MAKEFILES = $(shell find . -mindepth 2 -maxdepth 4 -type f -name Makefile)
SUBDIRS   = $(filter-out ./,$(dir $(MAKEFILES)))

# CV500: build ISP library + sensor drivers from SDK source +
# nnie_neo userspace (cv500-only — NNIE block doesn't exist on V4).
ifeq ($(CHIPARCH),hi3516cv500)
    SUBDIRS := $(filter ./sensor/hi3516cv500/% ./isp/ ./nnie_neo/,$(SUBDIRS))
endif

# nnie_neo is cv500-only — exclude from any other chiparch (V4, cv200,
# etc.) where its cv500-specific MPI headers wouldn't compile.
ifneq ($(CHIPARCH),hi3516cv500)
    SUBDIRS := $(filter-out ./nnie_neo/,$(SUBDIRS))
endif

# CV300: build sensor drivers from SDK source
ifeq ($(CHIPARCH),hi3516cv300)
    SUBDIRS := $(filter ./sensor/hi3516cv300/%,$(SUBDIRS))
endif

# CV100: build sensor drivers from SDK source
ifeq ($(CHIPARCH),hi3516cv100)
    SUBDIRS := $(filter ./sensor/hi3516cv100/%,$(SUBDIRS))
endif

# CV200: build sensor drivers from SDK source
ifeq ($(CHIPARCH),hi3516cv200)
    SUBDIRS := $(filter ./sensor/hi3516cv200/%,$(SUBDIRS))
endif

# AV100: build sensor drivers from SDK source
ifeq ($(CHIPARCH),hi3516av100)
    SUBDIRS := $(filter ./sensor/hi3516av100/%,$(SUBDIRS))
endif

# hi3519v101: build sensor drivers from SDK source
ifeq ($(CHIPARCH),hi3519v101)
    SUBDIRS := $(filter ./sensor/hi3519v101/%,$(SUBDIRS))
endif

# hi3516cv6xx (V5): build sensor drivers from SDK source. Exclude the
# common/ subdir from the per-sensor build loop — sensor_common.c is
# pulled into each sensor's link via the per-sensor Makefile, so common/
# itself has no Makefile and would fail the outer `make -C`.
ifeq ($(CHIPARCH),hi3516cv6xx)
    SUBDIRS := $(filter ./sensor/hi3516cv6xx/%,$(SUBDIRS))
    SUBDIRS := $(filter-out ./sensor/hi3516cv6xx/common/,$(SUBDIRS))
endif

# hi3519dv500 (V5, aarch64): build sensor drivers from SDK source.
ifeq ($(CHIPARCH),hi3519dv500)
    SUBDIRS := $(filter ./sensor/hi3519dv500/%,$(SUBDIRS))
endif

# gk7205v500 (XMedia): the XMedia SPC020 sensor interface is the V4 one
# rebranded, so the V4 drivers in sensor/hi3516ev200 build for it unchanged.
# sensor/compat/xmedia maps their Goke names (GK_*, gk_api_*.h, hicompat.h)
# onto the SDK's XMEDIA_* API, and it and the SDK headers imported under
# kernel/ come first on the include path, ahead of the V4 headers the
# per-sensor Makefiles add.
ifeq ($(CHIPARCH),gk7205v500)
    SUBDIRS := $(filter ./sensor/hi3516ev200/% ./xmedia_npu/,$(SUBDIRS))
    XM_INC := $(CURDIR)/../kernel/include/gk7205v500
    XM_ISP := $(CURDIR)/../kernel/isp/gk7205v500
    SENSOR_CFLAGS := -I$(CURDIR)/sensor/compat/xmedia -I$(XM_INC) \
	-include $(CURDIR)/sensor/compat/xmedia/xm_gk_compat.h \
	-I$(XM_ISP)/include -I$(XM_ISP)/include/arch/xm72050200/include \
	-I$(XM_ISP)/kernel/arch/xm72050200/include -I$(XM_ISP)/kernel/mkp/include \
	-I$(XM_ISP)/kernel/arch/include -I$(XM_ISP)/firmware/include \
	-I$(XM_ISP)/firmware/arch/include -I$(XM_ISP)/ext_inc
endif
# xmedia_npu drives the XMedia NPU, which only the gk7205v500 family has.
ifneq ($(CHIPARCH),gk7205v500)
    SUBDIRS := $(filter-out ./xmedia_npu/,$(SUBDIRS))
endif
# V4 (hi3516ev200, gk7205v200): only its own sensor drivers, of the sensor
# trees. Without this the V4 pair, which has no clause of its own above, also
# compiled every other 32-bit family's drivers against V4 headers -- 108 of
# them, none ever installed -- so a V4 build was slower, and could fail on a
# change to another family's sensor. sensor/gk7205v200 is a symlink to
# sensor/hi3516ev200, which find does not follow.
ifneq ($(filter $(CHIPARCH),hi3516ev200 gk7205v200),)
    SUBDIRS := $(filter-out $(filter-out ./sensor/hi3516ev200/%,$(filter ./sensor/%,$(SUBDIRS))),$(SUBDIRS))
endif

# hi3519dv500 sensors are aarch64-only — the 32-bit toolchains used by every
# other chiparch can't compile their 64-bit-aligned vendor headers. Exclude
# them from any non-dv500 build (chiparchs without an explicit filter above,
# e.g. the V4 family, otherwise sweep in every sensor dir). Mirrors the
# nnie_neo guard.
ifneq ($(CHIPARCH),hi3519dv500)
    SUBDIRS := $(filter-out ./sensor/hi3519dv500/%,$(SUBDIRS))
endif

# gk7206v100 (GK7206V1, XMedia Lotus SDK): sensor drivers from SDK source,
# built here with the firmware's musl toolchain -- the SDK's own libsns_*.so
# are linked against uClibc-ng (libc.so.0). They include only the SDK
# headers imported under kernel/include/gk7206v100. Like the dv500 tree,
# keep them out of every other chiparch, the V4 pair included, whose build
# would otherwise sweep them in.
#
# gk7206v100/ holds the rest of the SDK's userspace source, rebuilt so its
# uClibc binaries need not ship: libxmedia_msensor, libxmedia_svp and the
# VI/VPSS/VO dump tools (which link the vendor libxmedia_*.so, so they build
# only when XMEDIA_LIBDIR points at them).
ifeq ($(CHIPARCH),gk7206v100)
    SUBDIRS := $(filter ./sensor/gk7206v100/% ./gk7206v100/%,$(SUBDIRS))
else
    SUBDIRS := $(filter-out ./sensor/gk7206v100/% ./gk7206v100/%,$(SUBDIRS))
endif

all:
	@failed=""; \
	for dir in $(SUBDIRS); do \
		$(MAKE) -C $$dir CHIPARCH=$(CHIPARCH) $(if $(SENSOR_CFLAGS),CFLAGS="$(SENSOR_CFLAGS) $(CFLAGS)") all || failed="$$failed $$dir"; \
	done; \
	if [ -n "$$failed" ]; then \
		echo; \
		echo "Build failed for:" >&2; \
		for d in $$failed; do echo "  $$d" >&2; done; \
		exit 1; \
	fi
