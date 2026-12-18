/*
 * Sony IMX664 for Hi3519DV500: ISP, AE and AWB callbacks.
 *
 * Recovered from the SIP-K664D5 module's stock xipc (aarch64, the IMX664
 * driver compiled in) and written against this tree's hi3519dv500 sensor
 * interface, following sony_imx515. The addresses in the comments are xipc's.
 * Linear only, at 30 or 60 fps; see README.md.
 */

#include <stdio.h>
#include <stdlib.h>
#include "ot_mpi_isp.h"
#include "ot_mpi_ae.h"
#include "ot_mpi_awb.h"
#include "securec.h"

#include "imx664_cmos_param.h"
#include "imx664_cmos.h"

#define IMX664_ID                    664

#define higher_4bits(x) (((x) & 0xf0000) >> 16)
#define high_8bits(x) (((x) & 0xff00) >> 8)
#define low_8bits(x)  ((x) & 0x00ff)

#ifndef max
#define max(a, b) (((a) < (b)) ?  (b) : (a))
#endif

#ifndef min
#define min(a, b) (((a) > (b)) ?  (b) : (a))
#endif

#define imx664_sensor_set_ctx(pipe, ctx)   ((g_imx664_sns_state[pipe]) = (ctx))
#define imx664_sensor_reset_ctx(pipe)      (g_imx664_sns_state[pipe] = TD_NULL)

static td_u8 g_ae_stat_pos[OT_ISP_MAX_PIPE_NUM] = {0};
static td_u32 g_init_exposure[OT_ISP_MAX_PIPE_NUM]  = {0};
static td_u32 g_lines_per500ms[OT_ISP_MAX_PIPE_NUM] = {0};

static td_u16 g_init_wb_gain[OT_ISP_MAX_PIPE_NUM][OT_ISP_RGB_CHN_NUM] = {{0}};
static td_u16 g_sample_r_gain[OT_ISP_MAX_PIPE_NUM] = {0};
static td_u16 g_sample_b_gain[OT_ISP_MAX_PIPE_NUM] = {0};
static td_bool g_quick_start_en[OT_ISP_MAX_PIPE_NUM] = {TD_FALSE};

static td_bool g_ae_route_ex_valid[OT_ISP_MAX_PIPE_NUM] = {0};
static ot_isp_ae_route g_init_ae_route[OT_ISP_MAX_PIPE_NUM] = {{0}};
static ot_isp_ae_route_ex g_init_ae_route_ex[OT_ISP_MAX_PIPE_NUM] = {{0}};
static ot_isp_ae_route g_init_ae_route_sf[OT_ISP_MAX_PIPE_NUM] = {{0}};
static ot_isp_ae_route_ex g_init_ae_route_sf_ex[OT_ISP_MAX_PIPE_NUM] = {{0}};

/* xipc 0x1657d50: the SDK's default bus, I2C 0. The application overrides it
 * through pfn_set_bus_info (the K664D5's sensor is on I2C 3). */
ot_isp_sns_commbus g_imx664_bus_info[OT_ISP_MAX_PIPE_NUM] = {
    [0] = { .i2c_dev = 0},
    [1 ... OT_ISP_MAX_PIPE_NUM - 1] = { .i2c_dev = -1}
};

ot_isp_sns_state *g_imx664_sns_state[OT_ISP_MAX_PIPE_NUM] = {TD_NULL};

static td_bool blc_clamp_info[OT_ISP_MAX_PIPE_NUM] = {[0 ...(OT_ISP_MAX_PIPE_NUM - 1)] = TD_TRUE};

ot_isp_sns_commbus *imx664_get_bus_info(ot_vi_pipe vi_pipe)
{
    return &g_imx664_bus_info[vi_pipe];
}

ot_isp_sns_state *imx664_get_ctx(ot_vi_pipe vi_pipe)
{
    return g_imx664_sns_state[vi_pipe];
}

td_void imx664_set_blc_clamp_value(ot_vi_pipe vi_pipe, td_bool clamp_en)
{
    blc_clamp_info[vi_pipe] = clamp_en;
}

/* xipc 0x15d4710, the linear rows of the vendor's mode table. */
const imx664_video_mode_tbl g_imx664_mode_tbl[IMX664_MODE_BUTT] = {
    {IMX664_VMAX_1520P_LINEAR, IMX664_FULL_LINES_MAX, 30, 1,
     2688, 1520, 0, OT_WDR_MODE_NONE, "IMX664_SENSOR_1520P_30FPS_LINEAR_MODE"},
    {IMX664_VMAX_1520P_LINEAR, IMX664_FULL_LINES_MAX, 60, 1,
     2688, 1520, 1, OT_WDR_MODE_NONE, "IMX664_SENSOR_1520P_60FPS_LINEAR_MODE"},
};

/* Gain: one register (0x3070) in 0.3 dB steps, analog and digital indexes
 * summed into it. Above analog index 79 the sensor goes to high conversion
 * gain (FDG_SEL0) and the code loses 51 steps (15.3 dB). */
#define IMX664_AGAIN_MIN          1024
#define IMX664_AGAIN_MAX          188495  /* index 151, 45.3 dB */
#define IMX664_DGAIN_MIN          1024
#define IMX664_DGAIN_MAX          128914  /* index 140, 42 dB */
#define IMX664_AGAIN_TBL_RANGE    151
#define IMX664_DGAIN_TBL_RANGE    140
#define IMX664_HCG_THRESHOLD      79
#define IMX664_HCG_STEPS          51

#define IMX664_SHR0_MIN           8
/* The longest exposure the shutter can be given: SHR0 no less than 8. */
#define imx664_max_int_time(fl)   ((fl) - IMX664_SHR0_MIN)
#define IMX664_PIXEL_DETECT_SHR0  6

#define imx664_err_mode_print(sns_image_mode, sns_state) \
    do { \
        isp_err_trace("Not support! Width:%u, Height:%u, Fps:%f, WDRMode:%d\n", \
                      (sns_image_mode)->width,  \
                      (sns_image_mode)->height, \
                      (sns_image_mode)->fps,    \
                      (sns_state)->wdr_mode); \
    } while (0)

