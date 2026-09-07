#!/usr/bin/env python3
"""APSIS — the bitmap font generator (crisp-text engine upgrade of PLAN.md 10.5).

Emits three things from ONE pass over one TrueType face, the same discipline
tools/gen_atlas.py uses for the part atlas and for the same reason: there is
no step where a rectangle or a pixel is typed twice, so the sheet, the blob
the console uploads and the header the game compiles against cannot drift
apart.

    gfx/font.png              the human-viewable sheet
    data/font.bin             the raw texels source/gfx/text.c blits and tiles
    source/gen/font_glyphs.h  the layout manifest text.c compiles against

Also emits a fourth file that is NOT one of the three above and is not read
by any C code — a legibility check for a human, in the same spirit as
gfx/icon_proof.png:

    gfx/font_proof.png        the sheet at 4x, plus the text drawn EXACTLY the
                              way the game will draw it (nearest-sampled at
                              zoom 1/2/3), for actually LOOKING at crispness

Run it from anywhere:  python3 tools/gen_font.py
Check it without writing:  python3 tools/gen_font.py --check

WHY A TTF ALL OF A SUDDEN (the "crisp text" brief)
---------------------------------------------------
The first font was hand-drawn 5x7 ink in a 6x8 cell and uploaded at that
resolution. It was honest work, but it had no resolution to give back: any
scale above 1 magnified 1-bit pixels into soft-edged blobs under GPU_LINEAR,
and the GPU_LINEAR filter itself smeared every glyph even at scale 1 whenever
a centered string landed on a half-pixel x. The fix has two halves and this
script owns the first one:

  1. MORE TEXELS PER SCREEN PIXEL. Glyphs are rasterized from consola.ttf
     (fallback arial.ttf) into 16x24-TEXEL cells but are DRAWN at half that —
     FONT_SS = 2 sheet texels per screen pixel — so the sheet carries twice
     the resolution the HUD asks for at zoom 1.

  2. NO SMOOTHING AT DRAW TIME. source/gfx/text.c samples this sheet with
     GPU_NEAREST and maps `scale` to an INTEGER zoom, so every on-screen
     quad edge lands on a whole screen pixel. Nearest + integral mapping =
     hard-edged glyphs at every scale the game uses; bilinear was the blur.

EVEN-SNAPPING, AND WHY EVERY ADVANCE IS AN EVEN NUMBER OF TEXELS
-----------------------------------------------------------------
A screen pixel is SS=2 texels wide, so an odd texel measurement is a HALF
pixel on screen. Every quantity this generator emits — each glyph's advance
and each UV rect's edges — is therefore rounded OUTWARD to an EVEN texel
boundary. That is what lets text.c draw quads whose edges sit exactly on
pixel boundaries at zoom 1 and at every integer multiple: nearest sampling
of a pixel-aligned quad reproduces the sheet's own pixels one-for-one, with
nothing for a filter to average and no subpixel phase to shimmer.

THE CELL IS 16x24 TEXELS BUT THE DESIGN CELL IS 8x12 PIXELS
------------------------------------------------------------
The spec for this upgrade says "16x24 base cell", and that is the SHEET
cell: FONT_TEXEL_W/H below. What a caller buys with scale 1 is the DESIGN
cell, FONT_CELL_W x FONT_CELL_H = 8x12 screen pixels — half the sheet cell
in each axis. gen/font_glyphs.h defines BOTH sets of names, because the
scenes' metrics overlays already compile against FONT_CELL_W/FONT_CELL_H
and those names must keep meaning "the box one glyph occupies on screen".

Consolas is monospaced with a 0.55 em advance, so at its selected size the
design-pixel advance lands on exactly 6 px — the SAME width-per-character
as the old hand-drawn font. Width metrics are preserved; line height grows
from 8 to 12 px, which is the price of the taller cell and is paid once,
in FONT_LINE_PX, not per call site.

SIZE SEARCH IS PART OF THE OUTPUT CONTRACT
-------------------------------------------
The FreeType size is chosen by a deterministic descending scan, not typed in:
largest integer size whose WORST glyph still fits the padded cell. If the
face changes and nothing fits any more the script FAILS LOUDLY rather than
clipping ink silently — a clipped glyph is a bug you cannot see in the diff.

DETERMINISM
-----------
Same rule as gen_atlas.py: iteration is always over range(ASCII_FIRST,
ASCII_LAST + 1) rather than over a dict's keys, there is no wall-clock or
random input anywhere, and the PNGs are written with a fixed zlib level.
Re-running this script on this machine must reproduce byte-identical files.
"""

