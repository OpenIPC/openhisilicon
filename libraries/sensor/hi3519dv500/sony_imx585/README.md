# Sony IMX585 on Hi3519DV500

Load `libsns_imx585.so` and select `g_sns_imx585_obj` for every mode.
The default is 3840×2160 linear RAW12 at 30 fps.

## Mode selection

| Readout | Size | `sns_mode` | Tested fps | Mbps/lane |
|---|---|---:|---:|---:|
| Linear RAW12 | 3840×2160 | 0 | 25, 30 | 1188 |
| Linear RAW10 | 3840×2160 | 4 | 30 | 1440 |
| Centre crop RAW12 | 1920×1080 | 0 | 30, 60 | 1188, 1782 |
| 2×2 binning RAW12 | 1920×1080 | 1 | 30, 60 | 1188, 1782 |
| Clear HDR RAW12 | 3840×2160 | 3 | 30 | 1782 |
| Clear HDR RAW16 | 3840×2160 | 5 | 30 | 1782 |
| DOL2 RAW12 | 3840×2160 | 0 | 30 | 1782 |

| ISP settings | DOL2 | All other modes |
|---|---|---|
| WDR | `OT_WDR_MODE_2To1_LINE` | `OT_WDR_MODE_NONE` |
| VI | One fusion group, pipe 0 short and pipe 1 long (16:1) | One pipe |
| Tone mapping | DRC on, gamma off | DRC off, gamma on |

Clear HDR combines both gains on VC0 and still needs colour tuning.

When switching WDR, call `pfn_cmos_set_wdr_mode` before
`pfn_cmos_set_image_mode`. The latter validates the full request, including
the 4K30 restriction for DOL2. If it fails, the previous readout stays
selected. Repeat both calls to retry a WDR change.

## SIP-K585K5 receiver

| Setting | Value |
|---|---|
| Sensor | INCK 37.125 MHz, I²C bus 3, 7-bit address `0x1a` |
| MIPI | RX0, lanes 0–3, RGGB. Use GT above 1500 Mbps/lane and LE otherwise |
| Crop Y at 4K | 20 |
| Crop Y at 1080p | 0 if RX filters DT `0x37`. If accepted as RAW12, use 10 for binning or 20 for crop |

## Shutdown

The ISP exit callback closes I²C without stopping the master. VI may
still need frame interrupts to drain the pipe. To stop the sensor
explicitly, call `pfn_standby` after VI drains and before ISP exit.
The next init checks for a previous readout in standby, including
when a new process takes over. A failed init still attempts to stop
the master and releases the bus.

Restore any test pattern or disabled clamp before unloading the
library. Their saved register values are local to the process.

## Optional controls

Serialize [control calls](imx585_cmos.h) with ISP callbacks.

| Call | Purpose |
|---|---|
| `imx585_set_hdr` | Clear HDR blending and RAW12 compression |
| `imx585_set_conversion_gain` | Linear AUTO, LCG or HCG |
| `imx585_set_test_pattern` | Colour bars with `(pipe, 11, 2)`, restore with `(pipe, -1, 0)` |

Set HDR and conversion gain after mode selection, before AE defaults and
sensor init. Use the test pattern on a running linear pipe.

**Linear AUTO** enters HCG at index 64 and exits below 51. A fixed
51-step offset (15.3 dB) corrects the brightness jumps measured with V39.
Forced LCG and HCG allow 150 analogue and 90 digital steps so their
sum fits the 240-step gain register. AUTO keeps 140 digital steps.

<details>
<summary>Register and tuning sources</summary>

HiFace `18.010.U35.5_MAIN_V39(250630)`, unpacked `xipc` at `0x400000`,
SHA-256 `85fde8cb7b9470f6ad411f44f7779b97417eac60f8a4e96fd85077e5724172ec`.

- Sensor object `0x13167e8`, registration `0x537060`, init `0x53b0e0` → `0x538a60`.
- [237 writes](imx585_cfg.h) via `0x5387c0`, AE replay at `0x538970`, gain callback `0x537da0`.
- [ISP, AWB and BLC tables](imx585_cmos_param.h) include the original addresses.
- V39 switches to `0x539db0` above 30 fps. This driver limits 60 fps to 1080p, keeps linear SHR0 even and ≥ 8, and caps combined gain at 240.
- Window and HDR settings follow [Kurokesu](https://github.com/Kurokesu/imx585-rpi-driver/blob/90e1150/imx585.c) and FRAMOS `fr_imx585_mode_tbls.h` (l4t-r39.2.1). RAW16 keeps `COMBI_EN=2`.

</details>
