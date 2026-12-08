
#include <linux/module.h>
#include <linux/errno.h>
#include <linux/miscdevice.h>
#include <linux/fcntl.h>

#include <linux/init.h>
#include <linux/delay.h>
#include <linux/proc_fs.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>

#include <asm/uaccess.h>
#include <asm/system.h>
#include <asm/io.h>

#include "gpio_i2c.h" 

/*
 * Hi3521A / Hi3520DV300: the I2C bus a driver bit-banges on two GPIOs, as
 * the Hi3520DV200's gpio_i2c (its routines and ioctls unchanged: vigil and
 * the decoder drivers call them the same way), with the pins as module
 * parameters instead of fixed. The default is the I2C0 pads as the SoC
 * names them, GPIO12_6 SDA (muxctrl 0x120F00E0) and GPIO12_7 SCL
 * (0x120F00E4). Some boards cross them: Xiongmai's AHB7004T-MH-V2
 * (Hi3520DV300) clocks its NVP6114A on GPIO12_6 and carries data on
 * GPIO12_7 (its gpioi2c.ko, V4.03.R11 firmware), which the I2C0 controller
 * cannot drive; there gpio_bank=12 scl=6 sda=7. The pads must be GPIOs
 * (muxctrl 0); the loader sets them.
 */
static int gpio_bank = 12;
module_param(gpio_bank, int, 0444);
MODULE_PARM_DESC(gpio_bank, "GPIO bank of both lines (0-13)");
static int scl = 7;
module_param(scl, int, 0444);
MODULE_PARM_DESC(scl, "SCL bit in the bank (0-7)");
static int sda = 6;
module_param(sda, int, 0444);
MODULE_PARM_DESC(sda, "SDA bit in the bank (0-7)");

#define GPIO_BANK_BASE(b)   (0x12150000 + (b) * 0x10000)
static void __iomem *gpio_regs;
static unsigned char SCL, SDA;
/* One transaction at a time from /dev/gpioi2c, a masked write included. */
static DEFINE_MUTEX(gpioi2c_ioctl_lock);
/* PL061 data: the address bits [9:2] mask the bits a write touches */
#define GPIO_I2C_SCL_REG    (gpio_regs + (SCL << 2))
#define GPIO_I2C_SDA_REG    (gpio_regs + (SDA << 2))
#define GPIO_I2C_SCLSDA_REG (gpio_regs + ((SCL | SDA) << 2))
#define GPIO_0_DIR          (gpio_regs + 0x400)

#define HW_REG(reg)         *((volatile unsigned int *)(reg))
#define DELAY(us)           time_delay_us(us)




/* 
 * I2C by GPIO simulated  clear 0 routine.
 *
 * @param whichline: GPIO control line
 *
 */
static void i2c_clr(unsigned char whichline)
{
	unsigned char regvalue;
	
	if(whichline == SCL)
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= SCL;
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SCL_REG) = 0;
		return;
	}
	else if(whichline == SDA)
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= SDA;
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SDA_REG) = 0;
		return;
	}
	else if(whichline == (SDA|SCL))
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= (SDA|SCL);
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SCLSDA_REG) = 0;
		return;
	}
	else
	{
		printk("Error input.\n");
		return;
	}
	
}

/* 
 * I2C by GPIO simulated  set 1 routine.
 *
 * @param whichline: GPIO control line
 *
 */
static void  i2c_set(unsigned char whichline)
{
	unsigned char regvalue;
	
	if(whichline == SCL)
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= SCL;
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SCL_REG) = SCL;
		return;
	}
	else if(whichline == SDA)
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= SDA;
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SDA_REG) = SDA;
		return;
	}
	else if(whichline == (SDA|SCL))
	{
		regvalue = HW_REG(GPIO_0_DIR);
		regvalue |= (SDA|SCL);
		HW_REG(GPIO_0_DIR) = regvalue;
		
		HW_REG(GPIO_I2C_SCLSDA_REG) = (SDA|SCL);
		return;
	}
	else
	{
		printk("Error input.\n");
		return;
	}
}

/*
 *  delays for a specified number of micro seconds rountine.
 *
 *  @param usec: number of micro seconds to pause for
 *
 */
void time_delay_us(unsigned int usec)
{
	//int i,j;
	
	udelay(1);
	/*
	for(i=0;i<usec * 50;i++)
	{
		for(j=0;j<4700;j++)
		{;}
	}*/
}

/* 
 * I2C by GPIO simulated  read data routine.
 *
 * @return value: a bit for read 
 *
 */
 
