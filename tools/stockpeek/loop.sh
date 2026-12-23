# stockpeek logger: runs from the SD card beside the stock firmware.
B=/sd/peek/busybox
L=/sd/peek/log.txt
n=0
echo "stockpeek start" > $L
while [ $n -lt 30 ]; do
	{
		echo "=== $n uptime $($B cat /p/uptime)"
		for f in /dbg/asoc/*/*/codec_reg; do echo "# $f"; $B cat "$f"; done
		for f in /dbg/regmap/*2030000*/registers; do echo "# $f"; $B cat "$f"; done
		for p in PC11 PD20; do
			echo $p > /dbg/sunxi_pinctrl/sunxi_pin
			$B cat /dbg/sunxi_pinctrl/function /dbg/sunxi_pinctrl/data
		done
		echo "# pcm"; $B cat /p/asound/card0/pcm0p/sub0/status /p/asound/card0/pcm0p/sub0/hw_params 2>&1
		echo "# mods"; $B cat /p/modules
	} >> $L 2>&1
	$B sync
	n=$((n+1))
	$B sleep 4
done
echo "stockpeek done" >> $L
# after two minutes of logging, make the next boot ours again (boot-gt.img), so a power cycle
# is all it takes to come back
if [ -f /sd/boot-gt.img ]; then
	$B cp /sd/boot-gt.img /sd/boot.img && $B sync && echo "boot.img restored to boot-gt.img" >> $L
fi
$B sync
