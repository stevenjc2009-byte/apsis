#!/usr/bin/env python3
"""APSIS — the part atlas generator (Phase 4.2).

Emits three files from ONE run over ONE pixel array:

    gfx/parts.png            the human-viewable artifact
    source/gen/atlas_uv.h    the UV manifest the game compiles against
    data/parts_atlas.bin     the raw texels the 3DS uploads

Run it from anywhere:  python3 tools/gen_atlas.py
Check it without writing:  python3 tools/gen_atlas.py --check

WHY THREE FILES AND NOT ONE
---------------------------
The PNG is what a person looks at. The manifest is what the compiler reads. The .bin is
what the console uploads. Emitting all three from the same array in the same run is the
whole point: there is no step where a rectangle is typed twice, so the atlas and the code
cannot disagree. PLAN.md 4.2 asks for the first two by name; the third exists because of
how the atlas is built on the device — see "WHY A RAW BLOB" below.

WHY A RAW BLOB AND NOT A t3x
----------------------------
The obvious 3DS pipeline is parts.png -> .t3s -> tex3ds -> parts.t3x -> its own texture.
Rejected: this renderer's entire design is ONE atlas bound once with zero texture changes
per frame (see source/gfx/atlas.h), and the atlas also carries two regions that cannot
come from a PNG at all — the atmosphere's exponential density column, whose curve is tied
to a constant in C, and the star tile, which sim-side code bakes from a seed and which the
host suite tests. A second texture would buy authored art at the price of the one
invariant the Phase 1 spike exists to protect.

So `source/gfx/atlas.c` keeps building the atlas in linear RGBA8 at boot, and simply
blits these texels into it. The blob is uncompressed because the alternative is a PNG
decoder on a 268 MHz core; it is kept small by emitting only the USED rows of the parts
region, rounded up to the PICA200's 8-texel tile height.

WHY IT READS data/parts.txt
---------------------------
Sprite sizes are not typed here. The script parses the part file and rasterises each
sprite at exactly `size * TEXELS_PER_METRE`, using THE PART'S OWN COLLISION HULL as the
silhouette. A part therefore cannot be drawn as a shape it does not collide as, and
`tests/test_atlas_uv.c` re-checks the emitted rectangles against the sizes the C parser
reads — two independent parsers agreeing, or the suite goes red.

DETERMINISM
-----------
PLAN.md's verify for 4.2 is "re-running the script reproduces a byte-identical atlas", so
nothing here may depend on dict iteration luck, wall time or floating-point mood: parts
are sorted by id, the packer is a plain deterministic shelf, and the PNG is written with
a fixed zlib level. Every colour is an integer computed from integers.
"""

import argparse
import hashlib
import math
import os
import struct
import sys
import zlib

# --------------------------------------------------------------------------------------
# Layout. These MUST match source/gfx/atlas.h — the manifest emits them back out as
# #defines and source/gfx/atlas.c is what consumes them, so a disagreement is a compile
# error there rather than a wrong-looking rocket here.
# --------------------------------------------------------------------------------------
ATLAS_W = 512
ATLAS_H = 256

# The parts region is the middle strip: the left 128 px hold the Phase 1 spike's synthetic
# cells (which must not change — their numbers are the H1 benchmark) and the right 256 px
# hold the star tile.
PARTS_X = 128
PARTS_Y = 0
PARTS_W = 128
PARTS_H = 256

# BRANDING.md's original scale rule was 1 part-metre = 8 texels. The 2026-08-22 art
# pass DOUBLED it: at 8 texels/m the sprites sampled soft under any magnification and
# there was no room to paint bell flares, rim rings or weld seams at all. Every consumer
# reads this value back out of the emitted manifest (atlasSpriteSize divides by it, the
# host test asserts against it), so doubling the texels doubles the rectangles and leaves
# every world-space size exactly what it was — logical part sizes never moved. BRANDING.md
# still says 8; it is owed an update, and this comment is where the discrepancy lives.
TEXELS_PER_METRE = 16

# The PICA200 tiles textures in 8x8 blocks. Rounding the emitted blob up to that keeps the
# blit in source/gfx/atlas.c on whole tiles and keeps the file small.
TILE = 8

