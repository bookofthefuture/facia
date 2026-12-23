#!/bin/sh
# Build the Facia userland (buildroot/facia_userland_defconfig) with Buildroot 2026.02.3 LTS.
# Output: build/userland/images/rootfs.squashfs (copy to the SD card as /mnt/sd/userland.squashfs;
# initramfs/facia-up mounts and runs it). First build takes a while (it builds its toolchain).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
V=2026.02.3
SHA=5a59e7501b0b4ec52c41f4bfa79412320e0b37eae5f719605a258e8d0c6fc7fb
DL="$ROOT/tools/third_party/src/buildroot-dl"
BR="$ROOT/build/buildroot/buildroot-$V"
O="$ROOT/build/userland"
DEFCONFIG="$ROOT/buildroot/facia_userland_defconfig"
OV="$ROOT/build/userland-overlay"
# Local music is off by default: no MiniDLNA (and so no ffmpeg) and no facia-music, in a separate
# Buildroot tree since the package set differs. FACIA_MUSIC=1 in build.conf (or the environment)
# turns it on (docs/music.md).
[ -f "$ROOT/build.conf" ] && [ -z "$FACIA_MUSIC" ] && . "$ROOT/build.conf"
MUSIC=${FACIA_MUSIC:-0}
if [ "$MUSIC" = 0 ]; then
	O="$ROOT/build/userland-nomusic"
	OV="$ROOT/build/userland-nomusic-overlay"
	mkdir -p "$O"
	grep -v '^BR2_PACKAGE_MINIDLNA=' "$ROOT/buildroot/facia_userland_defconfig" |
		sed "s|/\.\./userland-overlay|/../userland-nomusic-overlay|" > "$O/facia_userland_defconfig"
	DEFCONFIG="$O/facia_userland_defconfig"
fi
mkdir -p "$DL" "$ROOT/build/buildroot"
[ -f "$DL/buildroot-$V.tar.xz" ] || curl -sSfL -o "$DL/buildroot-$V.tar.xz" "https://buildroot.org/downloads/buildroot-$V.tar.xz"
echo "$SHA  $DL/buildroot-$V.tar.xz" | sha256sum -c --quiet
[ -d "$BR" ] || tar -xJf "$DL/buildroot-$V.tar.xz" -C "$ROOT/build/buildroot"
# Buildroot refuses a PATH with spaces (WSL adds the Windows folders): drop those entries.
PATH=$(printf '%s' "$PATH" | tr ':' '\n' | grep -v '[[:space:]]' | grep -v '^/mnt/' | paste -sd: -)
export PATH
# Downloads shared across rebuilds.
export BR2_DL_DIR="$ROOT/tools/third_party/src/buildroot-pkgs"
make -C "$BR" O="$O" BR2_EXTERNAL="$ROOT/buildroot/external" BR2_DEFCONFIG="$DEFCONFIG" defconfig >/dev/null
make -C "$BR" O="$O" "$@"

