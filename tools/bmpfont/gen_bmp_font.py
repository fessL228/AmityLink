#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Generates tablet/src/bitmap_font.h from a pinned X11 misc-fixed BDF font.

The AmityLink tablet client needs to show Russian CP1251 text on Western
Windows 95, where GDI renders CP1251 bytes through the Western ANSI codepage
(CP1252) and produces mojibake.  When that happens the client switches to a
software bitmap text path.  The glyph data for that path is generated here
from a small, public-domain, pixel-art BDF font:

  * font:    X11 misc-fixed 6x10 (ISO10646-1), "fixed" family
  * source:  https://github.com/ha1tch/bdf-fonts/blob/master/fonts/6x10.bdf
             (repository by IT Studio Rech / ha1tch, keeping X.Org fonts)
  * origin:  X.Org X11 fonts/misc (public domain, MIT-style "fixed" fonts)
  * pinned:  the BDF bytes are stored in tools/bmpfont/src/ and hashed below

Outputs:
  tablet/src/bitmap_font.h     glyph table indexed by CP1251 byte (0x00-0xFF)
  tools/bmpfont/build/reference.h  same glyphs in a self-describing form,
                               used by tools/bmpfont/test_bmp_text.cpp to
                               verify the C renderer without images

Usage:
  python tools/bmpfont/gen_bmp_font.py [--font 6x10|5x8]
