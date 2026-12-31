#!/usr/bin/env python3
"""Build-time data for the boot screen.

  GENBOOT.PY loader KERNEL.BIN FONT.psf line.bmp OUT.h   (UEFI loader)
  GENBOOT.PY line line.bmp OUT.c                         (kernel INBV)
"""
import struct
import sys


def bmp(path):
    d = open(path, "rb").read()
    off = struct.unpack_from("<I", d, 10)[0]
    w, h = struct.unpack_from("<ii", d, 18)
    bpp = struct.unpack_from("<H", d, 28)[0]
    assert d[:2] == b"BM" and bpp == 24 and h > 0, f"{path}: need 24 bit bottom-up BMP"
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(h - 1, -1, -1):
        r = d[off + y * stride:off + y * stride + w * 3]
        rows.append([r[x + 2] << 16 | r[x + 1] << 8 | r[x] for x in range(0, w * 3, 3)])
    return w, h, rows


def psf_ascii(path):
    d = open(path, "rb").read()
    assert d[:2] == b"\x36\x04" and d[2] & 6, "need a PSF1 font with a unicode table"
    count, size = 512 if d[2] & 1 else 256, d[3]
    table, glyph, where = d[4 + count * size:], 0, {}
    for i in range(0, len(table) - 1, 2):
        v = table[i] | table[i + 1] << 8
        if v == 0xFFFF:
            glyph += 1
        elif v != 0xFFFE:
            where.setdefault(v, glyph)
    out = bytearray()
    for cp in range(32, 127):
        g = where.get(cp, where[ord("?")])
        out += d[4 + g * size:4 + (g + 1) * size]
    return size, out


def carray(kind, name, values, fmt="{}", per=16):
    body = ",\n".join("    " + ",".join(fmt.format(v) for v in values[i:i + per])
                      for i in range(0, len(values), per))
    return f"{kind} {name}[{len(values)}] = {{\n{body}\n}};\n"


def line_data(path, kind):
    w, h, rows = bmp(path)
    return (f"#define LINE_W {w}\n#define LINE_H {h}\n" +
            carray(kind, "inbv_line", [p for r in rows for p in r], "0x{:06x}", 8))


def main():
    if sys.argv[1] == "loader":
        kernel, font, line, out = sys.argv[2:6]
        k = open(kernel, "rb").read()
        size, glyphs = psf_ascii(font)
        text = (f"#define KERNEL_IMG_SIZE {len(k)}u\n" +
                carray("static const unsigned char", "kernel_img", k) +
                f"#define GLYPH_H {size}\n" +
                carray("static const unsigned char", "boot_glyphs", glyphs) +
                line_data(line, "static const unsigned int"))
    else:
        line, out = sys.argv[2:4]
        text = line_data(line, "const unsigned int")
    open(out, "w").write(text)


if __name__ == "__main__":
    main()
