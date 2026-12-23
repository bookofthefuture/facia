#!/bin/sh
# Run on the board (as root, outside the /facia chroot) with regpeek.ko and a WAV in /facia/tmp.
# Dumps every codec register and the audio clocks while idle and in the middle of playback.
#   sh audio-dump.sh [/tmp/beep2.wav]   (path inside the /facia chroot)
WAV=${1:-/tmp/beep2.wav}
lsmod | grep -q regpeek || insmod /tmp/regpeek.ko || exit 1
echo "== idle"; cat /proc/regpeek_all
chroot /facia aplay -q -D default "$WAV" &
sleep 0.4
echo "== playing"; cat /proc/regpeek_all
wait