import argparse
import hashlib
import os
import struct
import sys
import zlib

from PIL import Image, ImageDraw, ImageFont

# --------------------------------------------------------------------------------------
# Layout. source/gen/font_glyphs.h mirrors every one of these back out as a #define or
# a table, and source/gfx/text.c is written against that header rather than against this
# file, so a change here that is not re-run is a stale header, not a silent mismatch —
# the same discipline atlas.c uses against atlas_uv.h.
# --------------------------------------------------------------------------------------
ASCII_FIRST = 32   # space
ASCII_LAST  = 126  # ~ — the full printable ASCII run, unlike the old 32..96
GLYPH_COUNT = ASCII_LAST - ASCII_FIRST + 1   # 95

CELL_W = 16    # sheet cell, TEXELS — the spec's "16x24 base cell"
CELL_H = 24
SS     = 2     # sheet texels per screen pixel at zoom 1 (the supersample factor)

# One texel of transparent padding on every side the ink can reach. The padding is
# load-bearing: text.c's UV rects land on exact even-texel boundaries with NO
# half-texel inset (an inset would shift sampling and break pixel-exactness), so the
# only thing standing between a glyph's edge texels and the neighbouring cell's ink
# is this padding row/column.
HPAD = 1
VPAD = 1

# How far a glyph's antialiased edge may reach past its own advance box before the build
# fails. One texel is half a screen pixel and is what Consolas actually does on four
# glyphs; see the long note in build_sheet's UV loop for why cropping it is the right
# trade and what a larger number would really mean.
INK_OVERHANG_TEXELS = 1

GRID_COLS = 16
GRID_ROWS = 6          # 96 slots for 95 glyphs — see the "holes" note below

BLOB_W = GRID_COLS * CELL_W                 # 256, already a multiple of TILE
BLOB_H = GRID_ROWS * CELL_H                 # 144, already a multiple of TILE
TILE = 8                                    # PICA200 tiles textures in 8x8 blocks

# The UPLOADED texture must be a power of two in both dimensions — the PICA200's rule.
# The blob (256x144) fits a 256x256 texture. Cost, stated plainly: 256 KiB of VRAM as
# GPU_RGBA8, four times the old 128x128 sheet, bought for 2x-per-axis supersampling.
SHEET_W = 256
SHEET_H = 256
assert BLOB_W <= SHEET_W and BLOB_H <= SHEET_H, "blob does not fit the sheet texture"
assert BLOB_W % TILE == 0 and BLOB_H % TILE == 0, "blob must be whole PICA200 tiles"

# The design cell: what one glyph occupies ON SCREEN at zoom 1. This is what scenes'
# metrics overlays mean by FONT_CELL_W/FONT_CELL_H — see the module docstring.
DESIGN_CELL_W = CELL_W // SS    # 8
DESIGN_CELL_H = CELL_H // SS    # 12

# --------------------------------------------------------------------------------------
# The face. consola.ttf first — a monospaced console face designed for exactly this job
# (dense numeric readouts) — falling back to arial.ttf so the script still runs on a
# machine missing Consolas. Whichever face wins, the SIZE SEARCH below adapts to it;
# nothing downstream knows or cares which one was used.
# --------------------------------------------------------------------------------------
FONT_CANDIDATES = [
    r"C:\Windows\Fonts\consola.ttf",
    r"C:\Windows\Fonts\arial.ttf",
]

SIZE_SEARCH_MAX = 26   # anything larger overflows a 16-wide cell by inspection
SIZE_SEARCH_MIN = 10   # below this the font would be illegible at zoom 1 anyway


