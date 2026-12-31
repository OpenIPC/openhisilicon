/* Sony IMX585 ISP, AE and AWB callbacks for Hi3519DV500. */
#include <string.h>
#include "ot_mpi_isp.h"
#include "ot_mpi_ae.h"
#include "ot_mpi_awb.h"
#include "imx585_cmos.h"
#include "imx585_cmos_param.h"

#define IMX585_ID 585
#define DOL_RATIO 16
#define DOL_MAX_SHORT 256
#define DOL_MAX_LONG (DOL_RATIO * DOL_MAX_SHORT)
#define MAX_GAIN_CODE 240
#define MAX_DGAIN_INDEX 140
#define HCG_OFFSET 51

enum { ISP_REGISTERED = 1, AE_REGISTERED = 2, AWB_REGISTERED = 4 };

/* Board settings outlive the ISP, AE and AWB registrations. */
ot_isp_sns_commbus g_imx585_bus[OT_ISP_MAX_PIPE_NUM] = {
    [0] = { .i2c_dev = 3 },
    [1 ... OT_ISP_MAX_PIPE_NUM - 1] = { .i2c_dev = -1 },
};
static ot_isp_init_attr g_init_attr[OT_ISP_MAX_PIPE_NUM];
static ot_isp_sns_state g_sns_state[OT_ISP_MAX_PIPE_NUM];
static ot_isp_drc_attr g_dol2_drc[OT_ISP_MAX_PIPE_NUM];
static ot_isp_gamma_attr g_dol2_gamma[OT_ISP_MAX_PIPE_NUM];
static td_u8 g_registered[OT_ISP_MAX_PIPE_NUM];
static td_u8 g_requested_wdr[OT_ISP_MAX_PIPE_NUM];
static td_u32 g_pending_short[OT_ISP_MAX_PIPE_NUM];
static td_u32 g_gain[OT_ISP_MAX_PIPE_NUM];
static td_bool g_hcg[OT_ISP_MAX_PIPE_NUM];
static imx585_conversion_gain g_conversion[OT_ISP_MAX_PIPE_NUM];
imx585_hdr_config g_imx585_hdr[OT_ISP_MAX_PIPE_NUM];
td_bool g_imx585_clamp[OT_ISP_MAX_PIPE_NUM];
td_bool g_imx585_failed[OT_ISP_MAX_PIPE_NUM];
/* The SDK can call the void exit hook before unregistering the sensor. */
td_s32 g_imx585_exit_status[OT_ISP_MAX_PIPE_NUM];
td_bool g_imx585_calibrating[OT_ISP_MAX_PIPE_NUM];

ot_isp_sns_state *imx585_get_ctx(ot_vi_pipe pipe)
{
    if ((unsigned int)pipe >= OT_ISP_MAX_PIPE_NUM || !g_registered[pipe])
        return NULL;
    return &g_sns_state[pipe];
}

static td_s32 imx585_set_bus_info(ot_vi_pipe pipe, ot_isp_sns_commbus bus)
{
    if ((unsigned int)pipe >= OT_ISP_MAX_PIPE_NUM || bus.i2c_dev < -1)
        return TD_FAILURE;
    if (g_imx585_bus[pipe].i2c_dev != bus.i2c_dev) {
        if (imx585_bus_open(pipe))
            return TD_FAILURE;
        g_imx585_bus[pipe] = bus;
        g_sns_state[pipe].sync_init = TD_FALSE;
    }
    return TD_SUCCESS;
}

static td_s32 sensor_set_init(ot_vi_pipe pipe, ot_isp_init_attr *initial)
{
    if ((unsigned int)pipe >= OT_ISP_MAX_PIPE_NUM || !initial)
        return TD_FAILURE;
    g_init_attr[pipe] = *initial;
    return TD_SUCCESS;
}

static td_u32 line_rate(td_u8 mode)
{
    return mode == IMX585_MODE_FULL || mode == IMX585_MODE_CROP ||
           mode == IMX585_MODE_BIN || mode == IMX585_MODE_RAW10 ? 67500 : 135000;
}

static td_u32 exposure_step(td_u8 mode)
{
    return mode == IMX585_MODE_HDR12 || mode == IMX585_MODE_HDR16 || mode == IMX585_MODE_DOL2 ? 4 : 2;
}

static td_u32 min_shr(const ot_isp_sns_state *sns)
{
    return sns->hdr ? 16 : 8;
}

static td_u32 max_lines(td_u32 step)
{
    return 0xfffffU - 0xfffffU % step;
}

