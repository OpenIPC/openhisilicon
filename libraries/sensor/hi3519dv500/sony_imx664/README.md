# Sony IMX664 for Hi3519DV500

The IMX664 driver of the SIP-K664D5 module's stock firmware (Hi3516DV500 /
Hi3519DV500 with an IMX664, OpenIPC/firmware#3101), recovered from its `xipc`
application (aarch64, the driver compiled in, sensor type 284) and written
against this tree's hi3519dv500 sensor interface, in the layout of
`sony_imx515`.

It is the same vendor driver as `hi3516cv6xx/sony_imx664`, from the
K662C6S: the power-on table is that driver's table with LANEMODE (0x3040) set
to 3, 4 MIPI lanes, where the CV610 module has 1, 2 lanes. It was matched to
`imx664_linear_1520p30_init` (0x54fc70) in the K664D5's xipc: every other
(register, value) pair is the same, in the same order. The ISP defaults, the
AWB calibration and the black level are this module's own, because the gen 5
SDK structures differ between the two chips and the vendor tuned the two
modules separately (see below).

Modes, both linear, RAW12, 2688x1520, 4 MIPI lanes, 37.125 MHz INCK
(INCK_SEL 0x3014 = 1), VMAX 1650:

| mode | fps | DATARATE_SEL (0x3015) | HMAX |
|---|---|---|---|
| `IMX664_SENSOR_1520P_30FPS_LINEAR_MODE` | 30 | 4, 1188 Mbps/lane | 1500 |
| `IMX664_SENSOR_1520P_60FPS_LINEAR_MODE` | 60 | 2, 1782 Mbps/lane | 750 |

The 60 fps table (`imx664_linear_1520p60_init`, 0x54eca0) differs from the
30 fps one in those three registers only. The vendor's 2to1 and 3to1 WDR
modes are not ported; `cmos_set_wdr_mode()` rejects every mode but linear.

## Where it comes from

Addresses are xipc's (load address 0x400000).

- `imx664_cfg.h`: the power-on table, byte for byte and in order, from
  `imx664_linear_1520p30_init` (0x54fc70) through the write helper
  `imx664_write_register` (0x54c9f0). STANDBY, 0x3001 and XMSTA are written
  before it by `imx664_standby` (0x54cb50); the AE registers after it
  (0x54caa0), then `imx664_restart` (0x54cbe0): standby cancel, 24 ms,
  master start, 0x30a5 = 0.
- `imx664_cmos.c`: the mode table (0x15d4710), AE defaults
  (`cmos_get_ae_default` 0x54bdb0, linear part 0x54a070), frame rate
  (0x54ba00, 0x54b7c0), exposure (0x54b400), gain (0x54b330, 0x549d60,
  0x549c10), AWB calibration (0x54c120), ISP defaults (0x54aca0), black level
  (0x54aba0), register list (0x54a680), pixel detect (0x54aa20), from the
  callbacks `sensor_register_callback` (0x54a340) registers and the
  `ot_isp_sns_obj` at 0x1657d60.
- `imx664_cmos_param.h`: the ISP default tables, each a byte image of its
  hi3519dv500 structure, read from xipc at the address in its comment. A
  `_Static_assert` beside each one refuses to build if the structure in this
  tree stops matching the image. The tables sit end to end in xipc's
  `.rodata`/`.data` with only alignment padding between them, so every size
  is confirmed by its neighbour's address as well as by the header.

The cv6xx images could not be reused: `ot_isp_cmos_lsc`, `ot_isp_cmos_acs`,
`ot_isp_sharpen_attr`, `ot_isp_drc_attr` and `ot_isp_nr_attr` have other sizes
in this SDK, and of the tables of the same size only demosaic, DPC, gamma,
dehaze and the WDR table hold the same bytes. The vendor's
`cmos_get_isp_default` sets no CA table here, and lsc/acs are passed with
their key bits off, as in `sony_imx515`.

## Exposure and gain

SHR0 (0x3050) holds the exposure, counted back from the frame end, rounded
to an even line and held in [8, VMAX-1]; AE works in steps of 2 lines. An
exposure as long as the frame or longer gives SHR0 = 8, never a wrapped
value, so AE is told the longest exposure is VMAX-8 (the vendor says
VMAX-2, which the shutter cannot reach). VMAX is kept even.

AE's line time and lines per 500 ms follow the mode's frame rate; the vendor
fixes them at 30 fps, which halves them in the 60 fps mode until the first
frame-rate call.

The gain register (0x3070) takes 0.3 dB steps; analog and digital gain are two
indexes into one table, summed into it. Above analog index 79 the driver
switches the sensor to high conversion gain (FDG_SEL0 0x3030, applied one
frame late) and takes 51 steps (15.3 dB) off the code. The cv6xx driver
switches above index 99; this is the K664D5 vendor's threshold. Analog gain
reaches index 151 (45.3 dB), digital 140 (42 dB), so the code stays within
240.

The bring-up replays the AE registers before streaming, as the vendor does.
A register write that fails, or sends less than its three bytes, fails the
bring-up, and the sensor is then not marked initialised (the vendor marks it
regardless), so the next bring-up writes the whole table again.
If AE has not filled them in yet, VMAX and SHR0 are seeded with the mode's
frame length and the shortest exposure, so they never go out as zero.

Pixel detection (`cmos_set_pixel_detect`, 0x54aa20) runs at 5 fps with the
shortest SHR0 and no gain, and also clears FDG_SEL0, which the vendor leaves
as AE set it; leaving it resynchronises every AE register.

A failed callback registration undoes the ones before it and frees the
context; unregistration tries every step and returns the first error.

## Orientation

`pfn_mirror_flip` writes HREVERSE (0x3020) and VREVERSE (0x3021), as the
vendor's does (0x550c50). The request is kept per pipe and written again by
every bring-up while the sensor is still in standby.

## The board

From the same xipc and the stock `sys_config.ko`:

- I2C bus 3 for the sensor on pipe 0 (0x4eee24 hands bus 3 to
  `pfn_set_bus_info`), address 0x34 (7-bit 0x1a).
- MIPI: `combo_dev_attr` at 0x1652488, picked for sensor type 284 by
  0x4e0968: device 0, RAW12, lanes 0, 1, 2, 3, crop (0, 20, 2688, 1520);
  lane divide mode 1 (0x4e1148).
- Sensor clock: the stock app loads `sys_config.ko` with `sns0=imx515` for
  this sensor (0x40aac0 onwards), which gives CRG 0x8440 the value 0x8001.
  `kernel/sys_config/hi3519dv500/sys_cfg.c` now gives `imx664` the same clock,
  which OpenIPC's `load_hisilicon` passes by name. Reset is the SENSOR0_RSTN
  pin that `sys_config` muxes; neither the app nor the stock scripts drive a
  GPIO of their own for it.

## Not done here

- Not run on an IMX664 on this SoC yet: build-tested only.
- `pfn_read_reg` is a stub that reads nothing, as for the other sensors in
  this tree.
- The vendor's day scene (`IMX664_Set_ISP_DayDefultParam`) is the host
  program's business, not the driver's.
