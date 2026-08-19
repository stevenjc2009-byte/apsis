#!/usr/bin/env python3
"""APSIS -- icon generator (PLAN.md 10.1).

Emits, from direct pixel plotting at each resolution (no antialiasing --
BRANDING.md "The icon" is explicit that a 48px icon reads as mud if it is
blurred):

    gfx/icon48.png              48x48 SMDH large icon
    gfx/icon24.png               24x24 SMDH small icon, hand-drawn with its
                                  own reduction rules (no stars, ellipse
                                  becomes an arc, limb keeps its rim, dot is
                                  2x2) -- NOT a downscale of the 48
    gfx/icon24_downscaled.png    the 48x48 box-downsampled to 24x24. The SMDH
                                  tools generate the small icon this way, so
                                  THIS is what the console actually shows --
                                  it is the thing that has to pass BRANDING's
                                  "bright point on an orbit above a world"
                                  legibility rule, not the hand-drawn 24
    gfx/icon_proof.png           all three, 8x nearest-neighbour, side by
                                  side, for a human to look at in one image
    <root>/apsis.png             a copy of icon48.png -- the Makefile
                                  auto-detects a root apsis.png as APP_ICON

Run it from anywhere: python tools/gen_icon.py

DETERMINISM
-----------
No wall time, no dict-iteration luck, no randomness anywhere -- every pixel
is an integer computed from integers and from the ellipse maths below, so
re-running the script must reproduce byte-identical PNGs.
"""

import hashlib
import math
import os
import sys

from PIL import Image

# ----------------------------------------------------------------------------
# BRANDING.md palette. Only these colours, plus documented blends of two.
# ----------------------------------------------------------------------------
VOID     = (0x06, 0x0A, 0x14)
STAR     = (0xE8, 0xF0, 0xFF)
ORBIT    = (0x3F, 0xD0, 0xC9)
BURN     = (0xFF, 0x9A, 0x3C)
BURN_HOT = (0xFF, 0xE0, 0xA3)
SKY      = (0x6F, 0xA8, 0xDC)
LAND     = (0x5B, 0x8C, 0x5A)
SEA      = (0x2E, 0x5F, 0x8A)


class Canvas:
    """A plain RGB pixel buffer with bounds-checked plotting."""

    def __init__(self, w, h, bg):
        self.w = w
        self.h = h
        self.px = [bg] * (w * h)

    def set(self, x, y, colour):
        x = int(round(x))
        y = int(round(y))
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = colour

    def get(self, x, y):
        return self.px[y * self.w + x]

    def image(self):
        img = Image.new("RGB", (self.w, self.h))
        img.putdata(self.px)
        return img


def planet_limb(c, radius, sky_bias=1):
    """A wide circular limb across the bottom of the canvas: a Land/Sea arc
    with a one-pixel Sky rim above it. The circle's topmost point sits at
    the start of the canvas's bottom third (BRANDING.md), and its radius is
    large relative to the canvas so the curvature across the width is gentle
    rather than a visible dome.

    Painted AFTER the orbit ellipse, so it naturally overpaints the lower
    part of the ellipse -- the planet reads as being in front of the orbit
    line, not behind it.
    """
    cx = (c.w - 1) / 2.0
    cy_top = c.h * 2.0 / 3.0
    cy_center = cy_top + radius
    for x in range(c.w):
        dx = x - cx
        dx2 = dx * dx
        row = c.h if dx2 >= radius * radius else cy_center - math.sqrt(radius * radius - dx2)
        row_i = int(math.floor(row))

        # A slow cosine threshold reads as two or three continent-like
        # masses across the width, rather than a hard 50/50 split.
        land = math.cos(x / c.w * 2 * math.pi * 2.2 + 0.6) > 0.0
        fill = LAND if land else SEA
        for y in range(max(row_i, 0), c.h):
            c.set(x, y, fill)

        c.set(x, row_i - sky_bias, SKY)


def orbit_ellipse(c, cx, cy, a, b, angle_deg, t_range, steps, colour=ORBIT):
    """Plots a tilted ellipse, or a slice of one via t_range, one sample at a
    time. `steps` is chosen large enough that consecutive samples are never
    more than a pixel apart at this canvas size, which is what keeps the
    line ~1px thick without antialiasing. Returns every sampled (x, y) so
    the caller can find the apoapsis (the point with the smallest y)
    exactly, rather than re-deriving it analytically for an arbitrary
    rotation.
    """
    rot = math.radians(angle_deg)
    cos_r, sin_r = math.cos(rot), math.sin(rot)
    t0, t1 = t_range
    pts = []
    for i in range(steps + 1):
        t = t0 + (t1 - t0) * i / steps
        x0 = a * math.cos(t)
        y0 = b * math.sin(t)
        xr = x0 * cos_r - y0 * sin_r
        yr = x0 * sin_r + y0 * cos_r
        x, y = cx + xr, cy + yr
        pts.append((x, y))
        c.set(x, y, colour)
    return pts


