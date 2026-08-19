#!/usr/bin/env python3
"""APSIS -- CIA banner generator (PLAN.md 10.2).

Emits, from one pixel-plotting pass:

    gfx/banner.png        256x128 RGB, per BRANDING.md "The CIA banner"
    gfx/banner_proof.png  the banner at 2x nearest-neighbour, for looking at

Run it from anywhere: python tools/gen_banner.py

WHY THE WORDMARK IS HAND-STROKED
---------------------------------
BRANDING.md and the standing rule at the top of this project both say every
asset is original -- nothing loaded, nothing borrowed. Loading a system font
file would put someone else's letterforms in the one piece of art a player
sees before the game even starts, so APSIS and its subtitle are drawn from a
small 5x7 stroke table defined below (GLYPHS), rendered as scaled filled
rectangles. That table is the entire "font": no font file is opened anywhere
in this script.

DETERMINISM
-----------
The only randomness is the background star scatter, and that uses a
`random.Random` instance seeded with a fixed constant rather than the module-
global RNG, so re-running the script reproduces the same stars and the same
bytes.
"""

import hashlib
import math
import os
import random
import sys

from PIL import Image

# ----------------------------------------------------------------------------
# BRANDING.md palette. Only these colours, plus documented blends of two.
# ----------------------------------------------------------------------------
VOID       = (0x06, 0x0A, 0x14)
VOID_HAZE  = (0x0E, 0x15, 0x26)
STAR       = (0xE8, 0xF0, 0xFF)
HULL_LIGHT = (0xED, 0xEF, 0xF2)
HULL_MID   = (0xC9, 0xCE, 0xD6)
HULL_SHADE = (0x8A, 0x92, 0x9E)
BURN       = (0xFF, 0x9A, 0x3C)
BURN_HOT   = (0xFF, 0xE0, 0xA3)
ORBIT      = (0x3F, 0xD0, 0xC9)

W, H = 256, 128


def lerp_rgb(a, b, t):
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


class Canvas:
    def __init__(self, w, h, bg):
        self.w = w
        self.h = h
        self.px = [bg] * (w * h)

    def set(self, x, y, colour):
        x = int(round(x))
        y = int(round(y))
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = colour

    def image(self):
        img = Image.new("RGB", (self.w, self.h))
        img.putdata(self.px)
        return img


