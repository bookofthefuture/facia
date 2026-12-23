#!/usr/bin/env python3
"""Make a brand pack's boot logo from facia-dash's splash render, without the car name, so the logo
sits exactly where facia-dash's splash puts it (no jump at hand-over) and one image fits every car.

  FACIA_BRAND_DIR=PACK facia-dash --headless --screen splash --at 1500 --shot splash.ppm
  python3 tools/make_bootlogo.py splash.png PACK/bootlogo.jpg

Output: 1024x600 baseline JPEG, 4:2:0 (as stock's), well under the partition's 128 KB.
Install on the board with initramfs/bootlogo-write.
"""
import sys
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
im = Image.open(src).convert("RGB")
w, h = im.size
assert (w, h) == (1024, 600), "expected a 1024x600 splash render"
px = im.load()
# rows with anything brighter than the background, grouped into bands: shield, wordmark, car name
rows = [y for y in range(h) if any(sum(px[x, y]) > 60 for x in range(0, w, 2))]
bands = []
for y in rows:
    if bands and y - bands[-1][1] <= 3:
        bands[-1][1] = y
    else:
        bands.append([y, y])
assert len(bands) == 3, f"expected shield, wordmark and car name, found {bands}"
y0, y1 = bands[2]
for y in range(y0 - 2, y1 + 3):
    for x in range(w):
        px[x, y] = (0, 0, 0)
im.save(dst, quality=92, subsampling=2, optimize=False, progressive=False)