"""
import hashlib
import io
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL_DIR = os.path.join(ROOT, "tools", "bmpfont")
SRC_DIR = os.path.join(TOOL_DIR, "src")
OUT_H = os.path.join(ROOT, "tablet", "src", "bitmap_font.h")
REF_H = os.path.join(TOOL_DIR, "build", "reference.h")

# CP1251 byte -> Unicode code point.  The BDF fonts are ISO10646-1, so glyphs
# are looked up by code point and stored back under the CP1251 byte index.
CP1251_TO_UNI = {
    0x80: 0x0402, 0x81: 0x0403, 0x82: 0x201A, 0x83: 0x0453, 0x84: 0x201E,
    0x85: 0x2026, 0x86: 0x2020, 0x87: 0x2021, 0x88: 0x20AC, 0x89: 0x2030,
    0x8A: 0x0409, 0x8B: 0x2039, 0x8C: 0x040A, 0x8D: 0x040C, 0x8E: 0x040B,
    0x8F: 0x040F, 0x90: 0x0452, 0x91: 0x2018, 0x92: 0x2019, 0x93: 0x201C,
    0x94: 0x201D, 0x95: 0x2022, 0x96: 0x2013, 0x97: 0x2014, 0x98: 0x2122,
    0x99: 0x0459, 0x9A: 0x203A, 0x9B: 0x045A, 0x9C: 0x045C, 0x9D: 0x045B,
    0x9E: 0x045E, 0x9F: 0x045F, 0xA0: 0x00A0, 0xA1: 0x040E, 0xA2: 0x045E,
    0xA3: 0x0408, 0xA4: 0x00A4, 0xA5: 0x0490, 0xA6: 0x00A6, 0xA7: 0x00A7,
    0xA8: 0x0401, 0xA9: 0x00A9, 0xAA: 0x0404, 0xAB: 0x00AB, 0xAC: 0x00AC,
    0xAD: 0x00AD, 0xAE: 0x00AE, 0xAF: 0x0407, 0xB0: 0x00B0, 0xB1: 0x00B1,
    0xB2: 0x0406, 0xB3: 0x0456, 0xB4: 0x0491, 0xB5: 0x00B5, 0xB6: 0x00B6,
    0xB7: 0x00B7, 0xB8: 0x0451, 0xB9: 0x2116, 0xBA: 0x0454, 0xBB: 0x00BB,
    0xBC: 0x0458, 0xBD: 0x0405, 0xBE: 0x0455, 0xBF: 0x0457,
    0xC0: 0x0410, 0xC1: 0x0411, 0xC2: 0x0412, 0xC3: 0x0413, 0xC4: 0x0414,
    0xC5: 0x0415, 0xC6: 0x0416, 0xC7: 0x0417, 0xC8: 0x0418, 0xC9: 0x0419,
    0xCA: 0x041A, 0xCB: 0x041B, 0xCC: 0x041C, 0xCD: 0x041D, 0xCE: 0x041E,
    0xCF: 0x041F, 0xD0: 0x0420, 0xD1: 0x0421, 0xD2: 0x0422, 0xD3: 0x0423,
    0xD4: 0x0424, 0xD5: 0x0425, 0xD6: 0x0426, 0xD7: 0x0427, 0xD8: 0x0428,
    0xD9: 0x0429, 0xDA: 0x042A, 0xDB: 0x042B, 0xDC: 0x042C, 0xDD: 0x042D,
    0xDE: 0x042E, 0xDF: 0x042F, 0xE0: 0x0430, 0xE1: 0x0431, 0xE2: 0x0432,
    0xE3: 0x0433, 0xE4: 0x0434, 0xE5: 0x0435, 0xE6: 0x0436, 0xE7: 0x0437,
    0xE8: 0x0438, 0xE9: 0x0439, 0xEA: 0x043A, 0xEB: 0x043B, 0xEC: 0x043C,
    0xED: 0x043D, 0xEE: 0x043E, 0xEF: 0x043F, 0xF0: 0x0440, 0xF1: 0x0441,
    0xF2: 0x0442, 0xF3: 0x0443, 0xF4: 0x0444, 0xF5: 0x0445, 0xF6: 0x0446,
    0xF7: 0x0447, 0xF8: 0x0448, 0xF9: 0x0449, 0xFA: 0x044A, 0xFB: 0x044B,
    0xFC: 0x044C, 0xFD: 0x044D, 0xFE: 0x044E, 0xFF: 0x044F,
}


class Glyph(object):
    def __init__(self, uni, adv, w, h, xoff, yoff, rows):
        self.uni = uni
        self.adv = adv
        self.w = w
        self.h = h
        self.xoff = xoff
        self.yoff = yoff
        self.rows = rows  # list of ints, one per bitmap row, MSB = leftmost

    def pack(self):
        """Rows -> one byte per row (width <= 8 guaranteed by assertion)."""
        out = []
        for row in self.rows:
            b = 0
            for c in range(self.w):
                if row & (1 << (self.w - 1 - c)):
                    b |= 0x80 >> c
            out.append(b)
        return out


def parse_bdf(path):
    glyphs = {}  # uni -> Glyph
    ascent = descent = 0
    cur = None
    rows = []
    with io.open(path, "r", encoding="latin-1") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            parts = line.split()
            key = parts[0]
            if key == "FONT_ASCENT":
                ascent = int(parts[1])
            elif key == "FONT_DESCENT":
                descent = int(parts[1])
            elif key == "STARTCHAR":
                cur = {"uni": -1, "adv": 0, "bbx": None}
                rows = []
            elif key == "ENCODING" and cur is not None:
                cur["uni"] = int(parts[1])
            elif key == "DWIDTH" and cur is not None:
                cur["adv"] = int(parts[1])
            elif key == "BBX" and cur is not None:
                cur["bbx"] = [int(v) for v in parts[1:5]]
            elif key == "BITMAP" and cur is not None:
                pass
            elif key == "ENDCHAR" and cur is not None:
                if cur["uni"] >= 0 and cur["bbx"]:
                    w, h, xoff, yoff = cur["bbx"]
                    assert w <= 8, "glyph wider than 8px: %r" % cur
                    glyphs[cur["uni"]] = Glyph(cur["uni"], cur["adv"], w, h,
                                               xoff, yoff, rows)
                cur = None
                rows = []
            elif key != "BITMAP" and cur is not None:
                # bitmap row tokens; several hex bytes per row are merged
                try:
                    vals = [int(t, 16) for t in parts]
                except ValueError:
                    continue
                merged = 0
                for v in vals:
                    merged = (merged << 8) | v
                rows.append(merged)
    if ascent == 0 or descent == 0:
        raise SystemExit("BDF has no FONT_ASCENT/FONT_DESCENT: " + path)
    return glyphs, ascent, descent


def cp1251_bytes():
    return list(range(0x20, 0x100))  # printable + CP1251 high half


def main():
    font_name = "6x10"
    if "--font" in sys.argv:
        font_name = sys.argv[sys.argv.index("--font") + 1]
    if font_name not in ("6x10", "5x8"):
        raise SystemExit("unknown font: " + font_name)
    src = os.path.join(SRC_DIR, font_name + ".bdf")
    if not os.path.isfile(src):
        raise SystemExit("missing pinned font, fetch it first:\n  %s" % src)

    glyphs, ascent, descent = parse_bdf(src)
    digest = hashlib.sha256(open(src, "rb").read()).hexdigest()

    table = []      # per CP1251 byte
    pool = []       # byte pool, glyph rows concatenated
    missing = []
    for b in cp1251_bytes():
        uni = CP1251_TO_UNI.get(b, b)
        g = glyphs.get(uni)
        if g is None:
            missing.append(b)
            table.append((0, 0, 0, 0, 0, 0xFFFF))
            continue
        off = len(pool)
        pool.extend(g.pack())
        table.append((g.adv, g.w, g.h, g.xoff, g.yoff, off))

    # control bytes and DEL: zero-width stubs so strlen-based loops are safe.
    # cp1251_bytes() already produced entries for 0x20..0xFF in order, so after
    # inserting the 0x00..0x1F stubs at the front, table[b] is byte b; DEL
    # (0x7F) is replaced in place.
    for b in list(range(0x00, 0x20)):
        table.insert(b, (0, 0, 0, 0, 0, 0xFFFF))
    table[0x7F] = (0, 0, 0, 0, 0, 0xFFFF)
    assert len(table) == 256, "table size %d" % len(table)

    # ASCII art preview of a few CP1251 words so the font is verifiable in text
    def art(s):
        out = []
        pen = 0
        base = ascent
        for ch in s.encode("cp1251"):
            g = table[ch]
            if g[1] == 0:
                pen += g[0]
                continue
            adv, w, h, xoff, yoff, off = g
            gx = pen + xoff
            gy = base - (yoff + h - 1)
            for r in range(h):
                row = pool[off + r]
                for c in range(w):
                    if row & (0x80 >> c):
                        while len(out) <= gy + r:
                            out.append("")
                        while len(out[gy + r]) < gx + c:
                            out[gy + r] += " "
                        srow = out[gy + r]
                        srow = srow[:gx + c] + "#" + srow[gx + c + 1:]
                        out[gy + r] = srow
            pen += adv
        return "\n".join(out) or "(empty)"

    print("font %s ascent=%d descent=%d glyphs=%d pool=%d bytes" %
          (font_name, ascent, descent, len(glyphs), len(pool)))
    print("missing CP1251 high bytes: %s" %
          [hex(b) for b in missing] if missing else "none")
    print()
    for word in ("\u0413\u043b\u0430\u0432\u043d\u0430\u044f",        # Главная
                 "\u0411\u0443\u0434\u0438\u043b\u044c\u043d\u0438\u043a",  # Будильник
                 "\u041f\u043e\u0434\u043a\u043b\u044e\u0447\u0435\u043d\u043e",  # Подключено
                 "\u0416\u0414\u0429 \u042e\u042f \u0436\u0434\u0449 \u044e\u044f"):
        print("== " + word)
        print(art(word))
        print()

    # ---- emit tablet/src/bitmap_font.h (ASCII only) ----
    with io.open(OUT_H, "w", encoding="ascii", newline="\n") as fh:
        fh.write("""/* Generated by tools/bmpfont/gen_bmp_font.py --font %s. Do not edit.
 *
 * Software bitmap text glyphs for CP1251, for the AmityLink tablet client.
 * Used on Western Windows 95 (ACP != 1251), where GDI renders CP1251 bytes
 * through the Western ANSI codepage and Russian text comes out as mojibake.
 *
 * Font: X11 misc-fixed %s (ISO10646-1), pixel art, no antialiasing.
 *   FONT %s
 *   FONT_ASCENT %d, FONT_DESCENT %d
 * Source: https://github.com/ha1tch/bdf-fonts (fonts/%s.bdf), a maintained
 *   fork of IT Studio Rech's bdf-fonts collection of X.Org/X11 fonts.
 *   The original misc-fixed family is part of X.Org X11 (public domain).
 * Pinned bytes: tools/bmpfont/src/%s.bdf
 *   sha256 %s
 * Reproduce: python tools/bmpfont/gen_bmp_font.py [--font %s]
 */\n""" % (font_name, font_name, font_name, ascent, descent,
           font_name, font_name, digest, font_name))

        fh.write("""
