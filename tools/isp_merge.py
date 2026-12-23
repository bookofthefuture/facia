#!/usr/bin/env python3
"""Build an ISP600 load block from stock's tuning and our kernel's buffer addresses.

  isp_merge.py STOCK.bin OURS.bin OUT.bin

Both inputs are 0x7700-byte blocks captured with kernel/physdump (offsets = ISP register offsets).
Kept from OURS: the top/AHB control words (0x000-0x0ff, which the kernel manages), the save/load address
(0x114), the D3D buffer addresses (0x140-0x14c), and any other word where both blocks hold an
IOMMU-address-looking value (0x10000000-0x13ffffff, i.e. addresses >> 2) that differs. Everything else
(settings and tables) comes from STOCK.
"""
import struct
import sys

S = struct.unpack("<7616I", open(sys.argv[1], "rb").read())
O = struct.unpack("<7616I", open(sys.argv[2], "rb").read())
out = list(S)
kept = []
looks_addr = lambda v: 0x10000000 <= v < 0x14000000
for i in range(7616):
    off = i * 4
    keep = off < 0x100 or off == 0x114 or 0x140 <= off <= 0x14c
    if not keep and i < 1024 and S[i] != O[i] and looks_addr(S[i]) and looks_addr(O[i]):
        keep = True
    if keep and S[i] != O[i]:
        out[i] = O[i]
        kept.append(off)
open(sys.argv[3], "wb").write(struct.pack("<7616I", *out))
print("kept %d words from ours: %s" % (len(kept), " ".join("0x%03x" % k for k in kept)))
