#!/usr/bin/env python3
"""Generates src/display/lcars_font.cpp: the bitmap fonts of the LCARS display.

All fonts are rendered from Gillius ADF Cond (Arkandis Digital Foundry, GPL with font exception) as 8 bit coverage
maps (0 = background, 255 = full text colour), supersampled 8x and box filtered down, so they can be blended onto any
background colour on the wheel. Digits of a font all have the same width, so a value does not shift while it counts.

  lcars_value  X, Y and Z values (0-9 . -), 29 px cap height, condensed to 0.75 so that -299.000 fits a 102 px cell
  lcars_feed   feed (0-9 . -), 27 px cap height
  lcars_axis   the letters X, Y and Z, 27 px cap height
  lcars_small  printable ASCII, 7 px cap height, Bold Cond with boosted coverage (legible at that size)
  lcars_mpos   machine position (0-9 . -), 11 px cap height: as high as the X, Y and Z labels of the background

Needs Python 3 with numpy and Pillow, and the Gillius ADF fonts (package fonts-adf-gillius on Debian/Ubuntu).
Run from the repository root; the declarations in src/display/lcars_font.h are not generated.

    python3 tools/generate_lcars_fonts.py [--fonts DIR]
"""
import argparse, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

SS = 8                                                  # supersampling factor
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'src', 'display', 'lcars_font.cpp')

HEADER = '''// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

// Generated from Gillius ADF Cond (Arkandis Digital Foundry, GPL with font exception) for the LCARS look.
// Each glyph is an 8 bit coverage map (0 = background, 255 = full text colour), row by row, w x h bytes. The digits
// of a font all share one width so a value does not shift sideways while it counts. lcars_value is condensed
// horizontally to 0.75 so that -299.000 fits a cell.

#include "lcars_font.h"

'''

MPOS_COMMENT = '''
// Machine position under the axis label: Gillius ADF Cond, about as high as the X, Y and Z labels of the background (11 pixel cap height).
// Same layout as the fonts above: tabular digits.
'''


def cap_font(path, cap_h, ref):
    """The font at the size where the reference glyph is cap_h pixels high (at the supersampled scale)."""
    sz = cap_h
    while True:
        f = ImageFont.truetype(path, sz * SS)
        bb = f.getbbox(ref, anchor='ls')
        if (bb[3] - bb[1]) / SS >= cap_h:
            return f
        sz += 1


def box_down(im):
    w, h = im.width // SS, im.height // SS
    im = im.crop((0, 0, w * SS, h * SS))
    return np.array(im, dtype=float).reshape(h, SS, w, SS).mean(axis=(1, 3))


def tabular(out, chars):
    if not any(c.isdigit() for c in chars):
        return
    dw = max(out[c].shape[1] for c in chars if c.isdigit())
    for c in chars:
        if c.isdigit():
            a = out[c]
            pad = dw - a.shape[1]
            l = pad // 2
            out[c] = np.pad(a, ((0, 0), (l, pad - l)))


def build_trimmed(path, chars, cap_h, squeeze, ref):
    """Glyphs trimmed to their ink columns, all with the same height (cap height plus 2 rows), digits tabular."""
    f = cap_font(path, cap_h, ref)
    out = {}
    for ch in chars:
        bb = f.getbbox(ch, anchor='ls')
        pad = SS
        im = Image.new('L', (bb[2] - bb[0] + 2 * pad, (cap_h + 2) * SS), 0)
        ImageDraw.Draw(im).text((pad - bb[0], SS + cap_h * SS), ch, font=f, fill=255, anchor='ls')
        if squeeze != 1.0:
            im = im.resize((max(SS, int(round(im.width * squeeze))), im.height), Image.LANCZOS)
        a = box_down(im)
        cols = np.where(a.max(axis=0) > 20)[0]
        out[ch] = a[:, cols.min():cols.max() + 1]
    tabular(out, chars)
    return out