#ifndef AMITY_BITMAP_FONT_H
#define AMITY_BITMAP_FONT_H

#define BMP_FONT_ASCENT  %d
#define BMP_FONT_DESCENT %d
#define BMP_GLYPH_MISSING 0xFFFFu

typedef struct {
    unsigned char  adv;   /* pen advance in pixels */
    unsigned char  w;     /* bitmap width in pixels */
    unsigned char  h;     /* bitmap height in rows */
    signed char    xoff;  /* bitmap left edge relative to pen origin */
    signed char    yoff;  /* bitmap bottom edge relative to baseline */
    unsigned short bits;  /* offset into bmp_font_bits, or BMP_GLYPH_MISSING */
} BmpGlyph;

extern const BmpGlyph bmp_glyphs[256];
extern const unsigned char bmp_font_bits[];

#ifdef AMITY_BITMAP_FONT_IMPL
/* Defined in the one translation unit that renders bitmap text
   (tablet/src/bmp_text.cpp); every other unit sees only the externs. */
static const BmpGlyph bmp_glyphs[256] = {
""" % (ascent, descent))

        for b in range(256):
            adv, w, h, xoff, yoff, off = table[b]
            fh.write("    { %3d, %3d, %3d, %4d, %4d, 0x%04X }%s\n" %
                     (adv, w, h, xoff, yoff, off,
                      "," if b < 255 else ""))
        fh.write("};\n\n")
        fh.write("static const unsigned char bmp_font_bits[%d] = {\n" % len(pool))
        for i in range(0, len(pool), 16):
            chunk = pool[i:i + 16]
            fh.write("    " + ", ".join("0x%02X" % v for v in chunk) + ",\n")
        fh.write("};\n#endif /* AMITY_BITMAP_FONT_IMPL */\n\n")
        fh.write("#endif /* AMITY_BITMAP_FONT_H */\n")

    # ---- emit tools/bmpfont/build/reference.h for the C renderer test ----
    if not os.path.isdir(os.path.dirname(REF_H)):
        os.makedirs(os.path.dirname(REF_H))
    with io.open(REF_H, "w", encoding="ascii", newline="\n") as fh:
        fh.write("/* Generated by tools/bmpfont/gen_bmp_font.py --font %s. */\n" % font_name)
        fh.write("#ifndef BMPFONT_REFERENCE_H\n#define BMPFONT_REFERENCE_H\n")
        fh.write("#define REF_FONT_ASCENT %d\n#define REF_FONT_DESCENT %d\n\n"
                 % (ascent, descent))
        fh.write("typedef struct {\n"
                 "    unsigned char adv, w, h;\n"
                 "    signed char xoff, yoff;\n"
                 "    unsigned char rows[%d];\n"
                 "} RefGlyph;\n\n" % max(1, max((g[2] for g in table), default=0)))
        fh.write("static const RefGlyph ref_glyphs[256] = {\n")
        for b in range(256):
            adv, w, h, xoff, yoff, off = table[b]
            if h == 0:
                rows = []
            else:
                rows = pool[off:off + h]
            rh = ", ".join("0x%02X" % v for v in rows)
            fh.write("    { %3d, %3d, %3d, %4d, %4d, { %-70s } },\n" %
                     (adv, w, h, xoff, yoff, rh))
        fh.write("};\n\n#endif\n")

    print("wrote %s (%d bytes)" % (OUT_H, os.path.getsize(OUT_H)))
    print("wrote %s" % REF_H)
    if missing:
        real = [b for b in missing if b != 0x7F]  # DEL is an intentional stub
        print("WARNING: missing glyphs for CP1251 bytes:", [hex(b) for b in real])


if __name__ == "__main__":
    main()
