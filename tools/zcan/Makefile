# zcan: CAN tools for the gt-display.
#   make            host build (for testing on vcan0)
#   make arm        static ARM build for the board, into ../../build/zcan-arm/
CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter
COMMON = can.c sdo.c paramdb.c oiclient.c dbc.c vendor/cJSON.c
HDRS = can.h sdo.h paramdb.h oiclient.h dbc.h vendor/cJSON.h
ARMCC = ../third_party/toolchain/armv7-eabihf--glibc--stable-2018.02-2/bin/arm-linux-gcc
ARMOUT = ../../build/zcan-arm

all: zcan zcan-sim

zcan: zcan.c $(COMMON) $(HDRS)
	$(CC) $(CFLAGS) -o $@ zcan.c $(COMMON) -lm

zcan-sim: zcan-sim.c can.c vendor/cJSON.c can.h
	$(CC) $(CFLAGS) -o $@ zcan-sim.c can.c vendor/cJSON.c -lm

arm: $(ARMOUT)/zcan $(ARMOUT)/zcan-sim

$(ARMOUT)/zcan: zcan.c $(COMMON) $(HDRS)
	mkdir -p $(ARMOUT)
	$(ARMCC) -static -O2 -Wall -s -o $@ zcan.c $(COMMON) -lm

$(ARMOUT)/zcan-sim: zcan-sim.c can.c vendor/cJSON.c can.h
	mkdir -p $(ARMOUT)
	$(ARMCC) -static -O2 -Wall -s -o $@ zcan-sim.c can.c vendor/cJSON.c -lm

test: all
	./test/run.sh

clean:
	rm -f zcan zcan-sim

.PHONY: all arm test clean