static td_u32 frame_length(td_u8 mode, td_float fps)
{
    td_u32 step = exposure_step(mode);
    td_u32 limit = mode == IMX585_MODE_CROP60 || mode == IMX585_MODE_BIN60 ? 60 : 30;

    if (!(fps >= 1 && fps <= limit) || (mode == IMX585_MODE_DOL2 && fps != 30))
        return 0;
    return (td_u32)((double)line_rate(mode) / fps / step + 0.5) * step;
}

static void set_lines(ot_isp_sns_state *sns, td_u32 lines)
{
    sns->fl[0] = lines;
    if (sns->wdr_int_time[0] > lines - min_shr(sns))
        sns->wdr_int_time[0] = lines - min_shr(sns);
}

static void select_readout(ot_vi_pipe pipe, td_u8 mode, td_u32 lines)
{
    ot_isp_sns_state *sns = &g_sns_state[pipe];

    if (sns->img_mode != mode || !sns->fl_std) {
        td_u8 previous = sns->img_mode;

        sns->img_mode = mode;
        sns->hdr = mode == IMX585_MODE_HDR12 || mode == IMX585_MODE_HDR16;
        sns->wdr_mode = mode == IMX585_MODE_DOL2 ? OT_WDR_MODE_2To1_LINE : OT_WDR_MODE_NONE;
        if (mode == IMX585_MODE_DOL2) {
            /* Apply one tone curve after fusion. Leave the shared tables intact. */
            g_dol2_drc[pipe] = g_drc;
            g_dol2_drc[pipe].enable = TD_TRUE;
            g_dol2_gamma[pipe] = g_gamma;
            g_dol2_gamma[pipe].enable = TD_FALSE;
            sns->wdr_int_time[0] = DOL_MAX_SHORT;
            sns->wdr_int_time[1] = DOL_MAX_LONG;
        } else {
            /* Carry the main exposure across line clocks. In DOL2 slot 0 is short. */
            td_u32 step = exposure_step(mode);
            td_u32 exposure = sns->wdr_int_time[previous == IMX585_MODE_DOL2 ? 1 : 0];

            exposure = (td_u64)exposure * line_rate(mode) / line_rate(previous);
            sns->wdr_int_time[0] = exposure < step ? step : exposure - exposure % step;
            sns->wdr_int_time[1] = 0;
        }
        g_imx585_hdr[pipe] = (imx585_hdr_config)IMX585_HDR_DEFAULTS;
        g_conversion[pipe] = IMX585_AUTO;
        g_hcg[pipe] = TD_FALSE;
        g_gain[pipe] = 0;
    }
    g_pending_short[pipe] = 0;
    g_requested_wdr[pipe] = sns->wdr_mode;
    sns->fl_std = lines;
    set_lines(sns, lines);
    sns->init = TD_FALSE;
    sns->sync_init = TD_FALSE;
    g_imx585_calibrating[pipe] = TD_FALSE;
}

static void sensor_global_init(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (sns) {
        memset(sns, 0, sizeof(*sns));
        select_readout(pipe, IMX585_MODE_FULL, 2250);
    }
}

static td_s32 cmos_set_image_mode(ot_vi_pipe pipe, const ot_isp_cmos_sns_image_mode *req)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    td_u8 mode, wdr;
    td_u32 lines;

    if (!sns)
        return TD_FAILURE;
    /* Consume the request once. On rejection keep the current WDR and AE. */
    wdr = g_requested_wdr[pipe];
    g_requested_wdr[pipe] = sns->wdr_mode;
    if (!req)
        return TD_FAILURE;
    if (req->width == 3840 && req->height == 2160) {
        if (wdr == OT_WDR_MODE_2To1_LINE && req->sns_mode != IMX585_LINEAR)
            goto unsupported;
        switch (req->sns_mode) {
        case IMX585_LINEAR:
            mode = wdr == OT_WDR_MODE_NONE ? IMX585_MODE_FULL : IMX585_MODE_DOL2;
            break;
        case IMX585_RAW10: mode = IMX585_MODE_RAW10; break;
        case IMX585_CLEAR_HDR: mode = IMX585_MODE_HDR12; break;
        case IMX585_CLEAR_HDR16: mode = IMX585_MODE_HDR16; break;
        default: goto unsupported;
        }
    } else if (req->width == 1920 && req->height == 1080 && wdr == OT_WDR_MODE_NONE) {
        if (req->sns_mode == IMX585_LINEAR)
            mode = req->fps > 30 ? IMX585_MODE_CROP60 : IMX585_MODE_CROP;
        else if (req->sns_mode == IMX585_BINNING)
            mode = req->fps > 30 ? IMX585_MODE_BIN60 : IMX585_MODE_BIN;
        else
            goto unsupported;
    } else {
        goto unsupported;
    }
    lines = frame_length(mode, req->fps);
    if (!lines)
        goto unsupported;
    if (sns->init && sns->img_mode == mode)
        return OT_ISP_DO_NOT_NEED_SWITCH_IMAGEMODE;
    select_readout(pipe, mode, lines);
    return TD_SUCCESS;

