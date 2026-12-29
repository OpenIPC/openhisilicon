/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Sensor register writes for the ISP on kernels without the vendor's I2C
 * extensions (hi_i2c_master_send() and the I2C_M_16BIT_* flags).
 *
 * The ISP calls its bus callback from its interrupt handler to set exposure
 * and gain for the next frame. i2c_transfer() sleeps, so such a write is
 * queued and sent, in order, from a workqueue. Writes from process context
 * go out at once, after those already queued.
 *
 * Each module that includes this gets its own queue.
 */
#ifndef SENSOR_I2C_SEND_H
#define SENSOR_I2C_SEND_H

#include <linux/errno.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/preempt.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#define SENSOR_I2C_RING 64 /* a power of 2 */

struct sensor_i2c_write {
	struct i2c_adapter *adap;
	unsigned short addr; /* 7 bits */
	unsigned short len;
	unsigned char buf[4]; /* in the order of the wire */
};

static struct {
	struct workqueue_struct *wq;
	struct work_struct work;
	spinlock_t lock;
	unsigned int head, tail;
	struct sensor_i2c_write ring[SENSOR_I2C_RING];
} sensor_i2c_queue;

static int sensor_i2c_transfer(struct sensor_i2c_write *w)
{
	struct i2c_msg msg = {
		.addr = w->addr,
		.len = w->len,
		.buf = w->buf,
	};
	int ret = i2c_transfer(w->adap, &msg, 1);

	if (ret == 1)
		return 0;

	printk_ratelimited(KERN_WARNING
		"sensor_i2c: write to 0x%02x, register 0x%02x%02x failed (%d)\n",
		w->addr, w->buf[0], w->buf[1], ret);
	return ret < 0 ? ret : -EIO;
}

static void sensor_i2c_worker(struct work_struct *work)
{
	struct sensor_i2c_write w;
	unsigned long flags;

	for (;;) {
		spin_lock_irqsave(&sensor_i2c_queue.lock, flags);
		if (sensor_i2c_queue.head == sensor_i2c_queue.tail) {
			spin_unlock_irqrestore(&sensor_i2c_queue.lock, flags);
			return;
		}
		w = sensor_i2c_queue.ring[sensor_i2c_queue.tail++ %
					  SENSOR_I2C_RING];
		spin_unlock_irqrestore(&sensor_i2c_queue.lock, flags);

		sensor_i2c_transfer(&w);
	}
}

/* dev_addr has 8 bits, as everywhere in the SDK. */
static int sensor_i2c_send(struct i2c_adapter *adap, unsigned char dev_addr,
			   unsigned int reg_addr, unsigned int reg_addr_num,
			   unsigned int data, unsigned int data_byte_num)
{
	struct sensor_i2c_write w = { .adap = adap, .addr = dev_addr >> 1 };
	unsigned long flags;
	int ret = 0;

	if (reg_addr_num == 2)
		w.buf[w.len++] = reg_addr >> 8;
	w.buf[w.len++] = reg_addr;
	if (data_byte_num == 2)
		w.buf[w.len++] = data >> 8;
	w.buf[w.len++] = data;

	if (!in_atomic() && !irqs_disabled()) {
		flush_work(&sensor_i2c_queue.work);
		return sensor_i2c_transfer(&w);
	}

	spin_lock_irqsave(&sensor_i2c_queue.lock, flags);
	if (sensor_i2c_queue.head - sensor_i2c_queue.tail < SENSOR_I2C_RING)
		sensor_i2c_queue.ring[sensor_i2c_queue.head++ %
				      SENSOR_I2C_RING] = w;
	else
		ret = -EBUSY;
	spin_unlock_irqrestore(&sensor_i2c_queue.lock, flags);

	if (ret)
		printk_ratelimited(KERN_WARNING
			"sensor_i2c: too many writes waiting, one is lost\n");
	else
		queue_work(sensor_i2c_queue.wq, &sensor_i2c_queue.work);
	return ret;
}

static int sensor_i2c_send_init(void)
{
	spin_lock_init(&sensor_i2c_queue.lock);
	INIT_WORK(&sensor_i2c_queue.work, sensor_i2c_worker);
	sensor_i2c_queue.wq = alloc_ordered_workqueue("sensor_i2c",
						      WQ_HIGHPRI);
	return sensor_i2c_queue.wq ? 0 : -ENOMEM;
}

/*
 * Call it after taking the callback back from the ISP and before the clients
 * go. The ISP's interrupt may still be in the callback on another CPU.
 */
static void sensor_i2c_send_exit(void)
{
	synchronize_rcu(); /* also waits for interrupt handlers */
	destroy_workqueue(sensor_i2c_queue.wq);
}

#endif
