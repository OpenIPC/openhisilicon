#ifndef IMX585_CMOS_H
#define IMX585_CMOS_H

#include "ot_sns_ctrl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Public sns_mode values. Resolution, frame rate and WDR are separate. */
enum {
    IMX585_LINEAR = 0,
    IMX585_BINNING = 1,
    IMX585_CLEAR_HDR = 3,
    IMX585_RAW10 = 4,
    IMX585_CLEAR_HDR16 = 5,
};

typedef struct {
    td_u16 low, high; /* EXP_TH_L/H, 0..4095 */
    td_u8 blend;      /* EXP_BK, 0..7 */
    td_u8 gain;       /* EXP_GAIN, 0..5 = +0/6/12/18/24/29.1 dB */
    td_u32 knee1, knee2; /* compression thresholds, 0..131071 */
    td_u8 mid, top;   /* slope = 1 / 2^code, mid 6..11, top 0..5 */
} imx585_hdr_config;

#define IMX585_HDR_DEFAULTS {0xc00, 0xe00, 0, 2, 1976, 0x1ffff, 6, 5}

typedef enum { IMX585_AUTO, IMX585_LCG, IMX585_HCG } imx585_conversion_gain;

/* Configure after image mode selection, before AE defaults and sns_init.
 * Serialize with callbacks. Changing modes restores the new mode defaults.
 * RAW16 ignores the compression fields. */
td_s32 imx585_set_hdr(ot_vi_pipe pipe, const imx585_hdr_config *config);
td_s32 imx585_set_conversion_gain(ot_vi_pipe pipe, imx585_conversion_gain mode);

/* On an initialized pipe, -1 restores the previous registers. 0..11
 * select Sony TPG patterns and width 0..3 selects 80/160/320/640 pixels. */
td_s32 imx585_set_test_pattern(ot_vi_pipe pipe, int pattern, unsigned int width);

#pragma GCC visibility push(hidden)
#define IMX585_I2C_ADDR 0x34
#define IMX585_DOL_RHS1 278

/* Internal readouts in ot_isp_sns_state.img_mode. */
enum {
    IMX585_MODE_FULL, IMX585_MODE_CROP, IMX585_MODE_BIN,
    IMX585_MODE_CROP60, IMX585_MODE_BIN60, IMX585_MODE_HDR12,
    IMX585_MODE_HDR16, IMX585_MODE_RAW10, IMX585_MODE_DOL2
};

extern ot_isp_sns_commbus g_imx585_bus[OT_ISP_MAX_PIPE_NUM];
extern imx585_hdr_config g_imx585_hdr[OT_ISP_MAX_PIPE_NUM];
extern td_bool g_imx585_clamp[OT_ISP_MAX_PIPE_NUM];
extern td_bool g_imx585_failed[OT_ISP_MAX_PIPE_NUM];
extern td_s32 g_imx585_exit_status[OT_ISP_MAX_PIPE_NUM];
extern td_bool g_imx585_calibrating[OT_ISP_MAX_PIPE_NUM];

ot_isp_sns_state *imx585_get_ctx(ot_vi_pipe pipe);
void imx585_update_regs(ot_vi_pipe pipe);
td_bool imx585_bus_open(ot_vi_pipe pipe);
void imx585_init(ot_vi_pipe);
void imx585_exit(ot_vi_pipe);
void imx585_standby(ot_vi_pipe);
void imx585_restart(ot_vi_pipe);
void imx585_mirror_flip(ot_vi_pipe, ot_isp_sns_mirrorflip_type);
void imx585_set_pixel_detect(ot_vi_pipe, td_bool);
td_s32 imx585_write_register(ot_vi_pipe, td_u32, td_u32);
td_s32 imx585_read_register(ot_vi_pipe, td_u32);

void imx585_set_clamp(ot_vi_pipe, ot_isp_sns_blc_clamp);
#pragma GCC visibility pop

#ifdef __cplusplus
}
#endif
#endif
