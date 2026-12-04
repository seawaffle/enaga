#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Enaga's logo, a shima enaga in pixel art, and the images made from it.

The art is written as an app's icon.txt is: one hex digit a pixel, a grey from 0 (black) to F (white) in the
screen's 16 greys, and '.' for nothing. LARGE is drawn for 32 x 32 and up, SMALL for 16 x 16. The bird is white, so
on a light background each empty pixel beside a light one becomes dark grey (outlined()); on a dark one it is drawn
as it is.

    python3 tools/logo.py          # writes the images below

website/static/img/logo.svg, logo-dark.svg              SMALL, for the site's header (light and dark themes)
website/static/img/logo-large.svg, logo-large-dark.svg  LARGE, for the home page
website/static/img/icon.png                             SMALL, outlined, 32 x 32 (each pixel 2 x 2): the favicon,
                                                        renamed from favicon.png so browsers drop the old one
docs/img/icon.png, icon-dark.png                        SMALL at 2 x, beside the README's title
firmware/include/logo.h                                 LARGE for the splash and TINY for the Enaga menu's title
                                                        bar (SMALL too), as they are, white on the black screen
"""
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The site's greys (website/src/css/custom.css), the same as the screen's.
GREYS = ["#0c0b0a", "#121110", "#25231f", "#37342f", "#49463f", "#5b574f", "#6d685f", "#7e7970",
         "#8f8a81", "#a09b92", "#b0aca4", "#c0bdb6", "#d0cdc8", "#e0deda", "#efeeed", "#fffdfa"]
OUTLINE = "3"

# Three-quarter view, the face turned to the right: the beak sits inside the white face, so it shows on the black
# screen, and the black tail has white outer feathers for the same reason.
LARGE = """
..............FFFFFFF...........
............FFFFFFFFFFF.........
..........FFFFFFFFFFFFFFF.......
.........FFFFFFFFFFFFFFFFF......
.........FFFFFFFFFFFFFFFFF......
........FFFFFFFFFFFFFFFFFFF.....
........FFFFFFFFFFF00FFFF0F.....
.......66FFFFFFFFFF00FFFF0FF....
.......6666FFFFFFFFFFFFFFFFF....
.......4444BFFFFFFFFFFF00FFF....
.......4444BFFFFFFFFFFF0FFFF....
.......4444BFFFFFFFFFFFFFFFE....
........444BFFFFFFFFFFFFFEE.....
........444BFFFFFFFFFFFEEEE.....
.........44BFFFFFFFFFFEEEE......
.........4BFFFFFFFFFEEEEEE......
.........44BFFFFFFEEEEEEE.......
........44B.FFFFEEEEEEE.........
......A4A.....EEEEEEE...........
.....A4A........8....8..........
....A4A.....777777777777777777..
...A4A........................7.
..A4A...........................
.A4A............................
A4..............................
A...............................
"""

SMALL = """
.......FFFFF....
.....FFFFFFFFF..
....FFFFFFFFFFF.
....FFFFF0FFF0F.
...FFFFFF0FFF0F.
...66FFFFFF0FFF.
...444BFFFFFFFE.
...444BFFFFFFED.
....44BFFFFFED..
...A4BEEEEDDD...
..A4A...8..8....
.A4A..777777777.
A4A.............
4A..............
"""

# For the Enaga menu's 9-pixel title bar: the face, wing and tail on a branch, in 12 x 9.
TINY = """
.....FFFF...
...FFFFFFFF.
...FFF0FF0F.
..6FFFFF0FF.
..44BFFFFFE.
..44BFFFFED.
.A4BEEEDD...
A4A..777777.
4A..........
"""


def grid(art):
    """The rows, cropped to the drawing and given a one-pixel margin for the outline."""
    rows = [r for r in art.strip("\n").splitlines()]
    w = max(len(r) for r in rows)
    rows = [r.ljust(w, ".") for r in rows]
    cols = [x for x in range(w) if any(r[x] != "." for r in rows)]
    rows = [r[cols[0]:cols[-1] + 1] for r in rows if r.strip(".")]
    blank = "." * (len(rows[0]) + 2)
    return [blank] + ["." + r + "." for r in rows] + [blank]


def outlined(rows):
    h, w = len(rows), len(rows[0])

    def light(y, x):
        return 0 <= y < h and 0 <= x < w and rows[y][x] != "." and int(rows[y][x], 16) >= 11

    return ["".join(ch if ch != "." else (OUTLINE if any(light(y + dy, x + dx) for dy, dx in
                                                          ((0, 1), (1, 0), (0, -1), (-1, 0))) else ".")
                    for x, ch in enumerate(row)) for y, row in enumerate(rows)]


def svg(rows, title):
    """One rect per run of a grey along a row; crispEdges keeps the pixels square at any size."""
    rects = []
    for y, row in enumerate(rows):
        x = 0
        while x < len(row):
            ch = row[x]
            n = 1
            while x + n < len(row) and row[x + n] == ch:
                n += 1
            if ch != ".":
                rects.append(f'<rect x="{x}" y="{y}" width="{n}" height="1" fill="{GREYS[int(ch, 16)]}"/>')
            x += n
    w, h = len(rows[0]), len(rows)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w * 2}" height="{h * 2}" '
            f'shape-rendering="crispEdges" role="img" aria-label="{title}">\n<title>{title}</title>\n'
            + "\n".join(rects) + "\n</svg>\n")


def png(rows, scale):
    """An RGBA PNG, each pixel scale x scale, written without any imaging library."""
    w, h = len(rows[0]) * scale, len(rows) * scale
    raw = bytearray()
    for row in rows:
        line = bytearray(b"\0")
        for ch in row:
            px = bytes(4) if ch == "." else bytes.fromhex(GREYS[int(ch, 16)][1:]) + b"\xff"
            line += px * scale
        raw += bytes(line) * scale

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def square(rows):
    """Trimmed of empty edges and centred on a square canvas, for the favicon."""
    cols = [x for x in range(len(rows[0])) if any(r[x] != "." for r in rows)]
    rows = [r[cols[0]:cols[-1] + 1] for r in rows if r.strip(".")]
    h, w = len(rows), len(rows[0])
    n = max(h, w)
    top, left = (n - h) // 2, (n - w) // 2
    blank = "." * n
    return [blank] * top + ["." * left + r + "." * (n - w - left) for r in rows] + [blank] * (n - h - top)


def c_header(small, large, tiny):
    """The art for the firmware: rows of hex digits and '.', cropped to the drawing (no outline margin)."""
    def rows(name, art):
        art = [r[1:-1] for r in art[1:-1]]
        body = ",\n".join(f'    "{r}"' for r in art)
        return (f"#define {name.upper()}_W {len(art[0])}\n#define {name.upper()}_H {len(art)}\n"
                f"static const char {name}[{len(art)}][{len(art[0]) + 1}] = {{\n{body}\n}};\n")
    return ("/* Enaga's logo, a shima enaga (tools/logo.py writes this file: edit the art there). One hex digit a\n"
            " * pixel, a grey 0-F, '.' for none; drawn with gfx_art. */\n#pragma once\n\n"
            + rows("logo_tiny", tiny) + "\n" + rows("logo_small", small) + "\n" + rows("logo_large", large))


def write(path, data):
    path = os.path.join(ROOT, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data.encode() if isinstance(data, str) else data)
    print(os.path.relpath(path, ROOT))


def main():
    small, large = grid(SMALL), grid(LARGE)
    write("website/static/img/logo.svg", svg(outlined(small), "Enaga"))
    write("website/static/img/logo-dark.svg", svg(small, "Enaga"))
    write("website/static/img/logo-large.svg", svg(outlined(large), "Enaga"))
    write("website/static/img/logo-large-dark.svg", svg(large, "Enaga"))
    write("website/static/img/icon.png", png(square(outlined(small)), 2))
    write("docs/img/icon.png", png(outlined(small), 2))
    write("docs/img/icon-dark.png", png(small, 2))
    write("firmware/include/logo.h", c_header(small, large, grid(TINY)))


if __name__ == "__main__":
    main()
