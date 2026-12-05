#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>

#include "hi_comm_video.h"
#include "hi_i2c.h"

/* Hi3518EV200 (T2 / V2) hi_i2c driver expects the 8-bit I2C slave address. */
const unsigned char sensor_i2c_addr  = 0x6e;
const unsigned int  sensor_addr_byte = 1;
const unsigned int  sensor_data_byte = 1;
static int g_fd = -1;

extern WDR_MODE_E genSensorMode;
extern HI_U8 gu8SensorImageMode;
extern HI_BOOL bSensorInit;

int sensor_i2c_init(void)
{
    int ret;

    if (g_fd >= 0) {
        return 0;
    }

    g_fd = open("/dev/i2c-0", O_RDWR);
    if (g_fd < 0) {
        printf("Open /dev/i2c-0 error!\n");
        return -1;
    }

    ret = ioctl(g_fd, I2C_SLAVE_FORCE, sensor_i2c_addr);
    if (ret < 0) {
        printf("CMD_SET_DEV error!\n");
        close(g_fd);
        g_fd = -1;
        return ret;
    }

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
    int ret;
    unsigned char buf[4];

    if (g_fd < 0) {
        return -1;
    }

    buf[0] = (unsigned char)(addr & 0xff);
    ret = ioctl(g_fd, I2C_16BIT_REG, 0);
    if (ret < 0) {
        return -1;
    }
    ret = ioctl(g_fd, I2C_16BIT_DATA, 0);
    if (ret < 0) {
        return -1;
    }
    ret = write(g_fd, buf, 1);
    if (ret != 1) {
        return -1;
    }
    ret = read(g_fd, buf, 1);
    if (ret != 1) {
        return -1;
    }
    return buf[0];
}

int sensor_write_register(int addr, int data)
{
    int idx = 0;
    int ret;
    char buf[8];

    if (g_fd < 0) {
        return -1;
    }

    buf[idx++] = addr & 0xFF;
    if (sensor_addr_byte == 2) {
        ret = ioctl(g_fd, I2C_16BIT_REG, 1);
        buf[idx++] = (addr >> 8) & 0xFF;
    } else {
        ret = ioctl(g_fd, I2C_16BIT_REG, 0);
    }
    if (ret < 0) {
        printf("CMD_SET_REG_WIDTH error!\n");
        return -1;
    }

    buf[idx++] = data & 0xFF;
    if (sensor_data_byte == 2) {
        ret = ioctl(g_fd, I2C_16BIT_DATA, 1);
        buf[idx++] = (data >> 8) & 0xFF;
    } else {
        ret = ioctl(g_fd, I2C_16BIT_DATA, 0);
    }
    if (ret < 0) {
        printf("hi_i2c write failed!\n");
        return -1;
    }

    ret = write(g_fd, buf, idx);
    if (ret != idx) {
        printf("I2C_WRITE error!\n");
        return -1;
    }

    return 0;
}

/*
 * Exact GC2053 MIPI 2-lane RAW10 1080p init sequence extracted from the
 * board's factory U-Boot (init_GC2053_MIPI, 24 MHz MCLK), with initial
 * exposure/gain/flip defaults replacing U-Boot's dynamic stack values.
 */
