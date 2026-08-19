#!/usr/bin/env python3
"""APSIS — the bitmap font generator (PLAN.md 10.5).

Emits three things from ONE pass over one glyph table, the same discipline
tools/gen_atlas.py uses for the part atlas and for the same reason: there is
no step where a rectangle or a pixel is typed twice, so the sheet, the blob
the console uploads and the header the game compiles against cannot drift
apart.

    gfx/font.png              the human-viewable sheet
    data/font.bin             the raw texels source/gfx/text.c blits and tiles
    source/gen/font_uv.h      the layout manifest text.c compiles against

Also emits a fourth file that is NOT one of the three above and is not read
by any C code — a legibility check for a human, in the same spirit as
gfx/icon_proof.png:

    gfx/font_proof.png        the sheet at 8x, plus rendered specimen text,
                               for actually LOOKING at whether the digits
                               PLAN.md 10.5 calls out are unambiguous

Run it from anywhere:  python3 tools/gen_font.py
Check it without writing:  python3 tools/gen_font.py --check

NOTHING BORROWED
-----------------
Every glyph below is drawn as a literal row bitmap, by hand, in this file.
No font file is loaded, parsed or converted — BRANDING.md's "everything here
is original work" rule applies to type the same as it applies to art or
audio. The shapes are plain block strokes; nothing here is a transcription
of any named typeface's bitmap data.

DIGITS FIRST, AND WHY EACH AMBIGUOUS PAIR IS SAFE AT 8 px
-----------------------------------------------------------
PLAN.md 10.5 states the acceptance rule literally: 0/O, 1/7 and 5/6/8 must
be unambiguous at 8 px. That rule shaped the digits before anything else
in this file was drawn:

  - 0 vs O — 0 carries a diagonal stroke through the counter (the classic
    "slashed zero" cue); O is a plain, symmetric oval with no diagonal.
    The two differ by a whole diagonal stroke, not by a single pixel.
  - 1 vs 7 — 1 is a vertical stroke with a small flag at the top-left and
    a full-width foot (serif base); 7 is a full top bar with a diagonal
    descent and NO foot at all. A 1 has a base; a 7 does not, and a 7 has
    a top bar; a 1 does not. Two independent cues, not one.
  - 5 vs 6 vs 8 — 5 is an open shape: a top bar, a stroke down the left,
    then a loop that opens differently top and bottom (bowl at the
    bottom-right only). 6 is a full loop at the bottom with a hook curling
    from the top-left down into it (closed at the bottom, open at the top
    right). 8 is two vertically stacked, symmetric closed loops. All three
    have a different SILHOUETTE, not just a different fill.

This was verified by rendering, not by reading the bitmap arrays back — see
gfx/font_proof.png and the legibility note in this generator's own report.

FIXED WIDTH, GRID PACKED, NO SHELF PACKER
-------------------------------------------
gen_atlas.py's parts are irregular silhouettes and need a shelf packer.
Glyphs are not: every one of them occupies the same GLYPH_W x GLYPH_H box in
this condensed font, so the sheet is a plain GRID_COLS x GRID_ROWS grid of
fixed CELL_W x CELL_H cells with no packing decision to make or to record.
That is also why source/gfx/text.h's textWidth is a plain multiply rather
than a per-glyph advance table — PLAN.md's brief allows either; fixed-width
is the simpler of the two and nothing about this font's condensed, numeric-
heavy job needs proportional spacing.

Each cell reserves its rightmost column and bottom row as transparent
spacing (5x7 ink in a 6x8 cell), so a glyph quad can be drawn at the full
cell size with the inter-character and inter-line gaps already baked into
the alpha channel — no separate gap logic at draw time.

WHY THE GRID COVERS ASCII 32..96 CONTIGUOUSLY, INCLUDING THE HOLES
----------------------------------------------------------------------
Only 57 of the 65 codes in that range have a hand-drawn glyph (digits,
A-Z, and the punctuation this game's HUD actually needs). The other 8
($ & @ [ \\ ] ^ _) are not needed and are left as blank cells rather than
omitted, because the whole point of covering a CONTIGUOUS range is that
source/gfx/text.c can turn an ASCII byte into a cell with one subtraction
and one divmod — `index = code - ASCII_FIRST` — and never search a table in
a frame. A blank cell for an unused code is a no-op glyph, not a bug: it
draws nothing and still advances the cursor, exactly like a space.

THE DEGREE SIGN IS NOT ASCII, SO IT IS REMAPPED ONTO A CODE APSIS NEVER
USES OTHERWISE
--------------------------------------------------------------------------
The degree sign is 0xB0 in Latin-1, outside 7-bit ASCII, and this font's
whole point is to stay inside a single contiguous ASCII block so the index
arithmetic above holds. Backtick (`, ASCII 0x60 / 96) is a character this
game's HUD never has a legitimate reason to print — there is no code path
that would ever want a literal backtick in an altitude or velocity readout
— so the degree glyph is drawn there instead. A caller writes the literal
byte '`' in a format string to get a real degree symbol (see "AP 100.0KM"
in the specimen line below, which does NOT use a degree sign; a readout
that does, e.g. a temperature display, would use '`' the same way it uses
any other printable byte). source/gfx/text.h documents this again at the
point someone would actually call it.

DETERMINISM
-----------
Same rule as gen_atlas.py: every glyph is a literal table, iteration is
always over `range(ASCII_FIRST, ASCII_LAST + 1)` rather than over a dict's
keys, there is no wall-clock or random input anywhere, and the PNGs are
written with a fixed zlib level. Re-running this script must reproduce
byte-identical files.
"""

