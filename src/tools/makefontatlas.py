"""Bakes the Linux installer's fonts (2026-12-17): src/installer/fonts/NotoSans-*.ttf (from the Steam Deck's own
/usr/share/fonts/noto; licence in fonts/LICENSE-noto-fonts.txt) -> src/installer/font_atlas.h, anti-aliased glyph
pictures at the sizes the window uses (the Windows installer's Segoe UI sizes), at scale 1 and 2.
    python src/tools/makefontatlas.py
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "installer")
TEXT = [chr(c) for c in range(32, 127)] + [chr(c) for c in range(0xA0, 0x100)] + ["\u2026", "\u2013", "\u2014", "\u2019", "\u201c", "\u201d", "\u2192"]
TITLE = list(" 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZv.-")
# (name, file, px, characters): the Windows installer's g_font 14, g_fCard 15 semibold, g_fSmall 12, g_fSection 12 bold, g_fTitle 40 black
FONTS = [("Body", "Regular", 14, TEXT), ("Card", "Medium", 15, TEXT), ("Small", "Regular", 12, TEXT),
         ("Section", "Bold", 12, TEXT), ("Title", "Black", 40, TITLE)]


def bake(file, px, chars):
    f = ImageFont.truetype(os.path.join(ROOT, "fonts", "NotoSans-%s.ttf" % file), px)
    asc, desc = f.getmetrics()
    glyphs, data = [], bytearray()
    for ch in chars:
        l, t, r, b = f.getbbox(ch)
        w, h = max(r - l, 0), max(b - t, 0)
        if w and h:
            im = Image.new("L", (w, h), 0)
            ImageDraw.Draw(im).text((-l, -t), ch, font=f, fill=255)
            bits = im.tobytes()
        else:
            bits = b""
        glyphs.append((ord(ch), w, h, l, t, round(f.getlength(ch) * 64), len(data)))
        data += bits
    return asc, desc, glyphs, data


def main():
    out = ["// Made by src/tools/makefontatlas.py from Noto Sans (src/installer/fonts, licence there). Don't edit.",
           "#pragma once", "#include <cstdint>", "namespace atlas {",
           "struct Glyph { uint32_t cp; uint16_t w, h; int16_t x, y; uint16_t adv64; uint32_t off; };",
           "struct Font { int px, ascent, descent, n; const Glyph* g; const uint8_t* bits; };"]
    names = []
    for scale in (1, 2):
        for name, file, px, chars in FONTS:
            asc, desc, glyphs, data = bake(file, px * scale, chars)
            v = "%s%d" % (name, scale)
            names.append(v)
            out.append("static const Glyph k%sG[] = {%s};" % (v, ",".join("{%d,%d,%d,%d,%d,%d,%d}" % g for g in glyphs)))
            hexd = ",".join(str(x) for x in data) or "0"
            out.append("static const uint8_t k%sB[] = {%s};" % (v, hexd))
            out.append("static const Font k%s = {%d, %d, %d, %d, k%sG, k%sB};" % (v, px * scale, asc, desc, len(glyphs), v, v))
    out.append("}  // namespace atlas")
    with open(os.path.join(ROOT, "font_atlas.h"), "w", newline="\n") as fh:
        fh.write("\n".join(out) + "\n")
    print("font_atlas.h:", os.path.getsize(os.path.join(ROOT, "font_atlas.h")) // 1024, "KB,", ", ".join(names))


if __name__ == "__main__":
    main()
