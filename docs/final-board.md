# Final board — `F90C-MAIN-V2.1` (sticker `F90CAN V2.1`)

This is the board that will go in the car. Tom has two copies, so one can be used for experiments.
The test board (`ZCD-PND006-2900-MAIN V3.1`) is documented in [`recon.md`](recon.md).

- Silkscreen: `F90C-MAIN-V2.1`, dated `2024-06-29`
- Sticker: `F90CAN V2.1` / `KM20280 12806 2` (serial/batch)
- Black PCB with a tinned shield frame on one side. The lids are off; the frame is still soldered on.

Photos (shield lids removed):
- [`photos/f900can-shield-side.jpg`](photos/f900can-shield-side.jpg): SoC, power, audio, camera input
- [`photos/f900can-connector-side.jpg`](photos/f900can-connector-side.jpg): flash, Wi-Fi, connectors
- [`photos/f900can-soc.jpg`](photos/f900can-soc.jpg): shield side with the thermal pad removed

## Parts

| Part | Side | Marking | Notes |
|---|---|---|---|
| SoC | shield, centre | **Allwinner `V553`**, lot `RA107BA 9BJ1` | Genuine Allwinner, not rebadged. Not in xfel's support list (it has V851/V853, V821, V831 and others), so FEL support is unknown. `sunxi-fel version` should still report its chip ID. |
| SPI flash | connector, by Wi-Fi module | **`25QH128DHIQ`**, lot `P4G14400 01 25330` | **Same 16 MB SPI NOR as the test board.** |
| Wi-Fi/BT module | connector, top-left | shielded can, no marking visible | u.FL socket `WIFI-ANT`. |
| Camera decoder | shield, bottom-left | `Techpoint` | Analogue HD (AHD/TVI) camera receiver, i.e. a reversing-camera input. Has its own **24.000 MHz** crystal. |
| Audio amp | shield, bottom-right | `XPT4890` | Class-AB speaker amp. |
| Small QFN by crystal | shield, bottom-left | `8027 …` | Unidentified. |
| Regulators/FETs | shield, top-right | `T50AfQ2` ×4 | Power stage. |

## Connectors and pads

- **USB-C** socket (connector side, top-right): the unit's **power input**. On 2026-12-19, plugged
  into a PC with the board booted normally, **no USB device appeared** (`usbipd list`). Either
  power-only, host-only, or only enabled by software. **Also nothing with `KEY` held, or with
  either of the board's two buttons held, at power-on.**
  For that test, the display, camera, mic, speaker, external button and Wi-Fi antenna were all
  disconnected. No USB lead was among them, so the phone link is presumably wireless.
- microSD slot, two 3.5 mm jacks, RTC coin cell.
- **Three FPC (ribbon) sockets** (Tom, 2026-12-20):
  - Connector side, top edge: a wide one and a narrower one, both for the display assembly. The display's
    ribbons are a wide white one and a narrow brown one. The brown one carries touch (the GT911 only answers
    with it plugged in). The display also has a built-in front (driver-facing) camera, not seen on any I2C bus (see below).
  - Shield side, vertical, next to the SoC compartment: the **rear (road-facing) camera**, a white ribbon,
    MIPI, read by the `p1` driver. This is the camera the stock app shows.
- The optional analogue reversing camera plugs into an external port and goes to the TP9950 decoder.
- **`TX0` / `RX0`**: two round test pads side by side (shield side, top-right compartment, lower-left
  corner of the frame cutout). The `RX0` label is right of the right-hand pad; the `TX0` label is
  hidden under the shield frame (confirmed by Tom), so left pad = `TX0`, right pad = `RX0`.
  Probably **SoC UART0, i.e. the Linux console**. **`TX0` measures 3.3 V** with the board powered
  (2026-12-19), so a 3.3 V adapter is safe. **Wires now soldered to both pads** on one copy (2026-12-19). The pads are large enough to hold probes on.
  The **shield frame is ground**, a convenient clip point.
- **`KEY`** pad pair (connector side, left edge, by the side switch). Both pads already carry
  solder and burnt flux, and one has a blue wire stub: worked on before?
- `VBAT` / `GND` power pads, `GND` / `ADC` pads (probably steering-wheel key input), `MIC+`/`MIC-`, `SPK`.

## Boot log findings (2026-12-19)

Full log: [`logs/f900can-boot-01.log`](logs/f900can-boot-01.log). UART0 on `TX0` is the console, at **115200 8N1**.

- **SoC family `sun8iw21`**, the same family as V851/V853, which xfel supports. 256 MB DDR3, CPU at 900 MHz.
- Flash detected as **XM25QH128C** (JEDEC ID `20 40 18`), 16 MB.
- Boot chain: BOOT0 → OP-TEE (2022) → **U-Boot 2018.07** (built Jun 2025) → **Linux 4.9.191**
  (Allwinner Tina/Buildroot-style userland, BusyBox).
