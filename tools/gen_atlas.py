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
ATLAS_W = 1024
ATLAS_H = 256

# The parts region is the middle strip: the left 128 px hold the Phase 1 spike's synthetic
# cells (which must not change — their numbers are the H1 benchmark) and the star tile sits
# to the right of it.
#
# PARTS_W WAS 128 AND THE PACKER RAN OUT. Fourteen sprites at 16 texels/metre needed 232 of
# the 256 rows; Phase 16's part families (command pod, fins, structural, separators, extra
# cones, extra tanks, a bigger and a smaller engine) want roughly another 60,000 texels
# against the 3,000 that were left. 384 wide gave 98,304 texels, three times the old region.
#
# AND 384 IS NOW ALSO FULL (P18, 2026-08-24) — 87.5% of it, with steve's overnight brief
# asking for the whole tank matrix (small/medium/large at every width), structural blocks,
# command-pod variants, probe cores, batteries, solar panels, RTGs, docking ports, drogue
# chutes and more engines still to come. So the region takes the last of the texture: the
# star tile moves from x=512 to x=768 — into the 256-wide strip atlas.h deliberately
# reserved for exactly this — and the parts strip grows into the space it left, 128..768.
#
# THE STAR TILE IS THE THING THAT HAD TO MOVE, not be shrunk or re-laid. It is 256x256 drawn
# at 1:1 texel-to-pixel and that mapping is the one thing in this atlas that cannot absorb a
# rescale (see atlas.h). Sliding it 256 texels right changes only its U, which every
# consumer recomputes from ATLAS_W, and it lands texel-aligned at a power-of-two offset, so
# the seam behaviour is bit-for-bit what it was.
#
# 640 x 256 is 163,840 texels. There is no more after this: the next parts family needs a
# taller atlas, and ATLAS_H is the divisor in every V calculation in atlas.h, so that is a
# real piece of work rather than a constant change. The packer says so out loud when it
# fills.
PARTS_X = 128
PARTS_Y = 0
PARTS_W = 640
PARTS_H = 256

# BRANDING.md's original scale rule was 1 part-metre = 8 texels. The 2026-08-22 art
# pass DOUBLED it: at 8 texels/m the sprites sampled soft under any magnification and
# there was no room to paint bell flares, rim rings or weld seams at all. Every consumer
# reads this value back out of the emitted manifest (atlasSpriteSize divides by it, the
# host test asserts against it), so doubling the texels doubles the rectangles and leaves
# every world-space size exactly what it was — logical part sizes never moved.
#
# 2026-09-07: this comment used to end "BRANDING.md still says 8; it is owed an update, and
# this comment is where the discrepancy lives." BRANDING.md was updated at some point after
# that was written and now correctly says 16 — but nobody came back here, so the note
# outlived the discrepancy it described and started asserting a doc mismatch that did not
# exist. The next person to read it would have gone off to "fix" a file that was already
# right. Worth the line it costs: a stale comment about drift is itself drift.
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
    # P16. The command pod's heat shield wants a warm brown, and BRANDING.md already has
    # exactly one: Regolith, the Moon/Mercury/Mars terrain colour. Reused rather than
    # invented, so this dict stays what its comment says it is — the table, verbatim.
    "REGOLITH":   (0xC8, 0xB9, 0xA0),   # Moon / Mercury / Mars terrain
    # P19. The electrical family needs two colours that are not metal, and BRANDING.md
    # already has both, so nothing new was invented here either.
    #
    # SEA is the photovoltaic blue. A solar panel painted in the hull ramp is a silver
    # rectangle, which at 16 x 32 texels is indistinguishable from a structural plate; the
    # blue is the entire read. Reusing the Earth-sea blue rather than adding a sixteenth
    # colour keeps the palette the fifteen the document promises.
    #
    # ORBIT is the charge indicator on a battery, and it is used here for the same reason
    # BRANDING.md gives it to trajectory lines: it is the one colour in the palette that
    # says "instrumentation" rather than "structure". Deliberately NOT hazard yellow — rule
    # 3 spends that on things that separate or go wrong, and a charged battery is neither.
    "SEA":        (0x2E, 0x5F, 0x8A),   # Earth sea
    "ORBIT":      (0x3F, 0xD0, 0xC9),   # Trajectory lines, UI accents
}


def lerp_rgb(a, b, t):
    """Integer-safe blend. t is clamped to 0..1."""
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def scale_rgb(c, k):
    """Multiply a colour by a brightness factor, clamped to full scale. Used by the
    vertical gradient, which modulates rather than blends — blending toward a fixed
    target would grey out whatever it touched."""
    return tuple(min(255, int(round(ch * k))) for ch in c)