static unsigned char i2c_data_read(void)
{
	unsigned char regvalue;
	
	regvalue = HW_REG(GPIO_0_DIR);
	regvalue &= (~SDA);
	HW_REG(GPIO_0_DIR) = regvalue;
	DELAY(1);
		
	regvalue = HW_REG(GPIO_I2C_SDA_REG);
	if((regvalue&SDA) != 0)
		return 1;
	else
		return 0;
}



/*
 * sends a start bit via I2C rountine.
 *
 */
static void i2c_start_bit(void)
{
        DELAY(1);
        i2c_set(SDA | SCL);
        DELAY(1);
        i2c_clr(SDA);
        DELAY(1);
}

/*
 * sends a stop bit via I2C rountine.
 *
 */
static void i2c_stop_bit(void)
{
        /* clock the ack */
        DELAY(1);
        i2c_set(SCL);
        DELAY(1); 
        i2c_clr(SCL);  

        /* actual stop bit */
        DELAY(1);
        i2c_clr(SDA);
        DELAY(1);
        i2c_set(SCL);
        DELAY(1);
        i2c_set(SDA);
        DELAY(1);
}

/*
 * sends a character over I2C rountine.
 *
 * @param  c: character to send
 *
 */
static void i2c_send_byte(unsigned char c)
{
    int i;
    local_irq_disable();
    for (i=0; i<8; i++)
    {
        DELAY(1);
        i2c_clr(SCL);
        DELAY(1);

        if (c & (1<<(7-i)))
            i2c_set(SDA);
        else
            i2c_clr(SDA);

        DELAY(1);
        i2c_set(SCL);
        DELAY(1);
        i2c_clr(SCL);
    }
    DELAY(1);
   // i2c_set(SDA);
    local_irq_enable();
}

/*  receives a character from I2C rountine.
 *
 *  @return value: character received
 *
 */
static unsigned char i2c_receive_byte(void)
{
    int j=0;
    int i;
    unsigned char regvalue;

    local_irq_disable();
    for (i=0; i<8; i++)
    {
        DELAY(1);
        i2c_clr(SCL);
        DELAY(1);
        i2c_set(SCL);
        
        regvalue = HW_REG(GPIO_0_DIR);
        regvalue &= (~SDA);
        HW_REG(GPIO_0_DIR) = regvalue;
        DELAY(1);
        
        if (i2c_data_read())
            j+=(1<<(7-i));

        DELAY(1);
        i2c_clr(SCL);
    }
    local_irq_enable();
    DELAY(1);
   // i2c_clr(SDA);
   // DELAY(1);

    return j;
}

/*  receives an acknowledge from I2C rountine.
 *
 *  @return value: 0--Ack received; 1--Nack received
 *          
 */
static int i2c_receive_ack(void)
{
    int nack;
    unsigned char regvalue;
    
    DELAY(1);
    
    regvalue = HW_REG(GPIO_0_DIR);
    regvalue &= (~SDA);
    HW_REG(GPIO_0_DIR) = regvalue;
    
    DELAY(1);
    i2c_clr(SCL);
    DELAY(1);
    i2c_set(SCL);
    DELAY(1);
    
    

    nack = i2c_data_read();

    DELAY(1);
    i2c_clr(SCL);
    DELAY(1);
  //  i2c_set(SDA);
  //  DELAY(1);

    if (nack == 0)
        return 1; 

    return 0;
}

#if 0
static void i2c_send_ack(void)
{
    DELAY(1);
    i2c_clr(SCL);
    DELAY(1);
    i2c_set(SDA);
    DELAY(1);
    i2c_set(SCL);
    DELAY(1);
    i2c_clr(SCL);
    DELAY(1);
    i2c_clr(SDA);
    DELAY(1);
}
#endif

EXPORT_SYMBOL(gpio_i2c_read);
unsigned char gpio_i2c_read(unsigned char devaddress, unsigned char address)
{
    int rxdata;
    
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress));
    i2c_receive_ack();
    i2c_send_byte(address);
    i2c_receive_ack();   
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress) | 1);
    i2c_receive_ack();
    rxdata = i2c_receive_byte();
    //i2c_send_ack();
    i2c_stop_bit();

    return rxdata;
}


EXPORT_SYMBOL(gpio_i2c_write);
void gpio_i2c_write(unsigned char devaddress, unsigned char address, unsigned char data)
{
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress));
    i2c_receive_ack();
    i2c_send_byte(address);
    i2c_receive_ack();
    i2c_send_byte(data); 
   // i2c_receive_ack();//add by hyping for tw2815
    i2c_stop_bit();
}