/* cmos_get_ae_default, 0x54bdb0 */
static td_void cmos_get_ae_comm_default(ot_vi_pipe vi_pipe, ot_isp_ae_sensor_default *ae_sns_dft,
    const ot_isp_sns_state *sns_state)
{
    /* The vendor (0x54bdb0) writes 30 here for every mode; the 60 fps mode
     * has the same VMAX at half the line time, so take the mode's rate. */
    td_u32 fps = (sns_state->img_mode < IMX664_MODE_BUTT) ?
        (td_u32)g_imx664_mode_tbl[sns_state->img_mode].max_fps : 30; /* 30fps */

    ae_sns_dft->full_lines_std = sns_state->fl_std;
    ae_sns_dft->flicker_freq = 50 * 256; /* light flicker freq: 50Hz, accuracy: 256 */
    ae_sns_dft->full_lines_max = IMX664_FULL_LINES_MAX;
    ae_sns_dft->hmax_times = (1000000000) / (sns_state->fl_std * fps); /* 1000000000ns */

    ae_sns_dft->again_accu.accu_type = OT_ISP_AE_ACCURACY_TABLE;
    ae_sns_dft->again_accu.accuracy  = 1;

    ae_sns_dft->dgain_accu.accu_type = OT_ISP_AE_ACCURACY_TABLE;
    ae_sns_dft->dgain_accu.accuracy = 1;

    ae_sns_dft->isp_dgain_shift = 8; /* accuracy: 8 */
    ae_sns_dft->min_isp_dgain_target = 1 << ae_sns_dft->isp_dgain_shift;
    ae_sns_dft->max_isp_dgain_target = 2 << ae_sns_dft->isp_dgain_shift; /* max 2 */
    if (g_lines_per500ms[vi_pipe] == 0) {
        ae_sns_dft->lines_per500ms = sns_state->fl_std * fps / 2; /* div 2 */
    } else {
        ae_sns_dft->lines_per500ms = g_lines_per500ms[vi_pipe];
    }

    ae_sns_dft->max_iris_fno = OT_ISP_IRIS_F_NO_1_0;
    ae_sns_dft->min_iris_fno = OT_ISP_IRIS_F_NO_32_0;

    ae_sns_dft->ae_route_ex_valid = TD_FALSE;
    ae_sns_dft->ae_route_attr.total_num = 0;
    ae_sns_dft->ae_route_attr_ex.total_num = 0;
    ae_sns_dft->quick_start.quick_start_enable = g_quick_start_en[vi_pipe];
    ae_sns_dft->quick_start.black_frame_num = 0;
    ae_sns_dft->ae_stat_pos = g_ae_stat_pos[vi_pipe]; /* 1 use be stat to AE */
    return;
}

/* 0x54a070 */
static td_void cmos_get_ae_linear_default(ot_vi_pipe vi_pipe, ot_isp_ae_sensor_default *ae_sns_dft,
    const ot_isp_sns_state *sns_state)
{
    ae_sns_dft->int_time_accu.accu_type = OT_ISP_AE_ACCURACY_LINEAR;
    ae_sns_dft->int_time_accu.accuracy = 2; /* exposure in steps of 2 lines */
    ae_sns_dft->int_time_accu.offset = 0;

    ae_sns_dft->max_again = IMX664_AGAIN_MAX;
    ae_sns_dft->min_again = IMX664_AGAIN_MIN;
    ae_sns_dft->max_again_target = ae_sns_dft->max_again;
    ae_sns_dft->min_again_target = ae_sns_dft->min_again;

    ae_sns_dft->max_dgain = IMX664_DGAIN_MAX;
    ae_sns_dft->min_dgain = IMX664_DGAIN_MIN;
    ae_sns_dft->max_dgain_target = ae_sns_dft->max_dgain;
    ae_sns_dft->min_dgain_target = ae_sns_dft->min_dgain;

    ae_sns_dft->max_isp_dgain_target = 255 << ae_sns_dft->isp_dgain_shift; /* 0xff00 */

    ae_sns_dft->ae_compensation = 0x38;
    ae_sns_dft->ae_exp_mode = OT_ISP_AE_EXP_HIGHLIGHT_PRIOR;
    ae_sns_dft->init_exposure = g_init_exposure[vi_pipe] ? g_init_exposure[vi_pipe] : 76151; /* init 76151 */

    ae_sns_dft->max_int_time = imx664_max_int_time(sns_state->fl_std);
    ae_sns_dft->min_int_time = 2; /* min 2 */
    ae_sns_dft->max_int_time_target = 65535; /* max 65535 */
    ae_sns_dft->min_int_time_target = 1; /* min 1 */
    ae_sns_dft->ae_route_ex_valid = g_ae_route_ex_valid[vi_pipe];
    (td_void)memcpy_s(&ae_sns_dft->ae_route_attr, sizeof(ot_isp_ae_route),
                      &g_init_ae_route[vi_pipe],  sizeof(ot_isp_ae_route));
    (td_void)memcpy_s(&ae_sns_dft->ae_route_attr_ex, sizeof(ot_isp_ae_route_ex),
                      &g_init_ae_route_ex[vi_pipe], sizeof(ot_isp_ae_route_ex));
    return;
}

static td_s32 cmos_get_ae_default(ot_vi_pipe vi_pipe, ot_isp_ae_sensor_default *ae_sns_dft)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_return(ae_sns_dft);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    (td_void)memset_s(&ae_sns_dft->ae_route_attr, sizeof(ot_isp_ae_route), 0, sizeof(ot_isp_ae_route));

    cmos_get_ae_comm_default(vi_pipe, ae_sns_dft, sns_state);

    switch (sns_state->wdr_mode) {
        case OT_WDR_MODE_NONE:   /* linear mode */
            cmos_get_ae_linear_default(vi_pipe, ae_sns_dft, sns_state);
            break;
        default:
            break;
    }

    return TD_SUCCESS;
}

static td_void cmos_config_vmax(ot_isp_sns_state *sns_state, td_u32 vmax)
{
    if (sns_state->wdr_mode == OT_WDR_MODE_NONE) {
        sns_state->regs_info[0].i2c_data[5].data = low_8bits(vmax); /* array index 5 */
        sns_state->regs_info[0].i2c_data[6].data = high_8bits(vmax); /* array index 6 */
        sns_state->regs_info[0].i2c_data[7].data = higher_4bits(vmax); /* array index 7 */
    }
    return;
}

