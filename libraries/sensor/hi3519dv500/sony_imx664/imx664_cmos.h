/*
 * Sony IMX664 for Hi3519DV500, recovered from the SIP-K664D5 module's stock
 * firmware (xipc). See README.md.
 */

#ifndef IMX664_CMOS_H
#define IMX664_CMOS_H

#include "ot_common.h"
#include "ot_common_isp.h"
#include "ot_common_video.h"
#include "ot_sns_ctrl.h"
#include "ot_type.h"

#ifdef __cplusplus
#if __cplusplus
extern "C" {
#endif
#endif

#define IMX664_I2C_ADDR    0x34
#define IMX664_ADDR_BYTE   2
#define IMX664_DATA_BYTE   1
#define imx664_sensor_get_ctx(pipe, ctx)   ((ctx) = imx664_get_ctx(pipe))

#define IMX664_FULL_LINES_MAX 0xFFFFF

/* VMAX of both linear modes; the 60 fps mode halves HMAX instead. */
#define IMX664_VMAX_1520P_LINEAR   1650

/* Register map */
#define IMX664_STANDBY_ADDR        0x3000
#define IMX664_XMSTA_ADDR          0x3002
#define IMX664_VMAX_ADDR_L         0x3028
#define IMX664_VMAX_ADDR_M         0x3029
#define IMX664_VMAX_ADDR_H         0x302A
#define IMX664_FDG_SEL0_ADDR       0x3030
#define IMX664_HREVERSE_ADDR       0x3020
#define IMX664_VREVERSE_ADDR       0x3021
#define IMX664_SHR0_ADDR_L         0x3050
#define IMX664_SHR0_ADDR_M         0x3051
#define IMX664_SHR0_ADDR_H         0x3052
#define IMX664_GAIN_ADDR_L         0x3070
#define IMX664_GAIN_ADDR_H         0x3071

typedef enum {
    IMX664_SENSOR_1520P_30FPS_LINEAR_MODE = 0,
    IMX664_SENSOR_1520P_60FPS_LINEAR_MODE,
    IMX664_MODE_BUTT
} imx664_res_mode;

typedef struct {
    td_u32      ver_lines;
    td_u32      max_ver_lines;
    td_float    max_fps;
    td_float    min_fps;
    td_u32      width;
    td_u32      height;
    td_u8       sns_mode;
    ot_wdr_mode wdr_mode;
    const char *mode_name;
} imx664_video_mode_tbl;

ot_isp_sns_state *imx664_get_ctx(ot_vi_pipe vi_pipe);
ot_isp_sns_commbus *imx664_get_bus_info(ot_vi_pipe vi_pipe);

td_void imx664_init(ot_vi_pipe vi_pipe);
td_void imx664_exit(ot_vi_pipe vi_pipe);
td_void imx664_standby(ot_vi_pipe vi_pipe);
td_void imx664_restart(ot_vi_pipe vi_pipe);
td_void imx664_mirror_flip(ot_vi_pipe vi_pipe, ot_isp_sns_mirrorflip_type sns_mirror_flip);
td_s32  imx664_write_register(ot_vi_pipe vi_pipe, td_u32 addr, td_u32 data);
td_s32  imx664_read_register(ot_vi_pipe vi_pipe, td_u32 addr);
td_void imx664_blc_clamp(ot_vi_pipe vi_pipe, ot_isp_sns_blc_clamp blc_clamp);
td_void imx664_set_blc_clamp_value(ot_vi_pipe vi_pipe, td_bool clamp_en);

#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif /* End of #ifdef __cplusplus */
#endif /* IMX664_CMOS_H */
