#!/usr/bin/env python3
"""Show or change variables in an F900CAN U-Boot environment block.

The environment lives at SPI NOR offset 0x80000, size 0x20000: a 4-byte little-endian CRC32
followed by the data, with the CRC covering bytes 4..0x20000.

Usage:
  uboot_env.py show ENV.bin
  uboot_env.py set  ENV.bin OUT.bin name=value [name=value ...]
"""
import struct
import sys
import zlib

ENV_SIZE = 0x20000
HDR = 4


def load(path):
    blob = open(path, "rb").read()
    if len(blob) != ENV_SIZE:
        sys.exit(f"{path}: expected {ENV_SIZE:#x} bytes, got {len(blob):#x}")
    stored = struct.unpack("<I", blob[:HDR])[0]
    calc = zlib.crc32(blob[HDR:]) & 0xFFFFFFFF
    if stored != calc:
        sys.exit(f"{path}: CRC mismatch (stored {stored:#010x}, calculated {calc:#010x})")
    return blob[HDR:]


def parse(data):
    # Variables are NUL-separated "name=value" strings, ended by an empty string.
    # Keep any leading NUL bytes as found: this board's block starts with one.
    lead = len(data) - len(data.lstrip(b"\0"))
    out = []
    for item in data[lead:].split(b"\0"):
        if not item:
            break
        name, _, value = item.partition(b"=")
        out.append((name.decode(), value.decode()))
    return lead, out


def build(lead, pairs):
    body = b"\0" * lead + b"".join(f"{n}={v}".encode() + b"\0" for n, v in pairs) + b"\0"
    if len(body) > ENV_SIZE - HDR:
        sys.exit("environment too large")
    body = body.ljust(ENV_SIZE - HDR, b"\0")
    return struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF) + body


def main(argv):
    if len(argv) >= 2 and argv[0] == "show":
        _, pairs = parse(load(argv[1]))
        for n, v in pairs:
            print(f"{n}={v}")
    elif len(argv) >= 4 and argv[0] == "set":
        lead, pairs = parse(load(argv[1]))
        d = dict(pairs)
        order = [n for n, _ in pairs]
        for arg in argv[3:]:
            n, _, v = arg.partition("=")
            if n not in d:
                order.append(n)
            d[n] = v
        open(argv[2], "wb").write(build(lead, [(n, d[n]) for n in order]))
        load(argv[2])  # re-check the CRC of what we wrote
        print(f"wrote {argv[2]}")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
