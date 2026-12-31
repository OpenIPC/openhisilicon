/* Sony IMX585 I2C and master-mode sequencing for Hi3519DV500. */
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "imx585_cfg.h"

#define STANDBY 0x3000
#define XMSTA 0x3002
#define HREVERSE 0x3020
#define VREVERSE 0x3021

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define DIGITAL_CLAMP 0x3458

static int g_fd[OT_ISP_MAX_PIPE_NUM] = { [0 ... OT_ISP_MAX_PIPE_NUM - 1] = -1 };
static td_u8 g_previous_mode[OT_ISP_MAX_PIPE_NUM];
static td_bool g_clamp_saved[OT_ISP_MAX_PIPE_NUM];
static td_u8 g_clamp_default[OT_ISP_MAX_PIPE_NUM];
static ot_isp_sns_mirrorflip_type g_orientation[OT_ISP_MAX_PIPE_NUM];
static td_bool g_orientation_set[OT_ISP_MAX_PIPE_NUM];

td_bool imx585_bus_open(ot_vi_pipe pipe)
{
    return g_fd[pipe] >= 0;
}

static int open_bus(ot_vi_pipe pipe)
{
    char path[24];
    int fd;

    if (g_fd[pipe] >= 0)
        return TD_SUCCESS;
    if (g_imx585_bus[pipe].i2c_dev < 0)
        return TD_FAILURE;
    snprintf(path, sizeof(path), "/dev/i2c-%d", g_imx585_bus[pipe].i2c_dev);
    fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return TD_FAILURE;
    if (ioctl(fd, I2C_SLAVE_FORCE, (unsigned long)(IMX585_I2C_ADDR >> 1)) < 0) {
        close(fd);
        return TD_FAILURE;
    }
    g_fd[pipe] = fd;
    return TD_SUCCESS;
}

/* A short transfer is an error even if the kernel returned >= 0. */
static int write_reg(ot_vi_pipe pipe, td_u16 addr, td_u8 value)
{
    td_u8 tx[] = {addr >> 8, addr & 0xff, value};

    if (g_fd[pipe] < 0 || write(g_fd[pipe], tx, sizeof(tx)) != sizeof(tx)) {
        isp_err_trace("IMX585: write 0x%04x failed\n", addr);
        return TD_FAILURE;
    }
    return TD_SUCCESS;
}

td_s32 imx585_write_register(ot_vi_pipe pipe, td_u32 addr, td_u32 data)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || addr > 0xffff || data > 0xff)
        return TD_FAILURE;
    return write_reg(pipe, addr, data);
}

td_s32 imx585_read_register(ot_vi_pipe pipe, td_u32 addr)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    td_u8 reg[] = {addr >> 8, addr & 0xff};
    td_u8 val;
    struct i2c_msg msgs[] = {
        { .addr = IMX585_I2C_ADDR >> 1, .len = sizeof(reg), .buf = reg },
        { .addr = IMX585_I2C_ADDR >> 1, .flags = I2C_M_RD, .len = 1, .buf = &val },
    };
    struct i2c_rdwr_ioctl_data xfer = { .msgs = msgs, .nmsgs = 2 };

    if (!sns || g_fd[pipe] < 0 || addr > 0xffff || ioctl(g_fd[pipe], I2C_RDWR, &xfer) != 2)
        return TD_FAILURE;
    return val;
}

static int write_table(ot_vi_pipe pipe, const imx585_reg *regs, size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i) {
        if (write_reg(pipe, regs[i].addr, regs[i].data) != TD_SUCCESS)
            return TD_FAILURE;
    }
    return TD_SUCCESS;
}

static int wait_us(td_u32 us)
{
    struct timespec delay = { .tv_nsec = us * 1000L };

    while (nanosleep(&delay, &delay) < 0) {
        if (errno != EINTR)
            return TD_FAILURE;
    }
    return TD_SUCCESS;
}

static int stop_master(ot_vi_pipe pipe)
{
    if (write_reg(pipe, STANDBY, 1) != TD_SUCCESS)
        return TD_FAILURE;
    return write_reg(pipe, XMSTA, 1);
}

static int start_master(ot_vi_pipe pipe)
{
    if (write_reg(pipe, STANDBY, 0) != TD_SUCCESS ||
        wait_us(20000) != TD_SUCCESS)
        return TD_FAILURE;
    return write_reg(pipe, XMSTA, 0);
}

static imx585_reg g_pattern_saved[OT_ISP_MAX_PIPE_NUM][6];
static td_bool g_pattern_active[OT_ISP_MAX_PIPE_NUM];