unsupported:
    isp_err_trace("IMX585: unsupported %ux%u at %.2f fps, sns_mode %u, WDR %u\n",
                  req->width, req->height, req->fps, req->sns_mode, wdr);
    return TD_FAILURE;
}

static td_s32 cmos_set_wdr_mode(ot_vi_pipe pipe, td_u8 mode)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    mode &= 0x3f;
    if (!sns)
        return TD_FAILURE;
    if (mode != OT_WDR_MODE_NONE && mode != OT_WDR_MODE_2To1_LINE) {
        g_requested_wdr[pipe] = sns->wdr_mode;
        isp_err_trace("IMX585: unsupported WDR mode %u\n", mode);
        return TD_FAILURE;
    }
    /* The ISP supplies the destination size and fps in set_image_mode. */
    g_requested_wdr[pipe] = mode;
    return TD_SUCCESS;
}

/* Gain in units of 1/1024, floor(1024 * 10^(0.3 * index / 20)). */
static const td_u32 gain_table[] = {
    1024, 1059, 1097, 1135, 1175, 1217, 1259, 1304, 1349, 1397,
    1446, 1497, 1549, 1604, 1660, 1719, 1779, 1842, 1906, 1973,
    2043, 2114, 2189, 2266, 2345, 2428, 2513, 2601, 2693, 2788,
    2886, 2987, 3092, 3201, 3313, 3430, 3550, 3675, 3804, 3938,
    4076, 4219, 4368, 4521, 4680, 4845, 5015, 5191, 5374, 5562,
    5758, 5960, 6170, 6387, 6611, 6843, 7084, 7333, 7591, 7857,
    8133, 8419, 8715, 9021, 9338, 9667, 10006, 10358, 10722, 11099,
    11489, 11893, 12311, 12743, 13191, 13655, 14135, 14631, 15146, 15678,
    16229, 16799, 17390, 18001, 18633, 19288, 19966, 20668, 21394, 22146,
    22924, 23730, 24564, 25427, 26320, 27245, 28203, 29194, 30220, 31282,
    32381, 33519, 34697, 35916, 37179, 38485, 39838, 41238, 42687, 44187,
    45740, 47347, 49011, 50734, 52517, 54362, 56272, 58250, 60297, 62416,
    64610, 66880, 69230, 71663, 74182, 76789, 79487, 82281, 85172, 88165,
    91264, 94471, 97791, 101227, 104785, 108467, 112279, 116225, 120309, 124537,
    128913, 133444, 138133, 142988, 148013, 153214, 158598, 164172, 169941, 175913,
    182095, 188495,
};

/* V39 xipc 0x537da0 enters HCG at 64 but varies the compensation.
 * The measured HCG advantage is 15.3 dB (51 steps). Keep hysteresis
 * only while the compensated gain code is non-negative. */
static td_u8 convert_gain(td_u8 again, td_bool *hcg)
{
    if (again >= 64)
        *hcg = TD_TRUE;
    else if (again < HCG_OFFSET)
        *hcg = TD_FALSE;
    return *hcg ? again - HCG_OFFSET : again;
}

/* Clear HDR shares the shutter. LG accepts 0..80, HG 32..97. */
static const td_u8 hdr_offset[] = {0, 20, 40, 60, 80, 97};

static td_u32 min_again(ot_vi_pipe pipe)
{
    if (g_sns_state[pipe].hdr) {
        td_u8 offset = hdr_offset[g_imx585_hdr[pipe].gain];
        return offset < 32 ? 32 - offset : 0;
    }
    return g_conversion[pipe] == IMX585_HCG ? 34 : 0;
}

static td_u32 max_again(ot_vi_pipe pipe)
{
    if (g_sns_state[pipe].hdr) {
        td_u8 offset = hdr_offset[g_imx585_hdr[pipe].gain];
        return offset < 17 ? 80 : 97 - offset;
    }
    return g_sns_state[pipe].img_mode == IMX585_MODE_DOL2 ? 100 : 150;
}

static td_u32 max_dgain(ot_vi_pipe pipe)
{
    if (g_sns_state[pipe].hdr)
        return 0;
    /* Fixed LCG and HCG write the analogue index without AUTO's offset. */
    if (g_conversion[pipe] != IMX585_AUTO)
        return MAX_GAIN_CODE - max_again(pipe);
    return MAX_DGAIN_INDEX;
}

