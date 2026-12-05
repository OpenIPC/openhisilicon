#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "hi_comm_sns.h"
#include "hi_comm_video.h"
#include "hi_sns_ctrl.h"
#include "mpi_isp.h"
#include "mpi_ae.h"
#include "mpi_awb.h"
#include "mpi_af.h"

#define GC2053_ID 2053

extern const unsigned char sensor_i2c_addr;
extern const unsigned int  sensor_addr_byte;
extern const unsigned int  sensor_data_byte;

extern void sensor_init(void);
extern void sensor_exit(void);
extern int sensor_write_register(int addr, int data);

#define GC2053_FULL_LINES_MAX       (0x3FFF)
#define GC2053_EXPTIME_ADDR_H       (0x03)
#define GC2053_EXPTIME_ADDR_L       (0x04)
#define GC2053_AGAIN_ADDR_H         (0xb4)
#define GC2053_AGAIN_ADDR_L         (0xb3)
#define GC2053_DGAIN_ADDR_H         (0xb9)
#define GC2053_DGAIN_ADDR_L         (0xb8)
#define GC2053_AUTO_PREGAIN_ADDR_H  (0xb1)
#define GC2053_AUTO_PREGAIN_ADDR_L  (0xb2)
#define GC2053_VMAX_ADDR_H          (0x41)
#define GC2053_VMAX_ADDR_L          (0x42)
#define GC2053_STATUS_ADDR          (0x90)

#define SENSOR_1080P_30FPS_MODE     (1)
#define GC2053_VMAX_1080P30_LINEAR  (1125)

HI_U8 gu8SensorImageMode = SENSOR_1080P_30FPS_MODE;
WDR_MODE_E genSensorMode = WDR_MODE_NONE;
static HI_U32 gu32FullLinesStd = GC2053_VMAX_1080P30_LINEAR;
static HI_U32 gu32FullLines = GC2053_VMAX_1080P30_LINEAR;
static HI_BOOL bInit = HI_FALSE;
HI_BOOL bSensorInit = HI_FALSE;
ISP_SNS_REGS_INFO_S g_stSnsRegsInfo = {0};
ISP_SNS_REGS_INFO_S g_stPreSnsRegsInfo = {0};

static HI_S32 cmos_get_ae_default(AE_SENSOR_DEFAULT_S *pstAeSnsDft)
{
    if (HI_NULL == pstAeSnsDft) {
        printf("null pointer when get ae default value!\n");
        return -1;
    }

    pstAeSnsDft->u32LinesPer500ms = GC2053_VMAX_1080P30_LINEAR * 25 / 2;
    pstAeSnsDft->u32FullLinesStd = gu32FullLinesStd;
    pstAeSnsDft->u32FlickerFreq = 50 * 256;
    pstAeSnsDft->u32FullLinesMax = GC2053_FULL_LINES_MAX;
    pstAeSnsDft->u8AERunInterval = 1;
    pstAeSnsDft->u32InitExposure = 148859;

    pstAeSnsDft->au8HistThresh[0] = 0x0D;
    pstAeSnsDft->au8HistThresh[1] = 0x28;
    pstAeSnsDft->au8HistThresh[2] = 0x60;
    pstAeSnsDft->au8HistThresh[3] = 0x80;
    pstAeSnsDft->u8AeCompensation = 0x38;

    pstAeSnsDft->stIntTimeAccu.enAccuType = AE_ACCURACY_LINEAR;
    pstAeSnsDft->stIntTimeAccu.f32Accuracy = 1;
    pstAeSnsDft->stIntTimeAccu.f32Offset = 0;
    pstAeSnsDft->u32MaxIntTime = gu32FullLinesStd - 2;
    pstAeSnsDft->u32MinIntTime = 1;
    pstAeSnsDft->u32MaxIntTimeTarget = 65535;
    pstAeSnsDft->u32MinIntTimeTarget = 1;

    pstAeSnsDft->stAgainAccu.enAccuType = AE_ACCURACY_TABLE;
    pstAeSnsDft->stAgainAccu.f32Accuracy = 1;
    pstAeSnsDft->u32MaxAgain = 113168;
    pstAeSnsDft->u32MinAgain = 1024;
    pstAeSnsDft->u32MaxAgainTarget = pstAeSnsDft->u32MaxAgain;
    pstAeSnsDft->u32MinAgainTarget = pstAeSnsDft->u32MinAgain;

    pstAeSnsDft->stDgainAccu.enAccuType = AE_ACCURACY_LINEAR;
    pstAeSnsDft->stDgainAccu.f32Accuracy = 0.015625f;
    pstAeSnsDft->u32MaxDgain = 512;
    pstAeSnsDft->u32MinDgain = 64;
    pstAeSnsDft->u32MaxDgainTarget = pstAeSnsDft->u32MaxDgain;
    pstAeSnsDft->u32MinDgainTarget = pstAeSnsDft->u32MinDgain;

    pstAeSnsDft->u32ISPDgainShift = 8;
    pstAeSnsDft->u32MinISPDgainTarget = 1 << pstAeSnsDft->u32ISPDgainShift;
    pstAeSnsDft->u32MaxISPDgainTarget = 2 << pstAeSnsDft->u32ISPDgainShift;

    return 0;
}