static int restore_pattern(ot_vi_pipe pipe)
{
    imx585_reg *saved = g_pattern_saved[pipe];
    int ret = TD_SUCCESS;
    size_t i;

    if (!g_pattern_active[pipe])
        return TD_SUCCESS;
    for (i = 0; i < ARRAY_LEN(g_pattern_saved[pipe]); ++i) {
        if (write_reg(pipe, saved[i].addr, saved[i].data) != TD_SUCCESS)
            ret = TD_FAILURE;
    }
    if (ret == TD_SUCCESS)
        g_pattern_active[pipe] = TD_FALSE;
    return ret;
}

/* Save black level, clock and pattern state once per diagnostic session. */
td_s32 imx585_set_test_pattern(ot_vi_pipe pipe, int pattern, unsigned int width)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    const imx585_reg controls[] = {
        {0x30dc, 0}, {0x30dd, 0}, {0x30e2, pattern}, {0x30e4, width},
        {0x30e0, 1}, {0x5300, 0x0a},
    };
    size_t i;

    if (!sns || !sns->init || g_imx585_calibrating[pipe] || sns->img_mode == IMX585_MODE_DOL2 ||
        pattern < -1 || pattern > 11 || width > 3)
        return TD_FAILURE;
    if (pattern == -1)
        return restore_pattern(pipe);
    if (!g_pattern_active[pipe]) {
        for (i = 0; i < ARRAY_LEN(controls); ++i) {
            int value = imx585_read_register(pipe, controls[i].addr);
            if (value < 0)
                return TD_FAILURE;
            g_pattern_saved[pipe][i] = (imx585_reg){controls[i].addr, value};
        }
        g_pattern_active[pipe] = TD_TRUE;
    }
    if (write_table(pipe, controls, ARRAY_LEN(controls)) != TD_SUCCESS) {
        restore_pattern(pipe);
        return TD_FAILURE;
    }
    return TD_SUCCESS;
}

/* Kurokesu disables DIGITAL_CLAMP with zero. Restore the actual
 * power-on byte on enable, without assuming the value of reserved bits. */
static int apply_clamp(ot_vi_pipe pipe, td_bool enable)
{
    td_u16 addr = DIGITAL_CLAMP;

    if (enable && !g_clamp_saved[pipe])
        return TD_SUCCESS;
    if (!g_clamp_saved[pipe]) {
        int value = imx585_read_register(pipe, addr);
        if (value < 0)
            return TD_FAILURE;
        g_clamp_default[pipe] = value;
        g_clamp_saved[pipe] = TD_TRUE;
    }
    if (write_reg(pipe, addr, enable ? g_clamp_default[pipe] : 0) != TD_SUCCESS)
        return TD_FAILURE;
    if (enable)
        g_clamp_saved[pipe] = TD_FALSE;
    return TD_SUCCESS;
}

void imx585_set_clamp(ot_vi_pipe pipe, ot_isp_sns_blc_clamp clamp)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    td_bool enable = !!clamp.blc_clamp_en;

    if (sns && (!sns->init || apply_clamp(pipe, enable) == TD_SUCCESS))
        g_imx585_clamp[pipe] = enable;
}

static int restore_mode(ot_vi_pipe pipe)
{
    int ret = TD_SUCCESS;

    switch (g_previous_mode[pipe]) {
    case IMX585_MODE_FULL:
        /* A new ISP process may have inherited a live sensor. Check WDMODE,
         * WINMODE and ADBIT in standby. On read failure program the defaults. */
        if (imx585_read_register(pipe, 0x301a) != 0 &&
            write_table(pipe, normal, ARRAY_LEN(normal)) != TD_SUCCESS)
            return TD_FAILURE;
        if (imx585_read_register(pipe, 0x3018) != 0x10 ||
            imx585_read_register(pipe, 0x3022) != 2)
            return write_table(pipe, full_scan, ARRAY_LEN(full_scan));
        return TD_SUCCESS;
    case IMX585_MODE_HDR12:
    case IMX585_MODE_HDR16:
    case IMX585_MODE_DOL2:
        ret = write_table(pipe, normal, ARRAY_LEN(normal));
        break;
    default:
        ret = write_table(pipe, full_scan, ARRAY_LEN(full_scan));
        break;
    }
    if (ret == TD_SUCCESS)
        g_previous_mode[pipe] = IMX585_MODE_FULL;
    return ret;
}

