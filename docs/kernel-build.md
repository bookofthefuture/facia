# Custom kernel for the F900CAN

Decision and goals: see [`usb-can-and-audio.md`](usb-can-and-audio.md).

## Source

- YuzukiHD **TinyVision** SDK, shallow clone in `tools/third_party/TinyVision` (git-ignored, about 6.5 GB).
- `kernel/linux-4.9`: **4.9.191**, an exact version match with stock. It has `sun8iw21p1smp_nor_defconfig`
  for SPI-NOR boards like ours.

## Stock kernel facts to match

- vermagic `4.9.191 preempt mod_unload ARMv7 p2v8`, no `MODVERSIONS`. Keep this so the stock vendor
  modules stand a chance of loading: `p1_mipi` (a camera sensor, not the display), `gpio_detection`,
  `amux`, `tp9950`, `8733bs` and friends.
- Built with OpenWrt/Linaro GCC 6.4 (2017.11).
- The kernel ships as an Android boot image in the `boot` partition (mtdblock2): kernel only, with a
  12-byte dummy ramdisk. The **device tree comes from U-Boot** (`working_fdt`), not from the boot image.

## Drivers: SDK vs board

| Board needs | In SDK? |
|---|---|
| CAN core, `slcan`, `gs_usb`, `cdc-acm`, `snd-usb-audio` | yes (mainline drivers), just need enabling |
| Techpoint `tp9950` camera decoder | yes (`sunxi-vin` sensor) |
| Realtek `8733bs` Wi-Fi | yes |
| **Display panel `sh070_gh7702`** (MIPI DSI, 4 lanes, 1024×600, 51 MHz dclk) | **no**: vendor addition, built into the stock kernel |
| `p1_mipi`, `gpio_detection`, `amux` | no; reuse the stock `.ko` files |

The panel driver is the main gap. Its DSI init sequence will have to be recovered from the stock
kernel image (it sits next to the `sh070_gh7702` string) and written as a disp2 LCD driver.

## Build (2026-12-19)

- Toolchain: Bootlin `armv7-eabihf--glibc--stable-2018.02-2` (GCC 6.4.0), in `tools/third_party/toolchain/`.
  Linaro's old release site is gone; GCC 13 from Ubuntu is too new for 4.9.
- Kernel: `sun8iw21p1smp_nor_defconfig`, plus IKCONFIG, BLK_DEV_INITRD/RD_GZIP, and as modules
  CAN/CAN_RAW/CAN_BCM/CAN_GW/CAN_DEV/CAN_SLCAN/CAN_GS_USB, USB_ACM, USB_SERIAL (CH341/CP210X/FTDI),
  SND_USB_AUDIO. Built out of tree in `build/kernel-f900can` with `LOCALVERSION=` so the release is
  exactly `4.9.191`; vermagic matches stock (`preempt mod_unload ARMv7 p2v8`).
- zImage is **3.3 MB vs stock 2.3 MB**. That's fine for SD testing, but it must be slimmed (config
  closer to stock) before it fits the 2304 KB boot partition.
- Test initramfs: static BusyBox 1.36.1 (`build/busybox`), [`initramfs/rdinit`](../initramfs/rdinit) and the
  modules in [`initramfs/modules-load`](../initramfs/modules-load). `tools/build_test_bootimg.sh` builds
  `build/test-boot.img` (about 4.6 MB) using [`tools/mkbootimg_f900.py`](../tools/mkbootimg_f900.py), which
  reproduces the stock boot image byte-for-byte when given the stock zImage.

## Test loop (no flash writes)

U-Boot has `mmc`, `fatload`, `bootm`. Copy `build/test-boot.img` to a FAT32 microSD card as `boot.img`. **Don't use the FEL card**: its
boot sector would send the board into FEL instead. Then at the `=>` prompt:

```
sunxi_card0_probe
fatload mmc 0 44800000 boot.img
run setargs_nor
bootm 44800000
```

The flash copy stays untouched; power-cycle to return to stock.

## Test hardware (2026-12-19)

- CAN: a spare **FYSETC UCAN** (SLCAN firmware).
- Audio: a **cheap USB sound card** for testing only. The final DAC hasn't been chosen and no purchase
  is planned yet, so stick to generic USB Audio Class support (`snd-usb-audio`) and don't tune for a specific model.

## Results

### 2026-12-19: first boot from SD
- Loaded with `sunxi_card0_probe` then `fatload mmc 0 44800000 boot.img`; `run setargs_nor`; `bootm 44800000`.
  **Without `sunxi_card0_probe` first, `fatload` crashes U-Boot** (data abort): it doesn't initialise MMC when booting from NOR.
- Kernel boots, the initramfs shell comes up on UART0, the microSD mounts on `/mnt/sd`, and **all 16 modules
  load** (CAN, SLCAN, gs_usb, cdc-acm, USB serial, snd-usb-audio).
- **No sound cards**: the NOR defconfig lacks the on-board codec.

### 2026-12-19: build #4, audio and USB host
- Stock uses the **`sunxi_v2` audio framework** (`sunxi-snd-codec`, `sunxi-snd-mach`, `plat-aaudio`,
  `plat-daudio`), not the older `sound/soc/sunxi` one; enabling the old `SND_SUNXI_SOC_SUN8IW21_CODEC`
  builds nothing. Enabled `SND_SOC_SUNXI_AAUDIO` + `SND_SOC_SUNXI_DAUDIO` instead.