static HI_VOID cmos_fps_set(HI_FLOAT f32Fps, AE_SENSOR_DEFAULT_S *pstAeSnsDft)
{
    HI_U32 u32VMAX = GC2053_VMAX_1080P30_LINEAR;

    if (HI_NULL == pstAeSnsDft) {
        return;
    }

    if ((f32Fps <= 30.0f) && (f32Fps >= 2.1f)) {
        u32VMAX = (HI_U32)(GC2053_VMAX_1080P30_LINEAR * 25.0f / f32Fps);
    } else {
        printf("Not support Fps: %f\n", f32Fps);
        return;
    }

    if (u32VMAX > GC2053_FULL_LINES_MAX) {
        u32VMAX = GC2053_FULL_LINES_MAX;
    }
    gu32FullLinesStd = u32VMAX;
    gu32FullLines = u32VMAX;

    g_stSnsRegsInfo.astI2cData[8].u32Data = 0x0;
    g_stSnsRegsInfo.astI2cData[9].u32Data = (u32VMAX & 0xFF);
    g_stSnsRegsInfo.astI2cData[10].u32Data = ((u32VMAX & 0xFF00) >> 8);

    pstAeSnsDft->f32Fps = f32Fps;
    pstAeSnsDft->u32LinesPer500ms = GC2053_VMAX_1080P30_LINEAR * 25 / 2;
    pstAeSnsDft->u32FullLinesStd = gu32FullLinesStd;
    pstAeSnsDft->u32FullLines = gu32FullLines;
    pstAeSnsDft->u32MaxIntTime = gu32FullLinesStd - 2;
}

static HI_VOID cmos_slow_framerate_set(HI_U32 u32FullLines, AE_SENSOR_DEFAULT_S *pstAeSnsDft)
{
    if (u32FullLines > GC2053_FULL_LINES_MAX) {
        u32FullLines = GC2053_FULL_LINES_MAX;
    }
    gu32FullLines = u32FullLines;

    g_stSnsRegsInfo.astI2cData[8].u32Data = 0x0;
    g_stSnsRegsInfo.astI2cData[9].u32Data = (gu32FullLines & 0xFF);
    g_stSnsRegsInfo.astI2cData[10].u32Data = ((gu32FullLines & 0xFF00) >> 8);

    pstAeSnsDft->u32FullLines = gu32FullLines;
    pstAeSnsDft->u32MaxIntTime = gu32FullLines - 2;
}

static HI_VOID cmos_inttime_update(HI_U32 u32IntTime)
{
    HI_U32 u32Val = (u32IntTime > GC2053_FULL_LINES_MAX) ? GC2053_FULL_LINES_MAX : u32IntTime;

    g_stSnsRegsInfo.astI2cData[0].u32Data = (u32Val & 0xFF);
    g_stSnsRegsInfo.astI2cData[1].u32Data = ((u32Val & 0xFF00) >> 8);
}

