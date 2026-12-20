#!/usr/bin/env python3
"""Rasterises tools/preview dumps into PNGs (flat-shaded triangles, PIL text) for a quick look at
the UI on a PC. It is an approximation of what Xenos draws, for layout and colour review only."""
import glob
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 1280, 720


def rasterise(path, out):
    img = np.zeros((H, W, 3), np.float32)
    texts = []
    for line in open(path, encoding="latin-1"):
        if line.startswith("T "):
            v = list(map(float, line.split()[1:]))
            xs = [(v[0] + 1) * W / 2, (v[2] + 1) * W / 2, (v[4] + 1) * W / 2]
            ys = [(1 - v[1]) * H / 2, (1 - v[3]) * H / 2, (1 - v[5]) * H / 2]
            r, g, b, a = v[6:10]
            x0, x1 = max(int(min(xs)), 0), min(int(max(xs)) + 1, W)
            y0, y1 = max(int(min(ys)), 0), min(int(max(ys)) + 1, H)
            if x0 >= x1 or y0 >= y1 or a <= 0:
                continue
            px, py = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
            d = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if abs(d) < 1e-9:
                continue
            l0 = ((ys[1] - ys[2]) * (px - xs[2]) + (xs[2] - xs[1]) * (py - ys[2])) / d
            l1 = ((ys[2] - ys[0]) * (px - xs[2]) + (xs[0] - xs[2]) * (py - ys[2])) / d
            m = (l0 >= 0) & (l1 >= 0) & (l0 + l1 <= 1)
            region = img[y0:y1, x0:x1]
            region[m] = region[m] * (1 - a) + np.array([r, g, b], np.float32) * a
        elif line.startswith("S "):
            parts = line.rstrip("\n").split(" ", 8)
            texts.append((float(parts[1]), float(parts[2]), int(parts[3]),
                          tuple(float(c) for c in parts[4:8]), parts[8].replace("\x1f", "\n")))
    out_img = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8)).convert("RGBA")
    layer = Image.new("RGBA", out_img.size)
    draw = ImageDraw.Draw(layer)
    fonts = {}
    for x, y, scale, (r, g, b, a), s in texts:
        if scale not in fonts:
            try:
                fonts[scale] = ImageFont.truetype("DejaVuSansMono.ttf", 16 * scale)
            except OSError:
                fonts[scale] = ImageFont.load_default()
        draw.multiline_text((x, y), s, font=fonts[scale], spacing=4 * scale,
                            fill=(int(r * 255), int(g * 255), int(b * 255), int(a * 255)))
    Image.alpha_composite(out_img, layer).convert("RGB").save(out)


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "."
    for path in sorted(glob.glob(os.path.join(folder, "*.txt"))):
        rasterise(path, path[:-4] + ".png")
        print(path[:-4] + ".png")


if __name__ == "__main__":
    main()