def build_advance(path, cap_h, chars, top_px=None, bot_px=None):
    """Glyphs laid out by the advance width of the font (proportional text), all with the same height."""
    f = cap_font(path, cap_h, 'H')
    top = bot = 0
    for ch in chars:
        if ch != ' ':
            b = f.getbbox(ch, anchor='ls')
            top, bot = min(top, b[1]), max(bot, b[3])
    if top_px is None:
        top_px = int(np.ceil(-top / SS - 0.15))
    if bot_px is None:
        bot_px = int(np.ceil(bot / SS - 0.15))
    h = top_px + bot_px
    out = {}
    for ch in chars:
        w = max(1, int(round(f.getlength(ch) / SS)))
        pad = 2
        im = Image.new('L', ((w + 2 * pad) * SS, h * SS), 0)
        ImageDraw.Draw(im).text((pad * SS, top_px * SS), ch, font=f, fill=255, anchor='ls')
        a = np.array(im, dtype=float).reshape(h, SS, w + 2 * pad, SS).mean(axis=(1, 3))
        out[ch] = a[:, pad:pad + w]
    return out


def emit(name, chars, glyphs, gap):
    h = glyphs[chars[0]].shape[0]
    assert all(g.shape[0] == h for g in glyphs.values())
    arrs, tbl = [], []
    for ch in chars:
        a = np.clip(np.round(glyphs[ch]), 0, 255).astype(int)
        cname = '%s_%02x' % (name, ord(ch))
        body = ',\n'.join('    ' + ', '.join('%3d' % v for v in row) for row in a)
        arrs.append("static const uint8_t %s[] PROGMEM = { // '%s' %dx%d\n%s\n};" % (cname, ch, a.shape[1], h, body))
        lit = ch if ch not in "\\'" else '\\' + ch
        tbl.append("    { '%s', %d, %s }," % (lit, a.shape[1], cname))
    return ('\n\n'.join(arrs) + '\n\nstatic const LcarsGlyph %s_glyphs[] = {\n' % name + '\n'.join(tbl) +
            '\n};\n\nconst LcarsFont %s = { %d, %d, %d, %s_glyphs };\n' % (name, h, gap, len(chars), name))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--fonts', default='/usr/share/fonts/truetype/adf', help='folder with the Gillius ADF fonts')
    args = ap.parse_args()
    cond = os.path.join(args.fonts, 'GilliusADF-Cond.otf')
    bold = os.path.join(args.fonts, 'GilliusADF-BoldCond.otf')
    for p in (cond, bold):
        if not os.path.exists(p):
            sys.exit('font not found: ' + p)

    digits = '0123456789.-'
    ascii_chars = ''.join(chr(c) for c in range(32, 127))
    parts = [HEADER]

    # name, chars, cap height, gap, squeeze, reference glyph for the height
    for name, chars, cap_h, gap, sq, ref in [('lcars_value', digits, 29, 1, 0.75, '8'),
                                             ('lcars_feed', digits, 27, 1, 1.0, '8'),
                                             ('lcars_axis', 'XYZ', 27, 0, 1.0, 'X')]:
        parts.append(emit(name, chars, build_trimmed(cond, chars, cap_h, sq, ref), gap) + '\n')

    small = build_advance(bold, 7, ascii_chars, 7, 2)
    small = {c: np.clip(np.round(255 * np.power(a / 255.0, 0.75)), 0, 255).astype(int) for c, a in small.items()}
    parts.append(emit('lcars_small', ascii_chars, small, 0) + '\n')

    mpos = build_advance(cond, 11, digits)
    tabular(mpos, digits)
    parts.append(MPOS_COMMENT + emit('lcars_mpos', digits, mpos, 1))

    with open(OUT, 'w', newline='\n') as f:
        f.write(''.join(parts))
    print('wrote', os.path.relpath(OUT, ROOT))


if __name__ == '__main__':
    main()