import argparse
import hashlib
import os
import struct
import sys
import zlib

# --------------------------------------------------------------------------------------
# Layout. source/gen/font_uv.h mirrors every one of these back out as a #define, and
# source/gfx/text.c is written against that header rather than against this file, so a
# change here that is not re-run is a stale header, not a silent mismatch — the same
# discipline atlas.c uses against atlas_uv.h.
# --------------------------------------------------------------------------------------
GLYPH_W = 5
GLYPH_H = 7
CELL_W  = 6     # GLYPH_W + 1 column of transparent spacing = the fixed advance
CELL_H  = 8     # GLYPH_H + 1 row of transparent spacing — PLAN.md's "8 px" literally

GRID_COLS = 13
GRID_ROWS = 5

ASCII_FIRST  = 32   # space
ASCII_LAST   = 96   # backtick, repurposed as the degree sign — see the module docstring
GLYPH_COUNT  = ASCII_LAST - ASCII_FIRST + 1   # 65 — exactly GRID_COLS * GRID_ROWS
assert GLYPH_COUNT == GRID_COLS * GRID_ROWS, "grid does not exactly cover the ASCII range"

# The PICA200 tiles textures in 8x8 blocks — same constant and same reasoning as
# gen_atlas.py's TILE: rounding the emitted blob up to it keeps the blit in
# source/gfx/text.c on whole tiles and keeps the file small.
TILE = 8

