#!/usr/bin/env python3
"""Draw ClipVault's icon and write it as a multi-size .ico.

The shapes are signed distance functions in a 0..1 square, sampled once per
pixel and antialiased from the distance, so every size is drawn from the same
description instead of a bitmap being squeezed. Two details change with the
size: the lines inside the clipboard get thicker and fewer below 24 px, where
three hairlines would smear into a grey band.

    python tools/make_icon.py                 # assets/clipvault.ico + previews
    python tools/make_icon.py --preview out   # only the preview sheet

No dependencies: PNG and ICO are written here, in this file.
"""

import argparse
import math
import os
import struct
import zlib

# --- the design, in fractions of the icon's side -------------------------
#
#   tile   the rounded square the mark sits on, a blue gradient like the
#          app's default accent (CUI's accent-blue: #0562ef light, #3b82f6 dark)
#   board  the clipboard's page
#   clip   the little grip at the top, separated from the page by a gap
#   lines  text, cut out of the page in the tile's colour

TILE_TOP = (0x3B, 0x82, 0xF6)
TILE_BOTTOM = (0x1B, 0x3F, 0xC9)
MARK = (0xFF, 0xFF, 0xFF)

TILE_RADIUS = 0.225          # Windows 11-ish, and still a square at 16 px
BOARD = (0.205, 0.235, 0.795, 0.845)   # x0, y0, x1, y1
BOARD_RADIUS = 0.075
CLIP = (0.335, 0.130, 0.665, 0.340)
CLIP_RADIUS = 0.062
GAP = 0.024                  # separation between the grip and the page


def clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def sd_round_rect(x, y, x0, y0, x1, y1, r):
    cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
    hw, hh = (x1 - x0) * 0.5, (y1 - y0) * 0.5
    qx = abs(x - cx) - (hw - r)
    qy = abs(y - cy) - (hh - r)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def coverage(x, y, x0, y0, x1, y1, r, side):
    """Antialiased coverage of a rounded rectangle, in pixels of this size."""
    d = sd_round_rect(x, y, x0, y0, x1, y1, r) * side
    return clamp(0.5 - d)


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def lines_for(side):
    """The text lines on the page: (x0, x1, y_centre, height) in fractions.

    At 16-20 px a line is barely a pixel tall, so there are two of them and
    they are thick; from 24 px up there are three and the last one is short,
    which is what makes it read as writing rather than as a bar chart.
    """
    if side <= 20:
        return [(0.300, 0.700, 0.500, 0.085), (0.300, 0.700, 0.660, 0.085)]
    if side <= 32:
        return [(0.300, 0.700, 0.480, 0.060), (0.300, 0.700, 0.590, 0.060),
                (0.300, 0.700, 0.700, 0.060)]
    return [(0.300, 0.700, 0.492, 0.045), (0.300, 0.700, 0.600, 0.045),
            (0.300, 0.600, 0.708, 0.045)]


def render(side):
    """RGBA, straight alpha, one 0..255 tuple per pixel, row major."""
    px = bytearray(side * side * 4)
    sx0, sy0, sx1, sy1 = BOARD
    cx0, cy0, cx1, cy1 = CLIP
    gap = GAP
    lines = lines_for(side)

    for j in range(side):
        y = (j + 0.5) / side
        tile_rgb = lerp(TILE_TOP, TILE_BOTTOM, y)
        for i in range(side):
            x = (i + 0.5) / side

            a_tile = coverage(x, y, 0.0, 0.0, 1.0, 1.0, TILE_RADIUS, side)
            if a_tile <= 0.0:
                continue
            # everything inside the tile is opaque, so the colour can be
            # composited without tracking a separate alpha channel
            rgb = tile_rgb

            def paint(colour, cov):
                nonlocal rgb
                if cov <= 0.0:
                    return
                rgb = tuple(rgb[k] + (colour[k] - rgb[k]) * cov for k in range(3))

            paint(MARK, coverage(x, y, sx0, sy0, sx1, sy1, BOARD_RADIUS, side))
            # the grip sits on the page, so it is first punched out of it in
            # the tile's colour and then drawn: that gap is the whole gesture
            paint(tile_rgb, coverage(x, y, cx0 - gap, cy0 - gap, cx1 + gap,
                                     cy1 + gap, CLIP_RADIUS + gap, side))
            paint(MARK, coverage(x, y, cx0, cy0, cx1, cy1, CLIP_RADIUS, side))
            for lx0, lx1, lyc, lh in lines:
                paint(tile_rgb, coverage(x, y, lx0, lyc - lh * 0.5, lx1,
                                         lyc + lh * 0.5, lh * 0.5, side))

            o = (j * side + i) * 4
            px[o + 0] = int(rgb[0] + 0.5)
            px[o + 1] = int(rgb[1] + 0.5)
            px[o + 2] = int(rgb[2] + 0.5)
            px[o + 3] = int(a_tile * 255 + 0.5)
    return px