EXPORT_SYMBOL(gpio_i2c2_read);
unsigned int gpio_i2c2_read(unsigned char devaddress, unsigned short address, int num_bytes)
{
    unsigned char rxdata;
	unsigned int  ret = 0x00;
    int i;

	/* the value holds four bytes */
	if (num_bytes < 1 || num_bytes > 4)
		return 0;
	
#if 1
	for (i=0; i<num_bytes; i++) {
		i2c_start_bit();
		i2c_send_byte((unsigned char)(devaddress));
		i2c_receive_ack();
		i2c_send_byte((unsigned char)((address >> 8) & 0xff));
		i2c_receive_ack();
		i2c_send_byte((unsigned char)(address & 0xff));
		i2c_receive_ack();   
		
		i2c_start_bit();
		i2c_send_byte((unsigned char)(devaddress) | 1);
		i2c_receive_ack();
		rxdata = i2c_receive_byte();
		//		i2c_send_nack();
		i2c_stop_bit();
		
		ret |= (rxdata << (i * 8));
		
		address ++;
	}
#else
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress));
    i2c_receive_ack();
    i2c_send_byte((unsigned char)((address >> 8) & 0xff));
    i2c_receive_ack();
    i2c_send_byte((unsigned char)(address & 0xff));
    i2c_receive_ack();   
	
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress) | 1);
    i2c_receive_ack();
	for (i=0; i<num_bytes-1; i++) {
		rxdata = i2c_receive_byte();
		i2c_send_ack();
		ret |= rxdata;
		ret <<= 8;
	}
    rxdata = i2c_receive_byte();
	//  i2c_send_ack();
    i2c_stop_bit(ACK);
	ret |= rxdata;
#endif
	
	//	printk("dev=%x, reg =%x, rxd=%x\n", devaddress, address, ret);
	
    return ret;
}


EXPORT_SYMBOL(gpio_i2c2_write);
void gpio_i2c2_write(unsigned char devaddress, unsigned short address, unsigned int data, int num_bytes)
{
	int i;

	/* the value holds four bytes */
	if (num_bytes < 1 || num_bytes > 4)
		return;
	
	//	printk("wr: %x %x %x %x\n", devaddress, address, data, num_bytes);
#if 1
	for (i=0; i<num_bytes; i++) {
		i2c_start_bit();
		i2c_send_byte((unsigned char)(devaddress));
		i2c_receive_ack();
		i2c_send_byte((unsigned char)((address >> 8) & 0xff));
		i2c_receive_ack();
		i2c_send_byte((unsigned char)(address & 0xff));
		i2c_receive_ack();   
		
		i2c_send_byte((unsigned char)((data >> (i*8)) & 0xff)); 
		i2c_receive_ack();
		i2c_stop_bit();
		address++;
		//	DELAY(100);
	}
#else
    i2c_start_bit();
    i2c_send_byte((unsigned char)(devaddress));
    i2c_receive_ack();
    i2c_send_byte((unsigned char)((address >> 8) & 0xff));
    i2c_receive_ack();
    i2c_send_byte((unsigned char)(address & 0xff));
    i2c_receive_ack();
	for (i=0; i<num_bytes; i++) {
		i2c_send_byte((unsigned char)((data >> (i*8)) & 0xff)); 
		i2c_receive_ack();
	}
	//	i2c_send_byte((unsigned char)((data >> (i*8)) & 0xff)); 
    i2c_stop_bit(ACK);
#endif
}
//ÔÚ·¢²¼°æ±¾Ê±×¢ÊÍ

#if 1
void RegMaskWrite(unsigned char chip_addr, unsigned short addr, int lo_bit, int hi_bit, int data)
{
	int i, num_bytes;
	unsigned int value = 0;
	
	num_bytes = 4;
	
	value = gpio_i2c2_read(chip_addr, addr, num_bytes);

	for (i=lo_bit; i<=hi_bit; i++) {
		value &= ~(1u<<i);
	}
	
	/* only the field: the data's bits past hi_bit are not written */
	value |= ((unsigned int)data << lo_bit) &
		 (0xffffffffu >> (31 - hi_bit) & (0xffffffffu << lo_bit));

	gpio_i2c2_write(chip_addr, addr, value, num_bytes);
}

#endif

unsigned int gpio_i2c2_read_1bytesubaddr(unsigned char devaddress, unsigned char address, int num_bytes)
{
    unsigned int value = 0;
    value = gpio_i2c2_read(devaddress, address, num_bytes);

    return value;
    
}