# --------------------------------------------------------------------------------------
# Drawing toolkit.
#
# The first art pass filled every family from ONE horizontal ramp plus decoration, and
# the result read as coloured rectangles wearing stickers. This pass composes instead:
# four small primitives, each carrying exactly one shading cue, assembled per family
# the way the hardware itself is assembled —
#
#     sheen_band         the horizontal metal ramp: one strong off-centre highlight
#                        band whose falloff sinks all the way to HULL_DARK at the
#                        silhouette edges. Alone it is what turns a flat rectangle
#                        into a round hull.
#     vertical_gradient  a four-stop brightness falloff MULTIPLIED onto another cue,
#                        so light has a direction (upper body lit, foot in shadow).
#     ellipse_cap        the domed rim that ends a pressurised cylinder: a shallow
#                        elliptical face plus a crisp one-texel seam arc.
#     ribbed_bell        the expansion bell: centre-line glow, circumferential
#                        stiffener rings, and cooling-channel ribs that radiate WITH
#                        the flare instead of staying vertical columns.
#
# Two more helpers shape SILHOUETTES rather than fills. The collision hull is still the
# contract — a part cannot be drawn as a shape it does not collide as — but a hull is a
# straight-sided trapezoid, and real bells flare late while real nose cones are ogives.
# engine_profile() and nose_profile() curve the drawn outline INSIDE the hull polygon
# (every tested subsample must satisfy both), so the sprite is strictly a subset of
# what it collides as and the invariant survives the curvature.
#
# Everything here is a pure function of its coordinates and the shared PALETTE, which
# is what keeps --check byte-reproducible by construction.
# --------------------------------------------------------------------------------------

# Where the highlight band peaks, as a fraction of sprite width from the left edge.
# Off-centre on purpose: dead-centre light reads as "tube with a stripe", 36% reads as
# a cylinder lit from one side.
_SHEEN_PEAK = 0.36

# The vertical metal gradient, four stops of brightness from top to bottom. SFS tanks
# are not lit uniformly down their length: the upper body catches light, the foot of
# the tank falls into shadow. These multiply other cues rather than replacing them, so
# a tank keeps its centre-left sheen AND gains the vertical falloff — two cues, one
# flat-shaded sprite. Mild on purpose: at 16 texels/metre a heavy ramp reads as dirt.
_VERT_STOPS = ((0.00, 1.06), (0.33, 1.00), (0.66, 0.95), (1.00, 0.88))


def sheen_band(u, dark, shade, mid, light):
    """Horizontal cylinder shading for one texel at horizontal coordinate u (0..1).

    Four zones walking outward from the highlight: light core, light-to-mid, mid-
    to-shade, then shade sinking into dark at the very edge. The old ramp stopped
    at HULL_SHADE, which left every silhouette edge the same value and flattened
    the hull; letting the outer zone reach HULL_DARK is what draws the rounding.
    """
    # Distance from the highlight, normalised per side so BOTH silhouette edges
    # reach the same darkness despite the off-centre peak.
    dn = ((_SHEEN_PEAK - u) / _SHEEN_PEAK if u <= _SHEEN_PEAK
          else (u - _SHEEN_PEAK) / (1.0 - _SHEEN_PEAK))
    if dn < 0.14:
        return light
    if dn < 0.45:
        return lerp_rgb(light, mid, (dn - 0.14) / 0.31)
    if dn < 0.82:
        return lerp_rgb(mid, shade, (dn - 0.45) / 0.37)
    return lerp_rgb(shade, dark, (dn - 0.82) / 0.18)


def vertical_gradient(c, v):
    """Apply _VERT_STOPS to colour c at vertical coordinate v (0 top .. 1 bottom)."""
    for (v0, m0), (v1, m1) in zip(_VERT_STOPS, _VERT_STOPS[1:]):
        if v <= v1:
            return scale_rgb(c, m0 + (m1 - m0) * (v - v0) / (v1 - v0))
    return scale_rgb(c, _VERT_STOPS[-1][1])


def ellipse_cap(tx, ty, w, h, cap_rows, top=True):
    """Classify one texel against a cylinder sprite's elliptical end cap.

    The cap is a half-ellipse whose depth is cap_rows at the centre column and 0 at
    the corners, so its edge traces a smooth arc across the sprite. Returns "face"
    for texels inside the dome, "seam" for the one-texel arc where dome meets body
    (the crisp joint that keeps two stacked tanks reading as two), or None for body.
    """
    d = ty if top else (h - 1 - ty)
    nx = (tx + 0.5) * 2.0 / w - 1.0                 # -1 .. 1 across the sprite
    depth = int(round(cap_rows * math.sqrt(max(0.0, 1.0 - nx * nx))))
    if depth <= 0:
        return None
    if d < depth:
        return "face"
    if d == depth:
        return "seam"
    return None


# How sharply an engine bell flares. 1.0 would be the hull's straight cone; anything
# above it hugs the throat and saves the flare for the last stretch of bell — the
# proportions real expansion nozzles have, and what the straight trapezoid hull lacked.
_BELL_FLARE = 1.8


def engine_profile(mx, my, hw, hh, throat_ratio):
    """True if part-space point (mx, my) is inside the late-flaring bell outline.

    u runs 0 at the exit plane (sprite bottom) to 1 at the mount (top). The outline
    shares the hull's throat width at the top and its exit width at the bottom, and
    bends INSIDE the hull's straight taper everywhere between — (1-u)**_BELL_FLARE
    is never wider than the hull's linear (1-u), so subset-of-hull holds by algebra,
    not by hope.
    """
    u = (my + hh) / (2.0 * hh)
    limit = hw * (throat_ratio + (1.0 - throat_ratio) * (1.0 - u) ** _BELL_FLARE)
    return abs(mx) <= limit


