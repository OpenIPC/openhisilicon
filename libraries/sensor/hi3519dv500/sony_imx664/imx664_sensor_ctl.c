/*
 * Sony IMX664 for Hi3519DV500: I2C access and bring-up, in the order the
 * SIP-K664D5's stock xipc uses (imx664_init 0x550d20): standby, the register
 * table, the AE registers, then standby cancel and master start.
 */

#include <stdio.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>

#include "ot_i2c.h"
#include "securec.h"

#include "imx664_cmos.h"
#include "imx664_cfg.h"

#define I2C_DEV_FILE_NUM     16
#define I2C_BUF_NUM          8

static int g_fd[OT_ISP_MAX_PIPE_NUM] = {[0 ...(OT_ISP_MAX_PIPE_NUM - 1)] = -1};

/* The orientation last asked for, per pipe, written again by every bring-up
 * while the sensor is in standby. */
static ot_isp_sns_mirrorflip_type g_mirror_flip[OT_ISP_MAX_PIPE_NUM] = {
    [0 ...(OT_ISP_MAX_PIPE_NUM - 1)] = ISP_SNS_NORMAL
};

/* imx664_i2c_init, 0x54c860 */
static int imx664_i2c_init(ot_vi_pipe vi_pipe)
{
    int ret;
    char dev_file[I2C_DEV_FILE_NUM] = {0};
    td_u8 dev_num;
    ot_isp_sns_commbus *bus_info = TD_NULL;

    if (g_fd[vi_pipe] >= 0) {
        return TD_SUCCESS;
    }

    bus_info = imx664_get_bus_info(vi_pipe);
    dev_num = bus_info->i2c_dev;
    (td_void)snprintf_s(dev_file, sizeof(dev_file), sizeof(dev_file) - 1, "/dev/i2c-%u", dev_num);

    g_fd[vi_pipe] = open(dev_file, O_RDWR, S_IRUSR | S_IWUSR);
    if (g_fd[vi_pipe] < 0) {
        isp_err_trace("Open /dev/i2c-%u error!\n", dev_num);
        return TD_FAILURE;
    }

    ret = ioctl(g_fd[vi_pipe], OT_I2C_SLAVE_FORCE, (IMX664_I2C_ADDR >> 1));
    if (ret < 0) {
        isp_err_trace("I2C_SLAVE_FORCE error!\n");
        close(g_fd[vi_pipe]);
        g_fd[vi_pipe] = -1;
        return ret;
    }

    return TD_SUCCESS;
}

static int imx664_i2c_exit(ot_vi_pipe vi_pipe)
{
    if (g_fd[vi_pipe] >= 0) {
        close(g_fd[vi_pipe]);
        g_fd[vi_pipe] = -1;
        return TD_SUCCESS;
    }
    return TD_FAILURE;
}

td_s32 imx664_read_register(ot_vi_pipe vi_pipe, td_u32 addr)
{
    ot_unused(vi_pipe);
    ot_unused(addr);
    return TD_SUCCESS;
}

/* imx664_write_register, 0x54c9f0: 16-bit address, 8-bit data. */
td_s32 imx664_write_register(ot_vi_pipe vi_pipe, td_u32 addr, td_u32 data)
{
    td_s32 ret;
    td_u8 buf[I2C_BUF_NUM];

    if (g_fd[vi_pipe] < 0) {
        return TD_SUCCESS;
    }

    buf[0] = (addr >> 8) & 0xff; /* shift 8 */
    buf[1] = addr & 0xff;
    buf[2] = data & 0xff; /* index 2 */

    ret = write(g_fd[vi_pipe], buf, IMX664_ADDR_BYTE + IMX664_DATA_BYTE);
    if (ret != IMX664_ADDR_BYTE + IMX664_DATA_BYTE) {
        isp_err_trace("I2C_WRITE error!\n");
        return TD_FAILURE;
    }
    return TD_SUCCESS;
}

static void delay_ms(int ms)
{
    usleep(ms * 1000); /* 1ms: 1000us */
}