/* cmos_fps_set, 0x54ba00: VMAX is kept even. */
static td_void cmos_fps_set(ot_vi_pipe vi_pipe, td_float fps, ot_isp_ae_sensor_default *ae_sns_dft)
{
    td_u32 lines, lines_max, vmax;
    td_float max_fps, min_fps;
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_void_return(ae_sns_dft);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    lines = g_imx664_mode_tbl[sns_state->img_mode].ver_lines;
    lines_max = g_imx664_mode_tbl[sns_state->img_mode].max_ver_lines;
    max_fps = g_imx664_mode_tbl[sns_state->img_mode].max_fps;
    min_fps = g_imx664_mode_tbl[sns_state->img_mode].min_fps;

    if ((fps > max_fps) || (fps < min_fps)) {
        isp_err_trace("Not support Fps: %f\n", fps);
        return;
    }

    vmax = (td_u32)(lines * max_fps / div_0_to_1_float(fps));
    vmax = (vmax > lines_max) ? lines_max : vmax;
    vmax = (vmax + 1) & ~1U;
    cmos_config_vmax(sns_state, vmax);

    sns_state->fl_std = vmax;
    ae_sns_dft->lines_per500ms = (td_u32)(lines * max_fps / 2); /* div 2 */

    ae_sns_dft->fps = fps;
    ae_sns_dft->full_lines_std = sns_state->fl_std;
    ae_sns_dft->max_int_time = imx664_max_int_time(sns_state->fl_std);
    sns_state->fl[0] = sns_state->fl_std;
    ae_sns_dft->full_lines = sns_state->fl[0];
    ae_sns_dft->hmax_times =
        (td_u32)((1000000000) / (sns_state->fl_std * div_0_to_1_float(fps))); /* 1000000000ns */

    return;
}

/* cmos_slow_framerate_set, 0x54b7c0 */
static td_void cmos_slow_framerate_set(ot_vi_pipe vi_pipe, td_u32 full_lines, ot_isp_ae_sensor_default *ae_sns_dft)
{
    td_u32 lines_max;
    td_u32 vmax;
    ot_isp_sns_state *sns_state = TD_NULL;
    sns_check_pointer_void_return(ae_sns_dft);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    if (sns_state->wdr_mode != OT_WDR_MODE_NONE) {
        return;
    }

    lines_max = g_imx664_mode_tbl[sns_state->img_mode].max_ver_lines;
    vmax = (full_lines > lines_max) ? lines_max : full_lines;
    sns_state->fl[0] = vmax;
    cmos_config_vmax(sns_state, vmax);

    ae_sns_dft->full_lines = sns_state->fl[0];
    ae_sns_dft->max_int_time = imx664_max_int_time(sns_state->fl[0]);

    return;
}

/* cmos_inttime_update_linear, 0x54b400: SHR0 counts back from the frame end,
 * rounded to even and held in [8, VMAX-1]. */
static td_void cmos_inttime_update_linear(ot_vi_pipe vi_pipe, td_u32 int_time)
{
    ot_isp_sns_state *sns_state = TD_NULL;
    td_u32 fl, value;

    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    fl = sns_state->fl[0];
    int_time -= int_time & 1;
    value = (int_time < fl) ? (fl - int_time) : 0;
    value = min(value, IMX664_FULL_LINES_MAX);
    value = max(value, IMX664_SHR0_MIN);
    value = min(value, fl - 1);

    sns_state->regs_info[0].i2c_data[0].data = low_8bits(value);
    sns_state->regs_info[0].i2c_data[1].data = high_8bits(value); /* index 1 */
    sns_state->regs_info[0].i2c_data[2].data = higher_4bits(value); /* index 2 */
    return;
}

static td_void cmos_inttime_update(ot_vi_pipe vi_pipe, td_u32 int_time)
{
    ot_isp_sns_state *sns_state = TD_NULL;
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    if (sns_state->wdr_mode == OT_WDR_MODE_NONE) {
        cmos_inttime_update_linear(vi_pipe, int_time);
    }
    return;
}

/* 1024 * 10^(i * 0.3 / 20), truncated, as the vendor computes it at run time
 * (cmos_again_calc_table 0x549d60, cmos_dgain_calc_table 0x549c10). */
