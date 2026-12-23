#!/bin/sh
# zcan end-to-end test against zcan-sim on a virtual CAN interface.
#   test/run.sh [IFACE]     (default vcan0; must exist: ip link add dev vcan0 type vcan; ip link set vcan0 up)
# Works on the PC (from tools/zcan) and on the board (ZCAN=/mnt/sd/zcan/zcan SIM=/mnt/sd/zcan/zcan-sim
# DB=/mnt/sd/zcan/zombie-2.42A.json DBC=/mnt/sd/zcan/ev.dbc sh run.sh).
IF=${1:-vcan0}
HERE=$(cd "$(dirname "$0")" && pwd)
ZCAN=${ZCAN:-$HERE/../zcan}
SIM=${SIM:-$HERE/../zcan-sim}
DB=${DB:-$HERE/zombie-2.42A.json}
DBC=${DBC:-$HERE/../../../docs/can/dbc/ev.dbc}
export ZCAN_IF=$IF ZCAN_CACHE=${TMPDIR:-/tmp}/zcan-test-cache.$$
fail=0
pass=0

check() {	# check NAME EXPECTED-SUBSTRING COMMAND...
	name=$1; want=$2; shift 2
	out=$("$@" 2>&1)
	case "$out" in
	*"$want"*) pass=$((pass + 1)); echo "ok   $name" ;;
	*) fail=$((fail + 1)); echo "FAIL $name: wanted '$want', got:"; echo "$out" | sed 's/^/     /' | head -8 ;;
	esac
}

rm -rf "$ZCAN_CACHE"
"$SIM" -i "$IF" "$DB" >/dev/null 2>&1 &
simpid=$!
sleep 1

check "scan finds node 3"            "node   3: openinverter device"     "$ZCAN" scan
check "info downloads database"      "135 parameters, 109 values"        "$ZCAN" info
[ -n "$(ls "$ZCAN_CACHE"/node3-*.json 2>/dev/null)" ] && { pass=$((pass + 1)); echo "ok   database cached"; } ||
	{ fail=$((fail + 1)); echo "FAIL database not cached in $ZCAN_CACHE"; }
check "get enum value"               "Heater = None (0)"                 "$ZCAN" get Heater
check "get case-insensitive"         "opmode = Off (0)"                  "$ZCAN" get OPMODE
check "set by enum label"            "Heater = OutlanderCan (4)"         "$ZCAN" set Heater outlandercan
check "value persists"               "Heater = OutlanderCan (4)"         "$ZCAN" get Heater
check "set number"                   "BMS_VmaxLimit = 4.25 V"            "$ZCAN" set BMS_VmaxLimit 4.25
check "rounding to 1/32 is reported" "the device holds 4.15625"          "$ZCAN" set BMS_VmaxLimit 4.15
check "fixed point read back"        "BMS_VmaxLimit = 4.15625 V"         "$ZCAN" get BMS_VmaxLimit
check "client range check"           "outside 0..10"                     "$ZCAN" set BMS_VmaxLimit 11
check "bad enum label"               "is not a number or one of its options" "$ZCAN" set Heater Banana
check "unknown name"                 "no such parameter"                 "$ZCAN" get NoSuchThing
check "save command"                 "saved parameters to flash"         "$ZCAN" save
check "list category"                "Control          Disable (0)"      "$ZCAN" list "Heater Module"
check "set live value (warns)"       "opmode = Run (1)"                  "$ZCAN" set opmode Run
check "dump decodes VCU state"       "OpMode                   1 (Run)"  timeout -s INT 1 "$ZCAN" dump -d "$DBC" 3A1
check "dump decodes BMS SOC"         "SOC                      78 %"     timeout -s INT 1 "$ZCAN" dump -d "$DBC" 355
check "dump decodes signed current"  "PackCurrent              -0.4 A"   timeout -s INT 1 "$ZCAN" dump -d "$DBC" 356
check "dump decodes cell modules"    "CSC module 1 cells 1-3"            timeout -s INT 1 "$ZCAN" dump -c 120
check "dump DLC-4 frame"             "AhUsed                   8 Ah"     timeout -s INT 1 "$ZCAN" dump -d "$DBC" 379
( sleep 0.3; "$ZCAN" send 700#1234FED050000000; "$ZCAN" send 18EFF113#BEEF ) &
check "Motorola + extended decode"   "BE16                     4660"     timeout -s INT 1 "$ZCAN" dump -d "$HERE/motorola.dbc" 700
( sleep 0.3; "$ZCAN" send 700#1234FED050000000 ) &
check "Motorola signed 12-bit"       "BE12                     -9.5 V"     timeout -s INT 1 "$ZCAN" dump -d "$HERE/motorola.dbc" 700
( sleep 0.3; "$ZCAN" send 700#1234FED050000000 ) &
check "Intel nibble"                 "LE4                      5"        timeout -s INT 1 "$ZCAN" dump -d "$HERE/motorola.dbc" 700
( sleep 0.3; "$ZCAN" send 18EFF113#BEEF ) &
check "extended ID frame"            "Word                     61374"    timeout -s INT 1 "$ZCAN" dump -d "$HERE/motorola.dbc" 18EFF113
check "errors (empty log)"           "error log empty"                   "$ZCAN" errors
check "wrong node times out"         "no reply from node 5"              "$ZCAN" -n 5 get Heater

kill $simpid 2>/dev/null
check "no device: clear message"     "no reply from node 3"              "$ZCAN" info
rm -rf "$ZCAN_CACHE"
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