void sensor_linear_1080p30_init(void)
{
    static const struct {
        unsigned char reg;
        unsigned char val;
    } init_seq[] = {
        { 0xfe, 0x80 },
        { 0xfe, 0x80 },
        { 0xfe, 0x80 },
        { 0xfe, 0x00 },
        { 0xf2, 0x00 },
        { 0xf3, 0x00 },
        { 0xf4, 0x36 },
        { 0xf5, 0xc0 },
        { 0xf6, 0x44 },
        { 0xf7, 0x01 },
        { 0xf8, 0x32 },
        { 0xf9, 0x42 },
        { 0xfc, 0x8e },
        { 0xfe, 0x00 },
        { 0x87, 0x18 },
        { 0xee, 0x30 },
        { 0xd0, 0xb7 },
        { 0x03, 0x04 },
        { 0x04, 0x60 },
        { 0x05, 0x08 },
        { 0x06, 0x2a },
        { 0x07, 0x00 },
        { 0x08, 0x19 },
        { 0x09, 0x00 },
        { 0x0a, 0x02 },
        { 0x0b, 0x00 },
        { 0x0c, 0x02 },
        { 0x0d, 0x04 },
        { 0x0e, 0x40 },
        { 0x12, 0xe2 },
        { 0x13, 0x16 },
        { 0x19, 0x0a },
        { 0x21, 0x1c },
        { 0x28, 0x0a },
        { 0x29, 0x24 },
        { 0x2b, 0x04 },
        { 0x32, 0xf8 },
        { 0x37, 0x03 },
        { 0x39, 0x15 },
        { 0x41, 0x04 },
        { 0x42, 0x65 },
        { 0x43, 0x07 },
        { 0x44, 0x40 },
        { 0x46, 0x0b },
        { 0x4b, 0x20 },
        { 0x4e, 0x08 },
        { 0x55, 0x20 },
        { 0x66, 0x05 },
        { 0x67, 0x05 },
        { 0x77, 0x01 },
        { 0x78, 0x00 },
        { 0x7c, 0x93 },
        { 0x8c, 0x12 },
        { 0x8d, 0x92 },
        { 0x90, 0x00 },
        { 0x9d, 0x10 },
        { 0xce, 0x7c },
        { 0xd2, 0x41 },
        { 0xd3, 0xdc },
        { 0xe6, 0x50 },
        { 0xb6, 0xc0 },
        { 0xb0, 0x70 },
        { 0xb1, 0x01 },
        { 0xb2, 0x00 },
        { 0xb4, 0x00 },
        { 0xb3, 0x00 },
        { 0xb8, 0x01 },
        { 0xb9, 0x00 },
        { 0x26, 0x30 },
        { 0xfe, 0x01 },
        { 0x40, 0x23 },
        { 0x55, 0x07 },
        { 0x60, 0x40 },
        { 0xfe, 0x04 },
        { 0x14, 0x78 },
        { 0x15, 0x78 },
        { 0x16, 0x78 },
        { 0x17, 0x78 },
        { 0xfe, 0x01 },
        { 0x94, 0x03 },
        { 0x95, 0x04 },
        { 0x96, 0x38 },
        { 0x97, 0x07 },
        { 0x98, 0x80 },
        { 0xfe, 0x01 },
        { 0x01, 0x05 },
        { 0x02, 0x89 },
        { 0x04, 0x01 },
        { 0x07, 0xa6 },
        { 0x08, 0xa9 },
        { 0x09, 0xa8 },
        { 0x0a, 0xa7 },
        { 0x0b, 0xff },
        { 0x0c, 0xff },
        { 0x0f, 0x00 },
        { 0x50, 0x1c },
        { 0x89, 0x03 },
        { 0xfe, 0x04 },
        { 0x28, 0x86 },
        { 0x29, 0x86 },
        { 0x2a, 0x86 },
        { 0x2b, 0x68 },
        { 0x2c, 0x68 },
        { 0x2d, 0x68 },
        { 0x2e, 0x68 },
        { 0x2f, 0x68 },
        { 0x30, 0x4f },
        { 0x31, 0x68 },
        { 0x32, 0x67 },
        { 0x33, 0x66 },
        { 0x34, 0x66 },
        { 0x35, 0x66 },
        { 0x36, 0x66 },
        { 0x37, 0x66 },
        { 0x38, 0x62 },
        { 0x39, 0x62 },
        { 0x3a, 0x62 },
        { 0x3b, 0x62 },
        { 0x3c, 0x62 },
        { 0x3d, 0x62 },
        { 0x3e, 0x62 },
        { 0x3f, 0x62 },
        { 0xfe, 0x01 },
        { 0x9a, 0x06 },
        { 0xfe, 0x00 },
        { 0x7b, 0x2a },
        { 0x23, 0x2d },
        { 0xfe, 0x03 },
        { 0x01, 0x27 },
        { 0x02, 0x56 },
        { 0x03, 0xb6 },
        { 0x12, 0x80 },
        { 0x13, 0x07 },
        { 0x15, 0x12 },
        { 0xfe, 0x00 },
        { 0x3e, 0x91 },
        { 0x17, 0x80 },
    };
    size_t i;

    for (i = 0; i < sizeof(init_seq) / sizeof(init_seq[0]); i++) {
        if (sensor_write_register(init_seq[i].reg, init_seq[i].val) < 0) {
            printf("=== Galaxycore GC2053 MIPI 1080p T2 init failed at reg 0x%02x! ===\n",
                   init_seq[i].reg);
            return;
        }
    }

    printf("=== Galaxycore GC2053 MIPI 1080p T2 init success! ===\n");
    bSensorInit = HI_TRUE;
}

void sensor_init(void)
{
    if (sensor_i2c_init() < 0) {
        return;
    }
    sensor_linear_1080p30_init();
}

void sensor_exit(void)
{
    sensor_i2c_exit();
}