static const td_u32 g_gain_table[IMX664_AGAIN_TBL_RANGE + 1] = {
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

static td_void imx664_gain_calc_table(td_u32 *gain_lin, td_u32 *gain_db, td_u32 range)
{
    td_u32 i;

    if (*gain_lin >= g_gain_table[range]) {
        *gain_lin = g_gain_table[range];
        *gain_db = range;
        return;
    }
    for (i = 1; i <= range; i++) {
        if (*gain_lin < g_gain_table[i]) {
            *gain_lin = g_gain_table[i - 1];
            *gain_db = i - 1;
            return;
        }
    }
}

static td_void cmos_again_calc_table(ot_vi_pipe vi_pipe, td_u32 *again_lin, td_u32 *again_db)
{
    sns_check_pointer_void_return(again_lin);
    sns_check_pointer_void_return(again_db);
    ot_unused(vi_pipe);

    imx664_gain_calc_table(again_lin, again_db, IMX664_AGAIN_TBL_RANGE);
}

static td_void cmos_dgain_calc_table(ot_vi_pipe vi_pipe, td_u32 *dgain_lin, td_u32 *dgain_db)
{
    sns_check_pointer_void_return(dgain_lin);
    sns_check_pointer_void_return(dgain_db);
    ot_unused(vi_pipe);

    imx664_gain_calc_table(dgain_lin, dgain_db, IMX664_DGAIN_TBL_RANGE);
}

/* cmos_gains_update, 0x54b330 */
static td_void cmos_gains_update(ot_vi_pipe vi_pipe, td_u32 again, td_u32 dgain)
{
    ot_isp_sns_state *sns_state = TD_NULL;
    td_u32 hcg = 0;
    td_u32 tmp;

    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    if (again > IMX664_HCG_THRESHOLD) {
        hcg = 1;
        again -= IMX664_HCG_STEPS;
    }
    tmp = again + dgain;

    sns_state->regs_info[0].i2c_data[3].data = low_8bits(tmp); /* index 3 */
    sns_state->regs_info[0].i2c_data[4].data = hcg;            /* index 4 */

    return;
}

static td_void cmos_get_inttime_max(ot_vi_pipe vi_pipe, td_u16 man_ratio_enable, td_u32 *ratio,
    ot_isp_ae_int_time_range *int_time, td_u32 *lf_max_int_time)
{
    sns_check_pointer_void_return(ratio);
    sns_check_pointer_void_return(int_time);
    sns_check_pointer_void_return(lf_max_int_time);
    ot_unused(vi_pipe);
    ot_unused(man_ratio_enable);

    return;
}

/* Only used in LINE_WDR mode */
static td_void cmos_ae_fswdr_attr_set(ot_vi_pipe vi_pipe, ot_isp_ae_fswdr_attr *ae_fswdr_attr)
{
    sns_check_pointer_void_return(ae_fswdr_attr);
    ot_unused(vi_pipe);
    return;
}

static td_s32 cmos_init_ae_exp_function(ot_isp_ae_sensor_exp_func *exp_func)
{
    sns_check_pointer_return(exp_func);

    (td_void)memset_s(exp_func, sizeof(ot_isp_ae_sensor_exp_func), 0, sizeof(ot_isp_ae_sensor_exp_func));

    exp_func->pfn_cmos_get_ae_default    = cmos_get_ae_default;
    exp_func->pfn_cmos_fps_set           = cmos_fps_set;
    exp_func->pfn_cmos_slow_framerate_set = cmos_slow_framerate_set;
    exp_func->pfn_cmos_inttime_update    = cmos_inttime_update;
    exp_func->pfn_cmos_gains_update      = cmos_gains_update;
    exp_func->pfn_cmos_again_calc_table  = cmos_again_calc_table;
    exp_func->pfn_cmos_dgain_calc_table  = cmos_dgain_calc_table;
    exp_func->pfn_cmos_get_inttime_max   = cmos_get_inttime_max;
    exp_func->pfn_cmos_ae_fswdr_attr_set = cmos_ae_fswdr_attr_set;

    return TD_SUCCESS;
}

/* AWB calibration, cmos_get_awb_default 0x54c120 */
#define CALIBRATE_STATIC_TEMP                         4950
#define CALIBRATE_STATIC_WB_R_GAIN                    548
#define CALIBRATE_STATIC_WB_GR_GAIN                   256
#define CALIBRATE_STATIC_WB_GB_GAIN                   256
#define CALIBRATE_STATIC_WB_B_GAIN                    556

#define CALIBRATE_AWB_P1                              (-37)
#define CALIBRATE_AWB_P2                              293
#define CALIBRATE_AWB_Q1                              0
#define CALIBRATE_AWB_A1                              174921
#define CALIBRATE_AWB_B1                              128
#define CALIBRATE_AWB_C1                              (-125756)

#define GOLDEN_RGAIN                                  0
#define GOLDEN_BGAIN                                  0

static td_s32 cmos_get_awb_default(ot_vi_pipe vi_pipe, ot_isp_awb_sensor_default *awb_sns_dft)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_return(awb_sns_dft);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    (td_void)memset_s(awb_sns_dft, sizeof(ot_isp_awb_sensor_default), 0, sizeof(ot_isp_awb_sensor_default));

    awb_sns_dft->wb_ref_temp = CALIBRATE_STATIC_TEMP;

    awb_sns_dft->gain_offset[0] = CALIBRATE_STATIC_WB_R_GAIN;
    awb_sns_dft->gain_offset[1] = CALIBRATE_STATIC_WB_GR_GAIN;
    awb_sns_dft->gain_offset[2] = CALIBRATE_STATIC_WB_GB_GAIN; /* index 2 */
    awb_sns_dft->gain_offset[3] = CALIBRATE_STATIC_WB_B_GAIN; /* index 3 */

    awb_sns_dft->wb_para[0] = CALIBRATE_AWB_P1;
    awb_sns_dft->wb_para[1] = CALIBRATE_AWB_P2;
    awb_sns_dft->wb_para[2] = CALIBRATE_AWB_Q1; /* index 2 */
    awb_sns_dft->wb_para[3] = CALIBRATE_AWB_A1; /* index 3 */
    awb_sns_dft->wb_para[4] = CALIBRATE_AWB_B1; /* index 4 */
    awb_sns_dft->wb_para[5] = CALIBRATE_AWB_C1; /* index 5 */

    awb_sns_dft->golden_rgain = GOLDEN_RGAIN;
    awb_sns_dft->golden_bgain = GOLDEN_BGAIN;

    (td_void)memcpy_s(&awb_sns_dft->ccm, sizeof(ot_isp_awb_ccm), &g_awb_ccm, sizeof(ot_isp_awb_ccm));
    (td_void)memcpy_s(&awb_sns_dft->agc_tbl, sizeof(ot_isp_awb_agc_table),
                      &g_awb_agc_table, sizeof(ot_isp_awb_agc_table));

    awb_sns_dft->init_rgain = g_init_wb_gain[vi_pipe][0]; /* 0: Rgain */
    awb_sns_dft->init_ggain = g_init_wb_gain[vi_pipe][1]; /* 1: Ggain */
    awb_sns_dft->init_bgain = g_init_wb_gain[vi_pipe][2]; /* 2: Bgain */
    awb_sns_dft->sample_rgain = g_sample_r_gain[vi_pipe];
    awb_sns_dft->sample_bgain = g_sample_b_gain[vi_pipe];

    return TD_SUCCESS;
}

static td_s32 cmos_init_awb_exp_function(ot_isp_awb_sensor_exp_func *exp_func)
{
    sns_check_pointer_return(exp_func);

    (td_void)memset_s(exp_func, sizeof(ot_isp_awb_sensor_exp_func), 0, sizeof(ot_isp_awb_sensor_exp_func));

    exp_func->pfn_cmos_get_awb_default = cmos_get_awb_default;

    return TD_SUCCESS;
}