# ----------------------------------------------------------------------------
# The wordmark font: a 5x7 (or 3x7 for space) stroke table, hand-authored in
# this file. Each glyph is a list of 7 row-strings; 'X' is an inked cell,
# '.' is empty. Rendered by scaling each inked cell into a filled rectangle,
# which is what makes this "rectangles and lines" rather than a font file.
# ----------------------------------------------------------------------------
GLYPHS = {
    "A": [".XXX.", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"],
    "B": ["XXXX.", "X...X", "X...X", "XXXX.", "X...X", "X...X", "XXXX."],
    "F": ["XXXXX", "X....", "X....", "XXXX.", "X....", "X....", "X...."],
    "G": [".XXXX", "X....", "X....", "X.XXX", "X...X", "X...X", ".XXXX"],
    "H": ["X...X", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"],
    "I": ["XXXXX", "..X..", "..X..", "..X..", "..X..", "..X..", "XXXXX"],
    "L": ["X....", "X....", "X....", "X....", "X....", "X....", "XXXXX"],
    "M": ["X...X", "XX.XX", "X.X.X", "X...X", "X...X", "X...X", "X...X"],
    "O": [".XXX.", "X...X", "X...X", "X...X", "X...X", "X...X", ".XXX."],
    "P": ["XXXX.", "X...X", "X...X", "XXXX.", "X....", "X....", "X...."],
    "R": ["XXXX.", "X...X", "X...X", "XXXX.", "X.X..", "X..X.", "X...X"],
    "S": [".XXXX", "X....", "X....", ".XXX.", "....X", "....X", "XXXX."],
    "T": ["XXXXX", "..X..", "..X..", "..X..", "..X..", "..X..", "..X.."],
    "U": ["X...X", "X...X", "X...X", "X...X", "X...X", "X...X", ".XXX."],
    "-": [".....", ".....", ".....", "XXXXX", ".....", ".....", "....."],
    " ": ["...", "...", "...", "...", "...", "...", "..."],
}
GLYPHS["—"] = GLYPHS["-"]  # em dash, drawn with the same short bar


def draw_text(c, text, x0, y0, scale, colour, gap_cells):
    x = x0
    for ch in text:
        rows = GLYPHS.get(ch)
        if rows is None:
            raise SystemExit("gen_banner: no glyph defined for %r" % ch)
        w_cells = len(rows[0])
        for row_i, row in enumerate(rows):
            for col_i, cell in enumerate(row):
                if cell != "X":
                    continue
                px0 = x + col_i * scale
                py0 = y0 + row_i * scale
                for dy in range(scale):
                    for dx in range(scale):
                        c.set(px0 + dx, py0 + dy, colour)
        x += (w_cells + gap_cells) * scale
    return x


# ----------------------------------------------------------------------------
# Background: Void -> Void haze vertical gradient, with a scatter of Star
# pixels.
# ----------------------------------------------------------------------------
def draw_background(c):
    for y in range(c.h):
        t = y / (c.h - 1)
        col = lerp_rgb(VOID, VOID_HAZE, t)
        for x in range(c.w):
            c.set(x, y, col)

    # Stars are kept out of the band the wordmark and subtitle occupy. Not for
    # legibility -- the text is drawn last and covers anything under it -- but
    # because a single Star pixel landing in the gap between the two lines sits
    # directly above a letter and reads as a diacritic. The first render put one
    # over the I of ORBITAL and it looked like "ORBİTAL". The rectangle is the
    # two text runs plus a couple of pixels of margin: x 12..182 covers the
    # 26-character subtitle (16 + 26*6 = 172), y 28..78 covers the 21 px title
    # at y=32 and the 7 px subtitle at y=66.
    rng = random.Random(20260819)  # fixed seed -- see module docstring
    placed = 0
    while placed < 60:
        x = rng.randrange(c.w)
        y = rng.randrange(c.h)
        if 12 <= x <= 182 and 28 <= y <= 78:
            continue
        c.set(x, y, STAR)
        placed += 1


# ----------------------------------------------------------------------------
# The rocket: one silhouette polygon (nose, body, two fins) plus a plume
# quad, both defined nose-up in local space and rotated for the ~30 deg
# ascent. Filled with a ray-casting point-in-polygon test, which (unlike a
# convex-only hull test) copes with the fins' concave notches.
# ----------------------------------------------------------------------------
def point_in_poly(poly, x, y):
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > y) != (yj > y):
            x_at_y = (xj - xi) * (y - yi) / (yj - yi) + xi
            if x < x_at_y:
                inside = not inside
        j = i
    return inside


def rotate_pts(pts, deg):
    r = math.radians(deg)
    cs, sn = math.cos(r), math.sin(r)
    return [(x * cs - y * sn, x * sn + y * cs) for x, y in pts]


def cylinder_colour(u, shade, mid, light):
    """The same defining SFS trick used in gen_atlas.py: a flat silhouette
    reads as a cylinder because of a horizontal ramp, highlight offset from
    centre so the light reads as coming from one side."""
    peak = 0.36
    t = u / peak if u <= peak else (1.0 - u) / (1.0 - peak)
    if t < 0.55:
        return lerp_rgb(shade, mid, t / 0.55)
    return lerp_rgb(mid, light, (t - 0.55) / 0.45)


def draw_rocket(c, cx, cy, deg):
    bw = 6  # body half-width, local units
    body = [
        (0, -40), (bw, -20), (bw, 16), (bw + 10, 28), (bw - 2, 16),
        (2, 30), (-2, 30), (-(bw - 2), 16), (-(bw + 10), 28), (-bw, 16), (-bw, -20),
    ]
    plume_outer = [(-9, 28), (9, 28), (5, 54), (-5, 54)]
    plume_inner = [(-4, 28), (4, 28), (2, 46), (-2, 46)]

    body_r = rotate_pts(body, deg)
    outer_r = rotate_pts(plume_outer, deg)
    inner_r = rotate_pts(plume_inner, deg)

    xs = [p[0] for p in body_r + outer_r]
    ys = [p[1] for p in body_r + outer_r]
    x0, x1 = int(math.floor(min(xs))) - 1, int(math.ceil(max(xs))) + 1
    y0, y1 = int(math.floor(min(ys))) - 1, int(math.ceil(max(ys))) + 1

    inv = math.radians(-deg)
    cos_i, sin_i = math.cos(inv), math.sin(inv)

    # Plume first, so the body painted after it reads as being in front.
    for yy in range(y0, y1 + 1):
        for xx in range(x0, x1 + 1):
            if not point_in_poly(outer_r, xx, yy):
                continue
            px, py = cx + xx, cy + yy
            if 0 <= px < c.w and 0 <= py < c.h:
                colour = BURN_HOT if point_in_poly(inner_r, xx, yy) else BURN
                c.set(px, py, colour)

    for yy in range(y0, y1 + 1):
        for xx in range(x0, x1 + 1):
            if not point_in_poly(body_r, xx, yy):
                continue
            px, py = cx + xx, cy + yy
            if not (0 <= px < c.w and 0 <= py < c.h):
                continue
            # Inverse-rotate back to local space so the hull ramp always
            # runs the same way across the silhouette regardless of the
            # ascent angle.
            lx = xx * cos_i - yy * sin_i
            u = (lx + (bw + 10)) / (2 * (bw + 10))
            c.set(px, py, cylinder_colour(u, HULL_SHADE, HULL_MID, HULL_LIGHT))


def draw_trajectory_arc(c, cx, cy, a, b, deg, colour, t_range, steps=500):
    rot = math.radians(deg)
    cos_r, sin_r = math.cos(rot), math.sin(rot)
    t0, t1 = t_range
    for i in range(steps + 1):
        t = t0 + (t1 - t0) * i / steps
        x0 = a * math.cos(t)
        y0 = b * math.sin(t)
        xr = x0 * cos_r - y0 * sin_r
        yr = x0 * sin_r + y0 * cos_r
        c.set(cx + xr, cy + yr, colour)


def build_banner():
    c = Canvas(W, H, VOID)
    draw_background(c)

    # Faint teal trajectory arc, behind the rocket. "Faint" = a documented
    # blend of two palette colours (Void haze, Orbit) rather than a new one.
    faint_orbit = lerp_rgb(VOID_HAZE, ORBIT, 0.42)
    draw_trajectory_arc(c, cx=214, cy=96, a=78, b=34, deg=-30,
                         colour=faint_orbit,
                         t_range=(math.radians(150), math.radians(255)))

    draw_rocket(c, cx=206, cy=80, deg=30)

    # Left two-thirds: the wordmark, wide-tracked, Star white, with the
    # subtitle beneath in Orbit teal at about a third the scale (7*3=21px
    # title letters, 7*1=7px subtitle letters -- exactly a third).
    draw_text(c, "APSIS", x0=16, y0=32, scale=3, colour=STAR, gap_cells=2)
    draw_text(c, "— ORBITAL FLIGHT SIMULATOR", x0=16, y0=66, scale=1,
              colour=ORBIT, gap_cells=1)

    return c.image()


def nn_upscale(img, factor):
    w, h = img.size
    out = Image.new("RGB", (w * factor, h * factor))
    src = img.load()
    dst = out.load()
    for y in range(h):
        for x in range(w):
            col = src[x, y]
            for dy in range(factor):
                for dx in range(factor):
                    dst[x * factor + dx, y * factor + dy] = col
    return out


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    banner = build_banner()
    proof = nn_upscale(banner, 2)

    targets = [
        (os.path.join(root, "gfx", "banner.png"), banner),
        (os.path.join(root, "gfx", "banner_proof.png"), proof),
    ]
    for path, img in targets:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        img.save(path, "PNG")
        with open(path, "rb") as f:
            data = f.read()
        print("wrote %-32s %7d bytes  sha1 %s"
              % (os.path.relpath(path, root), len(data), hashlib.sha1(data).hexdigest()[:12]))

    return 0


if __name__ == "__main__":
    sys.exit(main())
