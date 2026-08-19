// Phase 7.1a — the palette's geometry.
//
// The test that matters here is the ROUND TRIP: for every cell, at several scroll offsets,
// take the rect the draw pass would emit and hand its corners and its centre back to the hit
// test. If they do not come back as the same index, the player taps one part and gets
// another — and that is the failure mode this module exists to make impossible, so it is
// asserted exhaustively rather than at a couple of sample points.
//
// The layout used throughout is the real one: the 3DS bottom screen is 320x240, the palette
// takes the lower 200 rows of it (the top 40 being the editor's tool strip), cells are 56x56
// and the gap is 8. That gives 4 columns, which is worth knowing is a DERIVED number — the
// first test asserts it, so a later change to the cell size that quietly drops the palette to
// 3 columns shows up here rather than on the handheld.

#include "../source/sim/uilayout.h"
#include "test.h"

// The panel: x 0, y 40, 320 wide, 200 tall. Cells 56, gap 8 → cols = floor((320-8)/64) = 4.
static const UiPaletteLayout L = { 0.0f, 40.0f, 320.0f, 200.0f, 56.0f, 56.0f, 8.0f };

#define N 13   // 13 parts: three full rows of four plus a ragged one, so the last-row
               // arithmetic is exercised rather than assumed.

void test_uilayout(void);