def apoapsis_dot(c, pts, hot_size, glow, margin):
    """Finds the highest point (min y) among the ellipse samples and paints
    the Burn-hot dot with its Burn glow ring there -- always last, so the
    focal point sits on top of everything else. `margin` guards against the
    apoapsis landing too close to an edge: if it does, the ellipse
    parameters upstream are wrong and this must say so loudly rather than
    draw a silently clipped dot.
    """
    ax, ay = min(pts, key=lambda p: p[1])
    ax_i, ay_i = int(round(ax)), int(round(ay))
    if not (margin <= ax_i < c.w - margin and margin <= ay_i < c.h - margin):
        raise SystemExit(
            "gen_icon: apoapsis (%d,%d) is too close to the %dx%d edge -- "
            "adjust the ellipse parameters" % (ax_i, ay_i, c.w, c.h))

    half = hot_size // 2
    ring = half + glow
    for dy in range(-ring, ring + 1):
        for dx in range(-ring, ring + 1):
            if abs(dx) <= half and abs(dy) <= half:
                c.set(ax_i + dx, ay_i + dy, BURN_HOT)
            elif abs(dx) <= ring and abs(dy) <= ring:
                c.set(ax_i + dx, ay_i + dy, BURN)
    return ax_i, ay_i


def place_stars(c, candidates):
    """Four single-pixel Star dots in the dark corners. Each candidate is
    nudged, pixel by pixel along its own search direction, until it lands on
    an un-painted (Void) pixel -- fails loudly if none of the nudges find
    one, rather than silently drawing a star on the planet or the orbit
    line.
    """
    for (x, y, ddx, ddy) in candidates:
        for step in range(8):
            xi, yi = x + ddx * step, y + ddy * step
            if 0 <= xi < c.w and 0 <= yi < c.h and c.get(xi, yi) == VOID:
                c.set(xi, yi, STAR)
                break
        else:
            raise SystemExit("gen_icon: no Void pixel found near star candidate (%d,%d)" % (x, y))


def build_icon48():
    c = Canvas(48, 48, VOID)
    pts = orbit_ellipse(c, cx=24, cy=17, a=20, b=9, angle_deg=-20,
                         t_range=(0.0, 2 * math.pi), steps=3000)
    planet_limb(c, radius=60)
    place_stars(c, [
        (4, 4, 1, 1), (43, 4, -1, 1),
        (4, 27, 1, -1), (43, 27, -1, -1),
    ])
    apoapsis_dot(c, pts, hot_size=3, glow=1, margin=3)
    return c.image()


def build_icon24():
    """The 24x24 reduction, per BRANDING.md: no stars, the ellipse becomes a
    simple arc (only the top half of the parametric curve is drawn -- an
    open arc, not a closed loop), the limb keeps its rim, and the apoapsis
    dot stays 2x2, proportionally larger than at 48x48 because it is the
    thing that has to read.
    """
    c = Canvas(24, 24, VOID)
    pts = orbit_ellipse(c, cx=12, cy=9, a=10, b=5, angle_deg=-20,
                         t_range=(math.pi, 2 * math.pi), steps=1500)
    planet_limb(c, radius=30)
    apoapsis_dot(c, pts, hot_size=2, glow=1, margin=2)
    return c.image()


def box_downsample_2x(img48):
    """The 48x48 box-downsampled to 24x24 by averaging each 2x2 block --
    what an SMDH tool actually does to derive the small icon from the large
    one, so this (not icon24.png) is what the console shows."""
    src = img48.load()
    out = Image.new("RGB", (24, 24))
    dst = out.load()
    for y in range(24):
        for x in range(24):
            acc = [0, 0, 0]
            for dy in range(2):
                for dx in range(2):
                    p = src[x * 2 + dx, y * 2 + dy]
                    for i in range(3):
                        acc[i] += p[i]
            dst[x, y] = tuple((v + 2) // 4 for v in acc)
    return out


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


def build_proof(icon48, icon24, icon24_down):
    a = nn_upscale(icon48, 8)          # 384x384
    b = nn_upscale(icon24, 8)          # 192x192
    d = nn_upscale(icon24_down, 8)     # 192x192
    gap = 8
    w = a.width + gap + b.width + gap + d.width
    h = max(a.height, b.height, d.height)
    out = Image.new("RGB", (w, h), VOID)
    out.paste(a, (0, (h - a.height) // 2))
    out.paste(b, (a.width + gap, (h - b.height) // 2))
    out.paste(d, (a.width + gap + b.width + gap, (h - d.height) // 2))
    return out


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    icon48 = build_icon48()
    icon24 = build_icon24()
    icon24_down = box_downsample_2x(icon48)
    proof = build_proof(icon48, icon24, icon24_down)

    targets = [
        (os.path.join(root, "gfx", "icon48.png"), icon48),
        (os.path.join(root, "gfx", "icon24.png"), icon24),
        (os.path.join(root, "gfx", "icon24_downscaled.png"), icon24_down),
        (os.path.join(root, "gfx", "icon_proof.png"), proof),
        (os.path.join(root, "apsis.png"), icon48),
    ]

    for path, img in targets:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        img.save(path, "PNG")
        with open(path, "rb") as f:
            data = f.read()
        print("wrote %-42s %7d bytes  sha1 %s"
              % (os.path.relpath(path, root), len(data), hashlib.sha1(data).hexdigest()[:12]))

    return 0


if __name__ == "__main__":
    sys.exit(main())
