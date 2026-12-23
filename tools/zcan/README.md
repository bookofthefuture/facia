# zcan: CAN tools for Facia

Command-line tools for the EV's CAN bus, written in C as static binaries that run on the display (ARM) and on a PC.
They are the protocol layer for the display app. Protocol notes are in [`docs/can/README.md`](../../docs/can/README.md).

- **`zcan`**: openinverter/ZombieVerter parameters over SDO, and a bus dump with DBC decoding.
- **`zcan-sim`**: a simulated ZombieVerter (SDO, parameter database from v2.42A) plus the example bus's traffic (BMS,
  VCU state, ISA shunt, Outlander heater, cell modules), for testing without the car.

## zcan

```
zcan [-i IFACE] [-n NODE] COMMAND
  scan                         find openinverter nodes (1-127)
  info                         serial, parameter-set checksum, entry counts, version
  list [-a|-v] [CATEGORY]      parameters with live values (-v live values, -a both)
  get NAME...                  e.g. zcan get opmode udc
  set NAME VALUE               VALUE may be an enum label: zcan set Heater OutlanderCan
  save                         save parameters to flash (set alone does not survive a reset)
  watch [-t MS] NAME...        poll values
  errors                       the device's error log
  json | refresh               print / re-download the parameter database
  dump [-d F.dbc]... [-c] [-r] [ID...]   decoded bus monitor; -c decodes BMW PHEV cell module frames
  send ID#HEXDATA              send a frame (cansend syntax)
```

- Defaults: interface `$ZCAN_IF` or `can0`; node `$ZCAN_NODE` or `3` (the ZombieVerter).
- **Edge builds:** names, units, ranges and enum options all come from the device's own parameter database
  (SDO 0x5001), never from this code. The database is cached in `$ZCAN_CACHE` (default `~/.cache/zcan`),
  keyed by node and parameter-set checksum, so new firmware is picked up automatically. Values are read and
  written by unique ID, which stays fixed when parameters are added or removed.
- Values are fixed point in steps of 1/32. `set` says when a value is rounded (e.g. 4.15 → 4.15625).
- The example bus (the one Facia was developed on) is described in [`docs/can/dbc/ev.dbc`](../../docs/can/dbc/ev.dbc).

## Building and testing

```
make            # host build
make arm        # static ARM build into build/zcan-arm/
make test       # end-to-end test against zcan-sim on vcan0
```

The PC needs a virtual CAN interface: `sudo modprobe vcan; sudo ip link add dev vcan0 type vcan; sudo ip link set vcan0 up`.

On the board (until a kernel with `CONFIG_CAN_VCAN` is booted, load the module from the SD card):

```
insmod /mnt/sd/zcan/vcan.ko; ip link add dev vcan0 type vcan; ip link set vcan0 up
cd /mnt/sd/zcan; ZCAN=./zcan SIM=./zcan-sim DB=./zombie-2.42A.json DBC=./ev.dbc sh ./run.sh
```

With the real adapter (FYSETC UCAN, SLCAN firmware):

```
slcand -o -s6 -t hw -S 3000000 /dev/ttyACM0 can0; ip link set can0 up
zcan info
```

## Not yet tested on real hardware

- The ZombieVerter streams the JSON from its main loop. If segments are requested faster than it prints, it
  may end the transfer early. zcan retries the download up to 3 times if the JSON does not parse, but real
  timing over SLCAN is unknown.
- `scan` uses a 40 ms timeout per node, which may be too short over SLCAN.
- The DBC is written from source code and needs checking against a capture of the car.

Vendored: [cJSON](https://github.com/DaveGamble/cJSON) v1.7.18 (MIT, `vendor/`).
