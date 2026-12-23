#!/bin/sh
# Assemble build/test-boot.img: our kernel + test initramfs (static BusyBox, our modules, initramfs/rdinit).
# Prerequisites (see docs/kernel-build.md): kernel built in build/kernel-f900can, BusyBox in build/busybox.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
K=$ROOT/build/kernel-f900can
BB=$ROOT/build/busybox/busybox
STAGE=$ROOT/build/initramfs-stage
REL=$(cat "$K/include/config/kernel.release")
export PATH="$ROOT/tools/third_party/toolchain/armv7-eabihf--glibc--stable-2018.02-2/bin:$PATH"

rm -rf "$STAGE"
mkdir -p "$STAGE"/bin "$STAGE"/sbin "$STAGE"/etc "$STAGE"/proc "$STAGE"/sys "$STAGE"/dev \
	"$STAGE"/mnt "$STAGE"/tmp "$STAGE"/root "$STAGE/lib/modules/$REL"
cp "$BB" "$STAGE/bin/busybox"
# Install applet links using the host-side list from the BusyBox build.
while read -r link; do
	mkdir -p "$STAGE/$(dirname "$link")"
	ln -sf /bin/busybox "$STAGE/$link"
done < "$ROOT/build/busybox/busybox.links"
cp "$ROOT/initramfs/rdinit" "$STAGE/rdinit"
chmod 755 "$STAGE/rdinit"
mkdir -p "$STAGE/bin" && cp "$ROOT/initramfs/load-cameras" "$STAGE/bin/load-cameras" && chmod 755 "$STAGE/bin/load-cameras"
cp "$ROOT/build/backlight" "$STAGE/bin/backlight"
cp "$ROOT/build/camtest" "$STAGE/bin/camtest"
cp "$ROOT/build/ispload" "$STAGE/bin/ispload"
cp "$ROOT/initramfs/camview" "$STAGE/bin/camview" && chmod 755 "$STAGE/bin/camview"
# CAN tools (tools/zcan, `make arm`), can-utils and tinyalsa (static builds in build/tools), the bus DBC and the
# simulator's parameter database (zcan-sim /usr/share/zcan/zombie-2.42A.json).
make -s -C "$ROOT/tools/zcan" arm
cp "$ROOT/build/zcan-arm/zcan" "$ROOT/build/zcan-arm/zcan-sim" "$STAGE/bin/"
cp "$ROOT/initramfs/can-up" "$STAGE/bin/can-up" && chmod 755 "$STAGE/bin/can-up"
cp "$ROOT/initramfs/usb-mode" "$STAGE/bin/usb-mode" && chmod 755 "$STAGE/bin/usb-mode"
cp "$ROOT/initramfs/stock-up" "$STAGE/bin/stock-up" && chmod 755 "$STAGE/bin/stock-up"
# Bluetooth (tools/build_bt.sh): Realtek loader, firmware, test tool, bt-up.
cp "$ROOT/build/bt/rtk_hciattach" "$ROOT/build/bt/hcitool-min" "$STAGE/bin/"
mkdir -p "$STAGE/lib/firmware/rtlbt"
cp "$ROOT"/build/bt/rtlbt/* "$STAGE/lib/firmware/rtlbt/"
cp "$ROOT/initramfs/bt-up" "$STAGE/bin/bt-up" && chmod 755 "$STAGE/bin/bt-up"
cp "$ROOT/initramfs/facia-up" "$STAGE/bin/facia-up" && chmod 755 "$STAGE/bin/facia-up"
cp "$ROOT/initramfs/bootmark" "$STAGE/bin/bootmark" && chmod 755 "$STAGE/bin/bootmark"
cp "$ROOT/initramfs/udhcpc-script" "$STAGE/bin/udhcpc-script" && chmod 755 "$STAGE/bin/udhcpc-script"
cp "$ROOT/initramfs/remote-shell" "$STAGE/bin/remote-shell" && chmod 755 "$STAGE/bin/remote-shell"
cp "$ROOT/initramfs/media-up" "$STAGE/bin/media-up" && chmod 755 "$STAGE/bin/media-up"
# bootlogo-write: replace U-Boot's power-on logo (flash), e.g. with the brand pack's
# /mnt/sd/brand/bootlogo.jpg (docs/branding.md).
cp "$ROOT/initramfs/bootlogo-write" "$STAGE/bin/bootlogo-write" && chmod 755 "$STAGE/bin/bootlogo-write"
rm -f "$STAGE"/share/bootlogo-*.jpg
# disp-layers: list display layers, or switch one off (facia-up clears facia-aa's video with it).
"$ROOT/build/userland/host/bin/arm-buildroot-linux-gnueabihf-gcc" -O2 -Wall -static -I"$ROOT/tools/aa" \
	-o "$ROOT/build/disp-layers" "$ROOT/tools/aa/disp-layers.c"
cp "$ROOT/build/disp-layers" "$STAGE/bin/disp-layers"
# facia-rear: the reversing camera, full screen while CAN says reverse (facia-up starts it).
"$ROOT/build/userland/host/bin/arm-buildroot-linux-gnueabihf-gcc" -O2 -Wall -static -I"$ROOT/tools/aa" \
	-o "$ROOT/build/facia-rear" "$ROOT/tools/board/facia-rear.c"
cp "$ROOT/build/facia-rear" "$STAGE/bin/facia-rear"
# The dashboard app (app/, `make arm`): run facia-dash on the board.
make -s -C "$ROOT/app" arm
cp "$ROOT/build/app-arm/facia-dash" "$STAGE/bin/facia-dash"
for t in slcand candump cansend tinyplay tinymix tinypcminfo; do cp "$ROOT/build/tools/$t" "$STAGE/bin/"; done
mkdir -p "$STAGE/usr/share/zcan"
cp "$ROOT/docs/can/dbc/ev.dbc" "$ROOT/tools/zcan/test/zombie-2.42A.json" "$STAGE/usr/share/zcan/"
cp "$ROOT/initramfs/modules-load" "$STAGE/etc/modules-load"
while read -r m; do
	mkdir -p "$STAGE/lib/modules/$REL/$(dirname "$m")"
	cp "$K/$m" "$STAGE/lib/modules/$REL/$m"
	"${CROSS_COMPILE:-arm-linux-}strip" --strip-debug "$STAGE/lib/modules/$REL/$m"
done < "$ROOT/initramfs/modules-load"

# Modules staged but not loaded at boot (load by hand while testing): initramfs/modules-extra.
# "stock/NAME.ko" comes from the vendor rootfs, "ext/NAME.ko" from build/ext-modules
# (out-of-tree drivers, e.g. tools/build_rtl8733bs.sh); anything else from our kernel build.
STOCK="$ROOT/firmware/f900can-extract/rootfs/lib/modules/$REL"
mkdir -p "$STAGE/lib/modules/extra"
grep -v '^#' "$ROOT/initramfs/modules-extra" | while read -r m; do
	[ -n "$m" ] || continue
	case "$m" in
	stock/*)	# optional: only stock-up (running the stock programs, for testing) loads these
		src="$STOCK/${m#stock/}"
		[ -f "$src" ] || { echo "note: $m not found (from the unit's stock firmware; only stock-up uses it): skipped"; continue; } ;;
	ext/*) src="$ROOT/build/ext-modules/${m#ext/}" ;;
	*) src="$K/$m" ;;
	esac
	cp "$src" "$STAGE/lib/modules/extra/$(basename "$m")"
	"${CROSS_COMPILE:-arm-linux-}strip" --strip-debug "$STAGE/lib/modules/extra/$(basename "$m")"
done

# Our own GPADC module (kernel/gpadc: supply voltage on the ADC pad), loaded by facia-up when car.conf
# has a vin_ratio.
make -s -C "$ROOT/tools/third_party/TinyVision/kernel/linux-4.9" O="$K" ARCH=arm CROSS_COMPILE=arm-linux- \
	LOCALVERSION= M="$ROOT/kernel/gpadc" modules 2>&1 | grep -v "exported twice" || true
cp "$ROOT/kernel/gpadc/gpadc.ko" "$STAGE/lib/modules/extra/gpadc.ko"
arm-linux-strip --strip-debug "$STAGE/lib/modules/extra/gpadc.ko"

# Kept out of the boot image, which U-Boot reads whole from the card before Linux starts: the Wi-Fi
# driver (3.3 MB, loaded by facia-up after it mounts the userland) and developer tools nothing at boot
# uses. They go to build/late-stage, which tools/build_userland.sh puts in the userland image at
# /opt/facia (on the board: /facia/opt/facia/bin on PATH, /facia/opt/facia/modules). Build this before the userland.
LATE="$ROOT/build/late-stage"
rm -rf "$LATE" && mkdir -p "$LATE/bin" "$LATE/modules"
for t in backlight camtest ispload camview zcan-sim candump cansend tinyplay tinymix tinypcminfo stock-up; do
	mv "$STAGE/bin/$t" "$LATE/bin/"
done
mv "$STAGE/lib/modules/extra/8733bs.ko" "$LATE/modules/"

# Build the archive with the kernel's gen_init_cpio (no root or host cpio needed). Everything is
# owned by root; /dev/console must exist before rdinit runs, the rest of /dev comes from devtmpfs.
python3 - "$STAGE" > "$ROOT/build/initramfs.list" <<'PY'
import os, stat, sys
top = sys.argv[1]
print("nod /dev/console 0600 0 0 c 5 1")
for d, dirs, files in sorted(os.walk(top)):
    dirs.sort()
    rel = "/" + os.path.relpath(d, top) if d != top else None
    if rel:
        print(f"dir {rel} 0755 0 0")
    for f in sorted(files) + [x for x in dirs if os.path.islink(os.path.join(d, x))]:
        path = os.path.join(d, f)
        r = "/" + os.path.relpath(path, top)
        if os.path.islink(path):
            print(f"slink {r} {os.readlink(path)} 0777 0 0")
        else:
            mode = stat.S_IMODE(os.stat(path).st_mode)
            print(f"file {r} {path} {mode:o} 0 0")
PY
"$K/usr/gen_init_cpio" "$ROOT/build/initramfs.list" > "$ROOT/build/initramfs.cpio"
gzip -9 -n -c "$ROOT/build/initramfs.cpio" > "$ROOT/build/initramfs.cpio.gz"

python3 "$ROOT/tools/mkbootimg_f900.py" "$K/arch/arm/boot/zImage" "$ROOT/build/test-boot.img" \
	"$ROOT/build/initramfs.cpio.gz"