# Nose cone silhouette: a cylindrical skirt for the first _NOSE_SKIRT of its height
# (where it stacks against a tank, the straight taper IS the hull), then an ogive
# that pulls away from the taper and closes to a point. Exponent > 1 keeps the ogive
# strictly under the hull line, so the drawn cone never outruns its collision hull.
_NOSE_SKIRT = 0.40
_NOSE_OGIVE = 1.35


def nose_profile(mx, my, hw, hh, tip_ratio):
    """True if part-space point (mx, my) is inside the ogive nose outline."""
    t = (my + hh) / (2.0 * hh)                      # 0 at the base, 1 at the tip
    if t <= _NOSE_SKIRT:
        limit = hw * (1.0 - (1.0 - tip_ratio) * t)
    else:
        shoulder = hw * (1.0 - (1.0 - tip_ratio) * _NOSE_SKIRT)
        limit = shoulder * ((1.0 - t) / (1.0 - _NOSE_SKIRT)) ** _NOSE_OGIVE
    return abs(mx) <= limit


def ribbed_bell(mount_w, throat_w, exit_w, len_px, ribs, bright=0.0):
    """Build the painter for one engine's expansion bell, from the assembly's own
    geometry in texels: the widths the bell hangs between (mount plate, throat,
    exit) and its length in rows. The exit/throat ratio sets how much of the bell
    still reads as lit throat metal near the top; the length sets how many
    circumferential stiffener rings a bell this tall carries.

    Returns paint(bx, t, hw_row) -> rgb. bx is the texel's -1..1 position across
    ITS OWN ROW, which is why the ribs radiate with the flare instead of staying
    vertical columns; t is 0 at the throat and 1 at the exit; hw_row is that row's
    half-width in texels, converting rib offsets back to absolute texels so a
    cooling channel stays one texel wide instead of stretching with the bell.
    """
    flare = float(throat_w) / float(exit_w)
    rings = max(1, min(3, len_px // 14))
    # P16. `bright` lifts BOTH ends of the bell's own ramp toward HULL_LIGHT before any
    # shading happens, which is how one engine ends up made of pale metal while the rest
    # stay dark steel. It exists for the vacuum engine: measured off the Spaceflight
    # Simulator sprite sheet on 2026-08-23, the Frontier is the only bell in that game
    # painted near-white (#E1E1E1 against the Hawk's #626262), and it is also the only one
    # with no cooling ribs at all — brightness plus a bare surface plus the widest flare is
    # the entire reason it reads as a different machine rather than a bigger one.
    bell_dark = lerp_rgb(PALETTE["HULL_DARK"], PALETTE["HULL_LIGHT"], bright)
    bell_shade = lerp_rgb(PALETTE["HULL_SHADE"], PALETTE["HULL_LIGHT"], bright)

    def paint(bx, t, hw_row):
        # Centre-line glow: the cone faces the viewer down its axis and falls into
        # shade at the silhouette edges, and the lit share grows toward the exit
        # where the mouth opens toward the camera.
        glow = max(0.0, 1.0 - abs(bx) * 1.15) ** 1.4
        c = lerp_rgb(bell_dark, bell_shade,
                     0.08 + 0.30 * glow * (0.50 + 0.50 * t) * flare)
        # Stiffener rings: one row each, spaced evenly down the bell. One per ~14
        # rows, clamped to 1..3, keeps them structural on the Condor and absent on
        # the Kestrel, whose bell is too short to carry even one honestly.
        for i in range(rings):
            rt = (i + 1.0) / (rings + 1.0)
            if abs(t - rt) < 0.5 / max(1, len_px):
                c = lerp_rgb(c, bell_dark, 0.35)
        # Cooling channels: `ribs` grooves at even fractions of the local width,
        # each kept under 1.5 texels wide in ABSOLUTE terms. Regenerative passages
        # catch light — lighter than the metal around them, never outlined.
        for i in range(1, ribs + 1):
            rbx = -1.0 + 2.0 * i / (ribs + 1.0)
            if abs(bx - rbx) * hw_row < 0.75:
                c = lerp_rgb(c, bell_shade, 0.45)
        return c

    return paint


# Engine assembly proportions per tier: (mount, deck, throat) as fractions of sprite
# height, plus cooling-channel rib count. Keyed by sprite id because tier is art
# intent, not sim data — parts.txt carries thrust, and mapping through that would
# break the day a part's balance numbers are retuned without wanting its looks to
# move. Bigger tiers spend a SMALLER share of their height on plate and machinery
# and a bigger share on bell: the Condor is a longer-winded nozzle than the Kestrel,
# not a scaled-up one, which is what "bigger engines" means on the reference sheet.
#
# P16 ADDS TWO MORE COLUMNS, because three tiers of the same silhouette is exactly the
# complaint steve made ("different looking engines because they all look the same"). The
# proportions alone only ever made a Condor a stretched Kestrel. What separates real
# engines on the Spaceflight Simulator sheet, measured 2026-08-23, is PLUMBING and
# SURFACE: the Hawk carries one turbopump offset to the right, the Titan carries a
# symmetric twin pair, and the Frontier carries a bare, near-white bell with no cooling
# ribs at all. So:
#
#   pumps   1 = one dome plus one offset hump (the Hawk's asymmetry)
#           2 = one dome plus a mirrored PAIR of humps (the Titan's symmetry)
#   bright  0..1 lift of the whole bell toward HULL_LIGHT, for the vacuum engine
#
# Rib counts now follow the measured sheet as well: ~9 on the Hawk, ~10-11 on the Titan,
# 0 on the Frontier. The small tier keeps fewer than the sheet says only because a
# 16-texel-wide bell cannot resolve nine grooves.
ENGINE_TIERS = {
    # sprite           mount   deck   throat  ribs  pumps  bright
    "engine_tiny":  (0.16, 0.30, 0.10, 3,  1, 0.00),
    "engine_small": (0.12, 0.26, 0.09, 9,  1, 0.00),
    "engine_mid":   (0.09, 0.20, 0.06, 8,  2, 0.00),
    "engine_big":   (0.07, 0.16, 0.05, 10, 2, 0.00),
    "engine_huge":  (0.06, 0.14, 0.04, 11, 2, 0.00),
    # The bell starts at 0.10 + 0.26 + 0.08 = 0.44, so it is the bottom 56% of the sprite
    # — the measured Frontier proportion, and the longest bell of the six.
    "engine_vac":   (0.10, 0.26, 0.08, 0,  1, 0.55),
}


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
                # P19 added battery/solar/rtg/probe. Every one of these mirrors a field
                # source/sim/part.c already parses, and they are read here for exactly one
                # reason: paint_sprite dispatches on physics fields, so a family this
                # reader does not know falls through to the tank painter and a solar panel
                # ships looking like a fuel drum. Defaulted to 0.0 like the rest — zero
                # means "not one of those", which is the part-file convention throughout.
                cur = {"id": tok[1], "sprite": None, "size": None,
                       "hull": [], "thrust": 0.0, "separate": 0.0, "rcs": 0.0,
                       "chute": 0.0, "legs": 0.0, "dock": 0.0, "crew": 0.0,
                       "battery": 0.0, "solar": 0.0, "rtg": 0.0, "probe": 0.0}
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
            elif key == "crew":
                cur["crew"] = float(tok[1])
            elif key == "battery":
                cur["battery"] = float(tok[1])
            elif key == "solar":
                cur["solar"] = float(tok[1])
            elif key == "rtg":
                cur["rtg"] = float(tok[1])
            elif key == "probe":
                cur["probe"] = float(tok[1])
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

    Two passes per sprite. Pass one rasterises the SILHOUETTE: the part's own collision
    hull, supersampled for coverage, narrowed by a profile curve where the family has
    one — engines get the late-flaring bell outline, nose_cone the ogive. Both curves
    stay strictly inside the hull polygon by construction, so a part still cannot be
    drawn as a shape it does not collide as; curving the outline only stops painting
    metal in corners the hull never reached. Pass one also records each row's covered
    extent, which is what lets pass two speak ROW-LOCAL coordinates: ribs and glow are
    placed relative to the metal actually present at that row, so they radiate with
    the flare instead of floating in sprite space. Pass two colours per family:

    ENGINES are painted as the three-segment assembly they are, top to bottom: mount
    plate (flat steel, contact shadow against whatever sits above, one row of bolt
    dots); machinery deck carrying the turbopump DOME plus a smaller offset pump hump;
    the pure-dark throat; then ribbed_bell's painter — centre-line glow widening toward
    the exit, circumferential stiffener rings, cooling channels radiating with the
    flare — finished with the inner-exit shadow ellipse and a lit exit lip. Segment
    fractions come from ENGINE_TIERS: bigger tiers spend proportionally LESS height on
    plate and machinery and MORE on bell, so a Condor is a longer-winded nozzle than
    the Kestrel, not a scaled-up one. BRANDING.md rule 3 throughout: mechanism = dark.

    TANKS are machined cylinders: sheen_band's strong off-centre highlight band whose
    falloff sinks to HULL_DARK at the silhouette edges, vertical_gradient's upper-lit
    falloff over it, an elliptical rim cap at each end — shallow dome face plus a crisp
    one-texel seam arc — and, on anything tall enough to carry one honestly (>= 24
    rows), a mid-height weld bead of groove-plus-lit-bead. tank_wide is square, so its
    centre ring is what reads it as two stacked drums rather than one fat drum;
    tank_tiny stays a clean single band, too short for either feature.

    NOSE CONES share every tank cue except the TOP cap and welds — the tip is an
    aerodynamic edge, not a joint; ringing it would halo thin air — and gain the ogive:
    a straight skirt where they stack against a tank, curving away above it.

    DECOUPLERS keep hazard yellow (BRANDING.md rule 3 — things that separate) worn as a
    DOUBLE ring flanking a dark centre seam. At 8 texels tall each band is one row,
    which is exactly why it reads as rings rather than as a stripe.

    RCS BLOCKS stay a hull segment in the ramp — structure first — with their four
    nozzles as dark stubs centred on each EDGE, not the corners: the nozzles fire along
    local +X/-X/+Y/-Y (source/sim/part.h), and a stub sits honestly where thrust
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

    SOLAR PANELS are the only non-metal part in the sheet: a dark frame around SEA-blue
    cells with a four-texel joint grid and a deliberately shallow sheen, because a panel
    is flat and the cylinder ramp would round it.

    BATTERIES keep the cylinder ramp, gain heavy dark end rails and vertical cell
    divisions, and carry one ORBIT charge stripe inset across the middle as a gauge.

    RTGs are a dark central drum flanked by combs of horizontal COOLING FINS with a
    transparent gap every third row. Fins are what makes one not-a-tank at a glance.

    PROBE CORES are dark and squat — lit mounting collar, body ramped toward HULL_DARK,
    one ORBIT sensor eye — against the capsule's dark and TAPERED.

    STRUCTURAL BLOCKS are filled plate: machined dark edge, lit top bevel, four bolt
    heads, and a mid seam once tall enough to need one. They are the deliberate opposite
    of the girder's open lattice, so the STRUCTURAL rail is not four silver rectangles.
    """
    w, h = sprite_size_texels(part)
    hw = part["size"][0] * 0.5
    hh = part["size"][1] * 0.5
    hull = part["hull"]
    is_engine = part["thrust"] > 0.0
    separates = part["separate"] > 0.0
    is_rcs = part["rcs"] > 0.0
    is_dock = part["dock"] > 0.0
    is_chute = part["chute"] > 0.0
    is_leg = part["legs"] > 0.0
    # P16. The pod is keyed off `crew` — the same rule every other family here follows,
    # because crew IS the command flag (source/sim/part.h) and there is nothing else a
    # crewed part could be.
    is_pod = part["crew"] > 0.0
    # Keyed off the id for the same reason nose_cone's tip test always was: whether a
    # part is a cone is art intent, not sim data, and parts.txt is not the place for it.
    # The prefix, not equality, since P16 added nose_cone_wide and nose_cone_long.
    is_nose = part["id"].startswith("nose_cone")
    # Same rule, same reason: fin-ness and girder-ness are art, not simulation. A fin's
    # cd is what the physics reads; nothing in sim/ asks whether a part is triangular.
    is_fin = part["id"].startswith("fin_")
    is_girder = part["id"] == "girder"

    # P19 — the electrical family, plus the solid structural blocks.
    #
    # The three electrical ones key off physics fields, exactly like every family above:
    # `solar`, `battery` and `rtg` ARE the flags (source/sim/part.h), and a part carrying
    # one cannot be anything else. `is_probe` additionally excludes crew, because is_pod is
    # tested first and a crewed part is a capsule no matter what else it does — that
    # ordering is what stops a future manned command pod with an autopilot losing its
    # capsule art.
    #
    # `is_block` keys off the id, like is_fin and is_girder, and for the same stated
    # reason: whether a structural part is an open lattice or a solid plate is ART, and
    # parts.txt has no field for it because the simulation does not care. The two must look
    # different or the STRUCTURAL rail is four sprites of the same silver rectangle.
    is_solar = part["solar"] > 0.0
    is_battery = part["battery"] > 0.0
    is_rtg = part["rtg"] > 0.0
    is_probe = part["probe"] > 0.0 and part["crew"] <= 0.0
    is_block = part["id"].startswith("block_")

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

    # Hull-derived silhouette ratios. The throat ratio is how much narrower an engine's
    # top (its mount end) is than its bell exit; both profiles below bend INSIDE the
    # straight taper these numbers describe.
    y_min = min(p[1] for p in hull)
    y_max = max(p[1] for p in hull)
    base_hw = max(abs(p[0]) for p in hull if p[1] == y_min)
    top_hw = max(abs(p[0]) for p in hull if p[1] == y_max)
    throat_ratio = top_hw / base_hw

    # Rim-cap depth: wide enough to read as a dome, capped by BOTH dimensions so a
    # squat canister never spends half its rows wearing a hat.
    cap_rows = max(2, min(6, w // 8, h // 8))

    # ----------------------------------------------------------------------------------
    # PASS 1 — silhouette coverage and per-row extents.
    # ----------------------------------------------------------------------------------
    cov = [0] * (w * h)
    row_lo = [w] * h
    row_hi = [-1] * h
    for ty in range(h):
        for tx in range(w):
            hits = 0
            for sy in range(SS):
                for sx in range(SS):
                    fx = (tx + (sx + 0.5) / SS) / w      # 0..1 across the sprite
                    fy = (ty + (sy + 0.5) / SS) / h      # 0..1 down the sprite
                    # Part-local metres. y is negated because texel row 0 is the TOP of
                    # the sprite and +y is up in part space.
                    mx = (fx - 0.5) * 2.0 * hw
                    my = (0.5 - fy) * 2.0 * hh
                    hit = inside_hull(hull, mx, my)
                    if hit and is_engine:
                        hit = engine_profile(mx, my, hw, hh, throat_ratio)
                    elif hit and is_nose:
                        hit = nose_profile(mx, my, hw, hh, throat_ratio)
                    if hit:
                        hits += 1
            if hits:
                o = ty * w + tx
                cov[o] = hits
                if tx < row_lo[ty]:
                    row_lo[ty] = tx
                row_hi[ty] = tx

    # ----------------------------------------------------------------------------------
    # Engine assembly geometry, from its tier: segment boundaries in rows, and the
    # bell painter built from the widths the bell actually hangs between.
    # ----------------------------------------------------------------------------------
    if is_engine:
        mount_f, deck_f, throat_f, ribs, pumps, bright = ENGINE_TIERS.get(
            part["sprite"], ENGINE_TIERS["engine_mid"])
        mount_end = max(2, int(round(h * mount_f)))
        deck_end = max(mount_end + 2, int(round(h * (mount_f + deck_f))))
        throat_end = max(deck_end + 1,
                         int(round(h * (mount_f + deck_f + throat_f))))
        bell_len = h - throat_end
        bell = ribbed_bell(int(round(w * throat_ratio)), int(round(w * throat_ratio)),
                           w, bell_len, ribs, bright)

    px = bytearray(w * h * 4)
    for ty in range(h):
        for tx in range(w):
            hits = cov[ty * w + tx]
            if hits == 0:
                continue

            u = (tx + 0.5) / w
            v = (ty + 0.5) / h

            # Row-local horizontal coordinate: -1..1 across THIS row's covered metal.
            hw_row = max(1.0, (row_hi[ty] - row_lo[ty] + 1) / 2.0)
            cx_row = (row_lo[ty] + row_hi[ty] + 1) / 2.0
            bx = ((tx + 0.5) - cx_row) / hw_row

            if is_engine:
                # Painted top-down as the three-segment hardware stack an engine is.
                if ty < mount_end:
                    # Mount plate: machined steel rather than pure black — a flat
                    # flange still catches light across its face. Row 0 darkens where
                    # the plate meets whatever is bolted above it; the middle row
                    # carries bolt dots at a fixed pitch, because hardware you can
                    # count is hardware you believe.
                    r, g, b = lerp_rgb(hull_dark, hull_shade, 0.22)
                    if ty == 0:
                        r, g, b = lerp_rgb((r, g, b), hull_dark, 0.35)
                    elif ty == mount_end // 2:
                        pitch = max(4, w // 6)
                        if tx % pitch == pitch // 2:
                            r, g, b = lerp_rgb((r, g, b), hull_light, 0.55)
                elif ty < deck_end:
                    # Machinery deck carrying TWO machines, not one blob: the big
                    # turbopump dome centred over the throat, and a smaller pump hump
                    # offset to the right of it. Each is its own ellipse with a
                    # lighter core where the light lands; no outlines anywhere.
                    r, g, b = hull_dark
                    deck_top = mount_end / float(h)
                    deck_h = (deck_end - mount_end) / float(h)
                    cy = deck_top + deck_h * 0.38
                    ry = deck_h * 0.60
                    e_dome = (bx / 0.62) ** 2 + ((v - cy) / ry) ** 2
                    # ONE pump offset right, or a MIRRORED PAIR. This is the cheapest
                    # honest difference between two engines that share a silhouette,
                    # and it is the one the reference sheet actually shows: the Hawk's
                    # plumbing is lopsided, the Titan's is symmetric. Taking the NEAREST
                    # of the pair (min of the two ellipse tests) draws both without a
                    # second painting pass.
                    e_pump = ((abs(bx) - 0.45) / 0.34) ** 2 + \
                             (((v - cy) - ry * 0.45) / (ry * 0.55)) ** 2
                    if pumps < 2:
                        e_pump = ((bx - 0.45) / 0.34) ** 2 + \
                                 (((v - cy) - ry * 0.45) / (ry * 0.55)) ** 2
                    if e_pump < 1.0:
                        r, g, b = lerp_rgb(hull_dark, hull_shade, 0.42)
                        if e_pump < 0.45:
                            r, g, b = lerp_rgb(hull_dark, hull_shade, 0.58)
                    if e_dome < 1.0:
                        r, g, b = lerp_rgb(hull_dark, hull_shade, 0.34)
                        if e_dome < 0.45:
                            r, g, b = lerp_rgb(hull_dark, hull_shade, 0.52)
                elif ty < throat_end:
                    # Throat: the darkest band on the sprite, pinching the bell off
                    # from the machinery above. Its last row lifts slightly where the
                    # metal folds outward into the flare — the one place throat steel
                    # turns to catch light.
                    r, g, b = hull_dark
                    if ty == throat_end - 1:
                        r, g, b = lerp_rgb(hull_dark, hull_shade, 0.28)
                else:
                    # The bell, painted by ribbed_bell in row-local coordinates, then
                    # finished as seen looking INTO a nozzle: inner-exit shadow first,
                    # lit exit lip last against the black of space.
                    t_bell = (ty + 0.5 - throat_end) / float(bell_len)
                    r, g, b = bell(bx, t_bell, hw_row)
                    e = ((u - 0.5) / 0.36) ** 2 + ((v - 1.03) / 0.10) ** 2
                    if e < 1.0:
                        r, g, b = hull_dark
                    if ty >= h - 2:
                        r, g, b = lerp_rgb((r, g, b), hull_light, 0.60)

            elif is_girder:
                # Structure only, like the leg: everything that is not a member goes
                # FULLY TRANSPARENT even though the hull covers it. An X-braced bay —
                # two verticals down the sides, a diagonal each way, a cap rail top and
                # bottom — which is what a girder is and what a solid rectangle called
                # one is not. The HULL stays the full rectangle, so the sprite remains a
                # strict subset of what the part collides as.
                d1 = seg_dist(tx + 0.5, ty + 0.5, 0.5, 0.5, w - 0.5, h - 0.5)
                d2 = seg_dist(tx + 0.5, ty + 0.5, w - 0.5, 0.5, 0.5, h - 0.5)
                rail = ty < 1 or ty >= h - 1
                post = tx < 1 or tx >= w - 1
                if not (d1 < 1.0 or d2 < 1.0 or rail or post):
                    continue
                if rail or post:
                    r, g, b = lerp_rgb(hull_dark, hull_shade, 0.55)
                else:
                    r, g, b = hull_dark

            elif is_fin:
                # A flat plate seen edge-on-ish, not a cylinder: NO sheen band, because a
                # band would round it and the whole read of a fin is that it is flat. One
                # gentle span-wise gradient (lit at the root, falling toward the tip) with
                # a dark LEADING edge, which is the hypotenuse the hull already describes
                # and which pass one has already narrowed each row to. bx is row-local, so
                # "within a texel of this row's outer end" tracks the sweep for free.
                span = 1.0 - 0.45 * (1.0 - abs(u * 2.0 - 1.0))
                r, g, b = scale_rgb(hull_mid, 0.72 + 0.28 * span)
                if (tx - row_lo[ty]) < 1 or (row_hi[ty] - tx) < 1:
                    r, g, b = lerp_rgb((r, g, b), hull_dark, 0.55)
                if ty >= h - 2:
                    r, g, b = lerp_rgb((r, g, b), hull_light, 0.25)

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
                # horizontal sheen band plus the vertical gradient multiplied on top.
                ramp = vertical_gradient(
                    sheen_band(u, hull_dark, hull_shade, hull_mid, hull_light), v)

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

                elif is_pod:
                    # THE ONE DARK, TAPERED PART among pale cylinders, and that contrast is
                    # the entire reason it reads as "the crew ride in this" — measured off
                    # the Spaceflight Simulator capsule on 2026-08-23, which has no window
                    # at all and still reads as a capsule at 16 px. Three bands, top down:
                    #
                    #   * a thin BRIGHT collar where a chute or a port bolts on, which is
                    #     also the only place the pod touches the hull palette;
                    #   * the dark tapered body, still carrying the sheen band so it is a
                    #     cone and not a cut-out, but ramped down hard toward HULL_DARK;
                    #   * the ablative HEAT SHIELD across the base in Regolith, darkened
                    #     to read as scorched rather than as sand, with its bottom rows
                    #     lifted where the rim catches light.
                    shield_top = 0.72
                    collar = 2.0 / h
                    if v < collar:
                        r, g, b = lerp_rgb(ramp, hull_light, 0.75)
                    elif v < shield_top:
                        body = lerp_rgb(ramp, hull_dark, 0.72)
                        r, g, b = scale_rgb(body, 0.88 + 0.24 * (1.0 - v))
                    else:
                        shield = lerp_rgb(PALETTE["REGOLITH"], hull_dark, 0.45)
                        r, g, b = shield
                        if ty >= h - 2:
                            r, g, b = lerp_rgb(shield, PALETTE["REGOLITH"], 0.55)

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

                elif is_solar:
                    # P19. A PANEL OF GLASS IN A FRAME, and the blue is the whole read:
                    # painted in the hull ramp this is a silver rectangle, which at 32 x 16
                    # texels is the same object as a structural plate. Dark frame one texel
                    # all round, SEA-blue cells inside it, cell joints every four texels,
                    # and a very shallow horizontal sheen — shallow because a panel is FLAT
                    # and the strong three-band ramp the cylinders wear would round it,
                    # which is the one thing the silhouette must not say.
                    if tx < 1 or tx >= w - 1 or ty < 1 or ty >= h - 1:
                        r, g, b = lerp_rgb(hull_dark, hull_shade, 0.50)
                    else:
                        cell = scale_rgb(PALETTE["SEA"],
                                         0.82 + 0.40 * (1.0 - abs(u * 2.0 - 1.0)))
                        r, g, b = cell
                        if tx % 4 == 0 or ty % 4 == 0:
                            r, g, b = lerp_rgb(cell, hull_dark, 0.45)

                elif is_battery:
                    # A CELL STACK, not a tank: same cylinder ramp underneath — it is still
                    # a drum bolted into the stack — with heavy dark rails top and bottom,
                    # vertical divisions marking the individual cells, and one ORBIT stripe
                    # across the middle as the charge indicator. The stripe is inset from
                    # both ends so it reads as a gauge window rather than as a paint band,
                    # and it is the last thing written so it survives a cell division
                    # landing under it.
                    r, g, b = ramp
                    if ty < 1 or ty >= h - 1:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.65)
                    elif tx % 5 == 2:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.45)
                    if ty == h // 2 and (w // 6) <= tx < w - (w // 6):
                        r, g, b = PALETTE["ORBIT"]

                elif is_rtg:
                    # COOLING FINS, which is what makes a radioisotope generator instantly
                    # not-a-tank. A dark central drum down the middle 60% carrying segment
                    # joints, and to either side a comb of horizontal fins with a fully
                    # TRANSPARENT gap every third row — the same trick the girder and the
                    # leg use, and legal for the same reason: the sprite stays a strict
                    # subset of the hull, so the art can never claim metal the part does not
                    # collide with. Deliberately NOT alert red despite being the hottest
                    # thing on the rocket; rule 3 spends that colour on failure, and an RTG
                    # running normally is not a failure.
                    if abs(u - 0.5) < 0.30:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.55)
                        if ty % 6 == 0:
                            r, g, b = lerp_rgb(ramp, hull_dark, 0.85)
                    else:
                        if ty % 3 == 2:
                            continue
                        r, g, b = lerp_rgb(ramp, hull_shade, 0.35)
                        if (tx - row_lo[ty]) < 1 or (row_hi[ty] - tx) < 1:
                            r, g, b = lerp_rgb((r, g, b), hull_dark, 0.50)

                elif is_probe:
                    # AN INSTRUMENT DECK. Eight texels tall is too short for bands, so this
                    # is three cues and no more: a lit mounting collar on the top row, a
                    # body ramped hard toward HULL_DARK, and a single ORBIT sensor eye on
                    # the centre line. Dark-and-squat is the read — the opposite of the
                    # capsule directly above it in the rail, which is dark-and-TAPERED.
                    #
                    # is_pod is tested before this branch, and `crew <= 0` is in is_probe
                    # as well: a part that is both crewed and computerised is a capsule,
                    # and belt-and-braces here costs nothing and survives a re-order.
                    r, g, b = lerp_rgb(ramp, hull_dark, 0.62)
                    if ty < 1:
                        r, g, b = lerp_rgb(ramp, hull_light, 0.55)
                    elif ty >= h - 1:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.85)
                    elif 2 <= ty <= h - 3 and \
                            abs((tx + 0.5) - w / 2.0) < max(1.5, w / 10.0):
                        r, g, b = PALETTE["ORBIT"]

                elif is_block:
                    # SOLID BOLTED PLATE, which exists to be the thing the girder is not.
                    # The girder is an open X-braced lattice with transparent bays; these
                    # are filled plate with a dark machined edge, a lit top bevel and four
                    # bolt heads set in from the corners. Without that contrast the
                    # STRUCTURAL rail is four sprites of the same silver rectangle in four
                    # different heights, and the player is picking by label alone.
                    #
                    # Tall blocks additionally get a mid seam, so a 4 m block reads as two
                    # plates bolted together rather than as one implausibly long casting —
                    # the same honesty rule the tank's weld bead follows, and gated on the
                    # same kind of height threshold for the same reason.
                    r, g, b = ramp
                    if tx < 1 or tx >= w - 1 or ty < 1 or ty >= h - 1:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.55)
                    elif ty == 1:
                        r, g, b = lerp_rgb(ramp, hull_light, 0.45)
                    if h >= 32 and ty == h // 2:
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.50)
                    bolt_in = 3
                    if (tx == bolt_in or tx == w - 1 - bolt_in) and \
                            (ty == bolt_in or ty == h - 1 - bolt_in):
                        r, g, b = hull_dark

                else:
                    # Tank, and nose_cone: cylinders finished with elliptical rim caps
                    # and a weld bead. Bottom cap always — that joint meets the stack.
                    # Top cap and weld only on true cylinders; capping or seaming the
                    # tapering tip would halo thin air. is_nose was decided up top.
                    r, g, b = ramp
                    cap = ellipse_cap(tx, ty, w, h, cap_rows, top=False)
                    if cap == "face":
                        # The dome face tilts toward the sky, so it catches light.
                        r, g, b = lerp_rgb(ramp, hull_light, 0.20)
                    elif cap == "seam":
                        r, g, b = lerp_rgb(ramp, hull_dark, 0.60)
                    if not is_nose:
                        cap = ellipse_cap(tx, ty, w, h, cap_rows, top=True)
                        if cap == "face":
                            r, g, b = lerp_rgb(ramp, hull_light, 0.20)
                        elif cap == "seam":
                            r, g, b = lerp_rgb(ramp, hull_dark, 0.60)
                        if h >= 24:
                            # Weld bead at mid-height: one dark groove row with the lit
                            # bead sitting just above it — how a rolled joint reads
                            # under one-sided light. This ring is also what makes
                            # tank_wide read as two stacked drums instead of one drum.
                            if ty == h // 2:
                                r, g, b = lerp_rgb(ramp, hull_dark, 0.55)
                            elif ty == h // 2 - 1:
                                r, g, b = lerp_rgb(ramp, hull_light, 0.30)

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
    128 x 256 parts region at 8 texels/metre. At 16 it needed 276 rows and overflowed.
    The single-shelf walk also strands whole rows whenever a wide sprite cannot follow a
    narrow one onto an otherwise empty shelf. First-fit over ALL open shelves keeps those
    gaps working; those fourteen sprites landed in 232 rows instead of not fitting at all.

    The region HAS since grown twice — 128 -> 384 (P16) -> 640 (P18), each time by taking
    texture the star tile or the reserve strip was holding. An older version of this note
    said it could never grow because the host test pinned the star tile's X; that was
    backwards. The host mirror is a MIRROR, and moving the layout means moving it too.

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