td_s32 imx585_set_hdr(ot_vi_pipe pipe, const imx585_hdr_config *c)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || sns->init || !sns->hdr || !c || c->gain > 5 || c->blend > 7 ||
        c->high > 4095 || c->low > c->high)
        return TD_FAILURE;
    if (sns->img_mode != IMX585_MODE_HDR16 && (c->knee1 >= c->knee2 || c->knee2 > 0x1ffff ||
        c->mid < 6 || c->mid > 11 || c->top > 5))
        return TD_FAILURE;
    g_imx585_hdr[pipe] = *c;
    g_gain[pipe] = min_again(pipe);
    sns->sync_init = TD_FALSE;
    return TD_SUCCESS;
}

td_s32 imx585_set_conversion_gain(ot_vi_pipe pipe, imx585_conversion_gain mode)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || sns->init || sns->hdr || sns->img_mode == IMX585_MODE_DOL2 || (unsigned int)mode > IMX585_HCG)
        return TD_FAILURE;
    g_conversion[pipe] = mode;
    g_gain[pipe] = min_again(pipe);
    g_hcg[pipe] = mode == IMX585_HCG;
    sns->sync_init = TD_FALSE;
    return TD_SUCCESS;
}

static void fill_timing(const ot_isp_sns_state *sns, ot_isp_ae_sensor_default *ae)
{
    ae->fps = (td_float)line_rate(sns->img_mode) / sns->fl_std;
    ae->full_lines_std = sns->fl_std;
    ae->full_lines = sns->fl[0];
    ae->max_int_time = sns->img_mode == IMX585_MODE_DOL2 ? DOL_MAX_LONG : sns->fl[0] - min_shr(sns);
    ae->lines_per500ms = line_rate(sns->img_mode) / 2;
    ae->hmax_times = 1000000000U / line_rate(sns->img_mode);
}

static td_s32 cmos_get_ae_default(ot_vi_pipe pipe, ot_isp_ae_sensor_default *ae)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    const ot_isp_init_attr *initial;

    if (!sns || !ae)
        return TD_FAILURE;
    initial = &g_init_attr[pipe];
    memset(ae, 0, sizeof(*ae));
    fill_timing(sns, ae);
    if (initial->lines_per500ms)
        ae->lines_per500ms = initial->lines_per500ms;

    ae->full_lines_max = max_lines(exposure_step(sns->img_mode));
    ae->flicker_freq = 50 * 256;
    ae->int_time_accu.accu_type = OT_ISP_AE_ACCURACY_LINEAR;
    ae->int_time_accu.accuracy = exposure_step(sns->img_mode);
    ae->min_int_time = exposure_step(sns->img_mode);
    ae->min_int_time_target = exposure_step(sns->img_mode);
    ae->max_int_time_target = sns->img_mode == IMX585_MODE_DOL2 ? DOL_MAX_LONG : ae->full_lines_max - min_shr(sns);
    ae->again_accu.accu_type = OT_ISP_AE_ACCURACY_TABLE;
    ae->again_accu.accuracy = 1;
    ae->dgain_accu = ae->again_accu;
    ae->min_again = ae->min_again_target = gain_table[min_again(pipe)];
    ae->max_again = ae->max_again_target = sns->hdr || sns->img_mode == IMX585_MODE_DOL2 ?
        gain_table[max_again(pipe)] : 182272;
    ae->min_dgain = ae->min_dgain_target = 1024;
    ae->max_dgain = ae->max_dgain_target = gain_table[max_dgain(pipe)];
    ae->isp_dgain_shift = 8;
    ae->min_isp_dgain_target = 1 << ae->isp_dgain_shift;
    ae->max_isp_dgain_target = 2 << ae->isp_dgain_shift;
    ae->max_iris_fno = OT_ISP_IRIS_F_NO_1_0;
    ae->min_iris_fno = OT_ISP_IRIS_F_NO_32_0;
    ae->ae_compensation = 0x38;
    ae->ae_exp_mode = OT_ISP_AE_EXP_HIGHLIGHT_PRIOR;
    ae->init_exposure = initial->exposure ? initial->exposure : 76151;
    if (sns->img_mode == IMX585_MODE_DOL2) {
        ae->full_lines_max = sns->fl_std;
        ae->ae_exp_mode = OT_ISP_AE_EXP_LOWLIGHT_PRIOR;
        ae->ae_compensation = 32;
        ae->man_ratio_enable = TD_TRUE;
        ae->arr_ratio[0] = DOL_RATIO * 0x40;
        ae->arr_ratio[1] = ae->arr_ratio[2] = 0x40;
    }
    ae->ae_route_ex_valid = initial->ae_route_ex_valid;
    ae->ae_route_attr = initial->ae_route;
    ae->ae_route_attr_ex = initial->ae_route_ex;
    ae->quick_start.quick_start_enable = initial->quick_start_en;
    ae->ae_stat_pos = initial->ae_stat_pos;
    return TD_SUCCESS;
}