# --- encoders -------------------------------------------------------------

def png_bytes(w, h, rgba):
    """RGBA, 8 bit, no interlace."""
    raw = bytearray()
    stride = w * 4
    for j in range(h):
        raw.append(0)                      # filter: none
        raw += rgba[j * stride:(j + 1) * stride]

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def dib_bytes(side, rgba):
    """A 32-bit bottom-up DIB with its AND mask, the classic .ico frame."""
    header = struct.pack("<IiiHHIIiiII", 40, side, side * 2, 1, 32, 0,
                         side * side * 4, 0, 0, 0, 0)
    body = bytearray()
    for j in range(side - 1, -1, -1):
        for i in range(side):
            o = (j * side + i) * 4
            body += bytes((rgba[o + 2], rgba[o + 1], rgba[o + 0], rgba[o + 3]))
    mask_stride = ((side + 31) // 32) * 4
    mask = bytearray(mask_stride * side)   # all zero: alpha decides
    return header + bytes(body) + bytes(mask)


def ico_bytes(frames):
    """frames: list of (side, rgba). Above 64 px the frame is PNG, below it is
    a DIB, which is what every loader since Windows 95 understands."""
    out = bytearray(struct.pack("<HHH", 0, 1, len(frames)))
    offset = 6 + 16 * len(frames)
    payload = []
    for side, rgba in frames:
        data = png_bytes(side, side, rgba) if side > 64 else dib_bytes(side, rgba)
        out += struct.pack("<BBBBHHII", side if side < 256 else 0,
                           side if side < 256 else 0, 0, 0, 1, 32,
                           len(data), offset)
        offset += len(data)
        payload.append(data)
    for data in payload:
        out += data
    return bytes(out)


def preview_sheet(sizes=(16, 24, 32, 48), zoom=6):
    """The small sizes blown up with no smoothing, on both backgrounds, so the
    icon can be judged at the size it is actually seen at."""
    pad, gap = 8, 10
    cols = len(sizes)
    cell_w = max(sizes) * zoom
    w = pad * 2 + cols * cell_w + (cols - 1) * gap
    h = pad * 2 + 2 * cell_w + gap
    rgba = bytearray(w * h * 4)
    for k, bg in enumerate(((0xF3, 0xF4, 0xF6), (0x20, 0x22, 0x28))):
        row_y = pad + k * (cell_w + gap)
        for j in range(cell_w):
            for i in range(w):
                o = ((row_y + j) * w + i) * 4
                rgba[o:o + 4] = bytes((bg[0], bg[1], bg[2], 255))
        for c, side in enumerate(sizes):
            cell_x = pad + c * (cell_w + gap)
            small = render(side)
            scale = zoom if side == max(sizes) else zoom
            ox = cell_x + (cell_w - side * zoom) // 2
            oy = row_y + (cell_w - side * zoom) // 2
            for j in range(side * zoom):
                for i in range(side * zoom):
                    src = small[((j // zoom) * side + (i // zoom)) * 4:][:4]
                    a = src[3] / 255.0
                    x, y = ox + i, oy + j
                    if x >= w or y >= h:
                        continue
                    o = (y * w + x) * 4
                    rgba[o + 0] = int(src[0] * a + rgba[o + 0] * (1 - a) + 0.5)
                    rgba[o + 1] = int(src[1] * a + rgba[o + 1] * (1 - a) + 0.5)
                    rgba[o + 2] = int(src[2] * a + rgba[o + 2] * (1 - a) + 0.5)
                    rgba[o + 3] = 255
    return w, h, rgba


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview", metavar="PNG", nargs="?",
                    const="icon-preview.png",
                    help="write a sheet of the small sizes on light and dark")
    ap.add_argument("--out", default=None, help="where to write the .ico")
    args = ap.parse_args()

    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.dirname(here)
    out = args.out or os.path.join(root, "assets", "clipvault.ico")
    os.makedirs(os.path.dirname(out), exist_ok=True)

    sizes = (16, 20, 24, 32, 48, 64, 256)
    frames = [(s, render(s)) for s in sizes]
    data = ico_bytes(frames)
    with open(out, "wb") as f:
        f.write(data)
    print(f"{out}: {len(sizes)} sizes, {len(data)} bytes")

    big = os.path.join(root, "docs", "icon.png")
    with open(big, "wb") as f:
        f.write(png_bytes(256, 256, render(256)))
    print(f"{big}: 256 px preview")

    if args.preview:
        w, h, rgba = preview_sheet()
        with open(args.preview, "wb") as f:
            f.write(png_bytes(w, h, rgba))
        print(f"{args.preview}: {w}x{h}")


if __name__ == "__main__":
    main()
