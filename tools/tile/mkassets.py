#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/tile/assets.h: the tiled interface's anti-aliased fonts and icons.

  tools/tile/mkassets.py          # writes src/tile/assets.h (needs Pillow with FreeType)

Fonts: DejaVu Sans Mono (third_party/dejavu, Bitstream Vera licence), rendered
by FreeType at a few pixel sizes into 4-bit coverage (16 alpha levels), each
glyph cropped to its ink box. Icons: original line drawings, drawn here with
Pillow at 8x and box-filtered down to 4-bit coverage, so they are anti-aliased
the same way as the text. No artwork is copied from anywhere.

Layout of the generated data (tile/font.h reads it):
  Glyph { cp, x, y, w, h, off }  x/y: ink box offset from the pen position at
  the top of the line; off: byte offset of its rows in the font's data, two
  pixels per byte (high nibble first), each row padded to a whole byte.
"""
import os, sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "src", "tile", "assets.h")
REG = os.path.join(ROOT, "third_party", "dejavu", "DejaVuSansMono.ttf")
BOLD = os.path.join(ROOT, "third_party", "dejavu", "DejaVuSansMono-Bold.ttf")

ASCII = [chr(c) for c in range(0x20, 0x7F)]
EXTRA = list("°·…‹›▸×↑↓●")
DIGITS = list(" 0123456789.,:-+%/°")
CAPS = list("ABCDEFGHIJKLMNOPQRSTUVWXYZ")

# name, ttf, pixel size, characters
FONTS = [
    ("S", REG, 12, ASCII + EXTRA),     # captions, lists
    ("SB", BOLD, 12, ASCII + EXTRA),   # tile titles (small caps feel)
    ("M", REG, 15, ASCII + EXTRA),     # body
    ("MB", BOLD, 15, ASCII + EXTRA),   # emphasised body, chips
    ("L", BOLD, 24, ASCII + EXTRA),    # values
    ("XL", BOLD, 46, DIGITS + CAPS),   # the hero number / state word
]


def q4(v):  # 0..255 coverage -> 0..15
    return (v * 15 + 127) // 255


def pack(img):
    """4-bit rows of an 'L' image, two pixels per byte, high nibble first."""
    w, h = img.size
    px = img.load()
    out = bytearray()
    for y in range(h):
        row = [q4(px[x, y]) for x in range(w)]
        if w % 2:
            row.append(0)
        for i in range(0, len(row), 2):
            out.append(row[i] << 4 | row[i + 1])
    return bytes(out)


def font(name, path, size, chars):
    f = ImageFont.truetype(path, size)
    ascent, descent = f.getmetrics()
    adv = round(f.getlength("M"))
    line = ascent + descent
    glyphs, data = [], bytearray()
    for ch in sorted(set(chars), key=ord):
        img = Image.new("L", (adv * 3, line * 2), 0)
        ImageDraw.Draw(img).text((adv, 0), ch, font=f, fill=255)
        box = img.getbbox()
        if box is None:  # space
            glyphs.append((ord(ch), 0, 0, 0, 0, len(data)))
            continue
        x0, y0, x1, y1 = box
        crop = img.crop(box)
        glyphs.append((ord(ch), x0 - adv, y0, x1 - x0, y1 - y0, len(data)))
        data += pack(crop)
    return {"name": name, "adv": adv, "ascent": ascent, "line": line, "glyphs": glyphs, "data": bytes(data),
            "size": size}


# ---- icons: 8x supersampled line drawings --------------------------------------------------
SS = 8


def icon(size, draw_fn):
    big = Image.new("L", (size * SS, size * SS), 0)
    d = ImageDraw.Draw(big)
    draw_fn(d, size * SS, SS)
    small = big.resize((size, size), Image.BOX)
    return small


def _pulse(d, s, k):
    pts = [(0.06, .55), (.28, .55), (.38, .25), (.52, .85), (.64, .4), (.72, .55), (.94, .55)]
    d.line([(x * s, y * s) for x, y in pts], fill=255, width=int(1.7 * k), joint="curve")


def _cube(d, s, k):
    w = int(1.6 * k)
    c = [(.5, .1), (.88, .3), (.88, .72), (.5, .92), (.12, .72), (.12, .3)]
    d.polygon([(x * s, y * s) for x, y in c], outline=255, width=w)
    d.line([(.12 * s, .3 * s), (.5 * s, .5 * s), (.88 * s, .3 * s)], fill=255, width=w)
    d.line([(.5 * s, .5 * s), (.5 * s, .92 * s)], fill=255, width=w)


def _chip(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.24 * s, .24 * s, .76 * s, .76 * s], radius=.08 * s, outline=255, width=w)
    d.rectangle([.4 * s, .4 * s, .6 * s, .6 * s], fill=255)
    for t in (.36, .5, .64):
        for a, b in (((t, .06), (t, .24)), ((t, .76), (t, .94)), ((.06, t), (.24, t)), ((.76, t), (.94, t))):
            d.line([(a[0] * s, a[1] * s), (b[0] * s, b[1] * s)], fill=255, width=w)


def _bolt(d, s, k):
    c = [(.58, .04), (.18, .56), (.46, .56), (.38, .96), (.82, .4), (.54, .4)]
    d.polygon([(x * s, y * s) for x, y in c], fill=255)


def _therm(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.38 * s, .06 * s, .62 * s, .66 * s], radius=.12 * s, outline=255, width=w)
    d.ellipse([.27 * s, .56 * s, .73 * s, .98 * s], fill=255)
    d.line([(.5 * s, .3 * s), (.5 * s, .7 * s)], fill=255, width=int(2.4 * k))


def _bot(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.14 * s, .3 * s, .86 * s, .86 * s], radius=.14 * s, outline=255, width=w)
    d.line([(.5 * s, .1 * s), (.5 * s, .3 * s)], fill=255, width=w)
    d.ellipse([.43 * s, .04 * s, .57 * s, .18 * s], fill=255)
    d.ellipse([.31 * s, .48 * s, .45 * s, .62 * s], fill=255)
    d.ellipse([.55 * s, .48 * s, .69 * s, .62 * s], fill=255)


def _grid(d, s, k):
    for x in (.1, .56):
        for y in (.1, .56):
            d.rounded_rectangle([x * s, y * s, (x + .34) * s, (y + .34) * s], radius=.08 * s, fill=255)


def _pause(d, s, k):
    d.rounded_rectangle([.2 * s, .14 * s, .4 * s, .86 * s], radius=.05 * s, fill=255)
    d.rounded_rectangle([.6 * s, .14 * s, .8 * s, .86 * s], radius=.05 * s, fill=255)


def _warn(d, s, k):
    w = int(1.7 * k)
    d.polygon([(.5 * s, .08 * s), (.95 * s, .9 * s), (.05 * s, .9 * s)], outline=255, width=w)
    d.line([(.5 * s, .38 * s), (.5 * s, .64 * s)], fill=255, width=int(2 * k))
    d.ellipse([.44 * s, .71 * s, .56 * s, .83 * s], fill=255)


def _cross(d, s, k):
    w = int(2 * k)
    d.line([(.2 * s, .2 * s), (.8 * s, .8 * s)], fill=255, width=w)
    d.line([(.8 * s, .2 * s), (.2 * s, .8 * s)], fill=255, width=w)


def _graph(d, s, k):
    w = int(1.6 * k)
    d.line([(.1 * s, .1 * s), (.1 * s, .9 * s), (.92 * s, .9 * s)], fill=255, width=w)
    d.line([(.22 * s, .72 * s), (.42 * s, .46 * s), (.6 * s, .6 * s), (.88 * s, .22 * s)], fill=255, width=w)


def _heart(d, s, k):
    d.ellipse([.08 * s, .14 * s, .52 * s, .56 * s], fill=255)
    d.ellipse([.48 * s, .14 * s, .92 * s, .56 * s], fill=255)
    d.polygon([(.11 * s, .45 * s), (.89 * s, .45 * s), (.5 * s, .9 * s)], fill=255)


def _key(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.06 * s, .22 * s, .94 * s, .78 * s], radius=.1 * s, outline=255, width=w)
    for x in (.24, .42, .6, .76):
        d.rectangle([(x - .05) * s, .38 * s, (x + .05) * s, .46 * s], fill=255)
    d.rectangle([.28 * s, .56 * s, .72 * s, .63 * s], fill=255)


def _chat(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.08 * s, .12 * s, .92 * s, .7 * s], radius=.14 * s, outline=255, width=w)
    d.polygon([(.26 * s, .66 * s), (.46 * s, .66 * s), (.26 * s, .9 * s)], fill=255)


def _list(d, s, k):
    for y in (.22, .5, .78):
        d.ellipse([.08 * s, (y - .07) * s, .22 * s, (y + .07) * s], fill=255)
        d.rounded_rectangle([.32 * s, (y - .05) * s, .92 * s, (y + .05) * s], radius=.04 * s, fill=255)


def _gear(d, s, k):
    import math
    pts = []
    for i in range(16):
        a = i * math.pi / 8
        r = .46 if i % 2 == 0 else .34
        for da in (-.16, .16):
            pts.append((.5 + r * math.cos(a + da), .5 + r * math.sin(a + da)))
    d.polygon([(x * s, y * s) for x, y in pts], fill=255)
    d.ellipse([.36 * s, .36 * s, .64 * s, .64 * s], fill=0)


def _layout(d, s, k):
    w = int(1.6 * k)
    d.rounded_rectangle([.08 * s, .12 * s, .92 * s, .88 * s], radius=.08 * s, outline=255, width=w)
    d.line([(.08 * s, .32 * s), (.92 * s, .32 * s)], fill=255, width=w)
    d.line([(.4 * s, .32 * s), (.4 * s, .88 * s)], fill=255, width=w)


def _moon(d, s, k):
    d.ellipse([.1 * s, .1 * s, .9 * s, .9 * s], fill=255)
    d.ellipse([.34 * s, .02 * s, 1.02 * s, .7 * s], fill=0)


def _sun(d, s, k):
    import math
    w = int(1.6 * k)
    d.ellipse([.3 * s, .3 * s, .7 * s, .7 * s], outline=255, width=w)
    for i in range(8):
        a = i * math.pi / 4
        d.line([((.5 + .3 * math.cos(a)) * s, (.5 + .3 * math.sin(a)) * s),
                ((.5 + .46 * math.cos(a)) * s, (.5 + .46 * math.sin(a)) * s)], fill=255, width=w)


def _drop(d, s, k):
    d.polygon([(.5 * s, .06 * s), (.82 * s, .56 * s), (.18 * s, .56 * s)], fill=255)
    d.ellipse([.18 * s, .32 * s, .82 * s, .94 * s], fill=255)


def _home(d, s, k):
    w = int(1.6 * k)
    d.line([(.08 * s, .5 * s), (.5 * s, .1 * s), (.92 * s, .5 * s)], fill=255, width=w, joint="curve")
    d.rectangle([.22 * s, .46 * s, .78 * s, .9 * s], outline=255, width=w)


def _flow(d, s, k):
    for i, x in enumerate((.06, .38, .7)):
        d.rounded_rectangle([x * s, .38 * s, (x + .24) * s, .62 * s], radius=.08 * s, fill=255 - 60 * (2 - i))


ICONS = [  # name, drawing; every icon at 16 px and 22 px
    ("PULSE", _pulse), ("CUBE", _cube), ("CHIP", _chip), ("BOLT", _bolt), ("THERM", _therm), ("BOT", _bot),
    ("GRID", _grid), ("PAUSE", _pause), ("WARN", _warn), ("CROSS", _cross), ("GRAPH", _graph), ("HEART", _heart),
    ("KEY", _key), ("CHAT", _chat), ("LIST", _list), ("GEAR", _gear), ("LAYOUT", _layout), ("MOON", _moon),
    ("SUN", _sun), ("DROP", _drop), ("HOME", _home), ("FLOW", _flow),
]
ICON_SIZES = (16, 22)


def carray(name, data, per=24):
    lines = []
    for i in range(0, len(data), per):
        lines.append("    " + ", ".join("0x%02X" % b for b in data[i:i + per]) + ",")
    return "inline const uint8_t %s[%d] = {\n%s\n};\n" % (name, len(data), "\n".join(lines))


def main():
    out = ["// Generated by tools/tile/mkassets.py. Do not edit by hand.",
           "// Fonts: DejaVu Sans Mono (Bitstream Vera licence, third_party/dejavu/LICENSE), 4-bit coverage.",
           "// Icons: original drawings from tools/tile/mkassets.py, 4-bit coverage.",
           "#pragma once", "#include <stdint.h>", "", '#include "tile/font.h"', "", "namespace tile {", "namespace assets {", ""]
    total = 0
    for name, path, size, chars in FONTS:
        f = font(name, path, size, chars)
        total += len(f["data"]) + 8 * len(f["glyphs"])
        out.append("// %s: %d px, %d glyphs, %d B of coverage" % (name, size, len(f["glyphs"]), len(f["data"])))
        out.append(carray("FONT_%s_DATA" % name, f["data"]))
        out.append("inline const Glyph FONT_%s_GLYPHS[%d] = {" % (name, len(f["glyphs"])))
        for cp, x, y, w, h, off in f["glyphs"]:
            out.append("    {0x%04X, %d, %d, %d, %d, %d}," % (cp, x, y, w, h, off))
        out.append("};")
        out.append("inline const Font FONT_%s = {FONT_%s_GLYPHS, %d, FONT_%s_DATA, %d, %d, %d};\n" % (
            name, name, len(f["glyphs"]), name, f["adv"], f["line"], f["ascent"]))
    out.append("enum Icon : uint8_t { " + ", ".join("ICON_" + n for n, _ in ICONS) + ", ICON_COUNT };\n")
    for size in ICON_SIZES:
        data = bytearray()
        for _, fn in ICONS:
            data += pack(icon(size, fn))
        total += len(data)
        out.append(carray("ICONS_%d" % size, data))
    out.append("constexpr int ICON_SIZES[] = {%s};" % ", ".join(str(s) for s in ICON_SIZES))
    out.append("")
    out.append("}  // namespace assets")
    out.append("}  // namespace tile")
    open(OUT, "w").write("\n".join(out) + "\n")
    print("wrote %s (%d B of glyph + icon data)" % (os.path.relpath(OUT, ROOT), total))


if __name__ == "__main__":
    sys.exit(main())