static const HI_U32 regValTable[29][4] = {
    { 0x00, 0x00, 0x01, 0x00 },
    { 0x00, 0x10, 0x01, 0x0c },
    { 0x00, 0x20, 0x01, 0x1b },
    { 0x00, 0x30, 0x01, 0x2c },
    { 0x00, 0x40, 0x01, 0x3f },
    { 0x00, 0x50, 0x02, 0x16 },
    { 0x00, 0x60, 0x02, 0x35 },
    { 0x00, 0x70, 0x03, 0x16 },
    { 0x00, 0x80, 0x04, 0x02 },
    { 0x00, 0x90, 0x04, 0x31 },
    { 0x00, 0xa0, 0x05, 0x32 },
    { 0x00, 0xb0, 0x06, 0x35 },
    { 0x00, 0xc0, 0x08, 0x04 },
    { 0x00, 0x5a, 0x09, 0x19 },
    { 0x00, 0x83, 0x0b, 0x0f },
    { 0x00, 0x93, 0x0d, 0x12 },
    { 0x00, 0x84, 0x10, 0x00 },
    { 0x00, 0x94, 0x12, 0x3a },
    { 0x01, 0x2c, 0x1a, 0x02 },
    { 0x01, 0x3c, 0x1b, 0x20 },
    { 0x00, 0x8c, 0x20, 0x0f },
    { 0x00, 0x9c, 0x26, 0x07 },
    { 0x02, 0x64, 0x36, 0x21 },
    { 0x02, 0x74, 0x37, 0x3a },
    { 0x00, 0xc6, 0x3d, 0x02 },
    { 0x00, 0xdc, 0x3f, 0x3f },
    { 0x02, 0x85, 0x3f, 0x3f },
    { 0x02, 0x95, 0x3f, 0x3f },
    { 0x00, 0xce, 0x3f, 0x3f },
};

static const HI_U32 analog_gain_table[29] = {
    1024,  1230,  1440,  1730,  2032,  2380,  2880,  3460,  4080,  4800,
    5776,  6760,  8064,  9500,  11552, 13600, 16132, 18912, 22528, 27036,
    32340, 38256, 45600, 53912, 63768, 76880, 92300, 108904, 123568,
};

static HI_VOID cmos_again_calc_table(HI_U32 *pu32AgainLin, HI_U32 *pu32AgainDb)
{
    int i;
    HI_U32 again;

    if (!pu32AgainLin || !pu32AgainDb) {
        return;
    }

    again = *pu32AgainLin;
    if (again >= analog_gain_table[28]) {
        *pu32AgainLin = analog_gain_table[28];
        *pu32AgainDb = 28;
        return;
    }

    for (i = 1; i < 29; i++) {
        if (again < analog_gain_table[i]) {
            *pu32AgainLin = analog_gain_table[i - 1];
            *pu32AgainDb = i - 1;
            break;
        }
    }
}

static HI_VOID cmos_gains_update(HI_U32 u32Again, HI_U32 u32Dgain)
{
    HI_U8 u8DgainHigh;
    HI_U8 u8DgainLow;

    if (u32Again >= 29) {
        u32Again = 28;
    }
    u8DgainHigh = (u32Dgain >> 6) & 0x0f;
    u8DgainLow = (u32Dgain & 0x3f) << 2;

    g_stSnsRegsInfo.astI2cData[2].u32Data = regValTable[u32Again][0];
    g_stSnsRegsInfo.astI2cData[3].u32Data = regValTable[u32Again][1];
    g_stSnsRegsInfo.astI2cData[4].u32Data = regValTable[u32Again][2];
    g_stSnsRegsInfo.astI2cData[5].u32Data = regValTable[u32Again][3];
    g_stSnsRegsInfo.astI2cData[6].u32Data = u8DgainHigh;
    g_stSnsRegsInfo.astI2cData[7].u32Data = u8DgainLow;
}

HI_S32 cmos_init_ae_exp_function(AE_SENSOR_EXP_FUNC_S *pstExpFuncs)
{
    memset(pstExpFuncs, 0, sizeof(AE_SENSOR_EXP_FUNC_S));
    pstExpFuncs->pfn_cmos_get_ae_default     = cmos_get_ae_default;
    pstExpFuncs->pfn_cmos_fps_set            = cmos_fps_set;
    pstExpFuncs->pfn_cmos_slow_framerate_set = cmos_slow_framerate_set;
    pstExpFuncs->pfn_cmos_inttime_update     = cmos_inttime_update;
    pstExpFuncs->pfn_cmos_gains_update       = cmos_gains_update;
    pstExpFuncs->pfn_cmos_again_calc_table   = cmos_again_calc_table;
    pstExpFuncs->pfn_cmos_dgain_calc_table   = NULL;
    return 0;
}

