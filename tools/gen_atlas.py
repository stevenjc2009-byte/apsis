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

# BRANDING.md, "Scale rule": 1 part-metre = 8 texels, for every part, so nothing needs a
# per-part scale fudge at draw time.
TEXELS_PER_METRE = 8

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
    """Exactly size * 8, or a hard stop. Rounding silently is how a sprite ends up half a
    texel wider than the part it is drawn on, which then looks like a physics offset."""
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

    The silhouette is the part's own collision hull, supersampled for coverage. The fill
    is the cylinder ramp for anything that is not an engine, and a dark ribbed bell for
    anything that is; BRANDING.md's rule 3 is two-tone functional colour — light hull,
    dark mechanism — so the colour is carrying information, not decoration.

    A part that SEPARATES gets hazard yellow over the same cylinder ramp. BRANDING.md
    rule 3 again: *"Hazard yellow appears only on things that separate or explode."* It is
    the ramp underneath rather than flat yellow so a decoupler still reads as a cylinder,
    and it is diagonal stripes rather than a band so it cannot be mistaken for a tank's
    end cap at 4 texels tall.

    An RCS BLOCK (5.5) keeps the cylinder ramp — it is a hull segment and should read as
    one — and gets four dark nozzle nubs at its corners. Rule 3 once more: the mechanism is
    the dark thing. Corners rather than a centred pair because the part's four nozzles fire
    along its local +X, -X, +Y and -Y (source/sim/part.h), and a player who can see which
    way the dark bits point can predict which way the craft will turn. NOT hazard yellow:
    an RCS block neither separates nor explodes, and spending the game's one alarm colour
    on a part that is safe to touch would make the colour mean nothing.

    The two P6 arrival parts follow the same rule from the same docstring: cylinder ramp,
    dark mechanism painted over it. A PARACHUTE is a stowed canopy, so the dark bit is an
    ARC — one band of the circle the canopy will open into, drawn about the sprite's bottom
    centre, which is where it hangs from the stack. A LANDING LEG is folded struts, so the
    dark bit is the splayed strut triangle the deployed foot will trace: both struts run
    from the top corners down to the middle of the bottom edge, which is exactly where
    MECH_LEG_REACH puts the foot relative to this part.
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

    # Nub footprint, derived from the sprite rather than typed, so a bigger RCS block gets
    # proportionally bigger nozzles instead of four specks. An eighth of the width each
    # side is 2 texels on the 16-texel block, which is the narrowest thing that still reads
    # as a nozzle and not as dirt.
    nub_w = max(1, w // 8)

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
                # A bell: dark metal, with vertical ribs picked out by alternating a
                # slightly lighter shade every other texel column, and a lighter throat
                # band across the top where it meets the tank above it.
                base = lerp_rgb(hull_dark, hull_shade, 0.0 if (tx & 1) else 0.22)
                if v < 0.28:
                    base = lerp_rgb(base, hull_shade, 0.55)
                r, g, b = base
            else:
                r, g, b = cylinder_colour(u, hull_shade, hull_mid, hull_light)
                # End caps: one darker texel row top and bottom, so two stacked tanks read
                # as two tanks rather than as one long tube.
                if ty == 0 or ty == h - 1:
                    r, g, b = lerp_rgb((r, g, b), hull_shade, 0.75)
                # Hazard stripes, over the ramp so the cylinder survives. The diagonal is
                # (tx + ty) so it runs the same way on every sprite regardless of size, and
                # the period is 4 texels — two on, two off — which is the coarsest stripe
                # that still reads as a stripe on a 16-texel-wide part.
                elif separates and ((tx + ty) & 3) < 2:
                    r, g, b = lerp_rgb((r, g, b), hazard, 0.85)

                # RCS nozzles. Painted AFTER the end caps and at full HULL_DARK rather
                # than blended, because a nub that is half hull colour on a 4-texel-tall
                # sprite is a smudge. Top and bottom rows only: those are the rows that
                # touch open space, which is where a thruster can actually point.
                if is_rcs and (ty == 0 or ty == h - 1) and (tx < nub_w or tx >= w - nub_w):
                    r, g, b = hull_dark

                # DOCKING PORT collars (P7). Same rule as the RCS nubs: full HULL_DARK,
                # after the end caps, because a half-blended ring on an 8x4 sprite would
                # read as dirt. The WHOLE top and bottom rows go dark rather than just the
                # corners — the port's mechanism is two capture rings facing up and down
                # (it docks through either face), so the dark bands are the rings
                # themselves and the light two-row middle is the seal between them.
                if is_dock and (ty == 0 or ty == h - 1):
                    r, g, b = hull_dark

                # P6. The chute's canopy arc: one band of the circle about the sprite's
                # BOTTOM CENTRE — the hinge the canopy hangs from. Radii 0.58..0.86 of the
                # half-width put the band across the middle of the canister at every size
                # this part family is likely to come in, and full HULL_DARK like every
                # other mechanism here.
                if is_chute:
                    nx = ((tx + 0.5) / w) * 2.0 - 1.0        # -1..1 across the sprite
                    ry = (h - ty - 0.5) / h                  # 0 bottom row, 1 top row
                    e = math.sqrt(nx * nx + ry * ry)
                    if abs(e - 0.72) < 0.14:
                        r, g, b = hull_dark

                # P6. The leg's splayed struts: from each top corner down to the middle of
                # the bottom edge, one texel either side of each line. That triangle is the
                # shadow of the deployed geometry — the foot lands exactly at its apex.
                if is_leg:
                    px_ = tx + 0.5
                    py_ = ty + 0.5                          # 0 at the TOP row
                    d1 = seg_dist(px_, py_, 0.0, 0.0, w / 2.0, float(h))
                    d2 = seg_dist(px_, py_, float(w), 0.0, w / 2.0, float(h))
                    if d1 < 1.0 or d2 < 1.0:
                        r, g, b = hull_dark

            a = (hits * 255) // (SS * SS)
            o = (ty * w + tx) * 4
            px[o + 0] = r
            px[o + 1] = g
            px[o + 2] = b
            px[o + 3] = a

    return w, h, px


def pack(sprites):
    """A plain shelf packer: sprites are already sorted by id, they are laid left to right
    until the row is full, then a new shelf starts below the tallest so far.

    Not the tightest packing there is, and deliberately so — a smarter packer whose output
    depends on the input order would make every rectangle in the manifest move whenever a
    part was renamed, and the whole point of this file is that the layout is reproducible.
    """
    placed = []
    x = y = shelf_h = 0
    for name, w, h, px in sprites:
        # A 1-texel gap, so a bilinear tap at a sprite's edge cannot reach its neighbour.
        # atlasSpriteUV also insets by half a texel; the gap is what makes that enough.
        if x + w > PARTS_W:
            x = 0
            y += shelf_h + 1
            shelf_h = 0
        if y + h > PARTS_H:
            raise SystemExit(
                "gen_atlas: the parts region (%dx%d) is full — atlas.h needs a bigger one"
                % (PARTS_W, PARTS_H))
        placed.append((name, x, y, w, h, px))
        x += w + 1
        shelf_h = max(shelf_h, h)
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
