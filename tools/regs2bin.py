#!/usr/bin/env python3
"""Turn a register dump (from tools/grab_regs.py: "ADDR VALUE" hex lines) into a little-endian binary.

  regs2bin.py DUMP.txt BASE SIZE OUT.bin

Fails if any 32-bit word in [BASE, BASE+SIZE) is missing (the serial link sometimes garbles a line:
capture again rather than guess).
"""
import struct
import sys

dump, base, size, out = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0), sys.argv[4]
regs = {}
for line in open(dump):
    a, v = line.split()
    regs[int(a, 16)] = int(v, 16)
missing = [a for a in range(base, base + size, 4) if a not in regs]
if missing:
    sys.exit("%d words missing, first at 0x%08x" % (len(missing), missing[0]))
with open(out, "wb") as f:
    for a in range(base, base + size, 4):
        f.write(struct.pack("<I", regs[a]))
print("wrote %s: %d bytes from 0x%08x" % (out, size, base))
