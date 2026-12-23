#!/usr/bin/env python3
"""Convert a raw NV12 frame to PNG (half size).  nv12png.py IN.nv12 OUT.png [W H]"""
import sys
import numpy as np
from PIL import Image
w, h = (int(sys.argv[3]), int(sys.argv[4])) if len(sys.argv) > 4 else (1280, 720)
d = np.fromfile(sys.argv[1], dtype=np.uint8)
Y = d[:w * h].reshape(h, w).astype(float)
uv = d[w * h:w * h * 3 // 2].reshape(h // 2, w // 2, 2).astype(float)
U = np.repeat(np.repeat(uv[:, :, 0], 2, 0), 2, 1) - 128
V = np.repeat(np.repeat(uv[:, :, 1], 2, 0), 2, 1) - 128
R, G, B = Y + 1.402 * V, Y - 0.344 * U - 0.714 * V, Y + 1.772 * U
Image.fromarray(np.clip(np.dstack([R, G, B]), 0, 255).astype(np.uint8)).resize((w // 2, h // 2)).save(sys.argv[2])
print("Y mean %.1f  U %.1f  V %.1f" % (Y.mean(), U.mean(), V.mean()))
