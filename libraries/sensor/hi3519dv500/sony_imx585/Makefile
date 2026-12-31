LIB_NAME := libsns_imx585

ISP_DIR := $(CURDIR)/../../../isp
KO_DIR  := $(CURDIR)/../../../../kernel

override CFLAGS += -fPIC -Wall -O2 -MMD -MP \
	-I$(ISP_DIR)/include/hi3519dv500 \
	-I$(ISP_DIR)/include/hi3519dv500/3a \
	-I$(ISP_DIR)/include/hi3519dv500/ext_inc \
	-I$(KO_DIR)/include/hi3519dv500 \
	-I.

SRCS := $(wildcard *.c)
OBJS := $(SRCS:%.c=%.o)
DEPS := $(OBJS:.o=.d)

all: $(LIB_NAME).so $(LIB_NAME).a
$(LIB_NAME).so: $(OBJS)
	$(CC) -shared -o $@ $(OBJS)
$(LIB_NAME).a: $(OBJS)
	$(AR) -rcs $@ $(OBJS)
clean:
	-rm -f $(OBJS) $(DEPS) $(LIB_NAME).so $(LIB_NAME).a

-include $(DEPS)
