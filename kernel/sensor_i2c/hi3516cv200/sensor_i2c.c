#include <linux/init.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/io.h>
#include <linux/i2c.h>
#include <linux/hardirq.h>
#include <linux/version.h>

#include <linux/delay.h>
#include "isp_ext.h"
#include "himedia_isp_bus.h"

/*
 * OpenIPC's hisilicon-hi3516cv200 kernel patches i2c with a vendor
 * extension: `hi_i2c_master_send` calls `hibvt_i2c_xfer` directly,
 * bypassing i2c-core's rt_mutex_trylock so it is safe from the ISP_ISR
 * hot path. The vendor uapi i2c.h also defines I2C_M_16BIT_REG and
 * I2C_M_16BIT_DATA so the controller can switch reg/data width per
 * transfer. On mainline kernels neither exists: sensor_i2c_send.h builds
 * standard messages and sends those of the ISP_ISR from a workqueue.
 *
 * Tell the two apart by the I2C_M_16BIT_REG macro -- it is the only
 * macro symbol the vendor provides that the preprocessor can see. The
 * function symbol `hi_i2c_master_send` is an extern, so a naive
 * `#ifndef hi_i2c_master_send` takes the vendor kernel for a mainline
 * one, silently routing all sensor writes through rt_mutex_trylock and
 * making AE writes fail from ISR context (OpenIPC/firmware#2144).
 */
#ifndef I2C_M_16BIT_REG
#include "../sensor_i2c_send.h"
#endif

/* i2c_new_device() removed in 5.x — replaced by i2c_new_client_device()
 * which returns ERR_PTR on failure (vs NULL). */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
#define i2c_new_device(adap, info) i2c_new_client_device((adap), (info))
#endif

static struct i2c_board_info hi_info =
{
     I2C_BOARD_INFO("sensor_i2c", 0x6c),
};

static struct i2c_client *sensor_client;

#ifdef I2C_M_16BIT_REG
int hi_i2c_read(unsigned char dev_addr, unsigned int reg_addr,
                unsigned int reg_addr_num, unsigned int data_byte_num);

int hi_sensor_i2c_write(unsigned char dev_addr,
                        unsigned int reg_addr, unsigned int reg_addr_num,
                        unsigned int data, unsigned int data_byte_num)
{
    unsigned char tmp_buf[8];
	int ret = 0;
    int idx = 0;
	struct i2c_client *client = sensor_client;
    unsigned int u32Tries = 0;

    sensor_client->addr = dev_addr;

    /* reg_addr config */
    tmp_buf[idx++] = reg_addr;
	if (reg_addr_num == 2)
	{
		client->flags  |= I2C_M_16BIT_REG;
        tmp_buf[idx++]  = (reg_addr >> 8);
	}
    else
    {
        client->flags &= ~I2C_M_16BIT_REG;
    }

    /* data config */
    tmp_buf[idx++] = data;
	if (data_byte_num == 2)
	{
		client->flags  |= I2C_M_16BIT_DATA;
        tmp_buf[idx++] = data >> 8;
	}
    else
    {
        client->flags &= ~I2C_M_16BIT_DATA;
    }

    while (1)
    {
        ret = hi_i2c_master_send(client, tmp_buf, idx);
        if (ret == idx)
        {
            break;
        }
        else if ((ret == -EAGAIN) && (in_atomic() || irqs_disabled()))
        {
            u32Tries++;
            if (u32Tries > 5)
            {
                return -1;
            }
        }
        else
        {
            printk("[%s %d] hi_i2c_master_send error, ret=%d. \n", __func__, __LINE__,
                ret);
            return ret;
        }
    }

	return 0;
}