- **`secure enable bit: 0`**: secure boot is off, so modified firmware should boot.
- U-Boot `bootdelay` is 0 ("Hit any key to stop autoboot: 0"). Holding a key during power-on may
  still break into the U-Boot prompt.
- Image name `v553-f900_1024x6…`, presumably a 1024×600 panel.
- Rootfs is `/dev/mtdblock3`, mounted **read-only**. The `rootfs_data` overlay is missing and
  `mkfs.jffs2` fails, so nothing written persists at the moment.
- **`telnetd` is started**, but no network interface exists at that point (Wi-Fi module not up).
- USB gadget ("enable android usb") **fails**: `sunxi_usb_udc.ko` and `sunxi_usbc.ko` are missing.
  That explains why the USB-C port never appeared on the PC.
- Several other modules and helpers are missing (`bootPlay`, `/sbin/ifup`, mpp modules). The log
  ends at a `(none) login:` prompt on the console.

## Flash dump (2026-12-19)

- Entered **FEL** by booting `build/fel-sdboot.img` from microSD (BROM checks SD before SPI NOR).
  UART0 shows only `CCC`, and USB-C enumerates as `1f3a:efe8`. FEL chip ID `0x00188600` (V851/V853 family).
- usbipd passthrough to WSL fails with FEL; **Windows-native `xfel.exe` v1.4.0** (WinUSB via Zadig) works
  and can be run from WSL.
- `xfel spinor read 0 16777216`, at about 335 KB/s (48 s). Two reads were identical.
  - File: `firmware/f900can-spinor-2026-12-19.bin` (local, git-ignored)
  - SHA-256: `282cc9dafcfa7cae2f272adf7675e2d4ddc85b9d08c939cfe9721f266deefa57`
- Layout (`mtdparts=spi0.0:128K(env),2304K(boot),12800K(rootfs),512K(userdata),128K(bootlogo)`):
  BOOT0/OP-TEE/U-Boot/DTB at the start, Android-format boot image (kernel) at `0xA0000`,
  **squashfs (xz) rootfs at `0x2E0000`** (built 2025-06-11), JFFS2 userdata at `0xF60000`,
  JPEG boot logo at `0xFE0000`.
- Rootfs extracted locally to `firmware/f900can-extract/rootfs` (BusyBox, `/etc/inittab` spawns `/bin/login` on the console).

## Modifications to the spare board

- **2026-12-19: U-Boot `bootdelay` changed 0 → 3** in the environment block (SPI NOR `0x80000`,
  size `0x20000`, CRC32 header) using [`tools/uboot_env.py`](../tools/uboot_env.py), written with
  `xfel spinor write` and verified by read-back. Only the value and CRC changed (5 bytes).
  To undo: write the original block back from the full dump (`firmware/env-live.bin`, identical to the dump at `0x80000`).
- **2026-12-20: `bootcmd` changed to boot from the SD card** (`build/env-sdboot.bin`):
  `sunxi_card0_probe; if fatload mmc 0 44800000 boot.img; then run setargs_nor; bootm 44800000; fi; run setargs_nand boot_normal`.
  **The stock fallback does not work** (found 2026-12-21): with no card, or a card without `boot.img`,
  the display stays dark and nothing appears on USB. Probably `sunxi_card0_probe` leaves `sunxi_flash`
  pointing at the card, so `boot_normal` reads the wrong device. Not verified on the console yet. Until
  the environment is fixed, the stock firmware only boots via the U-Boot prompt (serial console). To
  recover our firmware, make sure the card has `boot.img`.

## Compared with the test board

| | Test board | F900CAN |
|---|---|---|
| Board ID | `ZCD-PND006-2900-MAIN V3.1` | `F90C-MAIN-V2.1` |
| SoC | `DA-005` (rebadged), LQFP-128 | Allwinner `V553` |
| Flash | `25QH128DHIQ` 16 MB | `25QH128DHIQ` 16 MB (same) |
| SoC crystal | 27 MHz | not found yet (the 24 MHz one belongs to the Techpoint chip) |
| Wi-Fi | RTL8188FTV, on board | shielded module |
| Console | not found (`RX`/`TX` belong to the BT chip) | **`TX0`/`RX0` = UART0 console, 115200** |
| USB to PC | unpopulated micro-USB footprint | USB-C fitted |

## To do

1. Connect adapter TX to `RX0` and try logging in (`root` with no password first).
2. Otherwise, break into U-Boot by holding a key at power-on.
3. Dump the 16 MB flash, from a Linux shell to microSD if possible.
4. Fallback: force FEL and use xfel's V851/V853 support (same `sun8iw21` family).