static AWB_CCM_S g_stAwbCcm = {
    6150,
    {
        569, 33198, 117,
        32792, 282, 32770,
        46, 32974, 416
    },
    4850,
    {
        0x025E, 0x81BA, 0x005C,
        0x8011, 0x0117, 0x8006,
        0x001D, 0x8118, 0x01FB
    },
    2650,
    {
        594, 33130, 24,
        32892, 353, 27,
        32803, 33246, 769
    }
};

static AWB_AGC_TABLE_S g_stAwbAgcTable = {
    1,
    { 118, 120, 115, 110, 100, 90, 95, 90, 72, 64, 56, 56, 56, 56, 56, 56 }
};

static HI_S32 cmos_get_awb_default(AWB_SENSOR_DEFAULT_S *pstAwbSnsDft)
{
    if (HI_NULL == pstAwbSnsDft) {
        printf("null pointer when get awb default value!\n");
        return -1;
    }

    memset(pstAwbSnsDft, 0, sizeof(AWB_SENSOR_DEFAULT_S));
    pstAwbSnsDft->u16WbRefTemp = 5082;
    pstAwbSnsDft->au16GainOffset[0] = 404;
    pstAwbSnsDft->au16GainOffset[1] = 256;
    pstAwbSnsDft->au16GainOffset[2] = 256;
    pstAwbSnsDft->au16GainOffset[3] = 509;
    pstAwbSnsDft->as32WbPara[0] = 13;
    pstAwbSnsDft->as32WbPara[1] = 213;
    pstAwbSnsDft->as32WbPara[2] = -30;
    pstAwbSnsDft->as32WbPara[3] = 186383;
    pstAwbSnsDft->as32WbPara[4] = 128;
    pstAwbSnsDft->as32WbPara[5] = -131654;
    pstAwbSnsDft->u8AWBRunInterval = 4;

    memcpy(&pstAwbSnsDft->stCcm, &g_stAwbCcm, sizeof(AWB_CCM_S));
    memcpy(&pstAwbSnsDft->stAgcTbl, &g_stAwbAgcTable, sizeof(AWB_AGC_TABLE_S));

    return 0;
}

HI_S32 cmos_init_awb_exp_function(AWB_SENSOR_EXP_FUNC_S *pstExpFuncs)
{
    memset(pstExpFuncs, 0, sizeof(AWB_SENSOR_EXP_FUNC_S));
    pstExpFuncs->pfn_cmos_get_awb_default = cmos_get_awb_default;
    return 0;
}

#define DMNR_CALIB_CARVE_NUM_GC2053 5
float g_coef_calib_GC2053[DMNR_CALIB_CARVE_NUM_GC2053][4] = {
    { 100.000000f, 2.000000f, 0.040110f, 8.391255f },
    { 800.000000f, 2.903090f, 0.047486f, 9.635272f },
    { 2525.000000f, 3.402261f, 0.055028f, 13.068982f },
    { 5500.000000f, 3.740363f, 0.063797f, 17.750826f },
    { 6194.000000f, 3.791971f, 0.062829f, 17.908888f },
};

static ISP_NR_ISO_PARA_TABLE_S g_stNrIsoParaTab[HI_ISP_NR_ISO_LEVEL_MAX] = {
    { 1500, 160, 0, 0 },
    { 1500, 120, 0, 0 },
    { 1500, 100, 0, 0 },
    { 1750, 80,  0, 8 },
    { 1500, 255, 0, 6 },
    { 1500, 255, 0, 0 },
    { 1375, 255, 0, 0 },
    { 1375, 255, 0, 0 },
    { 1375, 255, 0, 0 },
    { 1375, 255, 0, 0 },
    { 1250, 255, 0, 0 },
    { 1250, 255, 0, 0 },
    { 1250, 255, 0, 0 },
    { 1250, 255, 0, 0 },
    { 1250, 255, 0, 0 },
    { 1250, 255, 0, 0 },
};

