# Recon

## Device

- Model / seller listing: _TBD_
- OS: embedded Linux (vendor-specific, not Android)
- Firmware update mechanism (USB stick / OTA / file name): _TBD_

### Main board — `ZCD-PND006-2900-MAIN V3.1`, dated 2025.03.13

Photo: [`photos/main-board-top.jpg`](photos/main-board-top.jpg)

| Part | Location | Notes |
|---|---|---|
| SoC | centre (heatsink removed) | ~128-pin LQFP, **rebadged `DA-005`**, lot `25045400226` — no vendor part number. **27 MHz crystal** (`X27.000`) beside it; Allwinner/ArtInChip normally use 24 MHz, consistent with FEL failing. No external DRAM. Photo: [`photos/soc-and-flash-macro.jpg`](photos/soc-and-flash-macro.jpg) |
| SPI flash | SOP-8 beside SoC | **`25QH128DHIQ`** (`P4A25800 01` / `2501Q` are lot/date) — 128 Mbit (**16 MB**) SPI NOR, probably XMC XM25QH128D. The main firmware store. |
| Wi-Fi | top-centre module `…L-M8188FU…`, 40 MHz crystal | Realtek **RTL8188FTV** USB Wi-Fi (2.4 GHz). So the SoC exposes USB host internally. |
| SSOP-28 | top-left, near PCB antenna, 24 MHz crystal | **JieLi (`JL`) `…18240-85M4`** Bluetooth audio SoC — matches the `RX`/`TX` pad log. |
| Assorted SOP-8 / MSOP | around board | Markings illegible — likely audio amp, power, EEPROM. |
| Unpopulated castellated footprint | left of Wi-Fi module | Footprint for an alternative module (probably a different Wi-Fi/BT module). |
| Connectors (right edge) | | 3-pin socket, 3.5 mm jack, USB-A, microSD slot, DC jack. **USB-A host port = likely route for a USB-CAN adapter.** |
| Ribbon | top-right | To the LCD/touch panel. |

No obvious labelled UART header on this side.

### Underside

Photo: [`photos/main-board-bottom.jpg`](photos/main-board-bottom.jpg)

- **`RX` / `TX` through-hole pads**, left of the heatsink: **Bluetooth chip UART, not the Linux
  console** — see [`uart-protocol.md`](uart-protocol.md). Linux console still to find.
- **`GND` / `KEY` pad pair** below that — probably a button or boot/upgrade key. Don't short
  it until we've seen the boot log.
- **Display connector silkscreened `MIPI-40P`** → the panel is MIPI DSI. That rules out
  F1C200s and V3s (no DSI). With the large heatsink bonded to the underside (exposed-pad
  package) and no external DRAM, **Allwinner T113-S3** is the leading candidate, with
  ArtInChip D21x as the alternative.
- **Unpopulated micro-USB footprint**, bottom-left, silkscreened `+5V +5V DM DP GND GND`
  (two shell pads + 5 signal pads). Probably the SoC's USB OTG/device port, left off in
  production. Strong candidate for a vendor download/upgrade mode, ADB or FEL. Worth a look
  before the serial-console hunt.
- The grids of square pads around the heatsink look like ground/thermal stitching, not test
  points.
- Another SOIC-8 near the top edge (marking illegible) — possible SPI flash.
- If it is Allwinner: FEL USB boot mode + `sunxi-fel spiflash-read` is a non-invasive way to
  dump the flash without a clip.

## Plan

1. Identify the hardware: open the case, photograph the board, note SoC, flash chip, and any
   UART / test pads.
2. Get a shell: serial console on UART, or abuse the USB firmware-update path.
3. Dump the firmware: from the update package if available, otherwise from flash.
4. Map the software: bootloader, kernel version and config (especially USB/CAN drivers —
   `gs_usb`, `slcan`, `can-raw`, `cdc_acm`), init scripts, launcher, how home-screen apps are
   registered.
5. Prove we can run our own code: a hello-world binary launched from the home screen.
6. Talk to CAN over USB from the display.
7. Build the app.

## Open questions

- What UI toolkit does the launcher use, and can we add an icon without replacing it?
- Is the root filesystem writable, or squashfs with an overlay?
- Is the firmware update package signed?

## Device protocols to support

- **ZombieVerter** – OpenInverter CAN SDO protocol for parameter read/write.
- **SimpBMS** – CAN status messages; check what configuration is reachable over CAN vs serial.
- **K-bus** – via the bridge; frame format between bridge and display to be defined in
  `docs/bridge-protocol.md`.

## Attempts log

### 2026-10-22

- **SPI flash next to SoC** — first read as `P4A25800` (actually a lot code; chip is a 16 MB `25QH128`). Pomona
  clip + CH341A: never detected (IDs read all `00` or all `ff`), even with a separate ground
  lead. Programmer supplies 3.3 V at the socket. Unresolved: clip contact vs board interference.
- **Allwinner FEL via microSD** (`build/fel-sdboot.img`, sunxi-tools `fel-sdboot.sunxi` at
  8 KB) — ignored; unit boots normally. Either not Allwinner, or the slot isn't on SMHC0.
- **Wi-Fi** — SSID `DIRECT-phonelink-278f17`, unit is `192.168.0.1` (DHCP server),
  IPv6 link-local `fe80::425d:90ff:fea9:bc02`. **All 65535 TCP ports closed** on both IPv4 and
  IPv6 with no phone connected. The unit drops idle clients after a few minutes.

### 2026-12-19

- **Firmware from manufacturer** — requested a firmware file and flashing instructions.
  Awaiting reply. When it arrives: record source, date and SHA-256 per `firmware/README.md`, check
  whether the package is signed/encrypted, and note the update mechanism (USB stick / microSD /
  file name) in the Device section above.
