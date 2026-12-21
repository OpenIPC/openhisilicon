/* SPDX-License-Identifier: GPL-2.0 */
/*
 * himedia_isp_bus.h -- where the sensor bus drivers and the ISP meet.
 *
 * sensor_i2c and sensor_spi give the ISP the functions it writes sensor
 * registers through (ISP_BUS_CALLBACK_S). They used to call
 * g_stIspExpFunc.pfnISPRegisterBusCallBack, i.e. import a symbol from
 * open_isp. open_isp links against the closed MPP modules (open_base, ...)
 * and carries their proprietary taint, and since Linux 5.13 a module that
 * uses GPL-only symbols -- as the I2C and SPI client APIs are -- may not
 * import from such a module: both were refused on the neo kernels.
 *
 * So the dependency runs the other way, through himedia, which is GPL and
 * imports nothing from the closed modules. The bus drivers offer their
 * callbacks here; the ISP subscribes at init and is handed whatever was
 * offered before or after. Load order between them stops mattering.
 *
 * Plain C types only: the callback struct is the ISP's ISP_BUS_CALLBACK_S
 * (isp_ext.h), passed through untouched; type is its ISP_BUS_TYPE_E.
 */
#ifndef HIMEDIA_ISP_BUS_H
#define HIMEDIA_ISP_BUS_H

/* the ISP's ISP_RegisterBusCallBack(dev, type, cb) */
typedef int (*himedia_isp_bus_fn)(int dev, int type, void *cb);

/*
 * ISP side: subscribe at init, pass NULL at exit. Every callback currently
 * offered is handed to @fn before this returns.
 */
void himedia_isp_bus_subscribe(himedia_isp_bus_fn fn);

/*
 * Bus driver side: @cb must stay valid until withdrawn (a static struct).
 * Offering again for the same dev/type replaces the earlier offer.
 */
int himedia_isp_bus_offer(int dev, int type, void *cb);
/* Withdraw at exit; the ISP is handed @empty_cb (all pointers NULL). */
void himedia_isp_bus_withdraw(int dev, int type, void *empty_cb);

#endif