- Result: card 0 `audiocodec` (on-board codec) and card 1 `snddaudio0` (I2S), the same numbering
  the stock app expects (`hw:0`, `hw:1`). A USB sound card will be card 2.
- USB host is up: `sunxi-ehci` bus 1 (high-speed) and `sunxi-ohci` bus 2, one root port each.
  `drvvbus` uses a dummy regulator, i.e. no VBUS switching, as the DT suggested.
- USB devices are not tested yet: waiting for a PD pass-through hub, since the single USB-C port is also the power input.

## Remote console

[`tools/console.py`](../tools/console.py): a daemon holds `/dev/ttyUSB0` (the CH340 passed through with
`usbipd attach --wsl --busid <id> --auto-attach`), logs everything to `build/console.log` and takes
input via a FIFO; `send`, `spam` (to catch the U-Boot countdown) and `tail` subcommands.
**Fast image updates without a card swap:** from the test initramfs shell, `stty 1500000` (exact divisor of
the 24 MHz UART clock), restart the daemon with `--baud 1500000`, then
`console.py upload build/test-boot.img /mnt/sd/boot.img` (base64 + MD5 check): 4.6 MB in about 75 s.
After a reset the board is back at 115200.

On 2026-12-19 the link once went silent without any error after the board was power-cycled; the cause is unknown.
Unplugging and reattaching the adapter fixed it.

## Display panel driver (2026-12-19)

Reconstructed the vendor `sh070_gh7702` driver from the stock kernel ([`kernel/panel/`](../kernel/panel/)):
- The `__lcd_panel` struct sits at Image offset `0x91abd4` (VA `0xc0922bd4`): the name, then `cfg_panel_info`
  `0xc03283f4`, `cfg_open_flow` `0xc03282a0`, `cfg_close_flow` `0xc03281ac`, `user_defined` `0xc03281a4`.
- The helper calls were identified by matching their address order to `lcd/lcd_source.c` (no kallsyms in stock).
- Init: `dsi_clk_enable`, 10 ms, then a **176-entry DCS table** at VA `0xc0922388` (entries
  `{u16 cmd; u32 len; u8 para[4]}`, `0xFFFE` = delay, `0xFFFC` = end): page-select `0xEE` banks 0–8 and 0x0F,
  then `0x11`, 120 ms, `0x29`. Extracted verbatim into `sh070_gh7702_init_table.inc`.
- Power-on: `pin_cfg(1)`, `power_enable(0)`, 10 ms, reset (gpio0) 1/0/1 at 100 ms steps, gpio1 high, 120 ms.
- Panel info: identity gamma (enabled) and the template cmap. A vendor-only helper that stores four
  default values of 50 is omitted.
- [`tools/install_panel_driver.sh`](../tools/install_panel_driver.sh) copies it into the SDK and registers it;
  `CONFIG_LCD_SUPPORT_SH070_GH7702=y`. Timings still come from the board DT (`lcd0`).
- Status (2026-12-19, build #5): **panel lights up** with our driver. `/dev/fb0` is 1024×600 (virtual 1024×1200), 32 bpp, stride 4096; `disp_device_attached_and_enable` logged. Colour bars and border correct.
- **Start-up glitch:** after boot, static short horizontal dashes appear in gradients (a different spread
  each boot). The framebuffer reads back byte-exact, DE reports `err:0 skip:0`, and the TCON built-in
  pattern is clean. Toggling the TCON source select (`echo 2`, then `echo 0` to
  `/sys/class/disp/disp/attr/colorbar`, i.e. `tcon0_ctl.src_sel`) **clears them every time**. Workaround in
  `initramfs/rdinit`, run in the background once `sys` reports a non-zero fps, plus 500 ms (the display enables at ~1.06 s, after the script has finished loading modules). TODO: find why the SDK display core needs this when stock doesn't (same panel
  open flow), and fix it in the kernel.
- The TCON built-in greyscale pattern showed slight vertical wobble; the normal DE image is steady.
- **Parked (2026-12-19).** A delayed automatic toggle at boot (once fps > 0, plus 500 ms) did **not** reliably
  clear the dashes, and the toggle caused a visible glitch, so it was removed from `initramfs/rdinit`. So the
  toggle is not a deterministic fix: it re-rolls the outcome, which is clean only some of the time. The root
  cause is still open; next step is to diff the SDK disp/TCON/DSI enable path against the stock kernel's.

## Touch (Goodix GT911)

- `twi2` (i2c-2), address 0x5d; reset PH8, int PH7 (from the stock device tree, `ctp0`). The GT911 has its own
  ribbon (the second connector, not a camera); it does not answer on I2C until that is plugged in.
- Chip: product ID "9147", firmware 0x1040, config version 0x64, 1024x600. Config backed up to
  `firmware/gt911-config-v0x64.bin` (186 bytes from 0x8047, checksum OK).
- The SDK `goodix.c` writes a built-in **GT5688 720x1280** config at every probe. On the first boot that ran it,
  the chip rejected it (its version 0x5a is older than 0x64), and the read-back matched. It also advertised a
  0..4096 range. `kernel/patches/0001-goodix-keep-chip-config-use-chip-resolution.patch` stops the write and
  takes the range from the chip (now 0..1023 x 0..599). `tools/install_panel_driver.sh` applies the patches.
- Input device `/dev/input/event0`.
- Corner test (2026-12-19): taps read (6,22) top-left, (1007,11) top-right, (1004,590) bottom-right,
  (523,328) centre. Axes match the framebuffer: no flip or swap needed. The bottom-left tap wasn't recorded.