static void cmos_fps_set(ot_vi_pipe pipe, td_float fps, ot_isp_ae_sensor_default *ae)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    td_u32 lines;

    if (!sns || !ae)
        return;
    lines = frame_length(sns->img_mode, fps);
    if (!lines) {
        isp_err_trace("IMX585: unsupported %.2f fps for readout %u\n", fps, sns->img_mode);
        return;
    }
    sns->fl_std = lines;
    set_lines(sns, lines);
    fill_timing(sns, ae);
}

static void cmos_slow_framerate_set(ot_vi_pipe pipe, td_u32 lines, ot_isp_ae_sensor_default *ae)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !ae)
        return;
    if (sns->img_mode == IMX585_MODE_DOL2) {
        fill_timing(sns, ae);
        return;
    }
    if (lines < sns->fl_std)
        lines = sns->fl_std;
    td_u32 step = exposure_step(sns->img_mode);
    if (lines > max_lines(step))
        lines = max_lines(step);
    set_lines(sns, (lines + step - 1) / step * step);
    ae->full_lines = sns->fl[0];
    ae->max_int_time = sns->fl[0] - min_shr(sns);
}

static void cmos_inttime_update(ot_vi_pipe pipe, td_u32 integration)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns)
        return;
    if (sns->img_mode == IMX585_MODE_DOL2) {
        /* OT delivers short then long. Keep the old pair until both arrive.
         * Quantize once in short-line units so both shutters stay in phase. */
        if (!g_pending_short[pipe]) {
            g_pending_short[pipe] = integration ? integration : exposure_step(sns->img_mode);
            return;
        }
        integration /= DOL_RATIO;
        if (integration > g_pending_short[pipe])
            integration = g_pending_short[pipe];
        g_pending_short[pipe] = 0;
        if (integration > DOL_MAX_SHORT)
            integration = DOL_MAX_SHORT;
        if (integration < exposure_step(sns->img_mode))
            integration = exposure_step(sns->img_mode);
        sns->wdr_int_time[0] = integration - integration % exposure_step(sns->img_mode);
        sns->wdr_int_time[1] = sns->wdr_int_time[0] * DOL_RATIO;
        return;
    }
    if (integration < exposure_step(sns->img_mode))
        integration = exposure_step(sns->img_mode);
    if (integration > sns->fl[0] - min_shr(sns))
        integration = sns->fl[0] - min_shr(sns);
    sns->wdr_int_time[0] = integration - integration % exposure_step(sns->img_mode);
}

static void cmos_get_inttime_max(ot_vi_pipe pipe, td_u16 manual, td_u32 *ratio,
    ot_isp_ae_int_time_range *range, td_u32 *long_max)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    (void)manual;
    if (sns && range && long_max && sns->img_mode == IMX585_MODE_DOL2) {
        if (ratio)
            ratio[0] = DOL_RATIO * 0x40;
        range->int_time_min[0] = exposure_step(sns->img_mode);
        range->int_time_min[1] = exposure_step(sns->img_mode) * DOL_RATIO;
        range->int_time_max[0] = DOL_MAX_SHORT;
        *long_max = range->int_time_max[1] = DOL_MAX_LONG;
    } else if (sns && range && long_max) {
        range->int_time_min[0] = exposure_step(sns->img_mode);
        range->int_time_max[0] = sns->fl[0] - min_shr(sns);
        *long_max = range->int_time_max[0];
    }
}

static void calc_gain(td_u32 *linear, td_u32 *index, td_u32 minimum, td_u32 limit)
{
    td_u32 i = minimum;

    if (!linear || !index)
        return;
    while (i < limit && gain_table[i + 1] <= *linear)
        ++i;
    *linear = gain_table[i];
    *index = i;
}

static void cmos_again_calc_table(ot_vi_pipe pipe, td_u32 *linear, td_u32 *index)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (sns)
        calc_gain(linear, index, min_again(pipe), max_again(pipe));
}

static void cmos_dgain_calc_table(ot_vi_pipe pipe, td_u32 *linear, td_u32 *index)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (sns)
        calc_gain(linear, index, 0, max_dgain(pipe));
}

static void cmos_gains_update(ot_vi_pipe pipe, td_u32 again, td_u32 dgain)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns)
        return;
    if (again < min_again(pipe))
        again = min_again(pipe);
    if (again > max_again(pipe))
        again = max_again(pipe);
    if (dgain > max_dgain(pipe))
        dgain = max_dgain(pipe);
    if (!sns->hdr && sns->img_mode != IMX585_MODE_DOL2 && g_conversion[pipe] == IMX585_AUTO)
        again = convert_gain(again, &g_hcg[pipe]);
    g_gain[pipe] = again + dgain;
    if (g_gain[pipe] > MAX_GAIN_CODE)
        g_gain[pipe] = MAX_GAIN_CODE;
}

