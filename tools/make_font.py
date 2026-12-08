#!/usr/bin/env python3
"""Extract ASCII 32..126 from Adafruit GFX glcdfont.c (BSD) into src/font.h (5 column bytes per glyph, LSB = top row)."""
import re, sys
src = open(sys.argv[1]).read()
body = src[src.index('font[]'):]
body = body[body.index('{') + 1: body.index('};')]
vals = [int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]{2}', body)]
assert len(vals) >= 256 * 5, len(vals)
out = ['// 5x7 font, ASCII 32..126. From Adafruit-GFX glcdfont.c (BSD license, see deps/font/LICENSE-adafruit-gfx.txt).',
       '#pragma once', '#include <stdint.h>', 'static const uint8_t font5x7[95][5] = {']
for c in range(32, 127):
    g = vals[c * 5: c * 5 + 5]
    out.append('    {%s}, // %r' % (', '.join('0x%02X' % b for b in g), chr(c)))
out.append('};')
open(sys.argv[2], 'w').write('\n'.join(out) + '\n')