# Coverage supersampling for the silhouette. BRANDING.md asks for hard silhouettes and no
# outlines; that is about keylines, not about staircase edges. 4x4 gives 17 alpha levels,
# which is enough at this size and costs nothing at runtime (edge texels only).
SS = 4

# --------------------------------------------------------------------------------------
# BRANDING.md palette. Fifteen colours are defined there; these are the five this
# script paints with. ONE dict, copied verbatim from the BRANDING.md "Palette" table,
# so there is a single place a colour value can be wrong — everything else in this file
# reads from it rather than carrying its own copy.
# --------------------------------------------------------------------------------------
PALETTE = {
    # Role          Hex        BRANDING.md note
    "HULL_LIGHT": (0xED, 0xEF, 0xF2),   # Cylinder highlight band
    "HULL_MID":   (0xC9, 0xCE, 0xD6),   # Cylinder base
    "HULL_SHADE": (0x8A, 0x92, 0x9E),   # Cylinder edge falloff
    "HULL_DARK":  (0x3A, 0x40, 0x49),   # Engine bells, greebles, nose cones
    "HAZARD":     (0xF0, 0xB4, 0x29),   # Decoupler stripes, warnings
}


def lerp_rgb(a, b, t):
    """Integer-safe blend. t is clamped to 0..1."""
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def cylinder_colour(u, dark, mid, light):
    """The defining SFS trick: a flat shape reads as a cylinder because of a horizontal
    five-band ramp baked into the texture — shade, mid, light, mid, shade. `u` is 0 at the
    left edge of the part and 1 at the right.

    The highlight sits at 36% rather than 50% so the light reads as coming from one side.
    That offset is the difference between "a cylinder" and "a tube with a stripe on it".
    """
    peak = 0.36
    if u <= peak:
        t = u / peak                       # left edge -> highlight
    else:
        t = (1.0 - u) / (1.0 - peak)       # highlight -> right edge
    # t is 0 at the silhouette edges and 1 at the highlight. Two segments so the mid tone
    # gets real width instead of being a single texel on the way past.
    if t < 0.55:
        return lerp_rgb(dark, mid, t / 0.55)
    return lerp_rgb(mid, light, (t - 0.55) / 0.45)


def scale_rgb(c, k):
    """Multiply a colour by a brightness factor, clamped to full scale. Used by the
    vertical gradient, which modulates rather than blends — blending toward a fixed
    target would grey out whatever it touched."""
    return tuple(min(255, int(round(ch * k))) for ch in c)


# The vertical metal gradient, four stops of brightness from top to bottom. SFS tanks
# are not lit uniformly down their length: the upper body catches light, the foot of
# the tank falls into shadow. These multiply the horizontal cylinder ramp rather than
# replace it, so a tank keeps its centre-left sheen AND gains the vertical falloff —
# two cues, one flat-shaded sprite. Values are mild on purpose: at 2x resolution a
# heavy ramp reads as dirt, not as shading.
_VERT_STOPS = ((0.00, 1.06), (0.33, 1.00), (0.66, 0.95), (1.00, 0.88))


def vertical_sheen(c, v):
    """Apply _VERT_STOPS to colour c at vertical coordinate v (0 top .. 1 bottom)."""
    for (v0, m0), (v1, m1) in zip(_VERT_STOPS, _VERT_STOPS[1:]):
        if v <= v1:
            return scale_rgb(c, m0 + (m1 - m0) * (v - v0) / (v1 - v0))
    return scale_rgb(c, _VERT_STOPS[-1][1])