static void put_reg(ot_isp_sns_regs_info *regs, td_u16 addr, td_u32 value, unsigned int bytes)
{
    unsigned int i;

    for (i = 0; i < bytes; ++i) {
        ot_isp_i2c_data *reg = &regs->i2c_data[regs->reg_num++];

        reg->dev_addr = IMX585_I2C_ADDR;
        reg->reg_addr = addr + i;
        reg->addr_byte_num = 2;
        reg->data_byte_num = 1;
        reg->data = (value >> (i * 8)) & 0xff;
    }
}

/* Standby replay uses the same registers without consuming ISP deltas. */
void imx585_update_regs(ot_vi_pipe pipe)
{
    ot_isp_sns_state *sns = &g_sns_state[pipe];
    ot_isp_sns_regs_info *regs = &sns->regs_info[0];
    td_bool dol = sns->img_mode == IMX585_MODE_DOL2;
    td_bool cal = g_imx585_calibrating[pipe];
    td_u32 lines = cal ? line_rate(sns->img_mode) / 5 : sns->fl[0];
    td_u32 shr = cal ? min_shr(sns) : lines - sns->wdr_int_time[dol ? 1 : 0];

    regs->sns_type = OT_ISP_SNS_TYPE_I2C;
    regs->com_bus = g_imx585_bus[pipe];
    regs->cfg2_valid_delay_max = 2;
    regs->reg_num = 0;
    put_reg(regs, 0x3050, shr, 3);
    if (dol)
        put_reg(regs, 0x3054, IMX585_DOL_RHS1 - sns->wdr_int_time[0], 3);
    put_reg(regs, 0x306c, cal ? min_again(pipe) : g_gain[pipe], 2);
    put_reg(regs, 0x3028, lines, 3);
    if (!dol)
        put_reg(regs, 0x3030, cal ? 0 : g_hcg[pipe], 1);
}

static td_s32 cmos_get_sns_regs_info(ot_vi_pipe pipe, ot_isp_sns_regs_info *info)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);
    ot_isp_sns_regs_info *cur, *prev;
    unsigned int i;

    if (!sns || !info)
        return TD_FAILURE;
    if (g_imx585_bus[pipe].i2c_dev == -1 || g_imx585_failed[pipe]) {
        memset(info, 0, sizeof(*info));
        info->com_bus.i2c_dev = -1;
        return TD_SUCCESS;
    }
    imx585_update_regs(pipe);
    cur = &sns->regs_info[0];
    prev = &sns->regs_info[1];
    for (i = 0; i < cur->reg_num; ++i)
        cur->i2c_data[i].update = !sns->sync_init || !info->config ||
            cur->i2c_data[i].data != prev->i2c_data[i].data;
    *info = *cur;
    *prev = *cur;
    sns->fl[1] = sns->fl[0];
    sns->sync_init = TD_TRUE;
    return TD_SUCCESS;
}

static void awb_defaults(ot_isp_awb_sensor_default *awb)
{
    *awb = (ot_isp_awb_sensor_default){
        .wb_ref_temp = 4950,
        .gain_offset = {450, 256, 256, 447},
        .wb_para = {18, 238, 0, 212714, 128, -163748},
        .ccm = g_ccm,
        .agc_tbl = g_agc_tbl,
    };
}

static void isp_defaults(ot_isp_cmos_default *isp)
{
    *isp = (ot_isp_cmos_default){
        .key = {
            .bit1_drc = 1, .bit1_demosaic = 1, .bit1_gamma = 1,
            .bit1_sharpen = 1, .bit1_ldci = 1, .bit1_dpc = 1,
            .bit1_ge = 1, .bit1_anti_false_color = 1, .bit1_bayer_nr = 1,
            .bit1_ca = 1, .bit1_clut = 1, .bit1_wdr = 1, .bit1_dehaze = 1,
        },
        .drc = &g_drc,
        .demosaic = &g_demosaic,
        .gamma = &g_gamma,
        .sharpen = &g_sharpen,
        .ldci = &g_ldci,
        .dpc = &g_dpc,
        .lsc = &g_lsc,
        .ge = &g_ge,
        .anti_false_color = &g_anti_false_color,
        .bayer_nr = &g_bayer_nr,
        .ca = &g_ca,
        .clut = &g_clut,
        .wdr = &g_wdr,
        .dehaze = &g_dehaze,
        .acs = &g_acs,
        .noise_calibration = g_noise_calibration,
        .dng_color_param = g_dng_color_param,
    };
}

