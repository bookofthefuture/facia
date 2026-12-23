#!/bin/sh
# Build the RTL8733BS Wi-Fi driver out of tree against build/kernel-f900can.
#
# The SDK's in-tree driver (v5.11, 2020) can't download firmware to this board's chip
# (RTL8733B U4), and stock's v5.14.1.1 module oopses on our kernel. This builds Realtek's
# v5.14.1.1-46 source as imported unmodified by CoreELEC (their first commit, before
# their Linux 6.12 changes), with the SDK's Allwinner power/rfkill glue.
#
# Output: build/ext-modules/8733bs.ko (picked up as "ext/8733bs.ko" in initramfs/modules-extra).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
REPO=https://github.com/CoreELEC/rtl8733BS
COMMIT=aaccea6   # "Initial commit": v5.14.1.1-46-g479a19ef3.20231025
SRC="$ROOT/tools/third_party/src/rtl8733bs-coreelec"
SDK="$ROOT/tools/third_party/TinyVision/kernel/linux-4.9/drivers/net/wireless/rtl8733bs"
K="$ROOT/build/kernel-f900can"
B="$ROOT/build/rtl8733bs-ce"
OUT="$ROOT/build/ext-modules"
export PATH="$ROOT/tools/third_party/toolchain/armv7-eabihf--glibc--stable-2018.02-2/bin:$PATH"

if [ ! -d "$SRC/.git" ]; then
	git clone -q "$REPO" "$SRC"
fi
git -C "$SRC" cat-file -e "$COMMIT^{commit}" 2>/dev/null || git -C "$SRC" fetch -q --unshallow 2>/dev/null || git -C "$SRC" fetch -q

mkdir -p "$B" "$OUT"
git -C "$SRC" archive "$COMMIT" rtl8733BS | tar -x -C "$B"
D="$B/rtl8733BS"
cp "$SDK/platform/platform_ARM_SUNxI_sdio.c" "$D/platform/"
# Allwinner platform, plain Linux (not Android/Amlogic as CoreELEC ships it).
sed -i \
	-e 's/^CONFIG_PLATFORM_I386_PC = y/CONFIG_PLATFORM_I386_PC = n/' \
	-e 's/^CONFIG_PLATFORM_AML_S905 = y/CONFIG_PLATFORM_AML_S905 = n/' \
	-e 's/^CONFIG_PLATFORM_ARM_SUNxI = n/CONFIG_PLATFORM_ARM_SUNxI = y/' \
	-e 's/^CONFIG_RTW_ANDROID ?= .*/CONFIG_RTW_ANDROID = 0/' \
	"$D/Makefile"

make -j"$(nproc)" -C "$K" M="$D" ARCH=arm CROSS_COMPILE=arm-linux- modules >"$B/build.log" 2>&1 || {
	grep -E "error" "$B/build.log" | head -20
	exit 1
}
cp "$D/8733bs.ko" "$OUT/8733bs.ko"
modinfo "$OUT/8733bs.ko" | grep -E "^version|vermagic"