void imx585_exit(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns)
        return;
    /* ISP can exit before VI drains its last frames. Leave the master
     * running and defer readout changes to the next init in standby. */
    if (g_fd[pipe] >= 0 && close(g_fd[pipe]) < 0) {
        g_imx585_exit_status[pipe] = TD_FAILURE;
        isp_err_trace("IMX585: pipe %d I2C close failed\n", pipe);
    }
    g_imx585_calibrating[pipe] = TD_FALSE;
    g_fd[pipe] = -1;
    g_previous_mode[pipe] = IMX585_MODE_FULL;
    sns->init = TD_FALSE;
    sns->sync_init = TD_FALSE;
}

static void abort_stream(ot_vi_pipe pipe)
{
    g_imx585_failed[pipe] = TD_TRUE;
    /* A failed setup must not leave a partially programmed stream live. */
    if (stop_master(pipe) != TD_SUCCESS || restore_mode(pipe) != TD_SUCCESS)
        g_imx585_exit_status[pipe] = TD_FAILURE;
    if (restore_pattern(pipe) != TD_SUCCESS)
        g_imx585_exit_status[pipe] = TD_FAILURE;
    if (apply_clamp(pipe, TD_TRUE) != TD_SUCCESS)
        g_imx585_exit_status[pipe] = TD_FAILURE;
    imx585_exit(pipe);
}

void imx585_standby(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (sns && sns->init && stop_master(pipe) != TD_SUCCESS)
        abort_stream(pipe);
}

void imx585_restart(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (sns && sns->init && start_master(pipe) != TD_SUCCESS)
        abort_stream(pipe);
}

static int write_orientation(ot_vi_pipe pipe, ot_isp_sns_mirrorflip_type orientation)
{
    if (write_reg(pipe, HREVERSE, !!(orientation & ISP_SNS_MIRROR)) != TD_SUCCESS)
        return TD_FAILURE;
    return write_reg(pipe, VREVERSE, !!(orientation & ISP_SNS_FLIP));
}

/* Preserve the power-on orientation until the host requests a change. */
void imx585_mirror_flip(ot_vi_pipe pipe, ot_isp_sns_mirrorflip_type orientation)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || (unsigned int)orientation >= ISP_SNS_BUTT)
        return;
    if (!g_orientation_set[pipe] && orientation == ISP_SNS_NORMAL)
        return;
    /* A failed second transfer can leave just one axis reversed. Retry the
     * pair once, then restore the last setting without interrupting AE. */
    g_orientation_set[pipe] = TD_TRUE;
    if (sns->init && write_orientation(pipe, orientation) != TD_SUCCESS &&
        write_orientation(pipe, orientation) != TD_SUCCESS) {
        if (write_orientation(pipe, g_orientation[pipe]) != TD_SUCCESS)
            isp_err_trace("IMX585: pipe %d orientation unknown after rollback failure\n", pipe);
        else
            isp_err_trace("IMX585: pipe %d orientation change rolled back\n", pipe);
        return;
    }
    g_orientation[pipe] = orientation;
}

static int write_ae(ot_vi_pipe pipe)
{
    ot_isp_sns_regs_info *regs = &imx585_get_ctx(pipe)->regs_info[0];
    unsigned int j;

    imx585_update_regs(pipe);
    for (j = 0; j < regs->reg_num; ++j) {
        ot_isp_i2c_data *reg = &regs->i2c_data[j];
        if (write_reg(pipe, reg->reg_addr, reg->data) != TD_SUCCESS)
            return TD_FAILURE;
    }
    return TD_SUCCESS;
}

void imx585_set_pixel_detect(ot_vi_pipe pipe, td_bool enable)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !sns->init || g_pattern_active[pipe] || sns->img_mode == IMX585_MODE_DOL2)
        return;
    g_imx585_calibrating[pipe] = enable;
    sns->sync_init = TD_FALSE;
    if (write_ae(pipe) != TD_SUCCESS) {
        /* A partial calibration write must not leave the stream at 5 fps.
         * Replay normal AE now and refresh all slots on the next ISP poll. */
        g_imx585_calibrating[pipe] = TD_FALSE;
        write_ae(pipe);
    }
}