static td_s32 cmos_get_awb_default(ot_vi_pipe pipe, ot_isp_awb_sensor_default *awb)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !awb)
        return TD_FAILURE;
    awb_defaults(awb);
    awb->init_rgain = g_init_attr[pipe].wb_r_gain;
    awb->init_ggain = g_init_attr[pipe].wb_g_gain;
    awb->init_bgain = g_init_attr[pipe].wb_b_gain;
    awb->sample_rgain = g_init_attr[pipe].sample_r_gain;
    awb->sample_bgain = g_init_attr[pipe].sample_b_gain;
    return TD_SUCCESS;
}

static td_s32 cmos_get_isp_default(ot_vi_pipe pipe, ot_isp_cmos_default *isp)
{
    static const td_u8 numbers[] = {
        [IMX585_MODE_FULL] = IMX585_LINEAR, [IMX585_MODE_CROP] = IMX585_LINEAR, [IMX585_MODE_BIN] = IMX585_BINNING,
        [IMX585_MODE_CROP60] = IMX585_LINEAR, [IMX585_MODE_BIN60] = IMX585_BINNING,
        [IMX585_MODE_DOL2] = IMX585_LINEAR,
        [IMX585_MODE_HDR12] = IMX585_CLEAR_HDR, [IMX585_MODE_HDR16] = IMX585_CLEAR_HDR16,
        [IMX585_MODE_RAW10] = IMX585_RAW10,
    };
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !isp)
        return TD_FAILURE;
    td_u8 bits = sns->img_mode == IMX585_MODE_RAW10 ? 10 : sns->img_mode == IMX585_MODE_HDR16 ? 16 : 12;
    isp_defaults(isp);
    if (sns->img_mode == IMX585_MODE_DOL2) {
        isp->drc = &g_dol2_drc[pipe];
        isp->gamma = &g_dol2_gamma[pipe];
    }
    isp->sns_mode = (ot_isp_cmos_sns_mode){
        .sns_id = IMX585_ID,
        .sns_mode = numbers[sns->img_mode],
        .valid_dng_raw_format = TD_TRUE,
        .dng_raw_format = {
            .bits_per_sample = bits,
            .white_level = (1U << bits) - 1,
            .default_scale = { .default_scale_hor = {1, 1}, .default_scale_ver = {1, 1} },
            .black_level_repeat_dim = {2, 2},
            .cfa_repeat_pattern_dim = {2, 2},
            .cfa_layout = OT_ISP_CFALAYOUT_TYPE_RECTANGULAR,
            .cfa_plane_color = {0, 1, 2},
            .cfa_pattern = {0, 1, 1, 2},
        },
    };
    isp->wdr_switch_attr.exp_ratio[0] = sns->img_mode == IMX585_MODE_DOL2 ? DOL_RATIO * 0x40 : 0x40;
    return TD_SUCCESS;
}

static td_s32 cmos_get_isp_black_level(ot_vi_pipe pipe, ot_isp_cmos_black_level *blc)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !blc)
        return TD_FAILURE;
    *blc = g_blc;
    return TD_SUCCESS;
}

static td_s32 cmos_get_blc_clamp_info(ot_vi_pipe pipe, td_bool *enable)
{
    ot_isp_sns_state *sns = imx585_get_ctx(pipe);

    if (!sns || !enable)
        return TD_FAILURE;
    *enable = g_imx585_clamp[pipe];
    return TD_SUCCESS;
}

static td_s32 sensor_unregister_callback(ot_vi_pipe pipe, ot_isp_3a_alg_lib *ae, ot_isp_3a_alg_lib *awb)
{
    td_s32 ret, first = TD_SUCCESS;

    if ((unsigned int)pipe >= OT_ISP_MAX_PIPE_NUM || !ae || !awb)
        return TD_FAILURE;
    /* Keep failed registrations visible so cleanup can be retried. */
    if (g_registered[pipe] & AWB_REGISTERED) {
        ret = ot_mpi_awb_sensor_unreg_callback(pipe, awb, IMX585_ID);
        if (ret == TD_SUCCESS)
            g_registered[pipe] &= ~AWB_REGISTERED;
        else
            first = ret;
    }
    if (g_registered[pipe] & AE_REGISTERED) {
        ret = ot_mpi_ae_sensor_unreg_callback(pipe, ae, IMX585_ID);
        if (ret == TD_SUCCESS)
            g_registered[pipe] &= ~AE_REGISTERED;
        else if (first == TD_SUCCESS)
            first = ret;
    }
    if (g_registered[pipe] & ISP_REGISTERED) {
        ret = ot_mpi_isp_sensor_unreg_callback(pipe, IMX585_ID);
        imx585_exit(pipe);
        if (ret == TD_SUCCESS)
            g_registered[pipe] &= ~ISP_REGISTERED;
        if (first == TD_SUCCESS)
            first = ret != TD_SUCCESS ? ret : g_imx585_exit_status[pipe];
    }
    return first;
}