void gpio_i2c2_write_1bytesubaddr(unsigned char devaddress, unsigned char address, unsigned int data, int num_bytes)
{
    gpio_i2c2_write(devaddress, address, data, num_bytes);

}


/*
 * The commands and their layout are the SDK's (gpio_i2c.h). The caller's
 * buffer is copied in and out; a bad one is -EFAULT, a masked write whose
 * bits are not 0 <= lobit <= hibit <= 31 is -EINVAL.
 */
static long gpioi2c_ioctl_locked(unsigned int cmd, void __user *argp)
{
	unsigned int val;
	unsigned char device_addr;
	int reg_val, reg_addr;
	cx25838_regs_data val1;

	switch (cmd) {
	case GPIO_I2C_READ_BYTE:
		if (copy_from_user(&val, argp, sizeof(val)))
			return -EFAULT;
		device_addr = (val & 0xff000000) >> 24;
		reg_addr = (val & 0xff0000) >> 16;
		reg_val = gpio_i2c_read(device_addr, reg_addr);
		val = (val & 0xffff0000) | reg_val;
		if (copy_to_user(argp, &val, sizeof(val)))
			return -EFAULT;
		break;

	case GPIO_I2C_WRITE_BYTE:
		if (copy_from_user(&val, argp, sizeof(val)))
			return -EFAULT;
		device_addr = (val & 0xff000000) >> 24;
		reg_addr = (val & 0xff0000) >> 16;
		reg_val = val & 0xffff;
		gpio_i2c_write(device_addr, reg_addr, reg_val);
		break;

	case GPIO_I2C_READ_DWORD:
		if (copy_from_user(&val, argp, sizeof(val)))
			return -EFAULT;
		device_addr = (val & 0xff000000) >> 24;
		reg_addr = (val & 0xffff00) >> 8;
		val = gpio_i2c2_read(device_addr, reg_addr, 4);
		if (copy_to_user(argp, &val, sizeof(val)))
			return -EFAULT;
		break;

	case GPIO_I2C_WRITE_DWORD:
		if (copy_from_user(&val1, argp, sizeof(val1)))
			return -EFAULT;
		if (val1.lobit > val1.hibit || val1.hibit > 31)
			return -EINVAL;
		RegMaskWrite(val1.chip & 0xff, val1.addr, val1.lobit,
			     val1.hibit, val1.data);
		break;

	default:
		return -1;
	}
	return 0;
}

long gpioi2c_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	long ret;

	mutex_lock(&gpioi2c_ioctl_lock);
	ret = gpioi2c_ioctl_locked(cmd, (void __user *)arg);
	mutex_unlock(&gpioi2c_ioctl_lock);
	return ret;
}

int gpioi2c_open(struct inode * inode, struct file * file)
{
    return 0;
}
int gpioi2c_close(struct inode * inode, struct file * file)
{
    return 0;
}


static struct file_operations gpioi2c_fops = {
    .owner          = THIS_MODULE,
    //.ioctl          = gpioi2c_ioctl,
    .unlocked_ioctl = gpioi2c_ioctl,
    .open           = gpioi2c_open,
    .release        = gpioi2c_close
};


static struct miscdevice gpioi2c_dev = {
   .minor		= MISC_DYNAMIC_MINOR,
   .name		= "gpioi2c",
   .fops        = &gpioi2c_fops,
};

static int __init gpio_i2c_init(void)
{
    int ret;
    //unsigned int reg;
    
    if (gpio_bank < 0 || gpio_bank > 13 || scl < 0 || scl > 7 || sda < 0 ||
        sda > 7 || scl == sda) {
        printk(KERN_ERR "gpioi2c: gpio_bank=%d scl=%d sda=%d: not two pins of one bank\n",
               gpio_bank, scl, sda);
        return -EINVAL;
    }
    SCL = 1 << scl;
    SDA = 1 << sda;
    gpio_regs = ioremap(GPIO_BANK_BASE(gpio_bank), 0x1000);
    if (!gpio_regs)
        return -ENOMEM;

    /* the bus idle (both lines high) before anyone can reach it */
    i2c_set(SCL | SDA);

    ret = misc_register(&gpioi2c_dev);
    if(0 != ret)
    {
        iounmap(gpio_regs);
    	return -1;
    }
    return 0;    
}

static void __exit gpio_i2c_exit(void)
{
    misc_deregister(&gpioi2c_dev);
    iounmap(gpio_regs);
}


module_init(gpio_i2c_init);
module_exit(gpio_i2c_exit);

#ifdef MODULE
//#include <linux/compile.h>
#endif
//MODULE_INFO(build, UTS_VERSION);
MODULE_LICENSE("GPL");