/* imx664_standby, 0x54cb50 */
static td_s32 imx664_enter_standby(ot_vi_pipe vi_pipe)
{
    td_s32 ret = TD_SUCCESS;
    ret += imx664_write_register(vi_pipe, IMX664_STANDBY_ADDR, 0x01);
    ret += imx664_write_register(vi_pipe, 0x3001, 0x00);
    ret += imx664_write_register(vi_pipe, IMX664_XMSTA_ADDR, 0x01);
    return ret;
}

/* imx664_restart, 0x54cbe0 */
static td_s32 imx664_leave_standby(ot_vi_pipe vi_pipe)
{
    td_s32 ret = TD_SUCCESS;
    ret += imx664_write_register(vi_pipe, IMX664_STANDBY_ADDR, 0x00);
    delay_ms(24); /* 24ms */
    ret += imx664_write_register(vi_pipe, IMX664_XMSTA_ADDR, 0x00);
    ret += imx664_write_register(vi_pipe, 0x30a5, 0x00);
    return ret;
}

void imx664_standby(ot_vi_pipe vi_pipe)
{
    if (imx664_enter_standby(vi_pipe) != TD_SUCCESS) {
        isp_err_trace("write register failed!\n");
    }
}

void imx664_restart(ot_vi_pipe vi_pipe)
{
    if (imx664_leave_standby(vi_pipe) != TD_SUCCESS) {
        isp_err_trace("write register failed!\n");
    }
}

static td_s32 imx664_write_orientation(ot_vi_pipe vi_pipe)
{
    td_s32 ret = TD_SUCCESS;
    td_u32 mirror = 0;
    td_u32 flip = 0;

    switch (g_mirror_flip[vi_pipe]) {
        case ISP_SNS_MIRROR:
            mirror = 1;
            break;
        case ISP_SNS_FLIP:
            flip = 1;
            break;
        case ISP_SNS_MIRROR_FLIP:
            mirror = 1;
            flip = 1;
            break;
        default:
            break;
    }
    ret += imx664_write_register(vi_pipe, IMX664_HREVERSE_ADDR, mirror);
    ret += imx664_write_register(vi_pipe, IMX664_VREVERSE_ADDR, flip);
    return ret;
}

/* imx664_mirror_flip, 0x550c50: HREVERSE and VREVERSE. */
void imx664_mirror_flip(ot_vi_pipe vi_pipe, ot_isp_sns_mirrorflip_type sns_mirror_flip)
{
    if (sns_mirror_flip >= ISP_SNS_BUTT) {
        return;
    }
    g_mirror_flip[vi_pipe] = sns_mirror_flip;
    if (imx664_write_orientation(vi_pipe) != TD_SUCCESS) {
        isp_err_trace("write register failed!\n");
    }
}

/* The vendor's pfn_set_blc_clamp (0x550c40) writes nothing. */
td_void imx664_blc_clamp(ot_vi_pipe vi_pipe, ot_isp_sns_blc_clamp blc_clamp)
{
    imx664_set_blc_clamp_value(vi_pipe, blc_clamp.blc_clamp_en);
}

/* 0x54caa0: replay the AE registers (SHR0, gain, FDG, VMAX) in standby. Before
 * AE has filled them in, VMAX and SHR0 would go out as zero, so they are
 * seeded with the mode's frame length and the shortest exposure. */
