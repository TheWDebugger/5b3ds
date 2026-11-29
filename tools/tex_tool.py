#!/usr/bin/env python3
"""Convert between the PTX1 atlas textures in romfs/assets/*.tex and PNG.

PTX1 layout: 'PTX1', u16 width, u16 height, 8 zero bytes, then width*height 32-bit
pixels stored as 8x8 tiles (row-major tile order, Morton/Z-order inside a tile),
byte order A,B,G,R per pixel (PICA200 RGBA8). Top row first.

  tex_tool.py decode romfs/assets/atlas_01.tex assets_src/atlas_01.png
  tex_tool.py encode assets_src/atlas_01.png   romfs/assets/atlas_01.tex
"""
import struct, sys
from PIL import Image

def _morton(i):
    x = y = 0
    for b in range(3):
        x |= ((i >> (2 * b)) & 1) << b
        y |= ((i >> (2 * b + 1)) & 1) << b
    return x, y

_LUT = [_morton(i) for i in range(64)]

def decode(path):
    d = open(path, 'rb').read()
    magic, w, h = struct.unpack('<4sHH', d[:8])
    assert magic == b'PTX1', 'not a PTX1 texture'
    px, out, tw = d[16:16 + w * h * 4], bytearray(w * h * 4), w // 8
    for t in range(tw * (h // 8)):
        tx, ty, base = (t % tw) * 8, (t // tw) * 8, t * 256
        for i, (x, y) in enumerate(_LUT):
            o = ((ty + y) * w + tx + x) * 4
            out[o:o + 4] = px[base + i * 4:base + i * 4 + 4]
    return Image.frombytes('RGBA', (w, h), bytes(out), 'raw', 'ABGR')

def encode(img):
    img = img.convert('RGBA')
    w, h = img.size
    assert w % 8 == 0 and h % 8 == 0
    raw, out, tw = img.tobytes('raw', 'ABGR'), bytearray(), w // 8
    for t in range(tw * (h // 8)):
        tx, ty = (t % tw) * 8, (t // tw) * 8
        for x, y in _LUT:
            o = ((ty + y) * w + tx + x) * 4
            out += raw[o:o + 4]
    return struct.pack('<4sHH8x', b'PTX1', w, h) + bytes(out)

if __name__ == '__main__':
    if len(sys.argv) != 4 or sys.argv[1] not in ('decode', 'encode'):
        sys.exit(__doc__)
    if sys.argv[1] == 'decode':
        decode(sys.argv[2]).save(sys.argv[3])
    else:
        open(sys.argv[3], 'wb').write(encode(Image.open(sys.argv[2])))