static ISP_CMOS_DEMOSAIC_S g_stIspDemosaic = {
    1,
    24,
    16,
    24,
    1,
    { 8, 8, 8, 8, 8, 8, 8, 8, 3, 0, 0, 0, 0, 0, 0, 0 },
    { 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24 },
    400,
    { 512, 512, 512, 512, 512, 512, 512, 400, 0, 0, 0, 0, 0, 0, 0, 0 },
};

static ISP_CMOS_GE_S g_stIspGe = {
    1,
    7,
    7,
    8192,
    8192,
    { 1024, 1024, 1024, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048 },
};

static ISP_CMOS_RGBSHARPEN_S g_stIspRgbSharpen = {
    { 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 120, 64, 64, 43, 43, 43, 18, 18, 18, 200, 250, 250, 250, 250, 250, 250 },
    { 128, 200, 103, 86, 86, 86, 80, 80, 80, 250, 250, 250, 250, 250, 250, 250 },
    { 0, 0, 0, 0, 0, 0, 0, 40, 190, 200, 220, 250, 250, 250, 250, 250 },
    { 0, 0, 0, 0, 0, 0, 0, 60, 140, 0, 0, 0, 0, 0, 0, 0 },
    { 59, 59, 59, 59, 59, 59, 59, 59, 101, 0, 0, 0, 0, 0, 0, 0 },
    { 117, 117, 117, 108, 108, 108, 122, 122, 139, 0, 0, 0, 0, 0, 0, 0 },
};

static ISP_CMOS_UVNR_S g_stIspUVNR = {
    { 1, 2, 4, 5, 7, 48, 32, 16, 16, 16, 16, 16, 16, 16, 16, 16 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 2, 2 },
    { 0, 0, 0, 16, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34 },
};

static ISP_CMOS_DPC_S g_stCmosDpc = {
    { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0x24, 0x80, 0x80, 0x80, 0xE5, 0xE5, 0xE5, 0xE5 },
};

HI_U32 cmos_get_isp_default(ISP_CMOS_DEFAULT_S *pstDef)
{
    if (HI_NULL == pstDef) {
        printf("null pointer when get isp default value!\n");
        return -1;
    }

    memset(pstDef, 0, sizeof(ISP_CMOS_DEFAULT_S));
    pstDef->stDrc.bEnable         = HI_FALSE;
    pstDef->stDrc.u8Asymmetry     = 0x02;
    pstDef->stDrc.u8SecondPole    = 0xC0;
    pstDef->stDrc.u8Stretch       = 0x3C;
    pstDef->stDrc.u16BrightGainLmt = 0x7F;
    pstDef->stDrc.u16DarkGainLmtC = 0x7F;
    pstDef->stDrc.u16DarkGainLmtY = 0x7F;
    pstDef->stDrc.u8RangeVar      = 0x00;
    pstDef->stDrc.u8SpatialVar    = 0x0A;

    memcpy(&pstDef->stDemosaic, &g_stIspDemosaic, sizeof(ISP_CMOS_DEMOSAIC_S));
    memcpy(&pstDef->stRgbSharpen, &g_stIspRgbSharpen, sizeof(ISP_CMOS_RGBSHARPEN_S));
    memcpy(&pstDef->stGe, &g_stIspGe, sizeof(ISP_CMOS_GE_S));
    pstDef->stNoiseTbl.stNrCaliPara.u8CalicoefRow = DMNR_CALIB_CARVE_NUM_GC2053;
    pstDef->stNoiseTbl.stNrCaliPara.pCalibcoef = (HI_FLOAT (*)[4])g_coef_calib_GC2053;
    memcpy(&pstDef->stNoiseTbl.stIsoParaTable[0], &g_stNrIsoParaTab[0],
           sizeof(ISP_NR_ISO_PARA_TABLE_S) * HI_ISP_NR_ISO_LEVEL_MAX);
    memcpy(&pstDef->stUvnr, &g_stIspUVNR, sizeof(ISP_CMOS_UVNR_S));
    memcpy(&pstDef->stDpc, &g_stCmosDpc, sizeof(ISP_CMOS_DPC_S));

    pstDef->stSensorMaxResolution.u32MaxWidth = 1920;
    pstDef->stSensorMaxResolution.u32MaxHeight = 1080;

    return 0;
}