static td_void cmos_get_isp_dng_default(const ot_isp_sns_state *sns_state, ot_isp_cmos_default *isp_def)
{
    ot_unused(sns_state);
    (td_void)memcpy_s(&isp_def->dng_color_param, sizeof(ot_isp_cmos_dng_color_param), &g_dng_color_param,
                      sizeof(ot_isp_cmos_dng_color_param));

    isp_def->sns_mode.dng_raw_format.bits_per_sample = 12; /* 12bit */
    isp_def->sns_mode.dng_raw_format.white_level = 4095; /* max 4095 */

    isp_def->sns_mode.dng_raw_format.default_scale.default_scale_hor.denominator = 1;
    isp_def->sns_mode.dng_raw_format.default_scale.default_scale_hor.numerator = 1;
    isp_def->sns_mode.dng_raw_format.default_scale.default_scale_ver.denominator = 1;
    isp_def->sns_mode.dng_raw_format.default_scale.default_scale_ver.numerator = 1;
    isp_def->sns_mode.dng_raw_format.cfa_repeat_pattern_dim.repeat_pattern_dim_row = 2; /* pattern 2 */
    isp_def->sns_mode.dng_raw_format.cfa_repeat_pattern_dim.repeat_pattern_dim_col = 2; /* pattern 2 */
    isp_def->sns_mode.dng_raw_format.black_level_repeat_dim.repeat_row = 2; /* pattern 2 */
    isp_def->sns_mode.dng_raw_format.black_level_repeat_dim.repeat_col = 2; /* pattern 2 */
    isp_def->sns_mode.dng_raw_format.cfa_layout = OT_ISP_CFALAYOUT_TYPE_RECTANGULAR;
    isp_def->sns_mode.dng_raw_format.cfa_plane_color[0] = 0;
    isp_def->sns_mode.dng_raw_format.cfa_plane_color[1] = 1;
    isp_def->sns_mode.dng_raw_format.cfa_plane_color[2] = 2; /* index 2, cfa_plane_color 2 */
    isp_def->sns_mode.dng_raw_format.cfa_pattern[0] = 0;
    isp_def->sns_mode.dng_raw_format.cfa_pattern[1] = 1;
    isp_def->sns_mode.dng_raw_format.cfa_pattern[2] = 1; /* index 2, cfa_pattern 1 */
    isp_def->sns_mode.dng_raw_format.cfa_pattern[3] = 2; /* index 3, cfa_pattern 2 */
    isp_def->sns_mode.valid_dng_raw_format = TD_TRUE;
    return;
}

/* cmos_get_isp_default, 0x54aca0. The vendor sets no CA table. */
static td_s32 cmos_get_isp_default(ot_vi_pipe vi_pipe, ot_isp_cmos_default *isp_def)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_return(isp_def);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    (td_void)memset_s(isp_def, sizeof(ot_isp_cmos_default), 0, sizeof(ot_isp_cmos_default));

    isp_def->key.bit1_clut    = 1;
    isp_def->clut             = &g_cmos_clut;
    isp_def->key.bit1_dpc     = 1;
    isp_def->dpc              = &g_cmos_dpc;
    isp_def->key.bit1_wdr     = 1;
    isp_def->wdr              = &g_cmos_wdr;
    isp_def->key.bit1_lsc     = 0;
    isp_def->lsc              = &g_cmos_lsc;
    isp_def->key.bit1_acs     = 0;
    isp_def->acs              = &g_cmos_acs;

    isp_def->key.bit1_demosaic         = 1;
    isp_def->demosaic                  = &g_cmos_demosaic;
    isp_def->key.bit1_sharpen          = 1;
    isp_def->sharpen                   = &g_cmos_yuv_sharpen;
    isp_def->key.bit1_drc              = 1;
    isp_def->drc                       = &g_cmos_drc;
    isp_def->key.bit1_bayer_nr         = 1;
    isp_def->bayer_nr                  = &g_cmos_bayer_nr;
    isp_def->key.bit1_anti_false_color = 1;
    isp_def->anti_false_color          = &g_cmos_anti_false_color;
    isp_def->key.bit1_ldci             = 1;
    isp_def->ldci                      = &g_cmos_ldci;
    isp_def->key.bit1_gamma            = 1;
    isp_def->gamma                     = &g_cmos_gamma;
    isp_def->key.bit1_ge               = 1;
    isp_def->ge                        = &g_cmos_ge;
    isp_def->key.bit1_dehaze           = 1;
    isp_def->dehaze                    = &g_cmos_dehaze;
    (td_void)memcpy_s(&isp_def->noise_calibration, sizeof(ot_isp_noise_calibration),
                      &g_cmos_noise_calibration, sizeof(ot_isp_noise_calibration));

    isp_def->wdr_switch_attr.exp_ratio[0] = 0x40;
    isp_def->sns_mode.sns_id = IMX664_ID;
    isp_def->sns_mode.sns_mode = sns_state->img_mode;
    cmos_get_isp_dng_default(sns_state, isp_def);

    return TD_SUCCESS;
}

/* cmos_get_isp_black_level, 0x54aba0: 720 on every channel in linear mode. */
static td_s32 cmos_get_isp_black_level(ot_vi_pipe vi_pipe, ot_isp_cmos_black_level *black_level)
{
    td_s32  i;
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_return(black_level);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    (td_void)memcpy_s(black_level, sizeof(ot_isp_cmos_black_level), &g_cmos_blc, sizeof(ot_isp_cmos_black_level));

    /* Don't need to update black level when iso change */
    black_level->auto_attr.update = TD_FALSE;

    if (sns_state->wdr_mode == OT_WDR_MODE_NONE) {
        for (i = 0; i < OT_ISP_BAYER_CHN_NUM; i++) {
            black_level->auto_attr.black_level[0][i] = 0x2D0;
        }
    }

    return TD_SUCCESS;
}

static td_s32 cmos_get_isp_blc_clamp_info(ot_vi_pipe vi_pipe, td_bool *blc_clamp_en)
{
    sns_check_pointer_return(blc_clamp_en);

    *blc_clamp_en = blc_clamp_info[vi_pipe];

    return TD_SUCCESS;
}