def find_face():
    """The first candidate that exists on disk, or a loud failure — silently rendering
    with no font at all would emit a blank sheet and a green build."""
    for path in FONT_CANDIDATES:
        if os.path.exists(path):
            return path
    raise SystemExit("no usable TTF found; looked for: %s" % ", ".join(FONT_CANDIDATES))


def measure_face(face, size):
    """The worst-case ink extents of the whole printable range at one size, in the
    'la' anchor space PIL draws in (origin = left of the advance box, TOP OF THE LINE).
    Returns None if any glyph overflows the padded cell — the caller treats that size
    as unavailable rather than clipping."""
    f = ImageFont.truetype(face, size)
    min_y0 = 0       # highest ink (can be negative: quotes and | rise past the ascender)
    max_y1 = 0       # lowest ink (descenders)
    max_w = 0        # widest ink
    for code in range(ASCII_FIRST, ASCII_LAST + 1):
        ch = chr(code)
        if ch == " ":
            continue
        x0, y0, x1, y1 = f.getbbox(ch)
        w = x1 - x0
        h = y1 - y0
        if w > max_w:
            max_w = w
        if y0 < min_y0:
            min_y0 = y0
        if y1 > max_y1:
            max_y1 = y1
    # Vertical fit: every glyph shares ONE line-top offset t (chosen below), so the
    # whole range fits iff the tallest ink run fits between the padding rows.
    if max_y1 - min_y0 > CELL_H - 2 * VPAD:
        return None
    if max_w > CELL_W - 2 * HPAD:
        return None
    return {"font": f, "min_y0": min_y0, "max_y1": max_y1, "size": size}


def pick_face_and_size():
    """Largest size that fits, scanning DOWN so the choice is deterministic and
    maximal. Fails loudly when nothing fits — see the module docstring."""
    face_path = find_face()
    for size in range(SIZE_SEARCH_MAX, SIZE_SEARCH_MIN - 1, -1):
        m = measure_face(face_path, size)
        if m is not None:
            return face_path, m
    raise SystemExit("no size in [%d..%d] fits a %dx%d cell for %s"
                     % (SIZE_SEARCH_MIN, SIZE_SEARCH_MAX, CELL_W, CELL_H, face_path))


def adv_screen_px(f, ch):
    """One glyph's advance in whole SCREEN pixels, rounded half-up and never zero.
    Rounding to whole design pixels BEFORE doubling back to texels is what keeps every
    advance an even texel count (see the module docstring's even-snapping note)."""
    raw = f.getlength(ch) / SS
    px = int(raw + 0.5)
    return px if px >= 1 else 1


# --------------------------------------------------------------------------------------
# The sheet pass. One L-mode canvas the size of the blob; every glyph rasterized straight
# into its cell by FreeType (antialiased coverage, white later); then one scan per cell to
# find the tight ink box, which is what the UV rect snaps OUTWARD to — outward, so the
# rect always CONTAINS the ink, and to even boundaries, so it stays pixel-aligned.
#
# The UV rect spans the glyph's ADVANCE BOX, not merely its ink: bearings are part of the
# letterform, and sampling them from real transparent texels inside the cell is how a
# proportional fallback face (arial) keeps correct spacing without text.c knowing
# anything about bearings. The advance box is centred horizontally in the cell and spans
# the full cell height, both on even boundaries, which is exactly the rectangle a quad
# covers on screen at zoom 1 — sheet texels map onto screen pixels one-for-one at SS=2.
# --------------------------------------------------------------------------------------


def snap_down_even(v):
    """Largest even integer <= v. Offsets and rect edges go DOWN so the rect grows."""
    return v & ~1


def snap_up_even(v):
    """Smallest even integer >= v."""
    return (v + 1) & ~1