# --------------------------------------------------------------------------------------
# A very small reader for data/parts.txt.
#
# It reads ONLY what the art needs — id, sprite, size, hull, thrust, separate, rcs,
# chute, legs — and
# validates nothing else: source/sim/part.c is the parser of record, the host suite runs
# it over this same file, and a second full validator here would be a second thing to keep
# correct. What it does do is fail loudly rather than guess.
# --------------------------------------------------------------------------------------
def read_parts(path):
    parts = []
    cur = None
    with open(path, "r", encoding="utf-8") as f:
        for lineno, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0]
            tok = line.split()
            if not tok:
                continue
            key = tok[0]

            if key == "part":
                cur = {"id": tok[1], "sprite": None, "size": None,
                       "hull": [], "thrust": 0.0, "separate": 0.0, "rcs": 0.0,
                       "chute": 0.0, "legs": 0.0, "dock": 0.0}
                continue
            if cur is None:
                continue
            if key == "end":
                for field in ("sprite", "size"):
                    if cur[field] is None:
                        raise SystemExit(
                            "gen_atlas: part '%s' has no %s (line %d)"
                            % (cur["id"], field, lineno))
                if len(cur["hull"]) < 3:
                    raise SystemExit(
                        "gen_atlas: part '%s' has no hull (line %d)"
                        % (cur["id"], lineno))
                parts.append(cur)
                cur = None
                continue

            if key == "sprite":
                cur["sprite"] = tok[1]
            elif key == "size":
                cur["size"] = (float(tok[1]), float(tok[2]))
            elif key == "thrust":
                cur["thrust"] = float(tok[1])
            elif key == "separate":
                cur["separate"] = float(tok[1])
            elif key == "rcs":
                cur["rcs"] = float(tok[1])
            elif key == "chute":
                cur["chute"] = float(tok[1])
            elif key == "legs":
                cur["legs"] = float(tok[1])
            elif key == "dock":
                cur["dock"] = float(tok[1])
            elif key == "hull":
                vals = [float(v) for v in tok[1:]]
                cur["hull"] = [(vals[i], vals[i + 1]) for i in range(0, len(vals), 2)]

    if not parts:
        raise SystemExit("gen_atlas: no parts in %s" % path)
    return sorted(parts, key=lambda p: p["id"])


def sprite_size_texels(part):
    """Exactly size * TEXELS_PER_METRE, or a hard stop. Rounding silently is how a
    sprite ends up half a texel wider than the part it is drawn on, which then looks
    like a physics offset."""
    out = []
    for i, axis in enumerate("wh"):
        exact = part["size"][i] * TEXELS_PER_METRE
        n = int(round(exact))
        if abs(exact - n) > 1e-9:
            raise SystemExit(
                "gen_atlas: part '%s' is %.4f m %s, which is %.4f texels at %d texels/m — "
                "sizes must land on whole texels (multiples of %.3f m)"
                % (part["id"], part["size"][i], axis, exact, TEXELS_PER_METRE,
                   1.0 / TEXELS_PER_METRE))
        if n < 1:
            raise SystemExit("gen_atlas: part '%s' has a zero-sized sprite" % part["id"])
        out.append(n)
    return out[0], out[1]


def inside_hull(hull, px, py):
    """Point-in-convex-polygon, counter-clockwise. The hull is guaranteed CCW and convex
    by source/sim/part.c, which is why this can be a plain sign test."""
    for i in range(len(hull)):
        ax, ay = hull[i]
        bx, by = hull[(i + 1) % len(hull)]
        if (bx - ax) * (py - ay) - (by - ay) * (px - ax) < 0.0:
            return False
    return True


