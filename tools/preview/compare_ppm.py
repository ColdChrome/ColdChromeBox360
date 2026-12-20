#!/usr/bin/env python3
"""Compares two preview directories (PPM frames from preview_dump) pixel by pixel.

    python3 tools/preview/compare_ppm.py build/preview_before build/preview

Prints, per frame, the largest channel difference and how many pixels differ by more than 2 and 8
levels, so renderer optimisations can show they leave the picture unchanged."""
import sys, os
from PIL import Image, ImageChops

a_dir, b_dir = sys.argv[1], sys.argv[2]
worst = 0
for name in sorted(os.listdir(a_dir)):
    if not name.endswith('.ppm'):
        continue
    pb = os.path.join(b_dir, name)
    if not os.path.exists(pb):
        print(f'{name}: missing'); continue
    a = Image.open(os.path.join(a_dir, name)).convert('RGB')
    b = Image.open(pb).convert('RGB')
    d = ImageChops.difference(a, b)
    px = d.getdata()
    m = max(max(p) for p in px)
    n2 = sum(1 for p in px if max(p) > 2)
    n8 = sum(1 for p in px if max(p) > 8)
    worst = max(worst, m)
    print(f'{name:40s} max {m:3d}  >2: {n2:6d}  >8: {n8:6d}')
print('worst', worst)