# Our programs, built with Buildroot's toolchain against its libraries, go into the generated
# overlay; a second make folds them into the image.
# The programs were renamed gt-* -> facia-* and /opt/gt -> /opt/facia (2026-12-23). Buildroot's
# target tree keeps whatever an earlier overlay put there, so clear the old names from both.
old_names=$(ls -d "$OV"/usr/bin/gt-* "$OV/opt/gt" "$O"/target/usr/bin/gt-* "$O/target/opt/gt" 2>/dev/null || true)
rm -rf $old_names
CC="$O/host/bin/arm-buildroot-linux-gnueabihf-gcc"
CXX="$O/host/bin/arm-buildroot-linux-gnueabihf-g++"
PKGCONF="$O/host/bin/pkg-config"
SYSROOT="$O/staging"
AA="$ROOT/tools/aa"
CEDAR_CFLAGS="-I$SYSROOT/usr/include/cedarc"
CEDAR_LIBS="-lvdecoder -lMemAdapter -lcdc_base -lVE -lvideoengine -ldl -lpthread"
mkdir -p "$OV/usr/bin" "$O/facia-obj"
changed=0
# install_new NAME: move NAME.new over NAME if it differs
install_new() {
	if ! cmp -s "$OV/usr/bin/$1.new" "$OV/usr/bin/$1"; then
		mv "$OV/usr/bin/$1.new" "$OV/usr/bin/$1"
		changed=1
	else
		rm -f "$OV/usr/bin/$1.new"
	fi
}
$CC -O2 -Wall -o "$OV/usr/bin/facia-aawd.new" "$ROOT/tools/aawd/facia-aawd.c" $($PKGCONF --cflags --libs dbus-1)
install_new facia-aawd
# Android Auto: the Cedar video module, its test player, and the client.
$CC -O2 -Wall -c -I"$AA" $CEDAR_CFLAGS -o "$O/facia-obj/cedar_video.o" "$AA/cedar_video.c"
# ve_lock: facia-aa and facia-cam share the video engine through a file lock (see the file); -rdynamic so
# the Cedar libraries find its GetVeOpsS before libVE's.
$CC -O2 -Wall -c -I"$AA" -o "$O/facia-obj/ve_lock.o" "$AA/ve_lock.c"
$CC -O2 -Wall -I"$AA" -o "$OV/usr/bin/cedar-play.new" "$AA/cedar-play.c" "$O/facia-obj/cedar_video.o" "$O/facia-obj/ve_lock.o" -rdynamic $CEDAR_LIBS
install_new cedar-play
$CXX -O2 -std=c++20 -Wall -Wno-deprecated-declarations -DBOOST_ALL_DYN_LINK -I"$AA" \
	-o "$OV/usr/bin/facia-aa.new" "$AA/facia-aa.cpp" "$O/facia-obj/cedar_video.o" "$O/facia-obj/ve_lock.o" -rdynamic -ldl \
	-laasdk -laap_protobuf $($PKGCONF --cflags --libs protobuf) -lboost_log -lboost_system -lboost_thread \
	-lssl -lcrypto -lusb-1.0 -lasound $CEDAR_LIBS
install_new facia-aa
# Dashcam recorder.
$CC -O2 -Wall -I"$ROOT/tools/cam" $CEDAR_CFLAGS -o "$OV/usr/bin/facia-cam.new" "$ROOT/tools/cam/facia-cam.c" "$O/facia-obj/ve_lock.o" -rdynamic \
	-lvencoder -lvenc_codec -lvenc_base -lMemAdapter -lcdc_base -lVE -lvideoengine -ldl -lpthread -lm
install_new facia-cam
# Hands-free calls (Bluetooth HFP, hands-free side).
$CC -O2 -Wall -o "$OV/usr/bin/facia-hfp.new" "$ROOT/tools/hfp/facia-hfp.c" \
	$($PKGCONF --cflags --libs dbus-1 bluez alsa) -lpthread -lm
install_new facia-hfp
# Music player for facia-dash's Music screen: ffmpeg decodes, MiniDLNA's database is the library.
if [ "$MUSIC" = 1 ]; then
	$CC -O2 -Wall -o "$OV/usr/bin/facia-music.new" "$ROOT/tools/music/facia-music.c" \
		$($PKGCONF --cflags --libs libavformat libavcodec libavutil libswresample sqlite3 libturbojpeg) -lpthread
	install_new facia-music
fi
# GPS: finds the receiver on a USB serial port and publishes its fix for facia-cam, facia-dash and facia-aa.
$CC -O2 -Wall -o "$OV/usr/bin/facia-gps.new" "$ROOT/tools/gps/facia-gps.c"
install_new facia-gps
# Files kept out of the boot image (tools/build_test_bootimg.sh stages them in build/late-stage; run it
# first): the Wi-Fi driver and developer tools, at /opt/facia.
LATE="$ROOT/build/late-stage"
if [ -d "$LATE" ] && ! diff -rq "$LATE" "$OV/opt/facia" >/dev/null 2>&1; then
	rm -rf "$OV/opt/facia" && mkdir -p "$OV/opt" && cp -a "$LATE" "$OV/opt/facia"
	changed=1
fi
[ -f "$OV/opt/facia/modules/8733bs.ko" ] || echo "warning: no Wi-Fi driver in the userland (run tools/build_test_bootimg.sh first)" >&2
[ -n "$old_names" ] && changed=1
if [ $changed = 1 ]; then
	make -C "$BR" O="$O"
fi
ls -l "$O/images/"
