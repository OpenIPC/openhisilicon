#include <linux/init.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/io.h>
#include <linux/i2c.h>

#include <linux/delay.h>
#include "isp_ext.h"

/* hi_i2c_master_send was a vendor BVT wrapper. Mainline uses i2c_master_send. */
#ifndef hi_i2c_master_send
#define hi_i2c_master_send i2c_master_send
#endif

/* A mainline kernel: the ISP's writes come from its interrupt handler, where
 * i2c_master_send() must not be called. */
#if !defined(__HuaweiLite__) && !defined(I2C_M_16BIT_REG)
#define SENSOR_I2C_QUEUED
#include "../sensor_i2c_send.h"
#endif

#define I2C_MAX_NUM 2

static struct i2c_board_info hi_info =
{
     I2C_BOARD_INFO("sensor_i2c", (0x6c>>1)),
};
static struct i2c_client *sensor_client[I2C_MAX_NUM];

#ifdef SENSOR_I2C_QUEUED
static int hi_sensor_i2c_write(unsigned char i2c_dev, unsigned char dev_addr,
                        unsigned int reg_addr, unsigned int reg_addr_num,
                        unsigned int data, unsigned int data_byte_num)
{
    if (I2C_MAX_NUM <= i2c_dev || NULL == sensor_client[i2c_dev])
    {
        return -1;
    }
    return sensor_i2c_send(sensor_client[i2c_dev]->adapter, dev_addr, reg_addr,
                           reg_addr_num, data, data_byte_num);
}
#else
static int hi_sensor_i2c_write(unsigned char i2c_dev, unsigned char dev_addr,
                        unsigned int reg_addr, unsigned int reg_addr_num,
                        unsigned int data, unsigned int data_byte_num)
{
    unsigned char tmp_buf[8];
	int ret = 0;
    int idx = 0;
	struct i2c_client client;
    HI_U32 u32Tries = 0;

    if (I2C_MAX_NUM <= i2c_dev)
    {
        return -1;
    }

    if (NULL == sensor_client[i2c_dev])
    {
        return -1;
    }
    memcpy(&client, sensor_client[i2c_dev], sizeof(struct i2c_client));

#ifdef __HuaweiLite__
	client.addr = (dev_addr>>1);
    /* reg_addr config */
    if(reg_addr_num == 1)
    {
		client.flags &= ~I2C_M_16BIT_REG;
        tmp_buf[idx++] = reg_addr & 0xff;
    }
    else
    {
		client.flags |= I2C_M_16BIT_REG;
	    tmp_buf[idx++] = reg_addr & 0xff;
        tmp_buf[idx++] = (reg_addr >> 8) & 0xff;
    }

    /* data config */
    if(data_byte_num == 1)
    {
		client.flags &= ~I2C_M_16BIT_DATA;
        tmp_buf[idx++] = data & 0xff;
    }
    else
    {
	    client.flags |= I2C_M_16BIT_DATA;
	    tmp_buf[idx++] = data & 0xff;
        tmp_buf[idx++] = (data >> 8) & 0xff;
    }
#else
	client.addr = (dev_addr>>1);

    /* reg_addr config */
    if(reg_addr_num == 1)
    {
        tmp_buf[idx++] = reg_addr & 0xff;
    }
    else
    {
        tmp_buf[idx++] = (reg_addr >> 8) & 0xff;
        tmp_buf[idx++] = reg_addr & 0xff;
    }

    /* data config */
    if(data_byte_num == 1)
    {
        tmp_buf[idx++] = data & 0xff;
    }
    else
    {
        tmp_buf[idx++] = (data >> 8) & 0xff;
        tmp_buf[idx++] = data & 0xff;
    }
#endif

    while (1)
    {
        ret = hi_i2c_master_send(&client, tmp_buf, idx);
        if (ret == idx)
        {
            break;
        }
    #ifdef __HuaweiLite__
        else if ((ret == -EAGAIN))
    #else
        else if ((ret == -EAGAIN) && (in_atomic() || irqs_disabled()))
    #endif
        {
            u32Tries++;
            if (u32Tries > 5)
            {
               return -1;
            }
        }
        else
        {
            printk("[%s %d] hi_i2c_master_send error, ret=%d. \n", __func__, __LINE__, ret);
            return ret;
        }
    }

	return 0;
}
#endif