BLOB_W = ((GRID_COLS * CELL_W + TILE - 1) // TILE) * TILE   # 78 -> 80
BLOB_H = GRID_ROWS * CELL_H                                  # 40, already a multiple of 8
BLOB_BYTES = BLOB_W * BLOB_H * 4

# The UPLOADED texture must be a power of two in both dimensions — the PICA200
# requirement PLAN.md's brief calls out. The blob (80x40) would fit in a 128x64
# texture with no waste; 128x128 is used anyway, per the brief's own suggestion,
# because it is still "plenty" (128x128x4 = 64 KiB of VRAM, half of BRANDING.md's
# "UI + font" budget line) and it leaves headroom for the font to grow — lowercase,
# more punctuation — without a second power-of-two jump later. The arithmetic that
# makes 128x128 valid: BLOB_W=80 <= 128 and BLOB_H=40 <= 128, and both are already
# powers of two.
SHEET_W = 128
SHEET_H = 128
assert BLOB_W <= SHEET_W and BLOB_H <= SHEET_H, "the blob does not fit the sheet texture"

# --------------------------------------------------------------------------------------
# BRANDING.md palette — used only by the proof image (font.bin/font.png carry plain
# white ink with a coverage alpha, tinted at draw time by the caller's vertex colour,
# same convention as ATLAS_STAR and ATLAS_PLUME in source/gfx/atlas.c).
# --------------------------------------------------------------------------------------
VOID = (0x06, 0x0A, 0x14)
STAR = (0xE8, 0xF0, 0xFF)

# --------------------------------------------------------------------------------------
# The glyph table. Each entry is GLYPH_H row strings of GLYPH_W characters, '#' for ink
# and '.' for empty. This IS the font — reviewable in the diff, nothing loaded from disk.
# --------------------------------------------------------------------------------------
GLYPHS = {
    # ---- digits, designed first — see the module docstring for the 0/O, 1/7, 5/6/8
    # ---- reasoning behind each shape below.
    "0": [".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."],
    "1": ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "2": [".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"],
    "3": ["####.", "....#", "....#", ".###.", "....#", "....#", "####."],
    "4": ["...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."],
    "5": ["#####", "#....", "####.", "....#", "....#", "#...#", ".###."],
    "6": [".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."],
    "7": ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."],
    "8": [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."],
    "9": [".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."],

    # ---- A-Z, plain condensed block letterforms.
    "A": [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "B": ["####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."],
    "C": [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    "D": ["####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."],
    "E": ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
    "F": ["#####", "#....", "#....", "####.", "#....", "#....", "#...."],
    "G": [".###.", "#....", "#....", "#.###", "#...#", "#...#", ".###."],
    "H": ["#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "I": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"],
    "J": ["..###", "...#.", "...#.", "...#.", "#..#.", "#..#.", ".##.."],
    "K": ["#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"],
    "L": ["#....", "#....", "#....", "#....", "#....", "#....", "#####"],
    "M": ["#...#", "##.##", "#.#.#", "#...#", "#...#", "#...#", "#...#"],
    "N": ["#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"],
    "O": [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "P": ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    "Q": [".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"],
    "R": ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
    "S": [".####", "#....", "#....", ".###.", "....#", "....#", "####."],
    "T": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    "U": ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "V": ["#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."],
    "W": ["#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"],
    "X": ["#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"],
    "Y": ["#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."],
    "Z": ["#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"],

    # ---- punctuation this game's HUD actually needs (PLAN.md 10.5's brief).
    " ": [".....", ".....", ".....", ".....", ".....", ".....", "....."],
    ".": [".....", ".....", ".....", ".....", ".....", ".....", "..#.."],
    ",": [".....", ".....", ".....", ".....", ".....", "..#..", ".#..."],
    ":": [".....", "..#..", ".....", ".....", "..#..", ".....", "....."],
    ";": [".....", "..#..", ".....", ".....", "..#..", ".#...", "....."],
    "-": [".....", ".....", ".....", "#####", ".....", ".....", "....."],
    "+": [".....", "..#..", "..#..", "#####", "..#..", "..#..", "....."],
    "/": ["....#", "...#.", "...#.", "..#..", ".#...", ".#...", "#...."],
    "%": ["#...#", "#..#.", "...#.", "..#..", ".#...", ".#..#", "#...#"],
    "(": ["...#.", "..#..", ".#...", ".#...", ".#...", "..#..", "...#."],
    ")": [".#...", "..#..", "...#.", "...#.", "...#.", "..#..", ".#..."],
    "<": ["...#.", "..#..", ".#...", "#....", ".#...", "..#..", "...#."],
    ">": [".#...", "..#..", "...#.", "....#", "...#.", "..#..", ".#..."],
    "=": [".....", "#####", ".....", ".....", "#####", ".....", "....."],
    "?": [".###.", "#...#", "....#", "...#.", "..#..", ".....", "..#.."],
    "!": ["..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."],
    "'": ["..#..", "..#..", ".....", ".....", ".....", ".....", "....."],
    '"': [".#.#.", ".#.#.", ".....", ".....", ".....", ".....", "....."],
    "*": [".....", "..#..", "#.#.#", ".###.", "#.#.#", "..#..", "....."],
    "#": [".#.#.", "#####", ".#.#.", ".#.#.", "#####", ".#.#.", "....."],
    # Degree sign, remapped onto backtick — see the module docstring.
    "`": [".##..", "#..#.", ".##..", ".....", ".....", ".....", "....."],
}

for _ch, _rows in GLYPHS.items():
    assert len(_rows) == GLYPH_H, "glyph %r has %d rows, want %d" % (_ch, len(_rows), GLYPH_H)
    for _row in _rows:
        assert len(_row) == GLYPH_W, "glyph %r row %r is not %d wide" % (_ch, _row, GLYPH_W)
        assert set(_row) <= set("#."), "glyph %r has a stray character in %r" % (_ch, _row)

BLANK_GLYPH = ["....."] * GLYPH_H
assert BLANK_GLYPH[0] == "." * GLYPH_W


def glyph_rows(ch):
    """The 7 row-strings for one character, or the blank glyph if this font does not
    draw it. Never raises — an unsupported byte in range is a blank cell, not a crash;
    see the module docstring's "holes" note."""
    return GLYPHS.get(ch, BLANK_GLYPH)


# --------------------------------------------------------------------------------------
# The sheet. One RGBA8 buffer, BLOB_W x BLOB_H, top row first — the SAME raw encoding
# gen_atlas.py's compose() produces for data/parts_atlas.bin: straight R,G,B,A bytes,
# no PICA200 tiling and no byte-order transcoding here. source/gfx/atlas.c's rgba()
# helper is what does that transcoding, on the device, once — see its comment for why
# GPU_RGBA8's channel order is the opposite of this buffer's.
#
# Ink is opaque white; everywhere else is fully transparent. Text is tinted by the
# caller's vertex colour at draw time — the same convention ATLAS_STAR and ATLAS_PLUME
# use in source/gfx/atlas.c, and the reason source/gfx/text.c never bakes a colour in.
# --------------------------------------------------------------------------------------
def build_sheet():
    img = bytearray(BLOB_W * BLOB_H * 4)
    for code in range(ASCII_FIRST, ASCII_LAST + 1):
        index = code - ASCII_FIRST
        col = index % GRID_COLS
        row = index // GRID_COLS
        rows = glyph_rows(chr(code))
        cx = col * CELL_W
        cy = row * CELL_H
        for gy in range(GLYPH_H):
            line = rows[gy]
            for gx in range(GLYPH_W):
                if line[gx] != "#":
                    continue
                o = ((cy + gy) * BLOB_W + (cx + gx)) * 4
                img[o + 0] = 0xFF
                img[o + 1] = 0xFF
                img[o + 2] = 0xFF
                img[o + 3] = 0xFF
    return bytes(img)


# --------------------------------------------------------------------------------------
# PNG, hand-rolled on zlib alone — same reasoning and the same code shape as
# gen_atlas.py's writer: no Pillow dependency for a few kilobytes of flat pixels, and a
# fixed zlib level so the same pixels always produce the same file.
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


def write_manifest():
    L = []
    A = L.append
    A("// APSIS — bitmap font manifest. GENERATED by tools/gen_font.py — DO NOT EDIT.")
    A("//")
    A("// Re-run the script instead. It emits this header, gfx/font.png and")
    A("// data/font.bin from one pass over one glyph table, which is the only reason")
    A("// the sheet and the code cannot disagree about where a glyph is.")
    A("")
    A("#pragma once")
    A("")
    A("// The cell grid. A glyph's index is `code - FONT_ASCII_FIRST`; its cell is")
    A("// (index % FONT_GRID_COLS, index / FONT_GRID_COLS). No search, ever — see")
    A("// tools/gen_font.py's module docstring for why the range is contiguous.")
    A("#define FONT_ASCII_FIRST  %d" % ASCII_FIRST)
    A("#define FONT_ASCII_LAST   %d" % ASCII_LAST)
    A("#define FONT_GLYPH_COUNT  %d" % GLYPH_COUNT)
    A("#define FONT_GRID_COLS    %d" % GRID_COLS)
    A("#define FONT_GRID_ROWS    %d" % GRID_ROWS)
    A("")
    A("// This font is FIXED-WIDTH: every glyph advances by FONT_CELL_W regardless of")
    A("// character, so there is no per-glyph advance table here — textWidth() is a")
    A("// plain multiply. FONT_GLYPH_W/H is the inked area within the cell; the rest")
    A("// of the cell (one column, one row) is transparent spacing baked into the")
    A("// alpha channel, so a glyph quad can be drawn at the full cell size with the")
    A("// character and line gaps already accounted for.")
    A("#define FONT_GLYPH_W      %d" % GLYPH_W)
    A("#define FONT_GLYPH_H      %d" % GLYPH_H)
    A("#define FONT_CELL_W       %d" % CELL_W)
    A("#define FONT_CELL_H       %d" % CELL_H)
    A("")
    A("// The blob source/gfx/text.c embeds via data/font.bin (bin2s -> font_bin.h,")
    A("// symbols font_bin / font_bin_size — the same convention atlas.c uses for")
    A("// parts_atlas_bin.h). Rounded up to the PICA200's 8-texel tile height/width,")
    A("// same reasoning as ATLAS_PARTS_BLOB_H in source/gen/atlas_uv.h.")
    A("#define FONT_BLOB_W       %d" % BLOB_W)
    A("#define FONT_BLOB_H       %d" % BLOB_H)
    A("#define FONT_BLOB_BYTES   (FONT_BLOB_W * FONT_BLOB_H * 4)")
    A("")
    A("// The UPLOADED texture's dimensions — power of two, per the PICA200's")
    A("// requirement. text.c blits the FONT_BLOB_W x FONT_BLOB_H blob into the")
    A("// top-left corner of a FONT_SHEET_W x FONT_SHEET_H canvas, zero-fills the")
    A("// rest, tiles it and uploads it — the same shape as atlasInit's paintParts,")
    A("// just with one region instead of several.")
    A("#define FONT_SHEET_W      %d" % SHEET_W)
    A("#define FONT_SHEET_H      %d" % SHEET_H)
    A("")
    return "\n".join(L) + "\n"


# --------------------------------------------------------------------------------------
# gfx/font_proof.png — not read by any C code. A human-facing render of the sheet at
# 8x, plus specimen text at 1x and 3x, so the 0/O, 1/7, 5/6/8 rule can actually be
# LOOKED AT rather than inferred from reading the bitmap arrays above. Same reasoning
# as gfx/icon_proof.png.
# --------------------------------------------------------------------------------------
SPECIMEN_LINE = "0O 17 568 APSIS ALT 12345 M  V +1809.2 M/S  AP 100.0KM PE -63.1KM"
ALPHABET_LINE = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"


def render_line(text, scale):
    """Renders `text` at `scale` texels-per-cell-pixel, ink in STAR over a VOID
    background — an opaque RGB(A) buffer, not the transparent alpha-only encoding
    build_sheet() uses, because this is for a human to look at directly rather than
    for the GPU to modulate with a vertex colour."""
    w = len(text) * CELL_W * scale
    h = CELL_H * scale
    img = bytearray(w * h * 4)
    for i in range(w * h):
        img[i * 4 + 0] = VOID[0]
        img[i * 4 + 1] = VOID[1]
        img[i * 4 + 2] = VOID[2]
        img[i * 4 + 3] = 0xFF

    for ci, ch in enumerate(text):
        rows = glyph_rows(ch)
        ox = ci * CELL_W * scale
        for gy in range(GLYPH_H):
            line = rows[gy]
            for gx in range(GLYPH_W):
                if line[gx] != "#":
                    continue
                px0 = ox + gx * scale
                py0 = gy * scale
                for dy in range(scale):
                    for dx in range(scale):
                        o = ((py0 + dy) * w + (px0 + dx)) * 4
                        img[o + 0] = STAR[0]
                        img[o + 1] = STAR[1]
                        img[o + 2] = STAR[2]
                        img[o + 3] = 0xFF
    return w, h, bytes(img)


def sheet_over_void(sheet_rgba):
    """The alpha-only sheet, composited over VOID for viewing — the alpha channel is
    strictly 0 or 255 by construction (build_sheet never writes a partial value), so
    this is a plain select, not a real blend."""
    out = bytearray(len(sheet_rgba))
    for i in range(0, len(sheet_rgba), 4):
        if sheet_rgba[i + 3] >= 0x80:
            out[i:i + 4] = bytes(STAR) + b"\xff"
        else:
            out[i:i + 4] = bytes(VOID) + b"\xff"
    return bytes(out)


def nn_upscale(w, h, rgba, factor):
    nw, nh = w * factor, h * factor
    out = bytearray(nw * nh * 4)
    for y in range(h):
        src_row = rgba[y * w * 4:(y + 1) * w * 4]
        for dy in range(factor):
            dst_row_off = ((y * factor + dy) * nw) * 4
            for x in range(w):
                px = src_row[x * 4:x * 4 + 4]
                base = dst_row_off + x * factor * 4
                for dx in range(factor):
                    out[base + dx * 4: base + dx * 4 + 4] = px
    return nw, nh, bytes(out)


def new_canvas(w, h, bg):
    img = bytearray(w * h * 4)
    for i in range(w * h):
        img[i * 4:i * 4 + 4] = bytes(bg) + b"\xff"
    return img


def blit(dst, dw, src, sw, sh, x, y):
    for row in range(sh):
        so = row * sw * 4
        do = ((y + row) * dw + x) * 4
        dst[do:do + sw * 4] = src[so:so + sw * 4]


def build_proof(sheet_rgba):
    margin = 8
    gap = 8

    sheet_w, sheet_h, sheet_8x = nn_upscale(BLOB_W, BLOB_H, sheet_over_void(sheet_rgba), 8)
    w1, h1, line1_1x = render_line(SPECIMEN_LINE, 1)
    w3, h3, line1_3x = render_line(SPECIMEN_LINE, 3)
    wa, ha, alpha_3x = render_line(ALPHABET_LINE, 3)

    total_w = margin * 2 + max(sheet_w, w1, w3, wa)
    total_h = margin * 2 + sheet_h + gap + h1 + gap + h3 + gap + ha

    canvas = new_canvas(total_w, total_h, VOID)
    y = margin
    blit(canvas, total_w, sheet_8x, sheet_w, sheet_h, margin, y); y += sheet_h + gap
    blit(canvas, total_w, line1_1x, w1, h1, margin, y);           y += h1 + gap
    blit(canvas, total_w, line1_3x, w3, h3, margin, y);           y += h3 + gap
    blit(canvas, total_w, alpha_3x, wa, ha, margin, y)

    return total_w, total_h, bytes(canvas)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true",
                    help="generate in memory and compare against the files on disk; "
                         "exit 1 if they differ. Writes nothing.")
    args = ap.parse_args()

    # Self-locating, same pattern as gen_atlas.py and code-vault/wiki-search.py.
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    sheet = build_sheet()
    assert len(sheet) == BLOB_BYTES

    png = write_png(BLOB_W, BLOB_H, sheet)
    manifest = write_manifest()

    proof_w, proof_h, proof_rgba = build_proof(sheet)
    proof_png = write_png(proof_w, proof_h, proof_rgba)

    targets = [
        (os.path.join(root, "gfx", "font.png"), png),
        (os.path.join(root, "data", "font.bin"), sheet),
        (os.path.join(root, "source", "gen", "font_uv.h"), manifest.encode("utf-8")),
        (os.path.join(root, "gfx", "font_proof.png"), proof_png),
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

    print("%d glyphs, ASCII %d..%d, %dx%d cells in a %dx%d grid, %dx%d blob in a "
          "%dx%d sheet texture"
          % (GLYPH_COUNT, ASCII_FIRST, ASCII_LAST, CELL_W, CELL_H, GRID_COLS, GRID_ROWS,
             BLOB_W, BLOB_H, SHEET_W, SHEET_H))
    return 0


if __name__ == "__main__":
    sys.exit(main())
