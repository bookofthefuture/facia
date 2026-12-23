# Facia

Open firmware for cheap 7" Linux car displays (Allwinner V553), turning one into a wireless
Android Auto head unit and a dashboard for a DIY electric car's CAN bus.

It was built for an EV conversion running a [ZombieVerter](https://github.com/damienmaguire/Stm32-vcu)
VCU, but the CAN layer reads a DBC file and openinverter parameters, so it can be adapted to other
VCUs, ECUs and BMSs.

**Status:** working on the bench and in development for the road. Building and installing it is a
developer job for now: see below. Use it at your own risk; it's a hobby project, not a certified
automotive product.

## What it does

- **Wireless Android Auto**, through its own head unit (`tools/aa/facia-aa.cpp`, on
  [aasdk](https://github.com/opencardev/aasdk)) with hardware video decoding. Touch, phone calls
  over Bluetooth hands-free, sound to the board's output or any USB audio device, and the car's
  GPS as Android Auto's location.
- **Car dashboard** (`app/`, LVGL): charge, power, battery and VCU state from the CAN bus; a
  workshop view of every signal, VCU parameters (openinverter SDO), the raw bus and system status.
- **Dashcam**: loop recording from the road camera with GPS and accelerometer logs, keeping the
  footage around a hard knock (`tools/cam/`).
- **Reversing camera**, shown when reverse is selected.
- **Performance screen**: g-meter (self-calibrating, from the board's accelerometer and GPS),
  0-60 mph, 30-70 and quarter-mile timing.
- **Branding as a pack on the SD card**: name, logo, colours, Bluetooth name, boot logo. Facia is
  plain by default. See [`docs/branding.md`](docs/branding.md).
- **Local music** from a USB drive, mixed under Android Auto. Off in a default build: see
  [`docs/music.md`](docs/music.md).

## Hardware

Developed on an "F900CAN" 7" unit (Allwinner V553, 1024x600 MIPI panel, Goodix touch, RTL8733BS
Wi-Fi and Bluetooth, Techpoint camera decoder, SPI NOR flash). Other V553 units may differ in panel,
touch and pin-out: [`docs/final-board.md`](docs/final-board.md) and [`docs/recon.md`](docs/recon.md)
record how this one was worked out.

Plus:
- a USB hub on the display's USB port
- a USB-CAN adapter: slcan (tested: FYSETC UCAN on slcan firmware) or gs_usb
- optional: a USB GPS receiver (NMEA; serial-over-USB), a USB audio converter, a USB drive for music

Facia boots from the microSD card; the unit's flash is left as it was, so removing the card returns
it to the stock firmware. Writing the boot logo to flash is a separate, optional step.

## Building

On Linux (WSL works). Roughly:

1. The kernel: the YuzukiHD TinyVision SDK (Linux 4.9.191) with the patches in `kernel/patches`;
   see [`docs/kernel-build.md`](docs/kernel-build.md).
2. A few vendor kernel modules (accelerometer, audio mux, GPIO detection) are copied from your own
   unit's stock firmware into `firmware/f900can-extract/`: they aren't in this repository.
3. `make -C app arm` (the dashboard), `tools/build_test_bootimg.sh` (kernel and initramfs:
   `build/test-boot.img`), `tools/build_userland.sh` (Buildroot userland: Android Auto, Bluetooth,
   the dashcam: `build/userland-nomusic/images/rootfs.squashfs`).
4. On a FAT32 or exFAT microSD card: `boot.img` and `userland.squashfs`, plus your settings
   ([`docs/examples/car.conf`](docs/examples/car.conf) as `car.conf`) and, if you like, a brand pack.

`make -C app` also builds the dashboard for a PC (SDL), with a simulated bus, for working on screens.

### The Android Auto credential

Android Auto needs a head-unit TLS certificate and key. **None is included.** facia-aa reads one PEM
file holding both from the SD card, `/mnt/sd/aa/head_unit.pem` (or `$AASDK_CREDENTIAL`), and the
build strips the one embedded in aasdk's source. Supplying one is up to you.

## Layout

| Path | What |
|---|---|
| `app/` | facia-dash, the dashboard (C, LVGL 9) |
| `tools/aa/`, `tools/aawd/`, `tools/hfp/` | Android Auto, its Bluetooth set-up, hands-free calls |
| `tools/cam/`, `tools/board/` | dashcam, reversing camera, board tools |
| `tools/gps/` | GPS receiver daemon |
| `tools/zcan/` | CAN tools and the protocol layer: SDO, openinverter parameters, DBC decoding, a ZombieVerter simulator |
| `tools/music/` | the music player (built only with music on) |
| `initramfs/` | start-up: `facia-up` runs everything and restarts what stops |
| `buildroot/` | the userland's Buildroot configuration and packages |
| `kernel/` | kernel patches and small drivers |
| `docs/` | how the hardware was worked out, and how each part works |

## Adapting it to another car

- **CAN signals:** facia-dash decodes the bus with a DBC file (`-d FILE.dbc`; the example is
  [`docs/can/dbc/ev.dbc`](docs/can/dbc/ev.dbc): ZombieVerter, BMW PHEV BMS, Outlander heater, ISA
  shunt). The Drive screen's signals are named in `app/src/ui.c`.
- **VCU parameters:** openinverter SDO, in `tools/zcan/`. Other protocols would go alongside.
- **The car:** name, range, driver side, camera and GPS settings in `car.conf`.

## Licence

GPL-3.0: see [`LICENSE`](LICENSE). Facia's Android Auto head unit links aasdk (GPL-3.0). Kernel
patches and modules are under the Linux kernel's GPL-2.0. Bundled third-party code keeps its own
licence (cJSON: MIT, in `tools/zcan/vendor`); Buildroot fetches the rest at build time, under their
own licences. Allwinner's video decoder library comes from the TinyVision SDK under Allwinner's terms.

Android Auto is a trademark of Google LLC. Facia isn't affiliated with or endorsed by Google, or by
the makers of the display units.