HI_U32 cmos_get_isp_black_level(ISP_CMOS_BLACK_LEVEL_S *pstBlackLevel)
{
    if (HI_NULL == pstBlackLevel) {
        printf("null pointer when get isp black level value!\n");
        return -1;
    }

    pstBlackLevel->bUpdate = HI_FALSE;
    pstBlackLevel->au16BlackLevel[0] = 256;
    pstBlackLevel->au16BlackLevel[1] = 256;
    pstBlackLevel->au16BlackLevel[2] = 256;
    pstBlackLevel->au16BlackLevel[3] = 256;

    return 0;
}

HI_VOID cmos_set_pixel_detect(HI_BOOL bEnable)
{
    (void)bEnable;
}

HI_VOID cmos_set_wdr_mode(HI_U8 u8Mode)
{
    bInit = HI_FALSE;
    if (u8Mode == WDR_MODE_NONE) {
        genSensorMode = WDR_MODE_NONE;
        gu32FullLinesStd = GC2053_VMAX_1080P30_LINEAR;
    } else {
        printf("GC2053 T2: unsupported WDR mode %u\n", u8Mode);
    }
}

HI_U32 cmos_get_sns_regs_info(ISP_SNS_REGS_INFO_S *pstSnsRegsInfo)
{
    HI_S32 i;

    if (HI_NULL == pstSnsRegsInfo) {
        printf("null pointer when get sns reg info!\n");
        return -1;
    }

    if (HI_FALSE == bInit) {
        g_stSnsRegsInfo.enSnsType = ISP_SNS_I2C_TYPE;
        g_stSnsRegsInfo.u8Cfg2ValidDelayMax = 3;
        g_stSnsRegsInfo.u32RegNum = 11;

        for (i = 0; i < (HI_S32)g_stSnsRegsInfo.u32RegNum; i++) {
            g_stSnsRegsInfo.astI2cData[i].bUpdate = HI_TRUE;
            g_stSnsRegsInfo.astI2cData[i].u8DevAddr = sensor_i2c_addr;
            g_stSnsRegsInfo.astI2cData[i].u32AddrByteNum = sensor_addr_byte;
            g_stSnsRegsInfo.astI2cData[i].u32DataByteNum = sensor_data_byte;
        }

        g_stSnsRegsInfo.astI2cData[0].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[0].u32RegAddr = GC2053_EXPTIME_ADDR_L;
        g_stSnsRegsInfo.astI2cData[0].u32Data = 0x60;
        g_stSnsRegsInfo.astI2cData[1].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[1].u32RegAddr = GC2053_EXPTIME_ADDR_H;
        g_stSnsRegsInfo.astI2cData[1].u32Data = 0x04;

        g_stSnsRegsInfo.astI2cData[2].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[2].u32RegAddr = GC2053_AGAIN_ADDR_H;
        g_stSnsRegsInfo.astI2cData[2].u32Data = 0x00;
        g_stSnsRegsInfo.astI2cData[3].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[3].u32RegAddr = GC2053_AGAIN_ADDR_L;
        g_stSnsRegsInfo.astI2cData[3].u32Data = 0x00;

        g_stSnsRegsInfo.astI2cData[4].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[4].u32RegAddr = GC2053_DGAIN_ADDR_L;
        g_stSnsRegsInfo.astI2cData[4].u32Data = 0x01;
        g_stSnsRegsInfo.astI2cData[5].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[5].u32RegAddr = GC2053_DGAIN_ADDR_H;
        g_stSnsRegsInfo.astI2cData[5].u32Data = 0x00;

        g_stSnsRegsInfo.astI2cData[6].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[6].u32RegAddr = GC2053_AUTO_PREGAIN_ADDR_H;
        g_stSnsRegsInfo.astI2cData[6].u32Data = 0x01;
        g_stSnsRegsInfo.astI2cData[7].u8DelayFrmNum = 1;
        g_stSnsRegsInfo.astI2cData[7].u32RegAddr = GC2053_AUTO_PREGAIN_ADDR_L;
        g_stSnsRegsInfo.astI2cData[7].u32Data = 0x00;

        g_stSnsRegsInfo.astI2cData[8].u8DelayFrmNum = 0;
        g_stSnsRegsInfo.astI2cData[8].u32RegAddr = GC2053_STATUS_ADDR;
        g_stSnsRegsInfo.astI2cData[8].u32Data = 0x00;
        g_stSnsRegsInfo.astI2cData[9].u8DelayFrmNum = 0;
        g_stSnsRegsInfo.astI2cData[9].u32RegAddr = GC2053_VMAX_ADDR_L;
        g_stSnsRegsInfo.astI2cData[9].u32Data = GC2053_VMAX_1080P30_LINEAR & 0xFF;
        g_stSnsRegsInfo.astI2cData[10].u8DelayFrmNum = 0;
        g_stSnsRegsInfo.astI2cData[10].u32RegAddr = GC2053_VMAX_ADDR_H;
        g_stSnsRegsInfo.astI2cData[10].u32Data = (GC2053_VMAX_1080P30_LINEAR >> 8) & 0xFF;

        bInit = HI_TRUE;
    } else {
        for (i = 0; i < (HI_S32)g_stSnsRegsInfo.u32RegNum - 2; i++) {
            g_stSnsRegsInfo.astI2cData[i].bUpdate =
                (g_stSnsRegsInfo.astI2cData[i].u32Data ==
                 g_stPreSnsRegsInfo.astI2cData[i].u32Data)
                    ? HI_FALSE
                    : HI_TRUE;
        }
        if (g_stSnsRegsInfo.astI2cData[6].bUpdate == HI_TRUE ||
            g_stSnsRegsInfo.astI2cData[7].bUpdate == HI_TRUE) {
            g_stSnsRegsInfo.astI2cData[6].bUpdate = HI_TRUE;
            g_stSnsRegsInfo.astI2cData[7].bUpdate = HI_TRUE;
        }
        g_stSnsRegsInfo.astI2cData[8].bUpdate = HI_TRUE;
        g_stSnsRegsInfo.astI2cData[9].bUpdate = HI_TRUE;
        g_stSnsRegsInfo.astI2cData[10].bUpdate = HI_TRUE;
    }

    memcpy(pstSnsRegsInfo, &g_stSnsRegsInfo, sizeof(ISP_SNS_REGS_INFO_S));
    memcpy(&g_stPreSnsRegsInfo, &g_stSnsRegsInfo, sizeof(ISP_SNS_REGS_INFO_S));

    return 0;
}