/* cmos_set_pixel_detect, 0x54aa20: 5 fps, no gain, the shortest SHR0. */
static td_void cmos_set_pixel_detect(ot_vi_pipe vi_pipe, td_bool enable)
{
    td_u32 full_lines_5fps;
    ot_isp_sns_state *sns_state = TD_NULL;

    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    if (sns_state->wdr_mode != OT_WDR_MODE_NONE || sns_state->img_mode >= IMX664_MODE_BUTT) {
        return;
    }
    full_lines_5fps = (td_u32)(IMX664_VMAX_1520P_LINEAR *
        g_imx664_mode_tbl[sns_state->img_mode].max_fps) / 5; /* 5fps */

    if (enable) { /* setup for ISP pixel calibration mode */
        imx664_write_register(vi_pipe, IMX664_GAIN_ADDR_L, 0x00);
        imx664_write_register(vi_pipe, IMX664_GAIN_ADDR_H, 0x00);
        /* Low conversion gain too, which the vendor (0x54aa20) leaves as AE
         * set it. Leaving the mode resynchronises every AE register,
         * FDG_SEL0 included, from the register list. */
        imx664_write_register(vi_pipe, IMX664_FDG_SEL0_ADDR, 0x00);

        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_L, low_8bits(full_lines_5fps));
        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_M, high_8bits(full_lines_5fps));
        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_H, higher_4bits(full_lines_5fps));

        imx664_write_register(vi_pipe, IMX664_SHR0_ADDR_L, low_8bits(IMX664_PIXEL_DETECT_SHR0));
        imx664_write_register(vi_pipe, IMX664_SHR0_ADDR_M, high_8bits(IMX664_PIXEL_DETECT_SHR0));
        imx664_write_register(vi_pipe, IMX664_SHR0_ADDR_H, higher_4bits(IMX664_PIXEL_DETECT_SHR0));
    } else { /* setup for ISP 'normal mode' */
        sns_state->fl_std = (sns_state->fl_std > IMX664_FULL_LINES_MAX) ?
            IMX664_FULL_LINES_MAX : sns_state->fl_std;
        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_L, low_8bits(sns_state->fl_std));
        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_M, high_8bits(sns_state->fl_std));
        imx664_write_register(vi_pipe, IMX664_VMAX_ADDR_H, higher_4bits(sns_state->fl_std));
        sns_state->sync_init = TD_FALSE;
    }

    return;
}

static td_s32 cmos_set_wdr_mode(ot_vi_pipe vi_pipe, td_u8 mode)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    sns_state->sync_init    = TD_FALSE;

    switch (mode & 0x3F) {
        case OT_WDR_MODE_NONE:
            sns_state->wdr_mode = OT_WDR_MODE_NONE;
            printf("linear mode\n");
            break;

        default:
            isp_err_trace("NOT support this mode!\n");
            return TD_FAILURE;
    }

    (td_void)memset_s(sns_state->wdr_int_time, sizeof(sns_state->wdr_int_time), 0, sizeof(sns_state->wdr_int_time));

    return TD_SUCCESS;
}

/* cmos_get_sns_regs_info, 0x54a680: SHR0, gain, FDG (one frame late), VMAX. */
static td_void cmos_comm_sns_reg_info_init(ot_vi_pipe vi_pipe, ot_isp_sns_state *sns_state)
{
    td_u32 i;
    sns_state->regs_info[0].sns_type = OT_ISP_SNS_TYPE_I2C;
    sns_state->regs_info[0].com_bus.i2c_dev = g_imx664_bus_info[vi_pipe].i2c_dev;
    sns_state->regs_info[0].cfg2_valid_delay_max = 5; /* delay_max 5 */
    sns_state->regs_info[0].reg_num = 8; /* reg_num 8 */

    for (i = 0; i < sns_state->regs_info[0].reg_num; i++) {
        sns_state->regs_info[0].i2c_data[i].update = TD_TRUE;
        sns_state->regs_info[0].i2c_data[i].dev_addr = IMX664_I2C_ADDR;
        sns_state->regs_info[0].i2c_data[i].addr_byte_num = IMX664_ADDR_BYTE;
        sns_state->regs_info[0].i2c_data[i].data_byte_num = IMX664_DATA_BYTE;
    }

    /* shutter related */
    sns_state->regs_info[0].i2c_data[0].delay_frame_num = 0;
    sns_state->regs_info[0].i2c_data[0].reg_addr = IMX664_SHR0_ADDR_L;
    sns_state->regs_info[0].i2c_data[1].delay_frame_num = 0;
    sns_state->regs_info[0].i2c_data[1].reg_addr = IMX664_SHR0_ADDR_M;
    sns_state->regs_info[0].i2c_data[2].delay_frame_num = 0; /* index 2 */
    sns_state->regs_info[0].i2c_data[2].reg_addr = IMX664_SHR0_ADDR_H; /* index 2 */

    sns_state->regs_info[0].i2c_data[3].delay_frame_num = 0; /* index 3 */
    sns_state->regs_info[0].i2c_data[3].reg_addr = IMX664_GAIN_ADDR_L; /* index 3 */
    sns_state->regs_info[0].i2c_data[4].delay_frame_num = 1;  /* index 4 */
    sns_state->regs_info[0].i2c_data[4].reg_addr = IMX664_FDG_SEL0_ADDR; /* index 4 */
    /* Vmax */
    sns_state->regs_info[0].i2c_data[5].delay_frame_num = 0; /* index 5 */
    sns_state->regs_info[0].i2c_data[5].reg_addr = IMX664_VMAX_ADDR_L; /* index 5 */
    sns_state->regs_info[0].i2c_data[6].delay_frame_num = 0; /* index 6 */
    sns_state->regs_info[0].i2c_data[6].reg_addr = IMX664_VMAX_ADDR_M; /* index 6 */
    sns_state->regs_info[0].i2c_data[7].delay_frame_num = 0; /* index 7 */
    sns_state->regs_info[0].i2c_data[7].reg_addr = IMX664_VMAX_ADDR_H; /* index 7 */
    return;
}

static td_void cmos_sns_reg_info_update(ot_vi_pipe vi_pipe, ot_isp_sns_state *sns_state)
{
    td_u32 i;
    ot_unused(vi_pipe);

    for (i = 0; i < sns_state->regs_info[0].reg_num; i++) {
        if (sns_state->regs_info[0].i2c_data[i].data ==
            sns_state->regs_info[1].i2c_data[i].data) {
            sns_state->regs_info[0].i2c_data[i].update = TD_FALSE;
        } else {
            sns_state->regs_info[0].i2c_data[i].update = TD_TRUE;
        }
    }

    return;
}

