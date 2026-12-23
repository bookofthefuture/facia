# isptest.sh VARIANT|default: fresh camera modules, AE preview, load the block at ~4 s, print stats
cd /; killall camtest 2>/dev/null; sleep 1
rmmod physdump 2>/dev/null; rmmod vin_v4l2; rmmod p1_mipi; rmmod vin_io; load-cameras >/dev/null 2>&1
(/mnt/sd/bin/camtest -a -s -d /dev/video0 -w 1280 -h 720 -n ${N:-300} -o /tmp/isp.nv12 > /tmp/ae.log 2>&1 &)
sleep 4
if [ "$1" != default ]; then insmod /mnt/sd/bin/physdump.ko; /mnt/sd/bin/ispload -l /proc/physdump /mnt/sd/isp-$1.bin; fi
sleep 8; echo "== $1"; grep mean /tmp/ae.log | tail -3