def build_sheet(face_path, m):
    f = m["font"]

    # One shared line-top offset for every glyph: the smallest t putting the worst
    # ascender at the top padding row, which also leaves the slack at the bottom where
    # descenders live. Same t for all cells is what makes baselines line up across a row.
    line_top = VPAD - m["min_y0"]
    assert line_top + m["max_y1"] <= CELL_H - VPAD, "vertical fit computed wrong"

    canvas = Image.new("L", (BLOB_W, BLOB_H), 0)
    draw = ImageDraw.Draw(canvas)

    advances_px = [0] * GLYPH_COUNT
    for code in range(ASCII_FIRST, ASCII_LAST + 1):
        index = code - ASCII_FIRST
        col = index % GRID_COLS
        row = index // GRID_COLS
        cx = col * CELL_W
        cy = row * CELL_H

        ch = chr(code)
        apx = adv_screen_px(f, ch)
        advances_px[index] = apx
        adv_tex = apx * SS

        # Advance box centred in the cell, pen snapped to an even texel so the box's
        # left edge is pixel-aligned on screen. For Consolas (monospace, 12-texel
        # advance in a 16-texel cell) this is always +2.
        pen = cx + snap_down_even((CELL_W - adv_tex) // 2)

        if ch != " ":
            draw.text((pen, cy + line_top), ch, font=f, fill=255, anchor="la")

    alpha = canvas.load()

    # The ink is still SCANNED off the rasterized canvas — the canvas is the thing being
    # shipped, so it is also the thing being measured — but only to answer two questions:
    # is this cell blank, and does its ink stay inside the advance box. A fully blank cell
    # (space, and any future blank slot) yields an empty rect, which text.c reads as
    # "advance only, draw nothing".
    #
    # THE RECT EMITTED IS THE ADVANCE BOX, NOT THE TIGHT INK BOX. Fixed 2026-08-24; the
    # module docstring above always said "the UV rect spans the glyph's ADVANCE BOX, not
    # merely its ink", and the code below said otherwise, which is a bug you can only see
    # by looking at the screen.
    #
    # WHY IT MATTERS: source/gfx/text.c sizes every glyph quad from the ADVANCE and the
    # LINE HEIGHT (FONT_ADV_PX[idx] * z wide, FONT_LINE_PX * z tall) — it has no per-glyph
    # offset table and therefore no way to place a smaller rect inside a larger box. Handed
    # a tight ink rect, it stretched that ink to fill the whole cell. Every glyph came out
    # distorted by its own private factor, which is most of the "blurry font": nearest
    # sampling at a non-integer magnification thickens and thins stems along a string.
    # The small glyphs were not merely soft, they were WRONG — MEASURED on Azahar
    # 2026-08-24, scratchpad/p20warp: '-' (ink 8x2 texels) rendered as a solid full-height
    # vertical bar, so the HUD's "-15 W" read as a block followed by "15 W", and '.' (ink
    # 4x4) rendered as a fat mid-height square, so "4.9 t" read as "4[block]9 t".
    #
    # With the advance box, the quad is adv_px x 12 screen pixels sampling adv_px*SS x
    # CELL_H = adv_px*2 x 24 texels: exactly SS texels per pixel in BOTH axes, which is
    # the one-for-one nearest mapping the whole generator was designed around. The full
    # cell height also means every glyph on a line shares one top and one bottom, so
    # baselines line up by construction rather than by luck.
    #
    # THE OVERHANG. Pillow lays a faint antialiased texel just past the advance on four
    # glyphs of Consolas — MEASURED: '&', 'Q', 'Y', '_', one texel each, i.e. half a
    # screen pixel of edge coverage. Clipping that is invisible; stretching every glyph
    # to avoid it was not. One texel is tolerated and anything worse is a hard failure,
    # because a face whose ink genuinely leaves its advance box needs a real bearing
    # table in text.c, not a silently cropped sheet.
    uvs = []   # per glyph: (u_x0, v_y0, u_x1, v_y1) in blob texels, exclusive x1/y1
    for code in range(ASCII_FIRST, ASCII_LAST + 1):
        index = code - ASCII_FIRST
        cx = (index % GRID_COLS) * CELL_W
        cy = (index // GRID_COLS) * CELL_H
        x0 = y0 = 10 ** 9
        x1 = y1 = -10 ** 9
        for y in range(cy, cy + CELL_H):
            for x in range(cx, cx + CELL_W):
                if alpha[x, y]:
                    if x < x0: x0 = x
                    if x > x1: x1 = x
                    if y < y0: y0 = y
                    if y > y1: y1 = y
        if x1 < x0:
            uvs.append(None)                       # blank glyph — space or spare slot
            continue

        ch = chr(code)
        # The SAME pen and advance the rasterizing loop above used, recomputed from the
        # same two inputs rather than carried across in a third list.
        adv_tex = advances_px[index] * SS
        pen     = cx + snap_down_even((CELL_W - adv_tex) // 2)

        rx0, ry0 = pen, cy
        rx1, ry1 = pen + adv_tex, cy + CELL_H
        assert rx0 >= cx and rx1 <= cx + CELL_W, "advance box escaped cell %r" % ch
        assert x0 >= rx0 - INK_OVERHANG_TEXELS and x1 <= rx1 - 1 + INK_OVERHANG_TEXELS, (
            "ink of %r leaves its advance box by more than %d texel(s): ink x %d..%d, "
            "box x %d..%d — this face needs a bearing table in text.c"
            % (ch, INK_OVERHANG_TEXELS, x0, x1, rx0, rx1 - 1))
        assert y0 >= ry0 and y1 <= ry1 - 1, "ink of %r leaves its cell vertically" % ch
        uvs.append((rx0, ry0, rx1, ry1))

    # L coverage -> RGBA blob: opaque white ink, alpha = coverage. Text is tinted by the
    # caller's vertex colour at draw time — same convention the old sheet and
    # source/gfx/atlas.c's ATLAS_STAR/ATLAS_PLUME cells use, so text.c never bakes colour.
    img = bytearray(BLOB_W * BLOB_H * 4)
    px = canvas.load()
    for y in range(BLOB_H):
        for x in range(BLOB_W):
            a = px[x, y]
            o = (y * BLOB_W + x) * 4
            img[o + 0] = 0xFF
            img[o + 1] = 0xFF
            img[o + 2] = 0xFF
            img[o + 3] = a
    return bytes(img), advances_px, uvs


# --------------------------------------------------------------------------------------
# PNG, hand-rolled on zlib alone — same reasoning and the same code shape as
# gen_atlas.py's writer: no Pillow PNG encoder dependency for a few kilobytes of flat
# pixels, and a fixed zlib level so the same pixels always produce the same file.
# --------------------------------------------------------------------------------------
def png_chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data +
            struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(w, h, rgba):
    raw = bytearray()
    for y in range(h):
        raw.append(0)                                  # filter type 0, none
        raw += rgba[y * w * 4:(y + 1) * w * 4]

    out = b"\x89PNG\r\n\x1a\n"
    out += png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    out += png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    out += png_chunk(b"IEND", b"")
    return out


def fmt(v):
    """A float formatted deterministically for C — %.9g round-trips a float through
    strtod, but prints whole values as bare integers ("0", "1"), which are no float
    literals; give those an explicit ".0" so the suffix below always lands."""
    s = "%.9g" % v
    if "." not in s and "e" not in s and "E" not in s:
        s += ".0"
    return s


def uv_of(index, uv):
    """UV floats for one glyph, already in text.c's orientation: tileImage's flip means
    V maps DIRECTLY to the linear image's rows (v=0 at the top row), so V_BOTTOM is the
    LARGER value and pairs with the quad's bottom vertex — the same convention the old
    glyphUV() documented and atlasCellUV measures."""
    if uv is None:
        return 0.0, 0.0, 0.0, 0.0                      # blank: text.c skips these
    x0, y0, x1, y1 = uv
    return (x0 / SHEET_W, y1 / SHEET_H, x1 / SHEET_W, y0 / SHEET_H)


def write_manifest(advances_px, uvs, face_name, size):
    L = []
    A = L.append
    A("// APSIS — TTF-derived glyph manifest. GENERATED by tools/gen_font.py — DO NOT EDIT.")
    A("//")
    A("// Re-run the script instead. It emits this header, gfx/font.png and")
    A("// data/font.bin from one pass over one face (%s at FreeType" % face_name)
    A("// size %d), which is the only reason the sheet and the code cannot disagree" % size)
    A("// about where a glyph is.")
    A("")
    A("#pragma once")
    A("")
    A("// A glyph's index is `code - FONT_ASCII_FIRST`. No search, ever — the range is")
    A("// contiguous and every code in it owns a table slot.")
    A("#define FONT_ASCII_FIRST  %d" % ASCII_FIRST)
    A("#define FONT_ASCII_LAST   %d" % ASCII_LAST)
    A("#define FONT_GLYPH_COUNT  %d" % GLYPH_COUNT)
    A("#define FONT_GRID_COLS    %d" % GRID_COLS)
    A("#define FONT_GRID_ROWS    %d" % GRID_ROWS)
    A("")
    A("// THE SHEET CELL, in texels — the spec's \"16x24 base cell\".")
    A("#define FONT_TEXEL_W      %d" % CELL_W)
    A("#define FONT_TEXEL_H      %d" % CELL_H)
    A("")
    A("// Texels per screen pixel at zoom 1. text.c draws with GPU_NEAREST and integer")
    A("// zoom, so this ratio is why the text is sharp: the sheet carries twice the")
    A("// resolution the HUD asks for, and every emitted coordinate below is an EVEN")
    A("// texel count — a whole number of screen pixels — so quad edges land on pixel")
    A("// boundaries and nearest sampling has no subpixel phase to shimmer on.")
    A("#define FONT_SS           %d" % SS)
    A("")
    A("// THE DESIGN CELL, in screen pixels — what one glyph occupies at zoom 1. The")
    A("// scenes' metrics overlays compile against these names; they mean the on-screen")
    A("// box, not the sheet cell above.")
    A("#define FONT_CELL_W       %d" % DESIGN_CELL_W)
    A("#define FONT_CELL_H       %d" % DESIGN_CELL_H)
    A("")
    A("// One line occupies this many screen pixels vertically at zoom 1 (the sheet cell")
    A("// divided by SS). textHeight() returns FONT_LINE_PX * zoom — the single place the")
    A("// old 8 px line height grew, paid here rather than per call site.")
    A("#define FONT_LINE_PX      %d" % DESIGN_CELL_H)
    A("")
    A("// Advances for bytes outside the table (and the space's own advance), in screen")
    A("// pixels — the cursor step for anything with no glyph of its own.")
    A("#define FONT_DEFAULT_ADV_PX %d" % advances_px[ord(" ") - ASCII_FIRST])
    A("")
    A("// Per-glyph tables, indexed like everything else by code - FONT_ASCII_FIRST.")
    A("// ADV_PX: the glyph's cursor advance in whole screen pixels (textWidth sums these;")
    A("// textDraw steps the pen by them — the two CANNOT drift, they read one array).")
    A("// U0/V0/U1/V1: the glyph's UV rect, oriented so V0 pairs with the quad's BOTTOM")
    A("// vertex (V0 > V1 numerically — tileImage's flip puts v=0 at the image's top row).")
    A("// A degenerate rect (U0 == U1) marks a blank glyph: advance, draw nothing.")
    A("static const unsigned char FONT_ADV_PX[FONT_GLYPH_COUNT] = {")
    for i in range(0, GLYPH_COUNT, 24):
        A("    " + ", ".join("%2d" % a for a in advances_px[i:i + 24]) + ",")
    A("};")
    for name, comp in (("U0", 0), ("V0", 1), ("U1", 2), ("V1", 3)):
        A("static const float FONT_%s[FONT_GLYPH_COUNT] = {" % name)
        vals = [uv_of(i, uvs[i])[comp] for i in range(GLYPH_COUNT)]
        for i in range(0, GLYPH_COUNT, 3):
            A("    " + ", ".join("%sf" % fmt(v) for v in vals[i:i + 3]) + ",")
        A("};")
    A("")
    A("// The blob source/gfx/text.c embeds via data/font.bin (bin2s -> font_bin.h,")
    A("// symbols font_bin / font_bin_size — the same convention atlas.c uses for")
    A("// parts_atlas_bin.h), rounded up to whole PICA200 8-texel tiles.")
    A("#define FONT_BLOB_W       %d" % BLOB_W)
    A("#define FONT_BLOB_H       %d" % BLOB_H)
    A("#define FONT_BLOB_BYTES   (FONT_BLOB_W * FONT_BLOB_H * 4)")
    A("")
    A("// The UPLOADED texture's dimensions — power of two, per the PICA200's requirement.")
    A("// text.c blits the FONT_BLOB_W x FONT_BLOB_H blob into the top-left corner of a")
    A("// FONT_SHEET_W x FONT_SHEET_H canvas, zero-fills the rest, tiles it and uploads it")
    A("// — the same shape as atlasInit's paintParts, just with one region instead of")
    A("// several.")
    A("#define FONT_SHEET_W      %d" % SHEET_W)
    A("#define FONT_SHEET_H      %d" % SHEET_H)
    A("")
    return "\n".join(L) + "\n"


# --------------------------------------------------------------------------------------
# gfx/font_proof.png — not read by any C code. Two things a human needs to LOOK at:
# the sheet itself at 4x, and specimen text rendered EXACTLY the way the game renders
# it — nearest-sampled out of the sheet at zoom 1, 2 and 3, half-resolution screen
# simulation included — so "is it crisp" is answered by looking, not by arguing.
# --------------------------------------------------------------------------------------
SPECIMEN = "APSIS ALT 12345 M  V +1809.2 M/S  AP 100.0KM PE -63.1KM  g,q y@{}`"


def nn_scale(w, h, rgba, factor):
    nw, nh = w * factor, h * factor
    out = bytearray(nw * nh * 4)
    for y in range(h):
        src_row = rgba[y * w * 4:(y + 1) * w * 4]
        for dy in range(factor):
            dst_row_off = ((y * factor + dy) * nw) * 4
            for x in range(w):
                p = src_row[x * 4:x * 4 + 4]
                base = dst_row_off + x * factor * 4
                for dx in range(factor):
                    out[base + dx * 4: base + dx * 4 + 4] = p
    return nw, nh, bytes(out)


VOID = (0x06, 0x0A, 0x14)


def composite_over_void(sheet_rgba):
    """The sheet as the game composites it: ink tinted near-white over the void colour,
    alpha blended — the proof shows the ANTIALIASED edges, not a thresholded mask."""
    out = bytearray(len(sheet_rgba))
    for i in range(0, len(sheet_rgba), 4):
        a = sheet_rgba[i + 3] / 255.0
        for c in range(3):
            out[i + c] = int(sheet_rgba[i + c] * a + VOID[c] * (1.0 - a))
        out[i + 3] = 0xFF
    return bytes(out)


def render_zoomed_line(text, zoom, advances_px, uvs, sheet_over_void_rgba):
    """One line at `zoom`, sampled the way text.c + GPU_NEAREST sample it: for every
    screen pixel of the quad, floor() into the sheet's UV space. Half of SS is what
    makes this the truth about crispness rather than a flattering upscale."""
    sw = sum(advances_px[ord(c) - ASCII_FIRST] if ASCII_FIRST <= ord(c) <= ASCII_LAST
             else advances_px[ord(" ") - ASCII_FIRST]
             for c in text)
    w = sw * zoom
    h = DESIGN_CELL_H * zoom
    img = bytearray(w * h * 4)
    for i in range(w * h):
        img[i * 4:i * 4 + 4] = bytes(VOID) + b"\xff"

    default_adv = advances_px[ord(" ") - ASCII_FIRST]
    cursor = 0
    for ch in text:
        code = ord(ch)
        in_range = ASCII_FIRST <= code <= ASCII_LAST
        idx = code - ASCII_FIRST if in_range else -1
        adv = advances_px[idx] if in_range else default_adv
        uv = uvs[idx] if in_range else None
        if uv is not None:
            x0, y0, x1, y1 = uv
            for py in range(h):
                ty = y0 + (py * SS // zoom)
                for pxx in range(adv * zoom):
                    tx = x0 + (pxx * SS // zoom)
                    o = ((ty) * BLOB_W + tx) * 4
                    # The whole RGBA texel, not just its alpha byte. Fixed 2026-08-24:
                    # this used to read [o+3:o+4] — ONE byte — and assign it into a
                    # FOUR-byte slice of a bytearray, and a bytearray slice assignment
                    # of the wrong length RESIZES the buffer rather than failing. Every
                    # glyph therefore shortened the image by three bytes and shifted
                    # everything after it, so the proof's specimen lines came out as
                    # colour noise and the PNG ended three bytes short per texel — which
                    # is why Pillow called the file truncated.
                    px4 = sheet_over_void_rgba[o:o + 4]
                    d = ((py) * w + cursor * zoom + pxx) * 4
                    img[d:d + 4] = px4
        cursor += adv
    return w, h, bytes(img)


def build_proof(sheet_rgba, advances_px, uvs):
    margin, gap = 8, 8
    s_w, s_h, sheet_4x = nn_scale(BLOB_W, BLOB_H, composite_over_void(sheet_rgba), 4)
    lines = [(render_zoomed_line(SPECIMEN, z, advances_px, uvs, composite_over_void(sheet_rgba)))
             for z in (1, 2, 3)]
    total_w = margin * 2 + max([s_w] + [w for w, _, _ in lines])
    total_h = margin * 2 + s_h + gap + sum(h + gap for _, h, _ in lines)

    canvas = bytearray(total_w * total_h * 4)
    for i in range(total_w * total_h):
        canvas[i * 4:i * 4 + 4] = bytes(VOID) + b"\xff"

    def blit(src, sw, sh, x, y):
        for row in range(sh):
            so = row * sw * 4
            do = ((y + row) * total_w + x) * 4
            canvas[do:do + sw * 4] = src[so:so + sw * 4]

    y = margin
    blit(sheet_4x, s_w, s_h, margin, y); y += s_h + gap
    for w, h, rgba in lines:
        blit(rgba, w, h, margin, y); y += h + gap
    return total_w, total_h, bytes(canvas)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true",
                    help="generate in memory and compare against the files on disk; "
                         "exit 1 if they differ. Writes nothing.")
    args = ap.parse_args()

    # Self-locating, same pattern as gen_atlas.py and code-vault/wiki-search.py.
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    face_path, m = pick_face_and_size()
    face_name = os.path.basename(face_path)

    sheet, advances_px, uvs = build_sheet(face_path, m)
    assert len(sheet) == BLOB_W * BLOB_H * 4

    png = write_png(BLOB_W, BLOB_H, sheet)
    manifest = write_manifest(advances_px, uvs, face_name, m["size"])

    proof_w, proof_h, proof_rgba = build_proof(sheet, advances_px, uvs)
    proof_png = write_png(proof_w, proof_h, proof_rgba)

    targets = [
        (os.path.join(root, "gfx", "font.png"), png),
        (os.path.join(root, "data", "font.bin"), sheet),
        (os.path.join(root, "source", "gen", "font_glyphs.h"), manifest.encode("utf-8")),
        (os.path.join(root, "gfx", "font_proof.png"), proof_png),
    ]

    if args.check:
        bad = 0
        for path, data in targets:
            try:
                with open(path, "rb") as fh:
                    on_disk = fh.read()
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
        with open(path, "wb") as fh:
            fh.write(data)
        print("wrote %-28s %7d bytes  sha1 %s"
              % (os.path.relpath(path, root), len(data),
                 hashlib.sha1(data).hexdigest()[:12]))

    print("%d glyphs, ASCII %d..%d, %s @ size %d, %dx%d-texel cells in a %dx%d grid, "
          "%dx%d blob in a %dx%d sheet, design cell %dx%d px (SS=%d)"
          % (GLYPH_COUNT, ASCII_FIRST, ASCII_LAST, face_name, m["size"],
             CELL_W, CELL_H, GRID_COLS, GRID_ROWS, BLOB_W, BLOB_H,
             SHEET_W, SHEET_H, DESIGN_CELL_W, DESIGN_CELL_H, SS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