static HI_S32 cmos_set_image_mode(ISP_CMOS_SENSOR_IMAGE_MODE_S *pstSensorImageMode)
{
    bInit = HI_FALSE;

    if (HI_NULL == pstSensorImageMode) {
        printf("null pointer when set image mode\n");
        return -1;
    }

    if ((pstSensorImageMode->u16Width <= 1920) &&
        (pstSensorImageMode->u16Height <= 1080) &&
        (pstSensorImageMode->f32Fps <= 30.0f)) {
        if (HI_FALSE == bSensorInit) {
            gu8SensorImageMode = SENSOR_1080P_30FPS_MODE;
            return 0;
        }
        if (gu8SensorImageMode == SENSOR_1080P_30FPS_MODE) {
            return -1;
        }
        gu8SensorImageMode = SENSOR_1080P_30FPS_MODE;
        return 0;
    }

    printf("Not support! Width:%d, Height:%d, Fps:%f\n",
           pstSensorImageMode->u16Width,
           pstSensorImageMode->u16Height,
           pstSensorImageMode->f32Fps);
    return -1;
}

HI_VOID sensor_global_init(void)
{
    gu8SensorImageMode = SENSOR_1080P_30FPS_MODE;
    genSensorMode = WDR_MODE_NONE;
    gu32FullLinesStd = GC2053_VMAX_1080P30_LINEAR;
    gu32FullLines = GC2053_VMAX_1080P30_LINEAR;
    bInit = HI_FALSE;
    bSensorInit = HI_FALSE;

    memset(&g_stSnsRegsInfo, 0, sizeof(ISP_SNS_REGS_INFO_S));
    memset(&g_stPreSnsRegsInfo, 0, sizeof(ISP_SNS_REGS_INFO_S));
}