static int write_hdr(ot_vi_pipe pipe, td_bool raw16)
{
    const imx585_hdr_config *c = &g_imx585_hdr[pipe];
    const imx585_reg controls[] = {
        {0x3081, c->gain}, {0x36d0, c->high & 255}, {0x36d1, c->high >> 8},
        {0x36d4, c->low & 255}, {0x36d5, c->low >> 8}, {0x36e2, c->blend},
    };
    const imx585_reg compressed[] = {
        {0x36e8, c->knee1 & 255}, {0x36e9, (c->knee1 >> 8) & 255}, {0x36ea, c->knee1 >> 16},
        {0x36e4, c->knee2 & 255}, {0x36e5, (c->knee2 >> 8) & 255}, {0x36e6, c->knee2 >> 16},
        {0x36ee, c->mid}, {0x36ec, c->top}, {0x36ef, 1},
    };
    /* Keep the two gain paths combined on VC0. On SIP-K585K5 the FRAMOS
     * COMBI_EN=0 delta produced two incomplete channels at 4K30. Only
     * disable gradation compression for native 16-bit output. */
    static const imx585_reg native[] = {{0x3023, 3}, {0x3024, 2}, {0x36ef, 0}};

    if (write_table(pipe, hdr, ARRAY_LEN(hdr)) != TD_SUCCESS ||
        write_table(pipe, controls, ARRAY_LEN(controls)) != TD_SUCCESS)
        return TD_FAILURE;
    return raw16 ? write_table(pipe, native, ARRAY_LEN(native)) :
        write_table(pipe, compressed, ARRAY_LEN(compressed));
}

/* Replace timing bytes in place to preserve the V39 write order. */
static int write_mode(ot_vi_pipe pipe, td_u8 mode)
{
    const imx585_reg *timing = NULL;
    size_t count = 0, i, j;

    if (mode == IMX585_MODE_RAW10) {
        timing = raw10;
        count = ARRAY_LEN(raw10);
    } else if (mode == IMX585_MODE_HDR12 || mode == IMX585_MODE_HDR16 || mode == IMX585_MODE_DOL2 ||
               mode == IMX585_MODE_CROP60 || mode == IMX585_MODE_BIN60) {
        timing = timing_1782;
        count = ARRAY_LEN(timing_1782);
    }
    g_previous_mode[pipe] = mode;
    for (i = 0; i < ARRAY_LEN(g_imx585_linear_4k30); ++i) {
        imx585_reg reg = g_imx585_linear_4k30[i];
        for (j = 0; j < count; ++j) {
            if (reg.addr == timing[j].addr) {
                reg.data = timing[j].data;
                break;
            }
        }
        if (write_reg(pipe, reg.addr, reg.data) != TD_SUCCESS)
            return TD_FAILURE;
    }
    switch (mode) {
    case IMX585_MODE_CROP:
    case IMX585_MODE_CROP60: return write_table(pipe, crop, ARRAY_LEN(crop));
    case IMX585_MODE_BIN:
    case IMX585_MODE_BIN60: return write_table(pipe, binning, ARRAY_LEN(binning));
    case IMX585_MODE_RAW10: return write_table(pipe, format10, ARRAY_LEN(format10));
    case IMX585_MODE_HDR12:
    case IMX585_MODE_HDR16: return write_hdr(pipe, mode == IMX585_MODE_HDR16);
    case IMX585_MODE_DOL2: return write_table(pipe, dol2_setup, ARRAY_LEN(dol2_setup));
    case IMX585_MODE_FULL: return TD_SUCCESS;
    default: return TD_FAILURE;
    }
}

void imx585_init(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns)
        return;
    sns->init = TD_FALSE;
    sns->sync_init = TD_FALSE;
    g_imx585_calibrating[pipe] = TD_FALSE;
    g_imx585_failed[pipe] = TD_TRUE;
    if (open_bus(pipe) != TD_SUCCESS) {
        isp_err_trace("IMX585: cannot open I2C bus %d\n", g_imx585_bus[pipe].i2c_dev);
        return;
    }
    if (stop_master(pipe) != TD_SUCCESS || restore_pattern(pipe) != TD_SUCCESS ||
        restore_mode(pipe) != TD_SUCCESS)
        goto fail;
    if (write_mode(pipe, sns->img_mode) != TD_SUCCESS ||
        apply_clamp(pipe, g_imx585_clamp[pipe]) != TD_SUCCESS ||
        write_ae(pipe) != TD_SUCCESS ||
        (g_orientation_set[pipe] && write_orientation(pipe, g_orientation[pipe]) != TD_SUCCESS) ||
        start_master(pipe) != TD_SUCCESS ||
        write_reg(pipe, 0x30a4, 0x0a) != TD_SUCCESS)
        goto fail;
    g_imx585_failed[pipe] = TD_FALSE;
    sns->init = TD_TRUE;
    return;

fail:
    abort_stream(pipe);
}