/* DOL2 uses a fixed ratio. There is no frame-stitching state to update. */
static void cmos_ae_fswdr_attr_set(ot_vi_pipe pipe, ot_isp_ae_fswdr_attr *attr)
{
    (void)pipe;
    (void)attr;
}

static td_s32 sensor_register_callback(ot_vi_pipe pipe, ot_isp_3a_alg_lib *ae, ot_isp_3a_alg_lib *awb)
{
    ot_isp_sns_attr_info info = { .sns_id = IMX585_ID };
    ot_isp_sns_register isp_reg = { .sns_exp = {
        .pfn_cmos_sns_init = imx585_init,
        .pfn_cmos_sns_exit = imx585_exit,
        .pfn_cmos_sns_global_init = sensor_global_init,
        .pfn_cmos_set_image_mode = cmos_set_image_mode,
        .pfn_cmos_set_wdr_mode = cmos_set_wdr_mode,
        .pfn_cmos_get_isp_default = cmos_get_isp_default,
        .pfn_cmos_get_isp_black_level = cmos_get_isp_black_level,
        .pfn_cmos_get_blc_clamp_info = cmos_get_blc_clamp_info,
        .pfn_cmos_get_sns_reg_info = cmos_get_sns_regs_info,
        .pfn_cmos_set_pixel_detect = imx585_set_pixel_detect,
    } };
    ot_isp_ae_sensor_register ae_reg = { .sns_exp = {
        .pfn_cmos_get_ae_default = cmos_get_ae_default,
        .pfn_cmos_fps_set = cmos_fps_set,
        .pfn_cmos_slow_framerate_set = cmos_slow_framerate_set,
        .pfn_cmos_inttime_update = cmos_inttime_update,
        .pfn_cmos_gains_update = cmos_gains_update,
        .pfn_cmos_again_calc_table = cmos_again_calc_table,
        .pfn_cmos_dgain_calc_table = cmos_dgain_calc_table,
        .pfn_cmos_get_inttime_max = cmos_get_inttime_max,
        .pfn_cmos_ae_fswdr_attr_set = cmos_ae_fswdr_attr_set,
    } };
    ot_isp_awb_sensor_register awb_reg = { .sns_exp = {
        .pfn_cmos_get_awb_default = cmos_get_awb_default,
    } };
    td_s32 ret;

    if ((unsigned int)pipe >= OT_ISP_MAX_PIPE_NUM || g_registered[pipe] || !ae || !awb)
        return TD_FAILURE;
    g_imx585_failed[pipe] = TD_FALSE;
    g_imx585_exit_status[pipe] = TD_SUCCESS;
    g_imx585_clamp[pipe] = TD_TRUE;
    /* ISP can call sns_global_init synchronously while registering. */
    g_registered[pipe] = ISP_REGISTERED;
    sensor_global_init(pipe);
    ret = ot_mpi_isp_sensor_reg_callback(pipe, &info, &isp_reg);
    if (ret != TD_SUCCESS) {
        imx585_exit(pipe);
        g_registered[pipe] = 0;
        return ret;
    }
    ret = ot_mpi_ae_sensor_reg_callback(pipe, ae, &info, &ae_reg);
    if (ret == TD_SUCCESS) {
        g_registered[pipe] |= AE_REGISTERED;
        ret = ot_mpi_awb_sensor_reg_callback(pipe, awb, &info, &awb_reg);
        if (ret == TD_SUCCESS) {
            g_registered[pipe] |= AWB_REGISTERED;
            return TD_SUCCESS;
        }
    }
    /* Preserve bus and initial attributes for a registration retry. */
    sensor_unregister_callback(pipe, ae, awb);
    return ret;
}

ot_isp_sns_obj g_sns_imx585_obj = {
    .pfn_register_callback = sensor_register_callback,
    .pfn_un_register_callback = sensor_unregister_callback,
    .pfn_set_bus_info = imx585_set_bus_info,
    .pfn_set_init = sensor_set_init,
    .pfn_standby = imx585_standby,
    .pfn_restart = imx585_restart,
    .pfn_mirror_flip = imx585_mirror_flip,
    .pfn_set_blc_clamp = imx585_set_clamp,
    .pfn_write_reg = imx585_write_register,
    .pfn_read_reg = imx585_read_register,
};
