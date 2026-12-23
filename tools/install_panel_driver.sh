#!/bin/sh
# Install our sh070_gh7702 panel driver (kernel/panel/) into the TinyVision linux-4.9 tree and register it.
# Safe to run repeatedly: files are re-copied, registration lines are only added once.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DISP=$ROOT/tools/third_party/TinyVision/kernel/linux-4.9/drivers/video/fbdev/sunxi/disp2/disp
LCD=$DISP/lcd

cp "$ROOT"/kernel/panel/sh070_gh7702.c "$ROOT"/kernel/panel/sh070_gh7702.h \
   "$ROOT"/kernel/panel/sh070_gh7702_init_table.inc "$LCD/"

grep -q LCD_SUPPORT_SH070_GH7702 "$DISP/Makefile" || \
	sed -i '/CONFIG_LCD_SUPPORT_HE0801A068/a disp-$(CONFIG_LCD_SUPPORT_SH070_GH7702) += lcd/sh070_gh7702.o' "$DISP/Makefile"

grep -q LCD_SUPPORT_SH070_GH7702 "$LCD/Kconfig" || \
	sed -i '0,/^config LCD_SUPPORT_HE0801A068/s//config LCD_SUPPORT_SH070_GH7702\n\tbool "LCD support sh070_gh7702 panel (F900CAN)"\n\tdefault n\n\t---help---\n\t\t7" 1024x600 MIPI-DSI panel on the F900CAN head unit.\n\nconfig LCD_SUPPORT_HE0801A068/' "$LCD/Kconfig"

grep -q sh070_gh7702_panel "$LCD/panels.h" || \
	sed -i '/extern struct __lcd_panel he0801a068_panel;/a extern struct __lcd_panel sh070_gh7702_panel;' "$LCD/panels.h"

grep -q sh070_gh7702_panel "$LCD/panels.c" || \
	sed -i '0,/#ifdef CONFIG_LCD_SUPPORT_HE0801A068/s//#ifdef CONFIG_LCD_SUPPORT_SH070_GH7702\n\t\&sh070_gh7702_panel,\n#endif\n#ifdef CONFIG_LCD_SUPPORT_HE0801A068/' "$LCD/panels.c"

grep -n SH070 "$DISP/Makefile" "$LCD/Kconfig" "$LCD/panels.c" "$LCD/panels.h" | sed "s|$DISP/||"

# Camera sensor drivers (kernel/camera/): the F900CAN rear road-facing "p1" camera.
SENS=$ROOT/tools/third_party/TinyVision/kernel/linux-4.9/drivers/media/platform/sunxi-vin/modules/sensor
cp "$ROOT"/kernel/camera/p1_mipi.c "$ROOT"/kernel/camera/p1_mipi_regs.inc "$SENS/"
grep -q SENSOR_P1_MIPI "$SENS/Makefile" || \
	sed -i '/CONFIG_SENSOR_GC2053_MIPI/a obj-$(CONFIG_SENSOR_P1_MIPI)\t\t\t+= p1_mipi.o' "$SENS/Makefile"
grep -q SENSOR_P1_MIPI "$SENS/Kconfig" || \
	sed -i '0,/^config SENSOR_GC2053_MIPI/s//config SENSOR_P1_MIPI\n\ttristate "F900CAN road camera p1 (gt-display)"\n\tdefault n\n\nconfig SENSOR_GC2053_MIPI/' "$SENS/Kconfig"

# Kernel patches (kernel/patches/*.patch), applied once each.
KSRC=$ROOT/tools/third_party/TinyVision/kernel/linux-4.9
for p in "$ROOT"/kernel/patches/*.patch; do
	if patch -d "$KSRC" -p1 -R --dry-run -s -f < "$p" >/dev/null 2>&1; then
		echo "already applied: $(basename "$p")"
	else
		patch -d "$KSRC" -p1 -N -s < "$p" && echo "applied: $(basename "$p")"
	fi
done