static td_s32 cmos_get_sns_regs_info(ot_vi_pipe vi_pipe, ot_isp_sns_regs_info *sns_regs_info)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    sns_check_pointer_return(sns_regs_info);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    if ((sns_state->sync_init == TD_FALSE) || (sns_regs_info->config == TD_FALSE)) {
        cmos_comm_sns_reg_info_init(vi_pipe, sns_state);
        sns_state->sync_init = TD_TRUE;
    } else {
        cmos_sns_reg_info_update(vi_pipe, sns_state);
    }

    sns_regs_info->config = TD_FALSE;
    (td_void)memcpy_s(sns_regs_info, sizeof(ot_isp_sns_regs_info),
                      &sns_state->regs_info[0], sizeof(ot_isp_sns_regs_info));
    (td_void)memcpy_s(&sns_state->regs_info[1], sizeof(ot_isp_sns_regs_info),
                      &sns_state->regs_info[0], sizeof(ot_isp_sns_regs_info));
    sns_state->fl[1] = sns_state->fl[0];

    return TD_SUCCESS;
}

/* cmos_set_image_mode, 0x54b090: above 30 fps is the 60 fps mode. */
static td_s32 cmos_set_image_mode(ot_vi_pipe vi_pipe, const ot_isp_cmos_sns_image_mode *sns_image_mode)
{
    td_u32 i;
    td_u8 image_mode;
    ot_isp_sns_state *sns_state = TD_NULL;
    sns_check_pointer_return(sns_image_mode);
    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_return(sns_state);

    image_mode = sns_state->img_mode;

    for (i = 0; i < IMX664_MODE_BUTT; i++) {
        if (sns_image_mode->fps <= g_imx664_mode_tbl[i].max_fps &&
            sns_image_mode->width <= g_imx664_mode_tbl[i].width &&
            sns_image_mode->height <= g_imx664_mode_tbl[i].height &&
            sns_state->wdr_mode == g_imx664_mode_tbl[i].wdr_mode) {
            image_mode = (imx664_res_mode)i;
            break;
        }
    }

    if (i >= IMX664_MODE_BUTT) {
        imx664_err_mode_print(sns_image_mode, sns_state);
        return TD_FAILURE;
    }

    sns_state->fl_std = g_imx664_mode_tbl[image_mode].ver_lines;

    if ((sns_state->init == TD_TRUE) && (image_mode == sns_state->img_mode)) {
        return OT_ISP_DO_NOT_NEED_SWITCH_IMAGEMODE; /* Don't need to switch image_mode */
    }

    sns_state->sync_init = TD_FALSE;
    sns_state->img_mode = image_mode;
    sns_state->fl[0] = sns_state->fl_std;
    sns_state->fl[1] = sns_state->fl[0];
    return TD_SUCCESS;
}

/* sensor_global_init, 0x54b2a0 */
static td_void sensor_global_init(ot_vi_pipe vi_pipe)
{
    ot_isp_sns_state *sns_state = TD_NULL;

    imx664_sensor_get_ctx(vi_pipe, sns_state);
    sns_check_pointer_void_return(sns_state);

    sns_state->init = TD_FALSE;
    sns_state->sync_init = TD_FALSE;
    sns_state->img_mode = IMX664_SENSOR_1520P_30FPS_LINEAR_MODE;
    sns_state->wdr_mode = OT_WDR_MODE_NONE;
    sns_state->fl_std  = IMX664_VMAX_1520P_LINEAR;
    sns_state->fl[0] = IMX664_VMAX_1520P_LINEAR;
    sns_state->fl[1] = IMX664_VMAX_1520P_LINEAR;

    (td_void)memset_s(&sns_state->regs_info[0], sizeof(ot_isp_sns_regs_info), 0, sizeof(ot_isp_sns_regs_info));
    (td_void)memset_s(&sns_state->regs_info[1], sizeof(ot_isp_sns_regs_info), 0, sizeof(ot_isp_sns_regs_info));
    return;
}

static td_s32 cmos_init_sensor_exp_function(ot_isp_sns_exp_func *sensor_exp_func)
{
    sns_check_pointer_return(sensor_exp_func);

    (td_void)memset_s(sensor_exp_func, sizeof(ot_isp_sns_exp_func), 0, sizeof(ot_isp_sns_exp_func));

    sensor_exp_func->pfn_cmos_sns_init         = imx664_init;
    sensor_exp_func->pfn_cmos_sns_exit         = imx664_exit;
    sensor_exp_func->pfn_cmos_sns_global_init  = sensor_global_init;
    sensor_exp_func->pfn_cmos_set_image_mode      = cmos_set_image_mode;
    sensor_exp_func->pfn_cmos_set_wdr_mode        = cmos_set_wdr_mode;
    sensor_exp_func->pfn_cmos_get_isp_default     = cmos_get_isp_default;
    sensor_exp_func->pfn_cmos_get_isp_black_level = cmos_get_isp_black_level;
    sensor_exp_func->pfn_cmos_get_blc_clamp_info  = cmos_get_isp_blc_clamp_info;
    sensor_exp_func->pfn_cmos_set_pixel_detect    = cmos_set_pixel_detect;
    sensor_exp_func->pfn_cmos_get_sns_reg_info    = cmos_get_sns_regs_info;

    return TD_SUCCESS;
}

static td_s32 imx664_set_bus_info(ot_vi_pipe vi_pipe, ot_isp_sns_commbus sns_bus_info)
{
    g_imx664_bus_info[vi_pipe].i2c_dev = sns_bus_info.i2c_dev;

    return TD_SUCCESS;
}

static td_s32 sensor_ctx_init(ot_vi_pipe vi_pipe)
{
    ot_isp_sns_state *sns_state_ctx = TD_NULL;

    imx664_sensor_get_ctx(vi_pipe, sns_state_ctx);

    if (sns_state_ctx == TD_NULL) {
        sns_state_ctx = (ot_isp_sns_state *)malloc(sizeof(ot_isp_sns_state));
        if (sns_state_ctx == TD_NULL) {
            isp_err_trace("Isp[%d] SnsCtx malloc memory failed!\n", vi_pipe);
            return OT_ERR_ISP_NOMEM;
        }
    }

    (td_void)memset_s(sns_state_ctx, sizeof(ot_isp_sns_state), 0, sizeof(ot_isp_sns_state));

    imx664_sensor_set_ctx(vi_pipe, sns_state_ctx);

    return TD_SUCCESS;
}