static td_s32 imx664_default_reg_init(ot_vi_pipe vi_pipe)
{
    td_u32 i;
    td_s32 ret = TD_SUCCESS;
    ot_isp_sns_state *sns_state = imx664_get_ctx(vi_pipe);
    ot_isp_i2c_data *d = sns_state->regs_info[0].i2c_data;
    td_u32 shr0, vmax;

    if (sns_state->regs_info[0].reg_num < 8) { /* 8 registers */
        return TD_SUCCESS;
    }
    shr0 = d[0].data | (d[1].data << 8) | (d[2].data << 16); /* index 1, 2; shift 8, 16 */
    vmax = d[5].data | (d[6].data << 8) | (d[7].data << 16); /* index 5, 6, 7; shift 8, 16 */
    if (vmax == 0) {
        vmax = sns_state->fl_std;
    }
    if (shr0 == 0) {
        shr0 = vmax - 2; /* the shortest exposure, 2 lines */
    }

    for (i = 0; i < sns_state->regs_info[0].reg_num; i++) {
        td_u32 data = d[i].data;
        switch (i) {
            case 0: data = shr0 & 0xff; break;
            case 1: data = (shr0 >> 8) & 0xff; break;  /* shift 8 */
            case 2: data = (shr0 >> 16) & 0xf; break;  /* index 2, shift 16 */
            case 5: data = vmax & 0xff; break;         /* index 5 */
            case 6: data = (vmax >> 8) & 0xff; break;  /* index 6, shift 8 */
            case 7: data = (vmax >> 16) & 0xf; break;  /* index 7, shift 16 */
            default: break;
        }
        ret += imx664_write_register(vi_pipe, d[i].reg_addr, data);
    }
    return ret;
}

static td_u8 imx664_table_value(const imx664_reg_cfg *cfg, td_bool fps60)
{
    td_u32 i;

    if (fps60) {
        for (i = 0; i < sizeof(g_imx664_linear_1520p60_delta) / sizeof(g_imx664_linear_1520p60_delta[0]); i++) {
            if (g_imx664_linear_1520p60_delta[i].addr == cfg->addr) {
                return g_imx664_linear_1520p60_delta[i].data;
            }
        }
    }
    return cfg->data;
}

/* imx664_linear_1520p30_init 0x54fc70, imx664_linear_1520p60_init 0x54eca0 */
static td_s32 imx664_linear_1520p_init(ot_vi_pipe vi_pipe, td_bool fps60)
{
    td_u32 i;
    td_s32 ret = TD_SUCCESS;

    ret += imx664_enter_standby(vi_pipe);
    for (i = 0; i < sizeof(g_imx664_linear_1520p30) / sizeof(g_imx664_linear_1520p30[0]); i++) {
        ret += imx664_write_register(vi_pipe, g_imx664_linear_1520p30[i].addr,
                                     imx664_table_value(&g_imx664_linear_1520p30[i], fps60));
    }
    ret += imx664_default_reg_init(vi_pipe);
    ret += imx664_write_orientation(vi_pipe);
    ret += imx664_leave_standby(vi_pipe);

    if (ret != TD_SUCCESS) {
        isp_err_trace("imx664 1520P %dfps LINE init failed!\n", fps60 ? 60 : 30); /* 60fps, 30fps */
        return TD_FAILURE;
    }
    printf("===IMX664 1520P %dfps 12bit LINE Init OK!===\n", fps60 ? 60 : 30); /* 60fps, 30fps */
    return TD_SUCCESS;
}

/* imx664_init, 0x550d20 */
void imx664_init(ot_vi_pipe vi_pipe)
{
    ot_isp_sns_state *sns_state = imx664_get_ctx(vi_pipe);

    sns_check_pointer_void_return(sns_state);
    if (imx664_i2c_init(vi_pipe) != TD_SUCCESS) {
        isp_err_trace("i2c init failed!\n");
        return;
    }

    /* Left uninitialised on a failed write, so the next bring-up writes the
     * whole table again. (The vendor's imx664_init sets it regardless.) */
    if (imx664_linear_1520p_init(vi_pipe, sns_state->img_mode == IMX664_SENSOR_1520P_60FPS_LINEAR_MODE) !=
        TD_SUCCESS) {
        return;
    }
    sns_state->init = TD_TRUE;
}

/* imx664_exit, 0x550e10 */
void imx664_exit(ot_vi_pipe vi_pipe)
{
    if (imx664_i2c_exit(vi_pipe) != TD_SUCCESS) {
        isp_err_trace("imx664 exit failed!\n");
    }
}
