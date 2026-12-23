# facia-dash: the Facia dashboard app (LVGL 9.2 + the zcan CAN layer).
#   make            host build (headless, for screenshots against zcan-sim on vcan0)
#   make arm        static ARM build for the board: ../build/app-arm/facia-dash
#   make shots      screenshots of each tab into ../build/app-shots/ (needs zcan-sim on vcan0)
# Build outputs live in ../build/app-host and ../build/app-arm; delete those to start clean.
ROOT := $(abspath ..)
LVGL := $(ROOT)/tools/third_party/src/lvgl
LVGL_TAG := v9.2.2
# Fetched on first use.
ifeq ($(wildcard $(LVGL)/lvgl.h),)
$(info fetching LVGL $(LVGL_TAG) into $(LVGL))
$(shell git clone -q --depth 1 -b $(LVGL_TAG) https://github.com/lvgl/lvgl.git $(LVGL) >&2)
endif
ZCAN := $(ROOT)/tools/zcan
ARMBIN := $(ROOT)/tools/third_party/toolchain/armv7-eabihf--glibc--stable-2018.02-2/bin

# Local music (the Music screen and the now-playing strip under Android Auto) is off by default:
# FACIA_MUSIC=1 in ../build.conf, or make MUSIC=1, turns it on (docs/music.md). build.conf is read
# by tools/build_userland.sh too, so the userland gets the player and media server to match.
-include $(ROOT)/build.conf
MUSIC ?= $(if $(FACIA_MUSIC),$(FACIA_MUSIC),0)
APP_SRC := src/main.c src/shell.c src/ui.c src/bus.c src/vcu.c src/gps.c src/accel.c src/brand.c
ifeq ($(MUSIC),1)
APP_SRC += src/music.c
endif
ZCAN_SRC := $(ZCAN)/can.c $(ZCAN)/sdo.c $(ZCAN)/paramdb.c $(ZCAN)/oiclient.c $(ZCAN)/dbc.c $(ZCAN)/vendor/cJSON.c
LVGL_SRC := $(shell find $(LVGL)/src -name '*.c')
CPPFLAGS := -I. -Isrc -I$(ZCAN) -I$(ZCAN)/vendor -I$(LVGL) -DLV_CONF_INCLUDE_SIMPLE -D_GNU_SOURCE -DFACIA_MUSIC=$(MUSIC)
CFLAGS ?= -O2 -g -Wall -Wno-unused-parameter
LDLIBS := -lm -lpthread

host-out := $(ROOT)/build/app-host
arm-out := $(ROOT)/build/app-arm

all: $(host-out)/facia-dash

define target
$(1)-lvgl-obj := $$(patsubst $(LVGL)/%.c,$$($(1)-out)/lvgl/%.o,$$(LVGL_SRC))
$$($(1)-out)/lvgl/%.o: $(LVGL)/%.c lv_conf.h
	@mkdir -p $$(dir $$@)
	@$(2) $$(CPPFLAGS) -O2 -w -c -o $$@ $$<
$$($(1)-out)/liblvgl.a: $$($(1)-lvgl-obj)
	$(3) rcs $$@ $$?
$$($(1)-out)/facia-dash: $$(APP_SRC) $$(ZCAN_SRC) $$(wildcard src/*.h) $$(wildcard $$(ZCAN)/*.h) lv_conf.h $$($(1)-out)/liblvgl.a
	$(2) $$(CPPFLAGS) $$(CFLAGS) $(4) -o $$@ $$(APP_SRC) $$(ZCAN_SRC) $$($(1)-out)/liblvgl.a $$(LDLIBS)
endef
$(eval $(call target,host,$(CC),ar,))
$(eval $(call target,arm,$(ARMBIN)/arm-linux-gcc,$(ARMBIN)/arm-linux-ar,-static -s))

arm: $(arm-out)/facia-dash

shots: $(host-out)/facia-dash
	@mkdir -p $(ROOT)/build/app-shots
	$(host-out)/facia-dash --headless -i vcan0 --screen splash --at 1200 --shot $(ROOT)/build/app-shots/splash.ppm
	for s in home perf; do $(host-out)/facia-dash --headless -i vcan0 --screen $$s --at 3000 \
		--shot $(ROOT)/build/app-shots/$$s.ppm; done
	for t in 0 1 2 3; do $(host-out)/facia-dash --headless -i vcan0 --screen workshop --tab $$t --at 4000 \
		--shot $(ROOT)/build/app-shots/tab$$t.ppm; done

.PHONY: all arm shots