## Hardware inventory (from the stock device tree and modules, 2026-12-19)

| Function | Part / driver | Bus / pins | Our kernel |
|---|---|---|---|
| Backlight | PWM9, 50 kHz, default 218/255 | `/dev/disp` ioctl 0x102/0x103 | Works (`tools/board/backlight.c`). Setting 0 switches the backlight **off**, and later non-zero values don't turn it back on. Use ≥1 for "dim". |
| Touch | Goodix GT911 | twi2 0x5d | Works (patched driver) |
| Camera A, "sensor0" | vendor `p1_mipi.ko` ("p1 sensors", 2024-02-29). MIPI CSI, SOI JX-style: ID reg 0x0A=0x08, 0x0B=0x48; default 1280x720@30. Has IR-flash controls. | twi1, 8-bit addr 0x80 (probes 0x40-0x46 too); reset PA10, pwdn PA11 | No source. The stock module loads against our vin, but I2C fails (struct mismatch). Needs our own driver. |
| Camera B, "sensor1" | Techpoint TP9950 AHD/analogue decoder (rear camera input) | twi4, 8-bit 0x88; reset PE15; mclk 2 | The stock module mismatches the same way. **SDK has `tp9950.c` source**, so build that. |
| Camera framework | sunxi vin (`vin_io`, `vin_v4l2`) | csi0-2, mipi0-1, isp, vinc0/4/8/12 | Builds and loads; creates /dev/video0,4,8,12 |
| G-sensor | `gsensor.ko`: SC7A20 / SC7A20E / DA221 (impact/parking detect) | twi0 0x19 | Not yet (vendor module) |
| RTC | `fp8563` (PCF8563-compatible) at twi4 0x51; SoC `sunxi-rtc` is rtc0 | twi4 0x51 | SoC RTC only. **Has battery backup** (confirmed by Tom). Worth enabling a PCF8563 driver so the clock survives power-off. |
| Audio mux / amp enable | `amux.ko`: codec_power_en PC11, spk_en PD20 (XPT4890 amp) | twi4 0x2c | Not yet; the speaker probably needs PD20 high |
| Car inputs | `gpio_detection.ko`: **ACC** PI1 (debounce 600 ms, low-battery logic), **reverse** PI0, **aux** PH11 | GPIO | Not yet. Needs GPIO_SYSFS or a small driver. Useful for the EV app. |
| Wi-Fi / BT | RTL8733BS (`8733bs.ko`), sdc1 | SDIO | Not built (probe errors on sdc1 are the card being absent from our kernel) |
| Other enabled DT nodes | gmac (Ethernet MAC, probably no PHY), NPU, powerkey | | Not investigated |

## Backups

- The git-ignored `firmware/` folder (stock flash dump, env copies, extracted kernel/rootfs/DTB) is attached to the
  private GitHub release `firmware-backup-2026-12-19` as `f900can-firmware-2026-12-19.tar.gz`
  (SHA-256 `3912600f7b36240f988fa8892e892fa9dacc28474439617ef185448bc1aca90e`, verified by re-download).
  Restore with `gh release download firmware-backup-2026-12-19` and `tar -xzf` from the repo root.

### Camera test results (2026-12-19)

