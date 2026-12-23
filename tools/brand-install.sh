#!/bin/sh
# brand-install.sh PACK [CAR.conf]: put a brand pack on the board's card as /mnt/sd/brand, over the
# network (tools/board.py; BOARD=address). With CAR.conf, its settings are added to the card's
# /mnt/sd/car.conf, replacing the same keys there and keeping the rest. Restart facia-dash (and
# facia-up aa / bt) or reboot to see it. The boot logo is a separate, deliberate step:
#   python3 tools/board.py run 'bootlogo-write'      (writes /mnt/sd/brand/bootlogo.jpg to flash)
# Example: tools/brand-install.sh assets/brand/mybrand assets/brand/mybrand/car.conf
set -e
PACK=$1; CARF=$2
[ -f "$PACK/brand.conf" ] || { echo "usage: brand-install.sh PACK [CAR.conf] (PACK holds brand.conf)"; exit 1; }
B="python3 $(dirname "$0")/board.py"
$B run 'mkdir -p /mnt/sd/brand' >/dev/null
for f in brand.conf logo.png bootlogo.jpg; do
	[ -f "$PACK/$f" ] && $B push "$PACK/$f" "/mnt/sd/brand/$f" >/dev/null && echo "brand/$f"
done
if [ -n "$CARF" ]; then
	$B push "$CARF" /tmp/car-add.conf >/dev/null
	# drop the card's lines for keys the new file sets, then append the new file's settings
	$B run 'touch /mnt/sd/car.conf; keys=$(sed -n "s/^[[:space:]]*\([a-z_0-9]*\)[[:space:]]*=.*/\1/p" /tmp/car-add.conf | tr "\n" "|"); grep -v -E "^[[:space:]]*(${keys%|})[[:space:]]*=" /mnt/sd/car.conf > /tmp/car.new; grep -v "^#" /tmp/car-add.conf | grep . >> /tmp/car.new; mv /tmp/car.new /mnt/sd/car.conf; rm /tmp/car-add.conf' >/dev/null
	echo "car.conf: settings from $CARF"
fi
$B run sync >/dev/null