HI_S32 cmos_init_sensor_exp_function(ISP_SENSOR_EXP_FUNC_S *pstSensorExpFunc)
{
    memset(pstSensorExpFunc, 0, sizeof(ISP_SENSOR_EXP_FUNC_S));
    pstSensorExpFunc->pfn_cmos_sensor_init         = sensor_init;
    pstSensorExpFunc->pfn_cmos_sensor_exit         = sensor_exit;
    pstSensorExpFunc->pfn_cmos_sensor_global_init  = sensor_global_init;
    pstSensorExpFunc->pfn_cmos_set_image_mode      = cmos_set_image_mode;
    pstSensorExpFunc->pfn_cmos_set_wdr_mode        = cmos_set_wdr_mode;
    pstSensorExpFunc->pfn_cmos_get_isp_default     = cmos_get_isp_default;
    pstSensorExpFunc->pfn_cmos_get_isp_black_level = cmos_get_isp_black_level;
    pstSensorExpFunc->pfn_cmos_set_pixel_detect    = cmos_set_pixel_detect;
    pstSensorExpFunc->pfn_cmos_get_sns_reg_info    = cmos_get_sns_regs_info;
    return 0;
}

int sensor_register_callback(void)
{
    ISP_DEV IspDev = 0;
    HI_S32 s32Ret;
    ALG_LIB_S stLib;
    ISP_SENSOR_REGISTER_S stIspRegister;
    AE_SENSOR_REGISTER_S stAeRegister;
    AWB_SENSOR_REGISTER_S stAwbRegister;

    cmos_init_sensor_exp_function(&stIspRegister.stSnsExp);
    s32Ret = HI_MPI_ISP_SensorRegCallBack(IspDev, GC2053_ID, &stIspRegister);
    if (s32Ret) {
        printf("sensor register callback function failed!\n");
        return s32Ret;
    }

    stLib.s32Id = 0;
    strncpy(stLib.acLibName, HI_AE_LIB_NAME, sizeof(stLib.acLibName) - 1);
    stLib.acLibName[sizeof(stLib.acLibName) - 1] = '\0';
    cmos_init_ae_exp_function(&stAeRegister.stSnsExp);
    s32Ret = HI_MPI_AE_SensorRegCallBack(IspDev, &stLib, GC2053_ID, &stAeRegister);
    if (s32Ret) {
        printf("sensor register callback function to ae lib failed!\n");
        return s32Ret;
    }

    stLib.s32Id = 0;
    strncpy(stLib.acLibName, HI_AWB_LIB_NAME, sizeof(stLib.acLibName) - 1);
    stLib.acLibName[sizeof(stLib.acLibName) - 1] = '\0';
    cmos_init_awb_exp_function(&stAwbRegister.stSnsExp);
    s32Ret = HI_MPI_AWB_SensorRegCallBack(IspDev, &stLib, GC2053_ID, &stAwbRegister);
    if (s32Ret) {
        printf("sensor register callback function to awb lib failed!\n");
        return s32Ret;
    }

    return 0;
}

int sensor_unregister_callback(void)
{
    ISP_DEV IspDev = 0;
    HI_S32 s32Ret;
    ALG_LIB_S stLib;

    s32Ret = HI_MPI_ISP_SensorUnRegCallBack(IspDev, GC2053_ID);
    if (s32Ret) {
        printf("sensor unregister callback function failed!\n");
        return s32Ret;
    }

    stLib.s32Id = 0;
    strncpy(stLib.acLibName, HI_AE_LIB_NAME, sizeof(stLib.acLibName) - 1);
    stLib.acLibName[sizeof(stLib.acLibName) - 1] = '\0';
    s32Ret = HI_MPI_AE_SensorUnRegCallBack(IspDev, &stLib, GC2053_ID);
    if (s32Ret) {
        printf("sensor unregister callback function to ae lib failed!\n");
        return s32Ret;
    }

    stLib.s32Id = 0;
    strncpy(stLib.acLibName, HI_AWB_LIB_NAME, sizeof(stLib.acLibName) - 1);
    stLib.acLibName[sizeof(stLib.acLibName) - 1] = '\0';
    s32Ret = HI_MPI_AWB_SensorUnRegCallBack(IspDev, &stLib, GC2053_ID);
    if (s32Ret) {
        printf("sensor unregister callback function to awb lib failed!\n");
        return s32Ret;
    }

    return 0;
}