static td_void sensor_ctx_exit(ot_vi_pipe vi_pipe)
{
    ot_isp_sns_state *sns_state_ctx = TD_NULL;

    imx664_sensor_get_ctx(vi_pipe, sns_state_ctx);
    sns_free(sns_state_ctx);
    imx664_sensor_reset_ctx(vi_pipe);
    return;
}

static td_s32 sensor_register_callback(ot_vi_pipe vi_pipe, ot_isp_3a_alg_lib *ae_lib, ot_isp_3a_alg_lib *awb_lib)
{
    td_s32 ret;
    ot_isp_sns_register isp_register;
    ot_isp_ae_sensor_register ae_register;
    ot_isp_awb_sensor_register awb_register;
    ot_isp_sns_attr_info sns_attr_info;

    sns_check_pointer_return(ae_lib);
    sns_check_pointer_return(awb_lib);

    ret = sensor_ctx_init(vi_pipe);
    if (ret != TD_SUCCESS) {
        return TD_FAILURE;
    }

    sns_attr_info.sns_id = IMX664_ID;
    (td_void)cmos_init_sensor_exp_function(&isp_register.sns_exp);
    (td_void)cmos_init_ae_exp_function(&ae_register.sns_exp);
    (td_void)cmos_init_awb_exp_function(&awb_register.sns_exp);

    /* A failure undoes the registrations before it and frees the context,
     * so a retry starts from nothing. */
    ret = ot_mpi_isp_sensor_reg_callback(vi_pipe, &sns_attr_info, &isp_register);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor register callback function failed!\n");
        goto free_ctx;
    }
    ret = ot_mpi_ae_sensor_reg_callback(vi_pipe, ae_lib, &sns_attr_info, &ae_register);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor register callback function to ae lib failed!\n");
        goto unreg_isp;
    }
    ret = ot_mpi_awb_sensor_reg_callback(vi_pipe, awb_lib, &sns_attr_info, &awb_register);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor register callback function to awb lib failed!\n");
        goto unreg_ae;
    }
    return TD_SUCCESS;

unreg_ae:
    (td_void)ot_mpi_ae_sensor_unreg_callback(vi_pipe, ae_lib, IMX664_ID);
unreg_isp:
    (td_void)ot_mpi_isp_sensor_unreg_callback(vi_pipe, IMX664_ID);
free_ctx:
    sensor_ctx_exit(vi_pipe);
    return ret;
}

/* Every step is tried even when one fails; the first error is returned. */
static td_s32 sensor_unregister_callback(ot_vi_pipe vi_pipe, ot_isp_3a_alg_lib *ae_lib, ot_isp_3a_alg_lib *awb_lib)
{
    td_s32 ret;
    td_s32 err = TD_SUCCESS;

    sns_check_pointer_return(ae_lib);
    sns_check_pointer_return(awb_lib);

    ret = ot_mpi_isp_sensor_unreg_callback(vi_pipe, IMX664_ID);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor unregister callback function failed!\n");
        err = ret;
    }

    ret = ot_mpi_ae_sensor_unreg_callback(vi_pipe, ae_lib, IMX664_ID);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor unregister callback function to ae lib failed!\n");
        err = (err == TD_SUCCESS) ? ret : err;
    }

    ret = ot_mpi_awb_sensor_unreg_callback(vi_pipe, awb_lib, IMX664_ID);
    if (ret != TD_SUCCESS) {
        isp_err_trace("sensor unregister callback function to awb lib failed!\n");
        err = (err == TD_SUCCESS) ? ret : err;
    }

    sensor_ctx_exit(vi_pipe);
    return err;
}

static td_s32 sensor_set_init(ot_vi_pipe vi_pipe, ot_isp_init_attr *init_attr)
{
    sns_check_pointer_return(init_attr);

    g_init_exposure[vi_pipe]  = init_attr->exposure;
    g_lines_per500ms[vi_pipe] = init_attr->lines_per500ms;
    g_init_wb_gain[vi_pipe][0] = init_attr->wb_r_gain; /* 0: rgain */
    g_init_wb_gain[vi_pipe][1] = init_attr->wb_g_gain; /* 1: ggain */
    g_init_wb_gain[vi_pipe][2] = init_attr->wb_b_gain; /* 2: bgain */
    g_sample_r_gain[vi_pipe] = init_attr->sample_r_gain;
    g_sample_b_gain[vi_pipe] = init_attr->sample_b_gain;
    g_quick_start_en[vi_pipe] = init_attr->quick_start_en;
    g_ae_stat_pos[vi_pipe]       = init_attr->ae_stat_pos;
    g_ae_route_ex_valid[vi_pipe] = init_attr->ae_route_ex_valid;
    (td_void)memcpy_s(&g_init_ae_route[vi_pipe], sizeof(ot_isp_ae_route),
                      &init_attr->ae_route, sizeof(ot_isp_ae_route));
    (td_void)memcpy_s(&g_init_ae_route_ex[vi_pipe], sizeof(ot_isp_ae_route_ex),
                      &init_attr->ae_route_ex, sizeof(ot_isp_ae_route_ex));
    (td_void)memcpy_s(&g_init_ae_route_sf[vi_pipe], sizeof(ot_isp_ae_route),
                      &init_attr->ae_route_sf, sizeof(ot_isp_ae_route));
    (td_void)memcpy_s(&g_init_ae_route_sf_ex[vi_pipe], sizeof(ot_isp_ae_route_ex),
                      &init_attr->ae_route_sf_ex, sizeof(ot_isp_ae_route_ex));

    return TD_SUCCESS;
}

/* g_sns_imx664_obj, 0x1657d60 */
ot_isp_sns_obj g_sns_imx664_obj = {
    .pfn_register_callback     = sensor_register_callback,
    .pfn_un_register_callback  = sensor_unregister_callback,
    .pfn_standby               = imx664_standby,
    .pfn_restart               = imx664_restart,
    .pfn_mirror_flip           = imx664_mirror_flip,
    .pfn_set_blc_clamp         = imx664_blc_clamp,
    .pfn_write_reg             = imx664_write_register,
    .pfn_read_reg              = imx664_read_register,
    .pfn_set_bus_info          = imx664_set_bus_info,
    .pfn_set_init              = sensor_set_init
};
