// APSIS — where the palette's cells are. Phase 7.1, the host-testable half of the editor's
// bottom screen.
//
// WHY A FILE FOR ARITHMETIC THIS SMALL
//
// Because there are two of it, and they have to agree exactly. The draw pass asks "where do
// I put cell 7" and the touch handler asks "which cell is under this pixel", and if those
// two disagree by three pixels the player taps a tank and gets a decoupler. Written twice —
// once in a draw loop, once in an if-chain — they WILL disagree eventually, and the symptom
// is a game that is subtly, intermittently wrong rather than one that breaks. One layout,
// two questions, and `uiPaletteHit` is the exact inverse of `uiPaletteItemRect` by
// construction: the test suite asserts that round trip on every cell at several scrolls,
// which is the check that catches the disagreement before a handheld does.
//
// It is also the piece 7.5 needs. "Only visible palette entries generate geometry" is
// `uiPaletteVisible` and nothing else — a draw loop that runs 0..n and culls per item has
// already paid for the parts it is culling.
//
// COORDINATES: PANEL SPACE, ORIGIN TOP LEFT, +Y DOWN.
//
// That is the 3DS touch panel's own convention (`touchPosition.px` / `.py`), and the touch
// handler is the caller that cannot afford a conversion — a flip in the hit path is a flip
// nobody sees until they tap the top of the screen and select the bottom of the list. The
// draw layer converts once, on its way out to vertices, because it is the side that already
// has a projection to apply.
//
// NOTHING HERE KNOWS WHAT A PART IS. It lays out `n` cells. The editor decides that cell 7
// is a fuel tank, and `gfx/uidraw.c` decides what that looks like.

#pragma once

#include <stdbool.h>

// A rectangle in panel space. Top-left corner plus size, because that is the form both the
// hit test and the vertex emitter want and it makes an empty rect unambiguous (w or h zero).
typedef struct {
	float x, y, w, h;
} UiRect;

// The palette's geometry. Everything is in panel pixels.
//
// `cols` is NOT in here — it is derived from the width and the cell size by
// `uiPaletteCols`. A stored column count is a second source of truth for something the
// dimensions already decide, and the first time it disagreed with them would be a row of
// cells drawn off the edge of the panel.
typedef struct {
	float x, y, w, h;      // the panel itself
	float cell_w, cell_h;  // one cell
	float gap;             // between cells, and between the cells and the panel edge
} UiPaletteLayout;

// True if `px`,`py` is inside `r`. Half-open on the far edges, so two rectangles that share
// an edge cannot both claim the same pixel.
bool uiRectContains(const UiRect *r, float px, float py);

// How many cells fit across the panel. At least 1 whenever the layout is usable at all, and
// 0 for a degenerate one (non-positive width, cell size or gap that leaves no room) — 0 is
// the signal every other function here uses to mean "there is no layout", rather than each
// of them repeating the same four validity tests.
int uiPaletteCols(const UiPaletteLayout *L);

// How many rows `n` cells occupy, and how tall the scrollable content is in pixels.
int   uiPaletteRows(const UiPaletteLayout *L, int n);
float uiPaletteContentH(const UiPaletteLayout *L, int n);

// The largest scroll offset worth allowing: content height minus panel height, never below
// zero. A list shorter than the panel does not scroll at all, which is why this is clamped
// rather than signed — a negative maximum would let a two-item palette drift off the top.
float uiPaletteScrollMax(const UiPaletteLayout *L, int n);

// `scroll` brought into [0, uiPaletteScrollMax]. Callers pass their raw drag delta through
// this rather than clamping at the call site, so the flick-past-the-end behaviour is defined
// in one place.
float uiPaletteScrollClamp(const UiPaletteLayout *L, int n, float scroll);

// Where cell `i` is, at scroll offset `scroll`. Returns false — and leaves `out` untouched —
// for an index outside 0..n-1 or a degenerate layout.
//
// The rect is NOT clipped to the panel: a cell half-scrolled off the top comes back with a
// negative `y`. Clipping here would lose the information the draw layer needs to draw the
// visible half of it, and the caller that wants "is this on screen" has uiPaletteVisible.
bool uiPaletteItemRect(const UiPaletteLayout *L, int n, int i, float scroll, UiRect *out);

// Which cell is under `px`,`py`, or -1 for the gaps, the panel's margin, anywhere outside
// the panel, and any index past `n`.
//
// The gaps returning -1 rather than the nearest cell is deliberate. A palette that snaps a
// near-miss to a neighbour makes a mis-tap invisible to the player, and on a resistive panel
// mis-taps are common enough that the player needs to be able to tell one from a hit.
int uiPaletteHit(const UiPaletteLayout *L, int n, float scroll, float px, float py);

// The half-open range of cells with any part of themselves inside the panel, at `scroll`.
// Returns how many that is; `*first` is the first index and `*last` is one PAST the last,
// both set to 0 when the answer is none. Either pointer may be NULL.
//
// This is C20's other half — the "palette virtual scrolling" in 7.5. It is a range and not a
// per-item predicate because the point is to never touch the invisible items at all.
int uiPaletteVisible(const UiPaletteLayout *L, int n, float scroll, int *first, int *last);
