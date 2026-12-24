#include <fcntl.h>
#include <hi_math.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "hi_comm_video.h"

#ifdef HI_GPIO_I2C
#include "gpioi2c_ex.h"
#else
#include "hi_i2c.h"
#endif

const unsigned char sensor_i2c_addr = 0x34; /* I2C Address of IMX291 */
const unsigned int sensor_addr_byte = 2;
const unsigned int sensor_data_byte = 1;
static int g_fd = -1;

extern WDR_MODE_E genSensorMode;
extern HI_BOOL bSensorInit;

int sensor_i2c_init(void)
{
	if (g_fd >= 0) {
		return 0;
	}
#ifdef HI_GPIO_I2C
	int ret;

	g_fd = open("/dev/gpioi2c_ex", 0);
	if (g_fd < 0) {
		printf("Open gpioi2c_ex error!\n");
		return -1;
	}
#else
	int ret;

	g_fd = open("/dev/i2c-0", O_RDWR);
	if (g_fd < 0) {
		printf("Open /dev/i2c-0 error!\n");
		return -1;
	}

	ret = ioctl(g_fd, I2C_SLAVE_FORCE, (sensor_i2c_addr >> 1));
	if (ret < 0) {
		printf("CMD_SET_DEV error!\n");
		return ret;
	}
#endif

	return 0;
}

int sensor_i2c_exit(void)
{
	if (g_fd >= 0) {
		close(g_fd);
		g_fd = -1;
		return 0;
	}
	return -1;
}

int sensor_read_register(int addr)
{
	// TODO:

	return 0;
}

int sensor_write_register(int addr, int data)
{
#ifdef HI_GPIO_I2C
	i2c_data.dev_addr = sensor_i2c_addr;
	i2c_data.reg_addr = addr;
	i2c_data.addr_byte_num = sensor_addr_byte;
	i2c_data.data = data;
	i2c_data.data_byte_num = sensor_data_byte;

	ret = ioctl(g_fd, GPIO_I2C_WRITE, &i2c_data);

	if (ret) {
		printf("GPIO-I2C write faild!\n");
		return ret;
	}
#else
	int idx = 0;
	int ret;
	char buf[8];

	if (sensor_addr_byte == 2) {
		buf[idx] = (addr >> 8) & 0xff;
		idx++;
		buf[idx] = addr & 0xff;
		idx++;
	} else {
		buf[idx] = addr & 0xff;
		idx++;
	}

	if (sensor_data_byte == 2) {
		buf[idx] = (data >> 8) & 0xff;
		idx++;
		buf[idx] = data & 0xff;
		idx++;
	} else {
		buf[idx] = data & 0xff;
		idx++;
	}

	ret = write(g_fd, buf, (sensor_addr_byte + sensor_data_byte));
	if (ret < 0) {
		printf("I2C_WRITE error!\n");
		return -1;
	}
#endif
	return 0;
}

static void delay_ms(int ms)
{
	hi_usleep(ms * 1000);
}

void sensor_prog(int *rom)
{
	int i = 0;
	while (1) {
		int lookup = rom[i++];
		int addr = (lookup >> 16) & 0xFFFF;
		int data = lookup & 0xFFFF;
		if (addr == 0xFFFE) {
			delay_ms(data);
		} else if (addr == 0xFFFF) {
			return;
		} else {
			sensor_write_register(addr, data);
		}
	}
}

static void sensor_1080p_init(HI_U8 u8Frsel, HI_U16 u16Hmax);

void sensor_init(HI_VOID)
{
	sensor_i2c_init();

	/* Start from the sensor's own defaults. The table below does not write every
	   register, and the sensor keeps its power, and so its registers, through a
	   restart of the streamer and a warm reboot. The prebuilt driver's WDR table
	   sets some 45 that linear mode never puts back (WDMODE, 0x300C, above all),
	   and after it linear mode stayed broken for good. The datasheet has the
	   registers back at their initial values and the sensor in standby 500 ns
	   after SW_RESET, which clears itself. It forbids this reset on CSI-2 output,
	   which this driver does not have. */
	sensor_write_register(0x3003, 0x01);
	delay_ms(1);

	/* Frame WDR is the linear mode at twice the rate; the exposures alternate
	   through SHS1, which AE drives. */
	if (WDR_MODE_2To1_FRAME == genSensorMode) {
		sensor_1080p_init(1, 2200);
		printf("===IMX291 1080P 60fps 12bit 2to1 frame WDR Init OK!===\n");
	} else {
		sensor_1080p_init(2, 4400);
		printf("===IMX291 1080P 30fps 12bit LINE Init OK!===\n");
	}

	bSensorInit = HI_TRUE;
}

void sensor_exit(HI_VOID)
{
	sensor_i2c_exit();

	return;
}

/* 1080p, 12 bit, 4 LVDS lanes: FRSEL 2 with HMAX 4400 is 30 fps, FRSEL 1 with
   2200 is 60. Every other register is the same in both. */
