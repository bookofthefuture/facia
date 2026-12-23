#!/bin/sh
# Bluetooth userspace for the RTL8733BS (UART, Realtek H5), into build/bt/:
#   rtk_hciattach   Realtek's firmware loader / line-discipline attacher: Rockchip's rkwifibt
#                   copy, pinned and checksummed as CoreELEC packages it, with CoreELEC's patches
#                   (incl. RTL8733BS support) and tools/bt/patches. Static. Address file moved
#                   to /mnt/sd/bt/btaddr.
#   rtlbt/          rtl8733bs_fw + rtl8733bs_config from CoreELEC/rtkbt-firmware-aml (pinned).
#   hcitool-min     tools/bt/hcitool-min.c: bring hci0 up, show its address, scan.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/build/bt"
DL="$ROOT/tools/third_party/src/bt-dl"
export PATH="$ROOT/tools/third_party/toolchain/armv7-eabihf--glibc--stable-2018.02-2/bin:$PATH"
CC="arm-linux-gcc"

RKV=3d0ed39cfdd24343715057e93134cd63b7321827
RKSHA=6c5908e4e07fe4a74c54f5b58f01bdbeffc2aa2f8b529c5f32ce897e087edf7a
CE_PATCHES="https://raw.githubusercontent.com/CoreELEC/CoreELEC/master/projects/Amlogic-ce/packages/tools/rtk_hciattach/patches"
FWC=492de5f2c6afbe51cb0ed120373ccdc4b0f36982
FWSHA_FW=45cc76eb84ae075849b5b14504ebcc7132cc0a8d09ce06bd576ccc6641ad70ec
FWSHA_CFG=efa8915db59c5bc30aaa23e1f264656bbf425fcaf091db0954c27752a1d8f7a0

mkdir -p "$DL/patches" "$OUT/rtlbt"
fetch() { [ -f "$2" ] || curl -sSfL -o "$2" "$1"; }
check() { echo "$1  $2" | sha256sum -c --quiet; }

# rtk_hciattach
fetch "https://github.com/Caesar-github/rkwifibt/archive/$RKV.tar.gz" "$DL/rkwifibt-$RKV.tar.gz"
check $RKSHA "$DL/rkwifibt-$RKV.tar.gz"
for p in 01-Makefile 02-change-location-of-btaddr-file 03-do-lmp_subver-check-on-H5-and-H4 04-add-rtl8733bs-support; do
	fetch "$CE_PATCHES/rtk_hciattach-$p.patch" "$DL/patches/rtk_hciattach-$p.patch"
done
B="$ROOT/build/rtk_hciattach-src"
mkdir -p "$B"
tar --strip-components=3 -xzf "$DL/rkwifibt-$RKV.tar.gz" -C "$B" "rkwifibt-$RKV/realtek/rtk_hciattach"
( cd "$B" && for p in "$DL"/patches/*.patch; do patch -p1 -s -N -r - < "$p" >/dev/null || true; done )
# Ours: the F900CAN's RTL8733BS reports HCI version 8 (CoreELEC's report 11).
( cd "$B" && for p in "$ROOT"/tools/bt/patches/*.patch; do patch -p1 -s -N -r - < "$p" >/dev/null || true; done )
grep -q "gt-display: F900CAN" "$B/hciattach_rtk.c" || { echo "tools/bt/patches not applied"; exit 1; }
sed -i 's#"/storage/.config/btaddr"#"/mnt/sd/bt/btaddr"#' "$B/rtb_fwc.c"
grep -q CHIP_8733BS "$B/rtb_fwc.h" || { echo "RTL8733BS patch not applied"; exit 1; }
make -s -C "$B" CC="$CC -static" rtk_hciattach >/dev/null
arm-linux-strip -o "$OUT/rtk_hciattach" "$B/rtk_hciattach"

# firmware
for f in rtl8733bs_fw rtl8733bs_config; do
	fetch "https://raw.githubusercontent.com/CoreELEC/rtkbt-firmware-aml/$FWC/$f" "$DL/$f"
done
check $FWSHA_FW "$DL/rtl8733bs_fw"
check $FWSHA_CFG "$DL/rtl8733bs_config"
cp "$DL/rtl8733bs_fw" "$OUT/rtlbt/"
# The F900CAN wires uart3 as TX/RX only (PA16/PA17, no RTS/CTS). Rewrite the config's UART
# entry (offset 0x000c): baud from BT_BAUD (Realtek vendor code) and flow control off (bit 2 of
# byte 12): with it on, as in stock's config, the chip stalls once its firmware is loaded,
# waiting for a CTS that isn't wired. Patch 06 keeps the host side off too. At 115200
# (the old setting, with flow control off) a call's voice link lost 40% of its packets: SCO
# needs 16 kB/s plus framing.
BT_BAUD=${BT_BAUD:-0x04928002}	# 1500000: uart3 runs from 24 MHz, so only 1.5M (24M/16) is exact among the fast rates
python3 -I - "$DL/rtl8733bs_config" "$OUT/rtlbt/rtl8733bs_config" "$BT_BAUD" <<'PY'
import struct, sys
src, dst, baud = sys.argv[1], sys.argv[2], int(sys.argv[3], 16)
d = bytearray(open(src, "rb").read())
assert d[:4] == bytes.fromhex("55ab2387"), "not a Realtek config"
i, found = 6, False
while i + 3 <= len(d):
    off, ln = struct.unpack_from("<HB", d, i)
    if off == 0x000c:
        struct.pack_into("<I", d, i + 3, baud)
        if ln > 12:
            d[i + 3 + 12] &= ~0x04
        found = True
    i += 3 + ln
assert found, "no UART entry"
open(dst, "wb").write(d)
PY

# test tool
$CC -static -O2 -Wall -o "$OUT/hcitool-min" "$ROOT/tools/bt/hcitool-min.c"
arm-linux-strip "$OUT/hcitool-min"
ls -l "$OUT" "$OUT/rtlbt"
