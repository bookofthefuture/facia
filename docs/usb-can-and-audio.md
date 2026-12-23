# F900CAN: USB-CAN and USB DAC feasibility

Offline analysis of the stock firmware (dump of 2026-12-19, see [`final-board.md`](final-board.md)).
Kernel `4.9.191 #4 PREEMPT Wed Jul 2 12:38:49 UTC 2025` (OpenWrt/Linaro GCC 6.4).
The kernel has no embedded `.config`, so the findings below come from strings in the
decompressed kernel, the device tree and the rootfs.

## USB hardware

- The V553 has **one USB controller** (`usbc0`). The device tree sets
  **`usb_port_type = 1` (host)** with EHCI0/OHCI0 enabled. That is the USB-C socket.
- `usb_drv_vbus_gpio` is empty: the board does **not** switch 5 V out to devices. Peripherals need
  power from elsewhere, e.g. a powered hub.
- The USB-C socket is also the board's power input. **Open hardware question:** how do power in and
  a host-mode data connection coexist? A powered hub that backfeeds VBUS might work, or `VBAT`/`GND`
  pads may be an alternative power input. Check how the stock product is cabled and what `VBAT` connects to.
- The stock firmware uses this port for wired CarPlay/Android Auto (`liblylinkusb.so`, `lylinkapp`).

## Kernel support

| Feature | In stock kernel? | Evidence |
|---|---|---|
| USB host (EHCI/OHCI, `sunxi_hci`) | yes | driver strings, DT nodes `okay` |
| usbfs (`/dev/bus/usb`, needed by libusb) | yes | `usbfs` strings; `libusb-1.0.so.0` shipped |
| USB hub, usb-storage, usbhid | yes | strings |
| SocketCAN core (`can`, `can-raw`, `can-dev`) | **no** | no `PF_CAN`/`can_raw` protocol strings |
| `gs_usb` (candleLight), `ucan`, `slcan` | **no** | no strings |
| USB serial (`cdc_acm`, `ch341`, `cp210x`, `ftdi_sio`) | **no** | no strings |
| ALSA core (`snd_pcm`) | yes | strings; `libasound.so.2` shipped |
| `snd-usb-audio` (USB DAC class driver) | **no** | only a HID quirk mentions "USB Audio" |
| Loadable modules | yes | 12 `.ko` in `/lib/modules/4.9.191`; no `MODVERSIONS` |

## Options

### CAN
1. **Userspace driver over libusb**, no kernel change. The candleLight/`gs_usb` protocol is a
   handful of USB control and bulk transfers, and libusb + usbfs are already present. Our app would
   own the adapter directly, with no `can0` interface.
2. **Build kernel modules** (`can`, `can-raw`, `can-dev`, `gs_usb`) against the matching kernel
   source (Allwinner Tina V853 SDK, 4.9.191). Gives standard SocketCAN, but the module structure
   layouts must match a kernel whose exact config we don't have.
3. **Replace the kernel** with our own build from the same SDK, with the options we need enabled.
   Cleanest long-term, but most work. Flashable via FEL with the backup available.

### USB DAC
- Needs `snd-usb-audio` (plus `snd-hwdep`, `snd-rawmidi`, `snd-usbmidi-lib`), so option 2 or 3 above.
  Doing it in userspace is impractical.
- The stock UI app `cdr` opens ALSA devices by fixed name (`hw:0`, `hw:1`, `hw:1,0`,
  `hw:UAC1Gadget`), not `default`. A DAC appearing as card 1 could collide with whatever `hw:1` is
  today, and routing stock audio (CarPlay etc.) to the DAC would need ALSA config or patching.

### Both at once
- No bandwidth concern: CAN is under 1 Mbit/s and 48 kHz/24-bit stereo is about 2.3 Mbit/s,
  so both fit easily on USB 2.0 through a hub.
- The limits are the single port (hub required, and it takes the CarPlay port) and power (above).

## Decision (2026-12-19)

- **Build our own kernel** from the matching Allwinner V853/V553 SDK source, rather than patching modules.
- CAN adapter: **FYSETC UCAN running SLCAN firmware**, not candleLight, to match the existing app we
  are building from. SLCAN enumerates as USB CDC-ACM serial, so the kernel needs at least
  `CONFIG_USB_ACM`. For SocketCAN via `slcand` it also needs `CONFIG_CAN`, `CONFIG_CAN_RAW`,
  `CONFIG_CAN_DEV` and `CONFIG_CAN_SLCAN`. Add `CONFIG_CAN_GS_USB` too, since it costs nothing.
- USB DAC: `CONFIG_SND_USB_AUDIO`.

## USB GPS (added 2026-12-20)

The dashcam came with a USB GPS receiver, wanted on the same hub as the UCAN and the DAC.
- The stock app `cdr` has GPS menu entries (`gpsMode`, "GPS status", GPS auto time) and the muxer has
  `gps_pack_method`, but **it opens no serial port at all** (no tty strings), and the stock kernel has no USB-serial
  drivers. How stock reads its GPS is unknown. It may go through another path, e.g. `/dev/goc_serial`, or be unfinished.
- Most USB GPS receivers are NMEA over USB serial: u-blox chips as CDC-ACM (`/dev/ttyACM*`, `cdc-acm` already
  built), others via PL2303 or CH340 (`/dev/ttyUSB*`). `CONFIG_USB_SERIAL_PL2303=m` was added alongside CH341,
  CP210X and FTDI. Plug it in, then check `dmesg` and `cat /dev/ttyACM0` (or ttyUSB0) for `$GPRMC` / `$GNRMC` lines.
- Device IDs to note when it arrives: `lsusb` / `/sys/bus/usb/devices/*/idVendor`.