static void sensor_1080p_init(HI_U8 u8Frsel, HI_U16 u16Hmax)
{
	sensor_write_register(0x3000, 1); // Set mode to Standby
	usleep(20000u);
	sensor_write_register(0x3007, 0); // VH normal modes, FullHD
	sensor_write_register(0x3009, u8Frsel); // Frame rate
	sensor_write_register(0x300A, 240); // BLKLEVEL
	sensor_write_register(0x300F, 0); // Set to "00h"
	sensor_write_register(0x3010, 33); // Set to "21h"
	sensor_write_register(0x3012, 100); // Set to "64h"
	sensor_write_register(0x3014, 32); // Gain setting
	sensor_write_register(0x3016, 9); // Set to "09h"
	sensor_write_register(0x3016, 9); // --"--
	sensor_write_register(0x3018, 109); // vertical span setting
	sensor_write_register(0x3019, 4); // vertical span setting
	sensor_write_register(0x301A, 0); // fixed to 0
	sensor_write_register(0x301B, 0); // fixed to 0
	sensor_write_register(0x301C,
			      u16Hmax & 0xFF); // horizontal span setting
	sensor_write_register(0x301D, u16Hmax >> 8); // horizontal span setting
	sensor_write_register(0x3020, 1); // Storage time adjustment
	sensor_write_register(0x3021, 0); // Storage time adjustment
	sensor_write_register(
		0x3046,
		225); // 10(0) or 12(1) bits[0], OPORTSEL = Parallel
	// CMOS, LVDS, etc 12bit, LVDS 4ch
	sensor_write_register(0x305C, 24); // INCKSEL1
	sensor_write_register(0x305E, 32); // INCKSEL3
	sensor_write_register(0x3070, 2); // Set to "02h" *
	sensor_write_register(0x3071, 17); // Set to "11h" *
	sensor_write_register(0x309B, 16); // Set to "10h" *
	sensor_write_register(0x309C, 34); // Set to "22h" *
	sensor_write_register(0x30A2, 2); // Set to "02h" *
	sensor_write_register(0x30A6, 32); // Set to "20h" *
	sensor_write_register(0x30A8, 32); // Set to "20h" *
	sensor_write_register(0x30AA, 32); // Set to "20h" *
	sensor_write_register(0x30AC, 32); // Set to "20h" *
	sensor_write_register(0x30B0, 67); // Set to "43h" *
	sensor_write_register(0x3119, 158); // Set to "9Eh" *
	sensor_write_register(0x311C, 30); // Set to "1Eh" *
	sensor_write_register(0x311E, 8); // Set to "08h" *
	sensor_write_register(0x3128, 5); // Set to "05h" *
	sensor_write_register(0x313D, 131); // Set to "83h" *
	sensor_write_register(0x3150, 3); // Set to "03h" *
	sensor_write_register(0x315E, 26); // INCKSEL5
	sensor_write_register(0x3164, 26); // INCKSEL6
	sensor_write_register(0x317C, 0); // ADBIT2, 10bit - 12h, 12bit - 0
	sensor_write_register(0x317E, 0); // Set to "00h" *
	sensor_write_register(0x317E, 0); // Set to "00h" *
	sensor_write_register(0x32B8, 80); // Set to "50h" *
	sensor_write_register(0x32B9, 16); // Set to "10h" *
	sensor_write_register(0x32BA, 0); // Set to "00h" *
	sensor_write_register(0x32BB, 4); // Set to "04h" *
	sensor_write_register(0x32C8, 80); // Set to "50h" *
	sensor_write_register(0x32C9, 16); // Set to "10h" *
	sensor_write_register(0x32CA, 0); // Set to "00h" *
	sensor_write_register(0x32CB, 4); // Set to "00h" *
	sensor_write_register(0x332C, 211); // Set to "D3h" *
	sensor_write_register(0x332D, 16); // Set to "10h" *
	sensor_write_register(0x332E, 13); // Set to "0Dh" *
	sensor_write_register(0x3358, 6); // Set to "06h" *
	sensor_write_register(0x3359, 225); // Set to "E1h" *
	sensor_write_register(0x335A, 17); // Set to "11h" *
	sensor_write_register(0x3360, 30); // Set to "1Eh" *
	sensor_write_register(0x3361, 97); // Set to "61h" *
	sensor_write_register(0x3362, 16); // Set to "10h" *
	sensor_write_register(0x33B0, 80); // Set to "50h" *
	sensor_write_register(0x33B2, 26); // Set to “1Ah”
	sensor_write_register(0x33B3, 4); // Set to "04h" *
	usleep(20000u);
	sensor_write_register(0x3000, 0); // Mode = Operating
	sensor_write_register(0x3002, 0); // Master mode operation start
	sensor_write_register(0x3049,
			      10); // XHS pulse width setting in master mode.

	return;
}