def seg_dist(px, py, ax, ay, bx, by):
    """Distance from a point to a line segment, in whatever units the arguments are in.
    Used by the leg sprite to test texels against its struts; nothing else."""
    vx, vy = bx - ax, by - ay
    t = ((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy)
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return math.hypot(px - (ax + t * vx), py - (ay + t * vy))


def paint_sprite(part):
    """Returns (w, h, [RGBA bytes]) — one sprite, top row first.

    The silhouette is still the part's own collision hull, supersampled for coverage —
    a part cannot be drawn as a shape it does not collide as. What the 2026-08-22 art
    pass changed is what FILLS that silhouette. The old ramp-plus-nubs read as coloured
    rectangles; these paint machined metal the way SFS parts do, per family:

    TANKS stack three cues. Horizontal: cylinder_colour's off-centre highlight, which
    alone turns a rectangle into a round hull. Vertical: vertical_sheen's faint
    four-stop falloff toward the base, so light has a direction. Detail: a bright rim
    ring two texels deep at top and bottom — SFS tanks end in lit end caps, and the
    ring doubles as the seam that keeps two stacked tanks reading as two — plus one
    weld seam at mid-height on anything tall enough to carry one.

    NOSE CONES share every tank layer except the weld and the TOP ring: the tip is an
    aerodynamic edge, not a joint, and ringing it would draw a bright halo around air.

    ENGINES are painted as the hardware stack they are, top to bottom: mount plate flat
    against whatever is above; a machinery deck carrying the turbopump DOME (its own
    ellipse, lighter core where light lands); a pure-dark throat shadow under the deck;
    then the bell — dark metal brighter down the centreline, cooling channels as light
    grooves every few columns, an inner-exit shadow ellipse hinting at the hollow, and
    a lit lip along the bottom rows. BRANDING.md rule 3 throughout: mechanism = dark.

    DECOUPLERS keep hazard yellow (BRANDING.md rule 3 — things that separate) but wear
    it as a DOUBLE ring flanking a dark centre seam. At 8 texels tall each band is one
    row, which is exactly why it reads as rings rather than as a stripe.

    RCS BLOCKS stay a hull segment in the ramp — structure first — with their four
    nozzles back as dark stubs centred on each EDGE, not the corners: the nozzles fire
    along local +X/-X/+Y/-Y (source/sim/part.h), and a stub sits honestly where thrust
    leaves. NOT hazard yellow: an RCS block neither separates nor explodes, and spending
    the game's one alarm colour on a safe part would make the colour mean nothing.

    PARACHUTES are the STOWED state only: a metal canister whose packed canopy is a
    dark domed cap, deepest mid-canister like a mound of folded fabric, on a mouth
    ring above plain metal. The open canopy belongs to another draw path entirely.

    LEGS stop pretending to be a rectangle: everything that is not structure goes fully
    transparent even inside the hull. Two struts run from the top corners to the bottom
    centre — the folded A-frame whose apex lands exactly where MECH_LEG_REACH puts the
    deployed foot — into a foot pad with a lit bevel row. What remains reads as a leg.

    DOCKING PORTS are concentric rings about the mid-height: outer capture ring,
    shoulder, inner ring, bright seal — with dark alignment ticks at the seal's ends.
    """
    w, h = sprite_size_texels(part)
    hw = part["size"][0] * 0.5
    hh = part["size"][1] * 0.5
    is_engine = part["thrust"] > 0.0
    separates = part["separate"] > 0.0
    is_rcs = part["rcs"] > 0.0
    is_dock = part["dock"] > 0.0
    is_chute = part["chute"] > 0.0
    is_leg = part["legs"] > 0.0

    # Pulled once from PALETTE, the single source of truth, rather than each call site
    # spelling out a dict key.
    hull_light = PALETTE["HULL_LIGHT"]
    hull_mid = PALETTE["HULL_MID"]
    hull_shade = PALETTE["HULL_SHADE"]
    hull_dark = PALETTE["HULL_DARK"]
    hazard = PALETTE["HAZARD"]

    # Nozzle footprint, derived rather than typed so a bigger RCS block gets
    # proportionally bigger nozzles: half-width of the up/down pair, half-height of the
    # side pair. Four texels across on today's 32-texel block is the smallest thing that
    # still reads as a nozzle instead of as dirt.
    nub_x = max(2, w // 8)
    nub_y = max(1, h // 4)

    # Cooling-channel pitch on engine bells: a groove every p-th column. An eighth of the
    # width gives eight channels on the Condor and still two visible ones on the Kestrel —
    # fewer than that and the bell reads as plain black again.
    rib_pitch = max(3, w // 8)

    px = bytearray(w * h * 4)
    for ty in range(h):
        for tx in range(w):
            # Coverage over the hull, and the ramp coordinate at the texel centre.
            hits = 0
            for sy in range(SS):
                for sx in range(SS):
                    fx = (tx + (sx + 0.5) / SS) / w      # 0..1 across the sprite
                    fy = (ty + (sy + 0.5) / SS) / h      # 0..1 down the sprite
                    # Part-local metres. y is negated because texel row 0 is the TOP of
                    # the sprite and +y is up in part space.
                    mx = (fx - 0.5) * 2.0 * hw
                    my = (0.5 - fy) * 2.0 * hh
                    if inside_hull(part["hull"], mx, my):
                        hits += 1

            if hits == 0:
                continue

            u = (tx + 0.5) / w
            v = (ty + 0.5) / h

            if is_engine:
                # Painted top-down as the hardware stack an engine actually is.
                if v < 0.10:
                    # Mount plate: the flange bolted flat against whatever sits above.
                    r, g, b = hull_dark
                elif v < 0.34:
                    # Machinery deck carrying the turbopump dome. The dome is its own
                    # ellipse, lighter than the deck, with a lighter core still where
                    # the light lands — three tones inside one shape, no outlines.
                    e = ((u - 0.5) / 0.17) ** 2 + ((v - 0.30) / 0.13) ** 2
                    if e < 1.0:
                        r, g, b = lerp_rgb(hull_dark, hull_shade, 0.30)
                        if e < 0.45:
                            r, g, b = lerp_rgb(hull_dark, hull_shade, 0.48)
                    else:
                        r, g, b = hull_dark
                elif v < 0.42:
                    # Throat shadow: the darkest band on the sprite, pinching the bell
                    # off from the machinery above it. The hull already draws narrow-
                    # throat-wide-exit as a silhouette; this is where the flare starts.
                    r, g, b = hull_dark
                else:
                    # The bell: dark metal brighter down the centreline, because the
                    # expansion cone faces the viewer there and falls into shade at the
                    # silhouette edges.
                    t = 1.0 - abs(u - 0.5) * 1.7
                    t = 0.0 if t < 0.0 else t
                    r, g, b = lerp_rgb(hull_dark, hull_shade, 0.08 + 0.20 * t)
                    # Cooling channels: a lighter groove every rib_pitch columns, so the
                    # regenerative passages read without turning into stripes.
                    if tx % rib_pitch == rib_pitch // 2:
                        r, g, b = lerp_rgb((r, g, b), hull_shade, 0.14)
                    # Inner-exit shadow: an ellipse straddling the bottom edge, dark as
                    # the throat — the hollow you see looking INTO a nozzle.
                    e = ((u - 0.5) / 0.40) ** 2 + ((v - 1.04) / 0.13) ** 2
                    if e < 1.0:
                        r, g, b = hull_dark
                    # Exit lip: the last rows go light — SFS bells end on a thin bright
                    # rim, and it doubles as the sprite's grounding edge against space.
                    if ty >= h - 2:
                        r, g, b = lerp_rgb((r, g, b), hull_light, 0.55)

            elif is_leg:
                # Structure only, and everything else goes FULLY TRANSPARENT even though
                # the hull covers it — this is what makes the sprite read as a leg rather
                # than as a striped rectangle. Two struts run top-corner to bottom-centre
                # (the folded A-frame whose apex is where MECH_LEG_REACH puts the foot),
                # meeting a foot pad two rows deep with one lit bevel row.
                d1 = seg_dist(tx + 0.5, ty + 0.5, 0.5, 0.5, w / 2.0, float(h))
                d2 = seg_dist(tx + 0.5, ty + 0.5, w - 0.5, 0.5, w / 2.0, float(h))
                pad = ty >= h - 2 and abs((tx + 0.5) - w / 2.0) <= w // 8
                if not (d1 < 1.1 or d2 < 1.1 or pad):
                    continue
                if pad and ty == h - 2:
                    r, g, b = lerp_rgb(hull_dark, hull_light, 0.30)
                else:
                    r, g, b = hull_dark

            else:
                # Everything that is hull-metal shares the same two shading cues: the
                # horizontal cylinder ramp plus the vertical sheen on top of it.
                ramp = vertical_sheen(
                    cylinder_colour(u, hull_shade, hull_mid, hull_light), v)

                if separates:
                    # Decoupler: double hazard ring flanking a dark centre seam. One
                    # texel per band at today's heights is exactly why it reads as
                    # rings; hazard stays blended OVER the ramp so the part is still a
                    # cylinder first and a warning second (BRANDING.md rule 3).
                    seam = ty == h // 2
                    band = ((h // 2 - 3) <= ty <= (h // 2 - 2)) or \
                           ((h // 2 + 1) <= ty <= (h // 2 + 2))
                    rim = ty < 2 or ty >= h - 2
                    if seam:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.75)
                    elif band:
                        r, g, b = lerp_rgb(ramp, hazard, 0.85)
                    elif rim:
                        r, g, b = lerp_rgb(ramp, hull_light, 0.60)
                    else:
                        r, g, b = ramp

                elif is_rcs:
                    # Nozzle stubs centred on each EDGE, full HULL_DARK and unblended —
                    # a half-hull smudge on an 8-texel-tall block reads as dirt. Top and
                    # bottom carry the +Y/-Y pair, the short ends carry +X/-X, matching
                    # sim/part.h's four-nozzle convention.
                    r, g, b = ramp
                    if (ty == 0 or ty == h - 1) and abs(tx - w // 2) < nub_x:
                        r, g, b = hull_dark
                    if (tx == 0 or tx == w - 1) and abs(ty - (h - 1) // 2) < nub_y:
                        r, g, b = hull_dark

                elif is_chute:
                    # Stowed state only: packed canopy as a dark domed cap, deepest mid-
                    # canister (a parabola in nx), on a mouth ring, above plain metal.
                    # The open canopy is another draw path's problem entirely.
                    nx = u * 2.0 - 1.0                     # -1..1 across the canister
                    cap_d = 0.26 + 0.18 * (1.0 - nx * nx)  # cap depth, fraction of h
                    if v < cap_d:
                        r, g, b = hull_dark
                        if v > cap_d - 1.5 / h:            # pack-door retaining band
                            r, g, b = lerp_rgb(hull_dark, hull_shade, 0.45)
                    elif v < cap_d + 1.5 / h:
                        r, g, b = lerp_rgb(hull_dark, hull_light, 0.50)   # mouth ring
                    else:
                        r, g, b = ramp
                        if ty >= h - 2:
                            r, g, b = lerp_rgb(ramp, hull_light, 0.55)

                elif is_dock:
                    # Ringed collar built symmetrically about the mid-height — outer
                    # capture ring, shoulder, inner ring, seal — with alignment ticks
                    # at the seal's ends so rotation is visible at a glance. Measuring
                    # distance from the middle in ROWS keeps it symmetric for free at
                    # any height this family ever grows to.
                    mid = abs(ty - (h - 1) / 2.0)
                    if mid > 2.5:
                        r, g, b = hull_dark
                    elif mid > 1.5:
                        r, g, b = lerp_rgb(hull_dark, hull_light, 0.35)
                    elif mid > 0.5:
                        r, g, b = hull_dark
                    elif tx < w // 8 or tx >= w - w // 8:
                        r, g, b = hull_dark
                    else:
                        r, g, b = hull_light

                else:
                    # Tank, and nose_cone. Both get the same three layers; only the tip
                    # and the weld differ, keyed off the id because neither belongs in
                    # parts.txt as data. Bottom rim always (that joint meets the stack);
                    # top rim and weld only on true cylinders — ringing a tapering tip
                    # would halo thin air.
                    is_nose = part["id"] == "nose_cone"
                    r, g, b = ramp
                    if ty >= h - 2:
                        r, g, b = lerp_rgb(ramp, hull_light, 0.65)
                    if not is_nose:
                        if ty < 2:
                            r, g, b = lerp_rgb(ramp, hull_light, 0.65)
                        elif h >= 12 and ty == h // 2:
                            r, g, b = lerp_rgb(ramp, hull_shade, 0.20)

            a = (hits * 255) // (SS * SS)
            o = (ty * w + tx) * 4
            px[o + 0] = r
            px[o + 1] = g
            px[o + 2] = b
            px[o + 3] = a

    return w, h, px


def pack(sprites):
    """A first-fit-decreasing shelf packer: TALLEST sprite first, each into the FIRST
    existing shelf it still fits, a new shelf below the rest when none does.

    History: this was a plain left-to-right walk over the id-sorted list, which fit the
    128 x 256 parts region at 8 texels/metre. At 16 it needed 276 rows and overflowed —
    and the region cannot grow, because tests/test_atlas_uv.c pins HOST_ATLAS_H 256 and
    HOST_ATLAS_STAR_X 256, capping this strip at 128 wide forever. The single-shelf walk
    also strands whole rows whenever a wide sprite cannot follow a narrow one onto an
    otherwise empty shelf. First-fit over ALL open shelves keeps those gaps working;
    these fourteen sprites land in 232 rows instead of not fitting at all.

    Still nowhere near tightest-possible packing, and still exactly reproducible, which
    is the property PLAN.md 4.2 actually demands: the order is a stable sort on
    (-height, -width, name), shelves are scanned in creation order, and no step consults
    anything but the rectangles themselves. Identical input, identical atlas.
    """
    placed = []
    shelves = []                       # [y, height, x_next], in creation order
    for name, w, h, px in sorted(sprites, key=lambda s: (-s[2], -s[1], s[0])):
        for sh in shelves:
            # A 1-texel gap after every sprite, so a magnified bilinear tap at a
            # sprite's edge cannot reach its neighbour. atlasSpriteUV also insets by
            # half a texel; the gap is what makes that enough.
            if sh[2] + w <= PARTS_W:
                placed.append((name, sh[2], sh[0], w, h, px))
                sh[2] += w + 1
                break
        else:
            # New shelf. Sprites arrive height-descending, so the newest shelf is
            # always the lowest one and stacking under shelves[-1] is exact.
            y = shelves[-1][0] + shelves[-1][1] + 1 if shelves else 0
            if y + h > PARTS_H:
                raise SystemExit(
                    "gen_atlas: the parts region (%dx%d) is full — atlas.h needs a "
                    "bigger one" % (PARTS_W, PARTS_H))
            shelves.append([y, h, w + 1])
            placed.append((name, 0, y, w, h, px))
    return placed


def compose(placed):
    """Blits the packed sprites into one RGBA8 region, top row first. Returns
    (used_height_rounded_to_tile, bytes)."""
    used = 0
    for _, _, y, _, h, _ in placed:
        used = max(used, y + h)
    blob_h = ((used + TILE - 1) // TILE) * TILE
    if blob_h == 0:
        blob_h = TILE

    img = bytearray(PARTS_W * blob_h * 4)
    for _, x, y, w, h, px in placed:
        for row in range(h):
            src = row * w * 4
            dst = ((y + row) * PARTS_W + x) * 4
            img[dst:dst + w * 4] = px[src:src + w * 4]
    return blob_h, bytes(img)


# --------------------------------------------------------------------------------------
# PNG, hand-rolled on zlib alone.
#
# Pillow is not a dependency of this project and adding one to write eight kilobytes of
# flat colour would be silly. Hand-rolling it also pins the output byte-for-byte: a fixed
# zlib level and a fixed filter byte mean the same pixels always produce the same file,
# which is exactly what PLAN.md 4.2 asks to be verifiable.
# --------------------------------------------------------------------------------------
def png_chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data +
            struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(path, w, h, rgba):
    raw = bytearray()
    for y in range(h):
        raw.append(0)                                  # filter type 0, none
        raw += rgba[y * w * 4:(y + 1) * w * 4]

    out = b"\x89PNG\r\n\x1a\n"
    out += png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    out += png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    out += png_chunk(b"IEND", b"")
    return out


def write_manifest(placed, blob_h):
    L = []
    A = L.append
    A("// APSIS — part atlas UV manifest. GENERATED by tools/gen_atlas.py — DO NOT EDIT.")
    A("//")
    A("// Re-run the script instead. It emits this header, gfx/parts.png and")
    A("// data/parts_atlas.bin from one pass over one pixel array, which is the only")
    A("// reason the atlas and the code cannot disagree about where a sprite is.")
    A("//")
    A("// Rectangles are in TEXELS, measured from the top-left of the whole atlas, in the")
    A("// linear (pre-tiling) image source/gfx/atlas.c builds at boot.")
    A("")
    A("#pragma once")
    A("")
    A("// Mirrors of the layout constants the generator used. source/gfx/atlas.c")
    A("// static-asserts these against source/gfx/atlas.h, so a change to either side")
    A("// that is not made to both is a COMPILE error rather than a wrong-looking rocket.")
    A("#define ATLAS_GEN_W       %d" % ATLAS_W)
    A("#define ATLAS_GEN_H       %d" % ATLAS_H)
    A("#define ATLAS_PARTS_X     %d" % PARTS_X)
    A("#define ATLAS_PARTS_Y     %d" % PARTS_Y)
    A("#define ATLAS_PARTS_W     %d" % PARTS_W)
    A("#define ATLAS_PARTS_H     %d" % PARTS_H)
    A("")
    A("// Rows actually used, rounded up to the PICA200's 8-texel tile height. Only these")
    A("// rows are in data/parts_atlas.bin; the rest of the region is transparent.")
    A("#define ATLAS_PARTS_BLOB_H %d" % blob_h)
    A("#define ATLAS_PARTS_BLOB_BYTES (ATLAS_PARTS_W * ATLAS_PARTS_BLOB_H * 4)")
    A("")
    A("// Art scale, from BRANDING.md: every sprite is exactly its part's size in metres")
    A("// times this. Nothing needs a per-part scale fudge at draw time.")
    A("#define ATLAS_TEXELS_PER_METRE %d" % TEXELS_PER_METRE)
    A("")
    A("enum {")
    for name, _, _, _, _, _ in placed:
        A("\tATLAS_SPRITE_%s," % name.upper())
    A("\tATLAS_SPRITE_COUNT")
    A("};")
    A("")
    A("typedef struct {")
    A("\tconst char *name;   // matches the `sprite` field in data/parts.txt")
    A("\tshort x, y, w, h;   // texels, from the top-left of the atlas")
    A("} AtlasSprite;")
    A("")
    A("static const AtlasSprite atlas_sprites[ATLAS_SPRITE_COUNT] = {")
    for name, x, y, w, h in [(n, x, y, w, h) for n, x, y, w, h, _ in placed]:
        A("\t{ \"%s\", %d, %d, %d, %d }," % (name, PARTS_X + x, PARTS_Y + y, w, h))
    A("};")
    A("")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true",
                    help="generate in memory and compare against the files on disk; "
                         "exit 1 if they differ. Writes nothing.")
    args = ap.parse_args()

    # Self-locating, so the script can be run from anywhere — the pattern used by
    # code-vault/wiki-search.py on this machine.
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    parts = read_parts(os.path.join(root, "data", "parts.txt"))

    sprites = []
    seen = set()
    for p in parts:
        if p["sprite"] in seen:
            raise SystemExit("gen_atlas: two parts share the sprite '%s'" % p["sprite"])
        seen.add(p["sprite"])
        w, h, px = paint_sprite(p)
        sprites.append((p["sprite"], w, h, px))

    placed = pack(sprites)
    blob_h, blob = compose(placed)

    png = write_png(None, PARTS_W, blob_h, blob)
    manifest = write_manifest(placed, blob_h)

    targets = [
        (os.path.join(root, "gfx", "parts.png"), png),
        (os.path.join(root, "data", "parts_atlas.bin"), blob),
        (os.path.join(root, "source", "gen", "atlas_uv.h"), manifest.encode("utf-8")),
    ]

    if args.check:
        bad = 0
        for path, data in targets:
            try:
                with open(path, "rb") as f:
                    on_disk = f.read()
            except OSError:
                print("MISSING  %s" % os.path.relpath(path, root))
                bad += 1
                continue
            if on_disk != data:
                print("DIFFERS  %s" % os.path.relpath(path, root))
                bad += 1
            else:
                print("same     %s  (%d bytes, sha1 %s)"
                      % (os.path.relpath(path, root), len(data),
                         hashlib.sha1(data).hexdigest()[:12]))
        return 1 if bad else 0

    for path, data in targets:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        print("wrote %-28s %7d bytes  sha1 %s"
              % (os.path.relpath(path, root), len(data),
                 hashlib.sha1(data).hexdigest()[:12]))

    print("%d sprites, %d used rows of the %dx%d parts region"
          % (len(placed), blob_h, PARTS_W, PARTS_H))
    return 0


if __name__ == "__main__":
    sys.exit(main())
