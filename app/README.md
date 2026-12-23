# facia-dash: the dashboard app

LVGL 9.2 on the framebuffer, with the CAN layer from [`tools/zcan`](../tools/zcan). A static ARM binary of about 1.3 MB.

| Tab | Shows | From |
|---|---|---|
| Drive | SOC, power, pack voltage, current, VCU mode, cell min/max, battery and heater temperatures | DBC signals (`docs/can/dbc/ev.dbc`) |
| Battery | every cell, coloured by distance from the average (blue low, red high), module temperatures | BMW PHEV cell module frames 0x100-0x18F |
| VCU | ZombieVerter parameters by category, and live values; tap a parameter to change it, then **Save to flash** | SDO, using the device's own parameter list (cached, so edge builds work) |
| Bus | every ID on the bus: name, data, rate, count | all frames |

A value that has not arrived for 2 s shows as `--`. The status at the top right shows the bus and the VCU link.

## Running

```
facia-dash [-i IFACE] [-n NODE] [-d FILE.dbc]...      # defaults: $ZCAN_IF or can0, node 3, /usr/share/zcan/ev.dbc
```

On the board: `can-up` (UCAN), or `can-up sim` and `facia-dash -i vcan0` to try it with the simulator.
The touch screen is found by name (Goodix). SDO runs in a worker thread, so the screen never waits on the bus.

## Building and testing on a PC

```
make            # host build: build/app-host/facia-dash (headless only)
make arm        # build/app-arm/facia-dash
make shots      # screenshots of each tab into build/app-shots/ (needs zcan-sim on vcan0)
```

Headless mode renders without a screen and can script taps, for testing the touch flows:

```
facia-dash --headless -i vcan0 --tab 2 --tap 138,184@1000 --tap 500,141@2000 --at 3000 --shot edit.ppm
```

LVGL is cloned into `tools/third_party/src/lvgl` (tag v9.2.2); `lv_conf.h` is here.