static int hi_dev_isp_register(void)
{
    ISP_BUS_CALLBACK_S stBusCb = {0};

    stBusCb.pfnISPWriteI2CData = hi_sensor_i2c_write;

    if ((NULL != FUNC_ENTRY(ISP_EXPORT_FUNC_S, HI_ID_ISP)) && (CKFN_ISP_RegisterBusCallBack()))
    {
        CALL_ISP_RegisterBusCallBack(0, ISP_BUS_TYPE_I2C, &stBusCb);
		CALL_ISP_RegisterBusCallBack(1, ISP_BUS_TYPE_I2C, &stBusCb);
    }
    else
    {
        printk("register i2c_write_callback to isp failed, hi_i2c init is failed!\n");
        return -1;
    }

    return 0;
}

#ifdef __HuaweiLite__
static struct i2c_client sensor_client_obj[I2C_MAX_NUM];
static struct i2c_client * hi_sensor_i2c_client_init(int i2c_dev )
{
    int ret = 0;
    struct i2c_client * i2c_client0 = &sensor_client_obj[i2c_dev];
    i2c_client0->addr = 0x6c >> 1;
    ret = client_attach(i2c_client0, i2c_dev);
    if(ret) {
        dprintf("Fail to attach client!\n");
        return NULL;
    }
    return &sensor_client_obj[i2c_dev];
}

int hi_dev_init(void)
{
	int i  = 0;
    struct i2c_adapter* i2c_adap;

	for(i = 0;i<I2C_MAX_NUM;i++)
	{
		sensor_client[i] = hi_sensor_i2c_client_init(i);
	}

    hi_dev_isp_register();

    return 0;
}
static void hi_dev_exit(void)
{
}

#else
static int __init hi_dev_init(void)
{
	int i  = 0;
    struct i2c_adapter* i2c_adap;

#ifdef SENSOR_I2C_QUEUED
	i = sensor_i2c_send_init();
	if (i)
	{
		return i;
	}
#endif

    for(i = 0;i<I2C_MAX_NUM;i++)
	{
		i2c_adap = i2c_get_adapter(i);
		if (NULL == i2c_adap)
		{
			/* hi_sensor_i2c_write() refuses a bus with no client */
			printk("hi_sensor_i2c: no I2C bus %d\n", i);
			continue;
		}
		sensor_client[i] = i2c_new_device(i2c_adap, &hi_info);
		/* NULL or an ERR_PTR, by the kernel's version */
		if (IS_ERR_OR_NULL(sensor_client[i]))
		{
			printk("hi_sensor_i2c: cannot use I2C bus %d\n", i);
			sensor_client[i] = NULL;
		}

		i2c_put_adapter(i2c_adap);
	}

    hi_dev_isp_register();

    printk("load hi_sensor_i2c.ko OK!!\n");

    return 0;
}
static void __exit hi_dev_exit(void)
{
	int i = 0;
    ISP_BUS_CALLBACK_S stNoBusCb = {0};

    /* the ISP must not call a module that is gone */
    if ((NULL != FUNC_ENTRY(ISP_EXPORT_FUNC_S, HI_ID_ISP)) && (CKFN_ISP_RegisterBusCallBack()))
    {
        CALL_ISP_RegisterBusCallBack(0, ISP_BUS_TYPE_I2C, &stNoBusCb);
        CALL_ISP_RegisterBusCallBack(1, ISP_BUS_TYPE_I2C, &stNoBusCb);
    }
#ifdef SENSOR_I2C_QUEUED
	sensor_i2c_send_exit();
#endif
	for(i = 0; i<I2C_MAX_NUM;i++)
	{
		if (sensor_client[i])
		{
			i2c_unregister_device(sensor_client[i]);
		}
	}

    printk("remove hi_sensor_i2c.ko OK!!\n");
}
module_init(hi_dev_init);
module_exit(hi_dev_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("hisilicon");

#endif
