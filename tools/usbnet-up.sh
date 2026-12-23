#!/bin/sh
# Attach the board's USB gadget (1d6b:0104, "gt-display") to WSL and bring up the Ethernet link.
#   tools/usbnet-up.sh          then: tools/board.py run 'uname -a', tools/board.py push FILE /mnt/sd/FILE
# First time only, in an administrator PowerShell on Windows:  usbipd bind --hardware-id 1d6b:0104
# The board side is usb-mode (device mode is the default). Board 192.168.7.2, PC 192.168.7.1.
set -e
HWID=1d6b:0104
HOSTMAC=02:47:54:00:00:01

# Attach unless usbipd already has it attached (after a replug an old interface can linger while
# the device sits unattached).
if ! usbipd.exe list 2>/dev/null | grep -i "$HWID" | grep -q Attached; then
	echo "attaching $HWID to WSL (usbipd)..."
	usbipd.exe attach --wsl --hardware-id $HWID >/dev/null 2>&1
	for i in $(seq 1 20); do
		usbipd.exe list 2>/dev/null | grep -i "$HWID" | grep -q Attached && break
		sleep 1
	done
	sleep 2	# the interface appears a moment after
fi
# The live interface: the newest one with the board's MAC (a stale one can linger, still "up").
IF=
for i in $(seq 1 20); do
	IF=$(ip -o link | grep -i "$HOSTMAC" | awk -F': ' '{print $1, $2}' | sort -n | tail -1 | awk '{print $2}' | cut -d@ -f1)
	[ -n "$IF" ] && break
	sleep 1
done
for n in $(ip -o link | grep -i "$HOSTMAC" | awk -F': ' '{print $2}' | cut -d@ -f1); do
	[ "$n" != "$IF" ] && sudo ip addr flush dev "$n" 2>/dev/null
done
if [ -z "$IF" ]; then
	echo "no board network interface. Is the board on, in device mode (usb-mode), and bound in usbipd?" >&2
	echo "  usbipd.exe list   (look for 1d6b:0104)" >&2
	exit 1
fi
ip -4 addr show dev "$IF" | grep -q 192.168.7.1 || sudo ip addr add 192.168.7.1/24 dev "$IF"
sudo ip link set "$IF" up
echo "board link: $IF"
ping -c 1 -W 2 192.168.7.2 >/dev/null && echo "board answers at 192.168.7.2" || echo "board not answering yet"
echo "shell: python3 tools/board.py run 'CMD'   files: tools/board.py push|pull"
