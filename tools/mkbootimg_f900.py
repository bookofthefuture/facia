#!/usr/bin/env python3
"""Pack a zImage into an Android v0 boot image laid out like the F900CAN's stock one.

Stock header (boot partition, SPI NOR 0xA0000): page 2048, kernel at 0x40008000, a 12-byte dummy
ramdisk ("ramdisk.img\\n") at 0x41000000, second 0x40f00000, tags 0x40000100, name
"v553-f900_1024x6", empty cmdline (U-Boot builds bootargs from its environment).

Usage: mkbootimg_f900.py zImage boot.img [ramdisk.cpio.gz]

With no ramdisk, the stock 12-byte dummy is used (as the stock image does). CMDLINE in the
environment goes into the header's cmdline field, which U-Boot appends to its bootargs (used for
a one-off boot with spi_nor_writable=1; normal images leave it empty).
"""
import os
import hashlib
import struct
import sys

PAGE = 2048
BOOT_PARTITION = 2304 * 1024


def pad(b):
    return b + b"\0" * (-len(b) % PAGE)


def main(zimage, out, ramdisk_path=None):
    kernel = open(zimage, "rb").read()
    ramdisk = open(ramdisk_path, "rb").read() if ramdisk_path else b"ramdisk.img\n"
    # Android v0 id: SHA-1 over kernel, its size, ramdisk, its size, second, its size.
    sha = hashlib.sha1()
    for blob in (kernel, ramdisk, b""):
        sha.update(blob)
        sha.update(struct.pack("<I", len(blob)))
    hdr = b"ANDROID!" + struct.pack(
        "<10I", len(kernel), 0x40008000, len(ramdisk), 0x41000000, 0, 0x40F00000,
        0x40000100, PAGE, 0, 0)
    cmdline = os.environ.get("CMDLINE", "").encode()
    assert len(cmdline) < 512, "cmdline too long"
    hdr += b"v553-f900_1024x6".ljust(16, b"\0") + cmdline.ljust(512, b"\0")
    hdr += sha.digest().ljust(32, b"\0") + b"".ljust(1024, b"\0")
    img = pad(hdr) + pad(kernel) + pad(ramdisk)
    open(out, "wb").write(img)
    fits = "fits" if len(img) <= BOOT_PARTITION else "DOES NOT FIT"
    print(f"{out}: {len(img)} bytes; {fits} in the {BOOT_PARTITION}-byte boot partition")


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    main(*sys.argv[1:])
