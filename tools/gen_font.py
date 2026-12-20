#!/usr/bin/env python3
"""Bakes ColdChromeBox360's UI fonts into src/ui/font_data.h (ui_blades).

    python3 tools/gen_font.py            # rewrites src/ui/font_data.h

The console build never runs this: the generated header is committed, so a build needs only the C
compiler. Fonts: Roboto (variable, wdth + wght axes; SIL Open Font License 1.1, tools/fonts/OFL-Roboto.txt),
the humanist sans the reference renders in ui_concepts/ were drawn with.

Each face in FACES is rasterised by FreeType through Pillow (hinted, 8-bit antialiased coverage) at one
pixel size, so text drawn 1:1 on the 1280x720 target is as crisp as the references. Optional extra
sets per face:
  stroke  - the glyph dilated by n px (dark rims under the chrome logo lettering)
  halo    - the glyph dilated and Gaussian-blurred (soft glows and drop shadows)
All glyph bitmaps are shelf-packed into one 8-bit coverage image, ATLAS_W wide, stored zero-run-length
encoded; src/ui/atlas.c expands it into the alpha channel of the UI texture at start-up.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_DIR = os.path.join(ROOT, "tools", "fonts")
OUT = os.path.join(ROOT, "src", "ui", "font_data.h")
ATLAS_W = 1024

# Code points: printable ASCII, then the punctuation the reference renders use.
EXTRA = "\u2022\u00b7\u2013\u2014\u2026\u2192\u2190\u00d7\u00b0\u00b5"
CHARS = sorted([chr(c) for c in range(32, 127)] + list(EXTRA))
# Stroke and halo sets only carry what logos and tab labels use.
DECOR_CHARS = sorted(set(" ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.v"))
# The logo faces carry only the letters of "COLDCHROMEBOX 360 v1.0".
LOGO_CHARS = sorted(set(" COLDHRMEBX3601v."))

# (enum name, file, weight, width %, pixel size, stroke px, halo px)
FACES = [
    ("R11", "Roboto-VF.ttf", 400, 100, 11, 0, 0),
    ("R12", "Roboto-VF.ttf", 400, 100, 12, 0, 0),
    ("R13", "Roboto-VF.ttf", 400, 100, 13, 0, 0),
    ("R14", "Roboto-VF.ttf", 400, 100, 14, 0, 0),
    ("R15", "Roboto-VF.ttf", 400, 100, 15, 0, 0),
    ("R16", "Roboto-VF.ttf", 400, 100, 16, 0, 0),
    ("R18", "Roboto-VF.ttf", 400, 100, 18, 0, 0),
    ("B9", "Roboto-VF.ttf", 700, 100, 9, 0, 0),
    ("B10", "Roboto-VF.ttf", 700, 100, 10, 0, 0),
    ("M10", "Roboto-VF.ttf", 500, 100, 10, 0, 0),
    ("M11", "Roboto-VF.ttf", 500, 100, 11, 0, 0),
    ("M12", "Roboto-VF.ttf", 500, 100, 12, 0, 0),
    ("M13", "Roboto-VF.ttf", 500, 100, 13, 0, 0),
    ("M14", "Roboto-VF.ttf", 500, 100, 14, 0, 0),
    ("M15", "Roboto-VF.ttf", 500, 100, 15, 0, 0),
    ("M16", "Roboto-VF.ttf", 500, 100, 16, 0, 0),
    ("M17", "Roboto-VF.ttf", 500, 100, 17, 0, 0),
    ("M18", "Roboto-VF.ttf", 500, 100, 18, 0, 0),
    ("M20", "Roboto-VF.ttf", 500, 100, 20, 0, 0),
    ("B12", "Roboto-VF.ttf", 700, 100, 12, 0, 0),
    ("B14", "Roboto-VF.ttf", 700, 100, 14, 0, 0),
    ("B16", "Roboto-VF.ttf", 700, 100, 16, 0, 0),
    ("B18", "Roboto-VF.ttf", 700, 100, 18, 0, 0),
    ("B20", "Roboto-VF.ttf", 700, 100, 20, 0, 0),
    ("B22", "Roboto-VF.ttf", 700, 100, 22, 0, 0),
    ("B24", "Roboto-VF.ttf", 700, 100, 24, 0, 0),
    ("B28", "Roboto-VF.ttf", 700, 100, 28, 0, 0),
    # Blade tab labels: condensed semibold caps with a soft halo (rotated +-90 degrees).
    ("TAB21", "Roboto-VF.ttf", 600, 85, 21, 0, 3),
    ("TAB26", "Roboto-VF.ttf", 600, 80, 26, 0, 3),
    ("TAB30", "Roboto-VF.ttf", 800, 85, 31, 0, 4),
    # Logo lettering, one face per header layout (fitted to the references' cap height and length):
    # heavy, with a dark stroke rim and an outer halo; only the letters of the name are baked.
    ("LOGO41", "Roboto-VF.ttf", 700, 80, 41, 2, 4, LOGO_CHARS),   # 01 Sequencer, 02 Crate Digger
    ("LOGO30", "Roboto-VF.ttf", 700, 95, 30, 2, 3, LOGO_CHARS),   # 03 Song Player
    ("LOGO56", "Roboto-VF.ttf", 800, 100, 56, 2, 5, LOGO_CHARS),  # 04 Drum Synths, Synth Rack
    ("LOGO45", "Roboto-VF.ttf", 500, 80, 45, 2, 4, LOGO_CHARS),   # 05 Arranger
    ("LOGO51", "Roboto-VF.ttf", 750, 80, 51, 2, 5, LOGO_CHARS),   # Community feed + hub
    ("LOGO42", "Roboto-VF.ttf", 800, 85, 42, 2, 4, LOGO_CHARS),   # 12 Media Vault
    ("LOGO22", "Roboto-VF.ttf", 600, 90, 22, 1, 2, LOGO_CHARS),   # compact headers (Quick Menu)
]


def load_face(path, weight, width, size):
    font = ImageFont.truetype(path, size)
    axes = font.get_variation_axes()
    values = []
    for axis in axes:
        name = axis["name"].decode() if isinstance(axis["name"], bytes) else axis["name"]
        values.append(weight if name == "Weight" else width if name == "Width" else axis["default"])
    font.set_variation_by_axes(values)
    return font


def has_glyph(font, ch, notdef):
    if ch == " ":
        return True
    try:
        m = font.getmask(ch)
    except Exception:
        return False
    return bytes(m) != notdef or m.size != notdef_size(font)


_nd = {}


def notdef_size(font):
    return _nd[id(font)]


ARROWS = "\u2190\u2192"


def render_arrow(font, ch):
    """Roboto has no arrows: draw one at x-height in the face's stroke weight (supersampled)."""
    xh = -font.getbbox("x", anchor="ls")[1]
    stem = max(1.0, font.getbbox("l", anchor="ls")[2] - font.getbbox("l", anchor="ls")[0])
    adv = font.getlength("0") * 1.25
    s = 4
    w, h = int(adv * s) + 4, int(xh * s) + 8
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    cy = h / 2
    x0, x1 = 0.12 * adv * s, 0.88 * adv * s
    head = xh * 0.42 * s
    sw = stem * 0.75 * s
    if ch == "\u2192":
        d.line([(x0, cy), (x1 - sw * 0.5, cy)], fill=255, width=int(sw))
        d.line([(x1 - head, cy - head), (x1, cy), (x1 - head, cy + head)], fill=255, width=int(sw), joint="curve")
    else:
        d.line([(x0 + sw * 0.5, cy), (x1, cy)], fill=255, width=int(sw))
        d.line([(x0 + head, cy - head), (x0, cy), (x0 + head, cy + head)], fill=255, width=int(sw), joint="curve")
    img = img.resize((w // s, h // s), Image.BOX)
    bbox = img.getbbox()
    img = img.crop(bbox)
    oy = -int(round(xh * 0.5 + (h // s) / 2 - bbox[1]))
    return img, bbox[0], -int(round(xh / 2)) - (h // s) // 2 + bbox[1], adv


def render(font, ch, stroke, halo):
    """Returns (bitmap L image or None, x offset, y offset from pen/baseline, advance)."""
    if ch in ARROWS and getattr(font, "_cc_no_arrows", False):
        return render_arrow(font, ch)
    advance = font.getlength(ch)
    ascent, descent = font.getmetrics()
    pad = stroke + halo * 3 + 2
    l, t, r, b = font.getbbox(ch, anchor="ls", stroke_width=stroke)
    if r <= l or b <= t:
        return None, 0, 0, advance
    w, h = r - l + 2 * pad, b - t + 2 * pad
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    d.text((pad - l, pad - t), ch, font=font, fill=255, anchor="ls", stroke_width=stroke, stroke_fill=255)
    ox, oy = l - pad, t - pad
    if halo:
        # Halos are blurred anyway: keep them at half resolution (drawn scaled 2x), a quarter of the texels.
        img = img.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(halo * 0.6))
        if ox % 2:
            img = img.crop((-1, 0, w, h)); ox -= 1
        if oy % 2:
            img = img.crop((0, -1, img.size[0], h)); oy -= 1
        img = img.resize(((img.size[0] + 1) // 2, (img.size[1] + 1) // 2), Image.BOX)
        bbox = img.getbbox()
        if not bbox:
            return None, 0, 0, advance
        img = img.crop(bbox)
        return img, ox + 2 * bbox[0], oy + 2 * bbox[1], advance
    bbox = img.getbbox()
    if not bbox:
        return None, 0, 0, advance
    img = img.crop(bbox)
    return img, ox + bbox[0], oy + bbox[1], advance


def main():
    glyph_rows = []  # per glyph: (cp, ox, oy, w, h, ax, ay, adv64)
    faces_out = []
    bitmaps = []  # (img, glyph index)
    for face in FACES:
        name, file, weight, width, size, stroke, halo = face[:7]
        charset = face[7] if len(face) > 7 else CHARS
        font = load_face(os.path.join(FONT_DIR, file), weight, width, size)
        nd = font.getmask("\uffff")
        _nd[id(font)] = nd.size
        notdef = bytes(nd)
        ascent, descent = font.getmetrics()
        cap = -font.getbbox("H", anchor="ls")[1]
        xh = -font.getbbox("x", anchor="ls")[1]
        sets = [("fill", 0, 0)]
        if stroke:
            sets.append(("stroke", stroke, 0))
        if halo:
            sets.append(("halo", 0, halo))
        firsts = {}
        counts = {}
        chars = [c for c in charset if has_glyph(font, c, notdef)]
        if charset is CHARS and not any(c in chars for c in ARROWS):
            font._cc_no_arrows = True
            chars = sorted(chars + list(ARROWS))
        for kind, st, ha in sets:
            firsts[kind] = len(glyph_rows)
            subset = chars if kind == "fill" else [c for c in DECOR_CHARS if c in chars]
            counts[kind] = len(subset)
            for ch in subset:
                img, ox, oy, adv = render(font, ch, st, ha)
                idx = len(glyph_rows)
                glyph_rows.append([ord(ch), ox, oy, img.size[0] if img else 0, img.size[1] if img else 0, 0, 0,
                                   int(round(adv * 64))])
                if img:
                    bitmaps.append((img, idx))
        faces_out.append(dict(name=name, size=size, ascent=ascent, descent=descent, cap=cap, xh=xh,
                              count=len(chars), first=firsts["fill"], stroke_count=counts.get("stroke", 0),
                              halo_count=counts.get("halo", 0), stroke=firsts.get("stroke", -1),
                              halo=firsts.get("halo", -1), halo_px=halo, stroke_px=stroke))

    # Shelf packing, tallest first, 1 px gutter so linear filtering never bleeds a neighbour in.
    order = sorted(bitmaps, key=lambda b: (-b[0].size[1], -b[0].size[0]))
    x = y = shelf = 1
    shelf_h = 0
    for img, idx in order:
        w, h = img.size
        if x + w + 1 > ATLAS_W:
            y += shelf_h + 1
            x = 1
            shelf_h = 0
        glyph_rows[idx][5] = x
        glyph_rows[idx][6] = y
        x += w + 1
        shelf_h = max(shelf_h, h)
    atlas_h = y + shelf_h + 1
    atlas_h = (atlas_h + 3) & ~3
    atlas = Image.new("L", (ATLAS_W, atlas_h), 0)
    for img, idx in bitmaps:
        atlas.paste(img, (glyph_rows[idx][5], glyph_rows[idx][6]))
    raw = atlas.tobytes()

    # Zero-run-length: 0x00 n = n zero bytes (1..255); anything else is a literal coverage byte.
    enc = bytearray()
    i = 0
    while i < len(raw):
        if raw[i] == 0:
            n = 1
            while i + n < len(raw) and raw[i + n] == 0 and n < 255:
                n += 1
            enc += bytes((0, n))
            i += n
        else:
            enc.append(raw[i])
            i += 1

    with open(OUT, "w") as f:
        f.write("// Generated by tools/gen_font.py - do not edit. Roboto, SIL Open Font License 1.1\n")
        f.write("// (tools/fonts/OFL-Roboto.txt). Baked glyph coverage for the ColdChromeBox360 UI.\n")
        f.write("#ifndef CC_FONT_DATA_H\n#define CC_FONT_DATA_H\n\n#include <stdint.h>\n\n")
        f.write(f"#define CC_FONT_ATLAS_W {ATLAS_W}\n#define CC_FONT_ATLAS_H {atlas_h}\n")
        f.write(f"#define CC_FONT_GLYPHS {len(glyph_rows)}\n#define CC_FONT_RLE_BYTES {len(enc)}\n\n")
        f.write("typedef enum {\n")
        for fo in faces_out:
            f.write(f"\tCC_FONT_{fo['name']},\n")
        f.write("\tCC_FONT_COUNT,\n} cc_font_id_t;\n\n")
        f.write("typedef struct {\n\tuint16_t cp;\n\tint8_t ox, oy; // bitmap top-left from the pen on the baseline\n"
                "\tuint8_t w, h;\n\tuint16_t ax, ay; // atlas position\n\tuint16_t adv64; // advance, 1/64 px\n"
                "} cc_glyph_t;\n\n")
        f.write("typedef struct {\n\tuint8_t size, ascent, descent, cap, xheight, stroke_px, halo_px;\n"
                "\tuint16_t count, stroke_count, halo_count; // glyphs per set, each sorted by code point\n"
                "\tint16_t first, stroke_first, halo_first; // -1 when the set is absent\n"
                "} cc_font_face_t;\n\n// Halo glyphs are stored at half resolution: draw them at twice w and h.\n\n")
        f.write("extern const cc_font_face_t cc_font_faces[CC_FONT_COUNT];\n"
                "extern const cc_glyph_t cc_font_glyphs[CC_FONT_GLYPHS];\n"
                "extern const uint8_t cc_font_rle[CC_FONT_RLE_BYTES];\n\n"
                "// Exactly one translation unit (src/ui/atlas.c) defines the tables.\n"
                "#ifdef CC_FONT_DATA_IMPLEMENTATION\n\n")
        f.write("const cc_font_face_t cc_font_faces[CC_FONT_COUNT] = {\n")
        for fo in faces_out:
            f.write(f"\t{{ {fo['size']}, {fo['ascent']}, {fo['descent']}, {fo['cap']}, {fo['xh']}, {fo['stroke_px']}, "
                    f"{fo['halo_px']}, {fo['count']}, {fo['stroke_count']}, {fo['halo_count']}, {fo['first']}, {fo['stroke']}, {fo['halo']} }}, // {fo['name']}\n")
        f.write("};\n\nconst cc_glyph_t cc_font_glyphs[CC_FONT_GLYPHS] = {\n")
        for g in glyph_rows:
            f.write(f"\t{{ {g[0]}, {g[1]}, {g[2]}, {g[3]}, {g[4]}, {g[5]}, {g[6]}, {g[7]} }},\n")
        f.write("};\n\nconst uint8_t cc_font_rle[CC_FONT_RLE_BYTES] = {\n")
        for j in range(0, len(enc), 24):
            f.write("\t" + ", ".join(str(v) for v in enc[j:j + 24]) + ",\n")
        f.write("};\n\n#endif // CC_FONT_DATA_IMPLEMENTATION\n\n#endif\n")
    print(f"{OUT}: {len(faces_out)} faces, {len(glyph_rows)} glyphs, atlas {ATLAS_W}x{atlas_h}, "
          f"{len(raw)} -> {len(enc)} bytes")
    if "--png" in sys.argv:
        atlas.save("/tmp/cc_font_atlas.png")


if __name__ == "__main__":
    main()