void test_uilayout(void)
{
	printf("\n-- uilayout (7.1a) --\n");

	// ---- geometry -----------------------------------------------------------------
	CHECK_EQ_INT("uilayout: 4 columns fit the bottom screen", uiPaletteCols(&L), 4);

	CHECK_EQ_INT("uilayout: no items, no rows",     uiPaletteRows(&L, 0),  0);
	CHECK_EQ_INT("uilayout: 1 item is one row",     uiPaletteRows(&L, 1),  1);
	CHECK_EQ_INT("uilayout: 4 items are one row",   uiPaletteRows(&L, 4),  1);
	CHECK_EQ_INT("uilayout: 5 items are two rows",  uiPaletteRows(&L, 5),  2);
	CHECK_EQ_INT("uilayout: 13 items are four rows", uiPaletteRows(&L, N), 4);

	// 8 margin + 4 rows * (56 + 8). The trailing gap on the last row is the bottom
	// margin, which is why this is 264 and not 256.
	CHECK_NEAR_F("uilayout: content height", uiPaletteContentH(&L, N), 264.0f, 0.001f);
	CHECK_NEAR_F("uilayout: empty content height", uiPaletteContentH(&L, 0), 0.0f, 0.001f);

	CHECK_NEAR_F("uilayout: scroll max", uiPaletteScrollMax(&L, N), 64.0f, 0.001f);
	CHECK_NEAR_F("uilayout: a short list does not scroll",
	             uiPaletteScrollMax(&L, 4), 0.0f, 0.001f);

	CHECK_NEAR_F("uilayout: clamp below zero",  uiPaletteScrollClamp(&L, N, -50.0f), 0.0f, 0.001f);
	CHECK_NEAR_F("uilayout: clamp past the end", uiPaletteScrollClamp(&L, N, 1000.0f), 64.0f, 0.001f);
	CHECK_NEAR_F("uilayout: clamp leaves the middle alone",
	             uiPaletteScrollClamp(&L, N, 30.0f), 30.0f, 0.001f);

	// ---- cell rects ---------------------------------------------------------------
	{
		UiRect r;
		CHECK_TRUE("uilayout: cell 0 has a rect", uiPaletteItemRect(&L, N, 0, 0.0f, &r));
		CHECK_NEAR_F("uilayout: cell 0 x", r.x, 8.0f, 0.001f);
		CHECK_NEAR_F("uilayout: cell 0 y", r.y, 48.0f, 0.001f);
		CHECK_NEAR_F("uilayout: cell 0 w", r.w, 56.0f, 0.001f);
		CHECK_NEAR_F("uilayout: cell 0 h", r.h, 56.0f, 0.001f);

		// Cell 5 is column 1, row 1 — one pitch right and one pitch down.
		CHECK_TRUE("uilayout: cell 5 has a rect", uiPaletteItemRect(&L, N, 5, 0.0f, &r));
		CHECK_NEAR_F("uilayout: cell 5 x", r.x, 72.0f, 0.001f);
		CHECK_NEAR_F("uilayout: cell 5 y", r.y, 112.0f, 0.001f);

		// Scrolling moves cells up and does NOT clip them: a cell that has gone off the
		// top comes back with a smaller y, because the draw layer needs to know where its
		// visible half is.
		CHECK_TRUE("uilayout: cell 0 at scroll 30", uiPaletteItemRect(&L, N, 0, 30.0f, &r));
		CHECK_NEAR_F("uilayout: scroll moves cell 0 up", r.y, 18.0f, 0.001f);

		// Out of range leaves `out` alone, which is what lets a caller keep a previous
		// rect across a failed call instead of getting garbage.
		r.x = -999.0f;
		CHECK_TRUE("uilayout: index past the end has no rect",
		           !uiPaletteItemRect(&L, N, N, 0.0f, &r));
		CHECK_TRUE("uilayout: negative index has no rect",
		           !uiPaletteItemRect(&L, N, -1, 0.0f, &r));
		CHECK_NEAR_F("uilayout: a failed rect call does not write out", r.x, -999.0f, 0.001f);
	}

	// ---- THE ROUND TRIP ------------------------------------------------------------
	// Every cell, at three scrolls, probed at its centre and at both diagonal corners.
	// The far corner is nudged inside because the rect is half-open there — 8+56 belongs
	// to the gap, not to the cell, and that boundary is exactly where an off-by-one would
	// live.
	{
		static const float scrolls[3] = { 0.0f, 17.0f, 64.0f };
		int mismatches = 0;
		int probed     = 0;
		for (int s = 0; s < 3; s++) {
			for (int i = 0; i < N; i++) {
				UiRect r;
				if (!uiPaletteItemRect(&L, N, i, scrolls[s], &r)) { mismatches++; continue; }

				const float cx = r.x + r.w * 0.5f;
				const float cy = r.y + r.h * 0.5f;
				const float px[3] = { cx, r.x,  r.x + r.w - 0.5f };
				const float py[3] = { cy, r.y,  r.y + r.h - 0.5f };

				for (int p = 0; p < 3; p++) {
					// Only probe points that are actually on the panel — a cell
					// scrolled half off the top has corners above it, and the hit
					// test is right to refuse those.
					const UiRect panel = { L.x, L.y, L.w, L.h };
					if (!uiRectContains(&panel, px[p], py[p])) continue;
					probed++;
					if (uiPaletteHit(&L, N, scrolls[s], px[p], py[p]) != i) mismatches++;
				}
			}
		}
		CHECK_TRUE("uilayout: round trip probed a meaningful number of points", probed > 80);
		CHECK_EQ_INT("uilayout: hit test is the exact inverse of the rect", mismatches, 0);
	}

	// ---- misses --------------------------------------------------------------------
	// The gap between column 0 and column 1: x 64..71 inclusive.
	CHECK_EQ_INT("uilayout: the gap between columns is a miss",
	             uiPaletteHit(&L, N, 0.0f, 66.0f, 60.0f), -1);
	// The gap between row 0 and row 1: y 104..111.
	CHECK_EQ_INT("uilayout: the gap between rows is a miss",
	             uiPaletteHit(&L, N, 0.0f, 20.0f, 108.0f), -1);
	// The panel's own margin.
	CHECK_EQ_INT("uilayout: the left margin is a miss",
	             uiPaletteHit(&L, N, 0.0f, 3.0f, 60.0f), -1);
	// Above the panel — the tool strip, which belongs to somebody else.
	CHECK_EQ_INT("uilayout: above the panel is a miss",
	             uiPaletteHit(&L, N, 0.0f, 20.0f, 10.0f), -1);
	// Right off the screen.
	CHECK_EQ_INT("uilayout: outside the panel is a miss",
	             uiPaletteHit(&L, N, 0.0f, 400.0f, 100.0f), -1);
	// Below the panel. This is the one the panel-rect test in uiPaletteHit exists for:
	// without it the arithmetic divides down to a real row and selects a hidden part.
	CHECK_EQ_INT("uilayout: below the panel is a miss",
	             uiPaletteHit(&L, N, 0.0f, 20.0f, 300.0f), -1);
	// A cell position that exists in the grid but not in the list: with 5 items, the
	// centre of what would be cell 6.
	{
		UiRect r;
		uiPaletteItemRect(&L, N, 6, 0.0f, &r);
		CHECK_EQ_INT("uilayout: past the end of a short list is a miss",
		             uiPaletteHit(&L, 5, 0.0f, r.x + 4.0f, r.y + 4.0f), -1);
	}
	CHECK_EQ_INT("uilayout: an empty palette is all misses",
	             uiPaletteHit(&L, 0, 0.0f, 20.0f, 60.0f), -1);

	// ---- visible range (the hook 7.5 needs) -----------------------------------------
	{
		int first = -1, last = -1;

		// At the top: rows 0..2 are on screen, row 3 starts exactly at the panel's
		// bottom edge (local y 200 of 200) and is therefore not.
		CHECK_EQ_INT("uilayout: 12 cells visible at the top",
		             uiPaletteVisible(&L, N, 0.0f, &first, &last), 12);
		CHECK_EQ_INT("uilayout: visible range starts at 0", first, 0);
		CHECK_EQ_INT("uilayout: visible range ends past 11", last, 12);

		// Scrolled to the end: row 0's bottom is exactly at the top edge, so it is out,
		// and the ragged last row is in — 9 cells, clamped by n rather than by the grid.
		CHECK_EQ_INT("uilayout: 9 cells visible at the end",
		             uiPaletteVisible(&L, N, 64.0f, &first, &last), 9);
		CHECK_EQ_INT("uilayout: visible range starts at 4 when scrolled", first, 4);
		CHECK_EQ_INT("uilayout: visible range is clamped to the item count", last, N);

		// A list that fits shows all of itself and nothing more.
		CHECK_EQ_INT("uilayout: a short list is entirely visible",
		             uiPaletteVisible(&L, 3, 0.0f, &first, &last), 3);
		CHECK_EQ_INT("uilayout: a short list ends at its count", last, 3);

		CHECK_EQ_INT("uilayout: an empty palette shows nothing",
		             uiPaletteVisible(&L, 0, 0.0f, &first, &last), 0);
		CHECK_EQ_INT("uilayout: an empty palette reports first 0", first, 0);
		CHECK_EQ_INT("uilayout: an empty palette reports last 0",  last,  0);

		// NULL outputs are allowed — a caller that only wants the count should not have
		// to invent two variables to throw away.
		CHECK_EQ_INT("uilayout: visible count without outputs",
		             uiPaletteVisible(&L, N, 0.0f, NULL, NULL), 12);

		// Scrolled past everything (which the clamp prevents, but the module must not
		// depend on the caller having clamped).
		CHECK_EQ_INT("uilayout: scrolled past the end shows nothing",
		             uiPaletteVisible(&L, N, 10000.0f, &first, &last), 0);
	}

	// ---- degenerate layouts ---------------------------------------------------------
	{
		const UiPaletteLayout zero  = { 0.0f, 0.0f, 0.0f, 200.0f, 56.0f, 56.0f, 8.0f };
		const UiPaletteLayout tiny  = { 0.0f, 0.0f, 20.0f, 200.0f, 56.0f, 56.0f, 8.0f };
		const UiPaletteLayout nocel = { 0.0f, 0.0f, 320.0f, 200.0f, 0.0f, 56.0f, 8.0f };
		UiRect r;

		CHECK_EQ_INT("uilayout: zero-width panel has no columns", uiPaletteCols(&zero), 0);
		CHECK_EQ_INT("uilayout: a panel narrower than a cell has no columns",
		             uiPaletteCols(&tiny), 0);
		CHECK_EQ_INT("uilayout: a zero-width cell has no columns", uiPaletteCols(&nocel), 0);
		CHECK_EQ_INT("uilayout: a NULL layout has no columns", uiPaletteCols(NULL), 0);

		CHECK_TRUE("uilayout: a degenerate layout has no rects",
		           !uiPaletteItemRect(&zero, N, 0, 0.0f, &r));
		CHECK_EQ_INT("uilayout: a degenerate layout is all misses",
		             uiPaletteHit(&zero, N, 0.0f, 5.0f, 5.0f), -1);
		CHECK_EQ_INT("uilayout: a degenerate layout shows nothing",
		             uiPaletteVisible(&zero, N, 0.0f, NULL, NULL), 0);
		CHECK_NEAR_F("uilayout: a degenerate layout does not scroll",
		             uiPaletteScrollMax(&zero, N), 0.0f, 0.001f);
	}

	// ---- 7.5: the EDITOR's real palette, and what virtual scrolling does to it -------
	//
	// Everything above uses a 56 px cell on a 200 px panel, which was the layout when 7.1
	// wrote it. scene/editor.c does not: 7.2 cut the palette down to a DRAWER — one row of
	// 66 px cells in an 82 px panel at y 24 — so the numbers that actually ship are these,
	// and they are pinned here because 7.5's claim ("only visible palette entries generate
	// geometry") is a claim about THAT layout and not about a test fixture.
	//
	// The two facts this section exists to state plainly:
	//
	//   * With the part table at its current four entries the drawer does not scroll at all
	//     — scrollMax is exactly 0 — so every cell is visible and the cull removes nothing.
	//     That is why the device measurement for 7.5 is a C20 measurement and not a virtual
	//     scrolling one: there is nothing off screen to leave undrawn.
	//   * Add a fifth part and it changes in the same instant. Five cells is two rows, the
	//     second row starts exactly at the panel's bottom edge, and the fifth cell stops
	//     being drawn — without one line of scene/editor.c changing, because the draw loop
	//     already runs over uiPaletteVisible's range rather than over 0..count.
	{
		// x 0, y PAL_HEADER_H, 320 wide, PAL_PANEL_H tall; PAL_CELL 66, PAL_GAP 8.
		const UiPaletteLayout E = { 0.0f, 24.0f, 320.0f, 82.0f, 66.0f, 66.0f, 8.0f };
		int first = -1, last = -1;
		UiRect r;

		CHECK_EQ_INT("uilayout/editor: the drawer is 4 columns", uiPaletteCols(&E), 4);
		CHECK_EQ_INT("uilayout/editor: 4 parts are one row", uiPaletteRows(&E, 4), 1);

		// The cell centres every device run since 7.2 has tapped: x 41, 115, 189, 263 at
		// y 65. Written out rather than derived, because a harness step is a literal and a
		// layout change that moved these would otherwise be found by a screenshot.
		for (int i = 0; i < 4; i++) {
			CHECK_TRUE("uilayout/editor: cell rect exists",
			           uiPaletteItemRect(&E, 4, i, 0.0f, &r));
			CHECK_NEAR_F("uilayout/editor: cell centre x",
			             r.x + r.w * 0.5f, 41.0f + (float)i * 74.0f, 0.001f);
			CHECK_NEAR_F("uilayout/editor: cell centre y",
			             r.y + r.h * 0.5f, 65.0f, 0.001f);
		}

		// Four parts fit exactly: content height equals the panel, so there is no scroll.
		CHECK_NEAR_F("uilayout/editor: 4 parts fill the drawer exactly",
		             uiPaletteContentH(&E, 4), 82.0f, 0.001f);
		CHECK_NEAR_F("uilayout/editor: 4 parts do not scroll",
		             uiPaletteScrollMax(&E, 4), 0.0f, 0.001f);
		CHECK_EQ_INT("uilayout/editor: all 4 parts are visible",
		             uiPaletteVisible(&E, 4, 0.0f, &first, &last), 4);
		CHECK_EQ_INT("uilayout/editor: the visible range covers the whole table", last, 4);

		// A fifth part is where the cull starts paying.
		CHECK_EQ_INT("uilayout/editor: 5 parts are two rows", uiPaletteRows(&E, 5), 2);
		CHECK_NEAR_F("uilayout/editor: 5 parts overflow the drawer by one pitch",
		             uiPaletteScrollMax(&E, 5), 74.0f, 0.001f);
		CHECK_EQ_INT("uilayout/editor: the fifth part is culled at the top",
		             uiPaletteVisible(&E, 5, 0.0f, &first, &last), 4);
		CHECK_EQ_INT("uilayout/editor: culled means the range stops at 4", last, 4);

		// Scrolled to the end, the first four are the ones that cost nothing.
		CHECK_EQ_INT("uilayout/editor: scrolled to the end, one cell is visible",
		             uiPaletteVisible(&E, 5, 74.0f, &first, &last), 1);
		CHECK_EQ_INT("uilayout/editor: and it is the fifth", first, 4);
		CHECK_EQ_INT("uilayout/editor: and nothing past it", last, 5);
	}

	// ---- the red check ---------------------------------------------------------------
	// A round-trip test that could not fail would prove nothing, so this asserts that the
	// hit test really does distinguish neighbours: the centre of cell 0 and the centre of
	// cell 1 must not come back as the same index. If the arithmetic ever collapsed to
	// "always 0" every assertion above would still pass, and this one would not.
	{
		UiRect a, b;
		uiPaletteItemRect(&L, N, 0, 0.0f, &a);
		uiPaletteItemRect(&L, N, 1, 0.0f, &b);
		const int ha = uiPaletteHit(&L, N, 0.0f, a.x + 4.0f, a.y + 4.0f);
		const int hb = uiPaletteHit(&L, N, 0.0f, b.x + 4.0f, b.y + 4.0f);
		CHECK_EQ_INT("uilayout: cell 0 is cell 0", ha, 0);
		CHECK_EQ_INT("uilayout: cell 1 is not cell 0", hb, 1);
	}
}