int hi_i2c_read(unsigned char dev_addr, unsigned int reg_addr,
                unsigned int reg_addr_num, unsigned int data_byte_num)
{
    unsigned char tmp_buf[8];
	int ret = 0;
    int ret_data = 0xFF;
    int idx = 0;
	struct i2c_client *client = sensor_client;

    sensor_client->addr = dev_addr;

    /* reg_addr config */
    tmp_buf[idx++] = reg_addr;
	if (reg_addr_num == 2)
	{
		client->flags  |= I2C_M_16BIT_REG;
        tmp_buf[idx++] = reg_addr >> 8;
	}
    else
    {
        client->flags &= ~I2C_M_16BIT_REG;
    }

    /* data config */
	if (data_byte_num == 2)
	{
		client->flags |= I2C_M_16BIT_DATA;
	}
    else
    {
        client->flags &= ~I2C_M_16BIT_DATA;
    }

    while (1)
    {
        ret = hi_i2c_master_recv(client, tmp_buf, idx);;
        if (ret == idx)
        {
            if (data_byte_num == 2)
            {
                ret_data = tmp_buf[0] | (tmp_buf[1] << 8);
            }
            else
            {
                ret_data = tmp_buf[0];
            }
            break;
        }
        else if ((ret == -EAGAIN) && (in_atomic() || irqs_disabled()))
        {
            continue;
        }
        else
        {
            printk("[%s %d] hi_i2c_master_recv error, ret=%d. \n", __func__, __LINE__,
                ret);
            break;
        }
    }

	return ret_data;
}

#else /* a mainline kernel */

int hi_sensor_i2c_write(unsigned char dev_addr,
                        unsigned int reg_addr, unsigned int reg_addr_num,
                        unsigned int data, unsigned int data_byte_num)
{
    return sensor_i2c_send(sensor_client->adapter, dev_addr, reg_addr,
                           reg_addr_num, data, data_byte_num);
}
#endif

/*
 * Hand the ISP our write function through himedia (himedia_isp_bus.h), not
 * through open_isp's g_stIspExpFunc: this module uses the GPL-only I2C
 * client API, and importing from open_isp -- which carries the closed MPP
 * modules' taint -- is refused since Linux 5.13. The ISP picks the
 * callback up whenever it loads, before or after this module.
 */
static ISP_BUS_CALLBACK_S stBusCb = {
    .pfnISPWriteI2CData = hi_sensor_i2c_write,
};
static ISP_BUS_CALLBACK_S stNoBusCb;

static int hi_dev_isp_register(void)
{
    return himedia_isp_bus_offer(0, ISP_BUS_TYPE_I2C, &stBusCb);
}

static int hi_dev_init(void)
{
    struct i2c_adapter *i2c_adap;

    // use i2c0
    i2c_adap = i2c_get_adapter(0);
    if (!i2c_adap)
    {
        printk(KERN_ERR "sensor_i2c: no I2C bus 0\n");
        return -ENODEV;
    }
	sensor_client = i2c_new_device(i2c_adap, &hi_info);

	i2c_put_adapter(i2c_adap);
    /* NULL on 4.9, an ERR_PTR from i2c_new_client_device() on newer kernels */
    if (IS_ERR_OR_NULL(sensor_client))
    {
        printk(KERN_ERR "sensor_i2c: cannot add the sensor client on I2C bus 0\n");
        return sensor_client ? PTR_ERR(sensor_client) : -ENODEV;
    }
#ifndef I2C_M_16BIT_REG
    if (sensor_i2c_send_init())
    {
        i2c_unregister_device(sensor_client);
        return -ENOMEM;
    }
#endif
    hi_dev_isp_register();

    printk(KERN_INFO "load sensor_i2c.ko ...OK!\n");
    return 0;
}

static void hi_dev_exit(void)
{
    himedia_isp_bus_withdraw(0, ISP_BUS_TYPE_I2C, &stNoBusCb);
#ifndef I2C_M_16BIT_REG
    sensor_i2c_send_exit();
#endif
    i2c_unregister_device(sensor_client);
    printk(KERN_INFO "unload sensor_i2c.ko ...OK!\n");
}

module_init(hi_dev_init);
module_exit(hi_dev_exit);
MODULE_LICENSE("GPL");