Naming (Tom): "front" faces the driver (like a phone's front camera); "rear" faces the road from the back of the unit.

- **Rear (road-facing), MIPI "p1" sensor:** our rewritten driver (`kernel/camera/p1_mipi.c`) powers it up, but nothing
  answers on twi1 at any address. Not connected at the moment, so that's expected.
- **Front (driver-facing), TP9950 decoder:** the chip answers (ID 0x6028, a newer revision than the SDK expects;
  patched in `kernel/patches/0002`). `/dev/video8` streams 1920x1080 NV12 at frame rate (`camtest -d /dev/video8 -w 1920 -h 1080`),
  but the frames are solid black. The decoder reports **video loss** (reg 0x01 = 0x8b/0x83, standard 0x0f) on all
  four inputs (reg 0x41 = 0..3). So no analogue signal reaches it: either the camera isn't connected to this input,
  or it isn't powered. Stock may switch camera power from somewhere we haven't found yet (`sensor_power.ko` is
  commented out in S00mpp). The SDK driver also only configures 1080p; the stock driver has AHD auto-detect.

### Correction and first image (2026-12-19, later)

**This "correction" was itself wrong: see "Road camera confirmed" below. The p1 sensor is the rear,
road-facing camera, as the first section said.** Original text:

I had the two cameras the wrong way round above. The camera in the **display surround** (driver-facing) is the
**MIPI "p1" sensor**. With it connected, our driver reads chip ID 0x0848 and it streams.

- Through the ISP (NV12): every frame is dropped (`isp0 frame lost!` at 30 Hz). The ISP needs a tuning/parameter
  table that the vendor's userspace ISP service normally loads.
- **Raw Bayer, bypassing the ISP, works:** `camtest -r -d /dev/video0 -w 1280 -h 720` gives 1280x720 SBGGR10
  (16 bits per pixel) at full rate. First frame: `docs/photos/f900can-road-camera-first-frame.png`
  (host-side demosaic, grey-world white balance, stretched). The raw values are only 8-33 of 1023, so it is badly
  underexposed. Exposure and gain control are next (SOI JX-style: gain reg 0x00, exposure 0x01/0x02, AEC 0x13).
- The TP9950 (road-facing/AHD input) found nothing, because no camera is plugged into it.
- `tools/fetch_file.py` pulls files off the board in md5-checked chunks. Long base64 dumps lose bytes on the PC
  side of the link, even at 115200.

### Road camera (p1): exposure, gain and preview (2026-12-19, night)

- The "vertical moving bands" on screen were a bug in my preview: sunxi-vin reports `bytesperline = 0` for raw
  formats, so every preview row came from the same sensor line. Fixed in `camtest`; the capture was always fine.
- **No auto exposure on the sensor**, despite `0x13 = 0x81` in the vendor table: exposure (regs 0x01 low / 0x02
  high, in lines) stays wherever it is written. The vendor driver leaves it at 31 lines, which is very dark.
  Presumably the vendor's userspace ISP ran AE.
- Line time = hts/pclk = 1600 / 36 MHz = 44.4 us. 10 ms = 225 lines, so 50 Hz-safe exposures are 225/450/675.
  The maximum at 30 fps is about 746 lines.
- **Gain, reg 0x00** (measured at 675 lines): gain = 2^(v>>4) x (16 + (v & 15)) / 16. 0x10 = 2x, 0x20 = 4x,
  0x30 = 8x, 0x40 = 16x. Green means at 0x00..0x40: 21, 42, 81, 165, 346.
- `camtest -r -a -s -b 12` runs software AE (exposure first in 10 ms steps, then gain up to 32x, targeting raw
  green 180/1023), grey-world AWB and auto preview gain. It settles in about 0.5 s. In Tom's room at night:
  675 lines, gain about 9x, WB r 1.27 / b 1.77. Black level is about 12 (raw minimum 10).
- Through the ISP (NV12) every frame is still dropped (needs the vendor ISP parameter loader). For the app, raw
  plus a software or NEON debayer at 640x360 is probably enough; the ISP can be revisited later.

### Road camera confirmed; the analogue decoder input (2026-12-20)

- **The rear, road-facing camera is the MIPI p1 sensor** (white ribbon, shield-side socket; see "Connectors and
  pads"). Confirmed by Tom with `camview` running: the screen shows the road camera, and our software AE (writing
  I2C bus 1, 0x40) visibly steers it. It is the only camera chip on any I2C bus.
- The stock app's camera thumbnail is this camera too: the TP9950 reported video loss while it was live.
- **The TP9950 is for the optional external analogue reversing camera** (external port), not either built-in
  camera. Nothing was plugged in, hence the video loss in every test, stock included.
- Its camera power is **PH15**, from the stock DT node `ahd_detect { gpio_power }`. The SDK driver looks for
  `tp9950_detect` and also requires a detect pin (this board has none), so it never switched power on.
  `kernel/patches/0003-tp9950-switch-on-camera-power.patch` drives PH15 at probe and releases it at remove.
  The module parameter `cam_power_level` (default 1, the SDK's polarity) is untested with a real camera.
- On stock, with only the stock driver loaded, the TP9950 has the stock 45-register 1080p25 BT656 table
  (0x4c=0x43, 0x4e=0x1d, 0xfa=0x00). Our SDK table differs; compare when a reversing camera is fitted.
  Stock also runs a reset sequence after the table and polls reg 0x01 bits 0x60 (lock) for up to ~2 s.
  The stock driver exposes `/sys/class/csi/ahd/{online,reg}`: `echo N > reg` dumps page N to dmesg. The app
  reads `online`.
- **Display front (driver-facing) camera:** no chip answers for it on any bus (with p1 powered). The stock DT
  describes only one MIPI sensor. Not connected on this board, or powered by something not found. Parked: not
  needed for now. Tom recalls a picture before the rear camera was connected; the 20:19 log (nothing on twi1
  with the display connected) suggests otherwise. Test: unplug the rear ribbon, `load-cameras`, `camview`.
- Other I2C chips found: bus 0 0x27 G-sensor (DA221); bus 2 0x5d touch; bus 4 0x2c amux, 0x51 RTC;
  **bus 3 0x10/0x11 Apple MFi authentication coprocessor 3.0** (ID regs 0x07 0x01 0x03 0x00; for CarPlay;
  bus 3 has no DT children, so stock talks to it from userspace).
- Stock booted with `init=/bin/sh` (set at the U-Boot prompt, not saved): a root shell without the login, and
  without `pseudo_init`, which can format the flash overlay. Mount tmpfs over `/data`, `/mnt`, `/var` before
  running `/usr/bin/cdr`. The app offers to format an SD card it doesn't like: decline.

### ISP stage 1: frames through the ISP (2026-12-20)

- **Fix: `CONFIG_SUPPORT_ISP_TDM=y`** (now in `kernel/f900can_defconfig`). The DT routes the road camera
  `mipi0 => csi0 => tdm_rx0 => isp0 => vipp0` (vinc0 offline mode, `tdm_rx_sel = 0`). Without the option the TDM
  block is never enabled (TDM reg 0x05908000 read 0), so the ISP gets no data and reports `isp0 frame lost!`
  every frame. The stock `vin_v4l2.ko` contains the `=> tdm_rx%d =>` route text, which is only compiled with the
  option. Only the VIN modules change (VIN is `=m`).
- Result: `camtest -d /dev/video0 -w 1280 -h 720` gives NV12 at full rate. With the kernel's default ISP
  parameters (`isp_default_tbl.h`) the colours are neutral. The image is very dark because the sensor sits at
  the vendor default exposure (31 lines); our software AE only runs in raw mode so far.
  Frame: `docs/photos/f900can-road-camera-isp-default.png`.
- The ISP needs no user-space service just to run: the kernel reloads its parameter block every frame
  (PARA_LOAD interrupt), from `isp_default_reg` or from what `VIDIOC_VIN_ISP_LOAD_REG` last supplied.
- The stock tuning is compiled into `/usr/bin/cdr` as `p1_mipi_default_v853` (Allwinner ISP library, statically
  linked; override files would be read from `/mnt/extsd/isp_test/isp/*.bin`, none shipped). Stage 2: capture
  stock's live parameter block and tables with `sunxi_dump` and feed them with `VIDIOC_VIN_ISP_LOAD_REG`.
- Register dumps: `sunxi_dump` (in both kernels) returns at most ~1 KB per read; `tools/board/camregs.cmd` dumps the
  CCU camera clocks, CSI, MIPI, TDM, ISP, DMA and scaler blocks in 1 KB chunks; `tools/grab_regs.py` parses
  the result out of the console log.
- **AE through the ISP works** (`camtest -a -s` without `-r`): steers sensor exposure/gain by mean luma
  (target 110/255, squared correction for the ISP's gamma, dead band, a step every 6 frames). Settles in ~3 s.
  With the kernel's default parameters the image is sharp but has a strong yellow-green cast (no AWB/CCM):
  `docs/photos/f900can-road-camera-isp-ae-default-params.png`.
- Tools for stage 2: `tools/board/ispload.c` (hand a parameter block to `sunxi_isp.0` with
  `VIDIOC_VIN_ISP_LOAD_REG`), `tools/board/ispcapture.cmd` (on stock: read the load address from ISP reg
  0x05900024, shifted left by 2, and dump the 0x7700-byte block), `tools/regs2bin.py`, `tools/nv12png.py`.
  `camtest` and `ispload` are also on the SD card in `/mnt/sd/bin`.
- Serial transfers: uploads run at ~8 KB/s (a 5 MB boot image takes ~10 min); `fetch_file.py` is slower, a
  900 KB gzipped frame took ~10 min. Prefer small captures.

### ISP stage 2: capturing the parameter block (2026-12-20, morning)

- The ISP is behind the **IOMMU** (DT `iommus = 0x23 0x4 0x1`): its load-address register holds an IO virtual
  address. A first capture that treated it as physical read unrelated RAM. Loading that "block" into our ISP
  **hung the board** (it contained junk DMA addresses). Those captures were deleted.
- `kernel/physdump/physdump.c` (no parameters) finds the `5900000.isp` device's IOMMU domain, translates the
  load address page by page and exposes the 0x7700-byte block as `/proc/physdump`. Verified on our kernel:
  the block starts `05 00 00 00 ...`, matching `isp_default_reg`; iova 0x488d1500 = phys 0x41051500.
- It also loads on the stock kernel (same vermagic `4.9.191 preempt mod_unload ARMv7 p2v8`, no modversions),
  but module parameters are not applied there. Stock has no base64: `tools/upload_printf.py` sends small
  files as octal escapes into a `read -r` loop with echo off (typing them at the prompt drops characters;
  BusyBox printf stops at NUL bytes). Stock's `sunxi_dump` reads hardware registers but not RAM, and a
  single-address read prints only the value.
- Never load a captured block without checking it first (`ispload` trusts its input).

### ISP stage 2: first results with the stock block (2026-12-20)

- A correct stock block was captured with the IOMMU-aware physdump: md5 a7c8b643...; our default block is
  043ed6b6... (both in the git-ignored `firmware/isp/`). Both start `00000005`. Stock enables `bypass1 =
  0x3d07f9f2` (dpc d2d d3d blc wb dg pltm lca sharp ccm cnr drc gamma cem + stats); ours enables nothing.
- Loaded with `ispload -l /proc/physdump` (stock tuning, our live control and buffer-address words), the
  picture was **scrolling, fuzzy and almost black and white**. camtest `-s` now prints chroma (mean |U-128| +
  |V-128|), sharp (horizontal Y gradient) and motion (frame-to-frame Y change; a still scene gives about 3).
- Measured by turning stages off (`tools/board/isptest.sh VARIANT`, still scene):

  | block | chroma | sharp | motion |
  |---|---|---|---|
  | our default | 32 (yellow-green cast) | 3.2 | 3.0 |
  | stock, no D3D | 7 | 27-33 | 52 (garbage) |
  | stock, no D3D/D2D/CNR | 8 | 46 | 56 (garbage) |
  | stock, no D3D/D2D/CNR/PLTM/LCA/DRC ("min") | 7 | 4.7 | 4.6 (stable) |
  | min + PLTM | 7 | 6.3 | 7.1 |
  | min + LCA | 7 | 4.5 | 4.4 |
  | min + DRC | 7 | 44 | 51 (garbage) |

- So **DRC** is what breaks the image (probably it uses a buffer or statistics our kernel does not set up),
  and D3D was not tested alone without DRC. Colour stays nearly grey (chroma about 7) in every stock variant:
  stock's CCM/saturation or WB values do not suit this static load, or the AWB library rewrites them each frame.
- Next: test min + D3D, min + D2D/CNR; then look at why colour is lost (compare the WB gains, CCM and CEM words
  with ours, and try our default WB/CCM inside the stock block).
- Follow-up (2026-12-20, 09:00-09:25), checked through the desk camera (Jock MCP, `desk` camera):
  - Without DRC every stage combination is stable (D3D, D2D, CNR, PLTM, LCA each fine). DRC alone breaks it.
  - The low chroma on the ceiling was the scene: stock's own app shows that view near-grey too.
  - Test card: a CD cover, purple-red-yellow flames with black lettering. Our default: crisp black text, colour
    leaning the right way but cast (U 102, V 136, chroma 34). Stock minus DRC: washed out, pale, low contrast,
    weak colour (U 128-130, V 134, chroma 18-26). On screen it looked cyan, but the statistics do not show a
    red/blue swap.
  - Sensor reg 0x12 is 0x30 in our driver (mirror + flip). Clearing it flipped the image but did not change the
    colour, so the Bayer-order theory is not supported.
  - Likely: stock's gamma/contrast assumes DRC is running, and its colour stages (CCM, saturation) are rewritten
    per frame by the 3A library, so a frozen snapshot is not enough. Next: make DRC work (find the buffer or
    statistics it needs), or put our default gamma into the stock block.

## Audio output (2026-12-21)

**Headphones (2026-12-22): the 3.5 mm audio jack works.** It carries the same I2S audio as the speaker
amp. Its plug-detect is PH11 (stock `gpio_detection.ko` calls it "aux"): high with a plug in, as an input
with the pull-up on. `facia-up jack` (started at boot) polls it every 0.3 s and switches the speaker amp
(PD20) off while headphones are in, back on when they come out; `/tmp/headphones` holds 1 or 0. The
notes below, which call the jack silent, were written about the SoC's analog codec, before the speaker
turned out to be on I2S.

**Solved: the speaker is fed from I2S0 (ALSA card `snddaudio0`, pins PH0-PH4), not the SoC's analog
codec.** Beeps through `plughw:snddaudio0,0` play from the speaker (PD20 high). Stock's app opens both
`hw:0` and `hw:1` and its asound.conf has an `I2STX` PCM. The analog codec's line-out probably feeds the
QN8027 FM transmitter (Tom's guess, unconfirmed); its ADC is still the microphone. Which chip sits on the
I2S pins, and whether the 3.5 mm jack is on the same path, are still to check. The notes below are the
investigation that led here.

- Stock has two outputs, chosen in its app: AUX (the single 3.5 mm jack, the default) and Speaker. The other
  3.5 mm jack is the reversing-camera input. Stock's "speaker" path: the `amux` driver's ioctl 13 sets
  PD20 (XPT4890 enable); it sets PC11 high and PD20 low at load, and ioctls 8/9/11/12 drive the QN8027 FM
  transmitter at twi4 0x2c. The app also sets mixer controls (`LINEOUT Output Select`, `LINEOUT volume`, `SPK`).
- Stock `amux.ko` can't be reused: it reads the device-tree node at a fixed offset in `struct i2c_client` that
  differs in our kernel, so its GPIO lookups fail.
- On our kernel, with `kernel/regpeek` (codec + GPIO registers), during playback: DAC enabled and unmuted,
  DVOL 0 (note: ALSA's `digital volume` is inverted, 63 = 0 dB), DAC sample counter advancing at the right
  rate, `DAC_REG` 0x0015b05f (DACLEN, LINEOUTLEN, DACLMUTE set; line-out 31), ALDO on at 1.8 V, VRA1 started,
  PMIC `pmc-aldo`/`pmc-ldoa` on (`kernel/regon`), PC11 and PD20 high. Tried: line-out single and differential,
  PD20 high and low, ramp register bits. **Still silent, headphones included**, so the analog output is dead,
  not the amp. BOOT0 logs "audio: avcc calibration". Next: compare the stock kernel's codec driver (V553
  vendor build) with our SDK source (written for V853) register write by register write.
- Booting stock from the card: put the stock boot image (extracted from the flash dump at 0xA0000, or
  `boot-stock.img` on the card) as `boot.img`. Its kernel has **no initramfs support**, so a logger can't be
  injected that way (`tools/stockpeek` is kept but doesn't work for this reason).
- **After stock has paired with the phone, Android Auto on ours fails** ("Connection refused"): both
  firmwares use the same Bluetooth address, and the phone keeps stock's key. Fix: `bluetoothctl remove` the
  phone on ours, forget the unit on the phone, pair again.

### Stock codec driver vs ours (first pass, 2026-12-21)

The stock kernel (`firmware/f900can-extract/Image`, load address 0xc0008000) holds the codec driver at about
0xc04b6000-0xc04bc200 (found through the `avcc-vol`, `lineout-vol`, `pa-pin-max` property strings). A scan of its
`regmap_update_bits` calls (0xc0386fa4) on the analog registers shows the same structure as our
`snd_sun8iw21_codec.c`: start-up writes ALDO_EN/voltage (POWER 0x348), RMC_EN (RAMP 0x31c = 2), ADCDFEN
(ADC_FIFOC 0x30 bit 25), MIC gains, and DAPM events toggling DAC_REG bits 12, 13 and 15, as ours do. No extra
analog register showed up in this pass. Still to check:
- the call sites with masks or values not loaded as constants (the scan shows them as "None");
- writes through other helpers (0xc061cd84, 0xc038709c, plain `writel`), and the VRA1 sequence at 0xc04bb108;
- the stock device tree's codec node against ours (property values such as `lineout-vol`, `pa-*`, `avcc-vol`);
- the audio PLL and codec clocks (clock tree, CCU registers), and any analog calibration value BOOT0 leaves
  ("audio: avcc calibration") that stock keeps and our kernel overwrites.

Second pass (same day): the stock hardware-setup code (`hw_params`: FIFO modes, the 0x200/0x204 filter
constants, sample-rate switch) matches our source exactly, and our kernel uses the same U-Boot device tree as
stock (our boot image carries none), so the codec node (`pa-pin-0` = PD20, `lineout-vol` 31, `avcc-vol`
1.8 V, `tx-hub-en`, `rx-sync-en`) is identical. Stock's clock driver has extra private handlers (`pll_csix4`,
`spif`, `dcxo_out`, `pll_npux4`); `dcxo_out` (a key-protected RTC register) is used by no device-tree node,
probably by `amux` for the QN8027's reference clock: not the codec. Our ALSA `default` has no softvol.
Next on the board: `kernel/regpeek/audio-dump.sh` dumps all codec registers (0x000-0x34c) and the CCU audio
clocks (PLL_AUDIO 0x078, its patterns, CODEC_DAC/ADC 0xa50/0xa54, gate 0xa5c) idle and during playback.
Check the DAC clock source and divider, DAC_DG, the DAP/DRC registers and anything outside the driver's view.

## Boot logo (2026-12-22)

U-Boot draws the flash `bootlogo` partition (mtd5, 128 KB at 0xFE0000, a 1024x600 baseline JPEG) at
power-on. Ours comes from the brand pack, `/mnt/sd/brand/bootlogo.jpg` (made by `tools/make_bootlogo.py`; docs/branding.md); stock's car photo is
saved on the card as `/mnt/sd/bootlogo-backup.bin` (identical to the 2026-12-19 flash dump).

Our kernel keeps the SPI NOR read-only (patch 0004) unless `spi_nor_writable=1` is on the command line.
To write the flash, boot once with an image whose header carries that argument (U-Boot appends the
header's cmdline to its bootargs), then put the normal image back:

    CMDLINE=spi_nor_writable=1 python3 tools/mkbootimg_f900.py build/kernel-f900can/arch/arm/boot/zImage \
        build/flash-write-boot.img build/initramfs.cpio.gz
    # card: boot.img = flash-write image; reboot; on the board:
    bootlogo-write                                  # the brand pack's logo, or /mnt/sd/bootlogo-backup.bin to undo
    # card: boot.img = boot-gt.img; reboot (flags in /sys/class/mtd/mtd5/flags: 0x800 = read-only)

## Reversing camera (2026-12-22)

The external analogue camera goes to the TP9950 (twi4 0x44, camera power PH15) -> `/dev/video8`, 1920x1080
NV12 at 25 fps. The SDK driver's 1080p25 table never locked to the camera supplied with the unit
(reg 0x01 = 0x0c, grey noise); stock's 45-register table (copied from the stock `tp9950.ko`,
`kernel/patches/0007`) locks at once (0x01 = 0x7a).

`facia-rear` (tools/board/facia-rear.c, started by facia-up) shows it full screen while a CAN signal says
reverse (`rear_*` settings in `/mnt/sd/car.conf`, example in docs/examples/car.conf). About 0.7 s from the
reverse frame to the picture. `facia-up rear on` / `facia-up rear off` to test.

Findings on the way:
- Zero-copy doesn't work: the camera can't export its buffers (`VIDIOC_EXPBUF` hits a WARN in
  vb2-dma-contig), and ION buffers imported into it bypass the CSI's IOMMU (faults at the physical
  address). So each frame is copied into an ION buffer for the display (about 9% CPU at 1080p25),
  with `ION_IOC_SYNC` after the copy, or the display reads stale cache.
- sunxi-vin's own scaler (asking for 1024x600) loses every frame ("scaler8 frame lost"); capture
  at 1920x1080 and let the display engine scale.
- vin lays NV12 out with the height rounded up to 16 (1088 lines; chroma starts at line 1088).
- Only layer 0 of the video channel shows a picture; a second layer on it (0.1) stays blank. facia-aa uses
  0.0 too, so they take turns: `/facia/tmp/facia-rear.on` tells facia-aa (cedar_video.c) to leave the layer alone,
  and facia-rear sends facia-aa SIGUSR1 afterwards if Android Auto was showing.
- While the camera is up, facia-rear grabs the touch screen (EVIOCGRAB), so taps don't reach Android Auto
  or facia-dash underneath.

## U-Boot bootdelay back to 0 (2026-12-22)

With the serial console wires gone, the 3 s `bootdelay` (set 2026-12-19) only slowed every boot. Written
back to 0 with the one-off writable boot (see "Boot logo" above): `tools/uboot_env.py set` on a fresh
read of mtd1 (only bootdelay and the CRC changed), `flashcp` to /dev/mtd1, verified by read-back. The
block from before is on the card as `/mnt/sd/env-backup-2026-12-22.bin` (md5 33f6a199...); the new one
is `env-bootdelay0.bin` (md5 9f6983ea...).

## Video engine shared between processes (2026-12-22)

facia-aa (Android Auto's H.264 decoder) and facia-cam (the dashcam's H.264 encoder) share the Cedar video
engine. libVE (binary) is written for one process: a pthread lock, a reset of the whole engine whenever
a codec starts, the clock switched off when one is released. With both running, Android Auto's picture
went green or blocky as soon as the dashcam started, and stayed that way until facia-aa restarted.

Cause, found on a bench (cedar-play decoding a 720p test clip through facia-aa's own decoder path, with
frames saved from the decoder by `touch /tmp/cedar-dump` in the chroot, `/tmp/cedar-frame.pgm`): the
encoder's start-up reset clears five top-level registers (0xb0, 0xb4, 0xc4, 0xc8, 0xec) that the decoder
writes only once, at start-up. Its next frame times out ("wait ve interrupt timeout"), the decoder resets
itself and drops its SPS/PPS, and Android Auto sends those only at the start of a session, so nothing
decodes again. Putting the two in one process didn't help (libVE resets the engine there too).

Fix, `tools/aa/ve_lock.c`, linked into facia-aa, facia-cam and cedar-play with -rdynamic: its `GetVeOpsS()`
hands the Cedar libraries a copy of libVE's function table whose lock/unlock and init/release also hold a
robust process-shared mutex (in /tmp/cedar-ve.lock; this kernel has no flock), save each process's
values of those five registers when it lets go of the engine and put them back when it gets the engine
after another process. An exported `ioctl()` drops libVE's "clock off" (IOCTL_DISABLE_VE) while another
process is using the engine. The libcedarc patch 0002 also sets the encoder's nResetVeMode to 1.
Tested: every start/stop order on the bench (30 fps throughout, no timeouts on either side), then
Android Auto with the dashcam started mid-session.

The card: Windows formats some cards without a partition table (FAT32 from sector 0). U-Boot reads
that; rdinit falls back to mounting the whole device.
