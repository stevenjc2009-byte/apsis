// APSIS — P24, wave 7 sweep. sim/uilayout.c's degeneracy guards were audited for the
// "a comparison that is false for NaN just like every other IEEE-754 comparison lets a bad
// value fall through" family, and test_uilayout.c already covers the one uiPaletteCols site
// (a NaN w/h/cell_w/cell_h/gap must return 0 columns, not reach the `(int)floorf` below it).
//
// This file is the second site the same sweep found: uiPaletteScrollClamp. Kept separate from
// test_uilayout.c rather than added to it, per this wave's file-ownership rule — one new file,
// registered with a two-line edit to test_main.c, so a wave working the rest of that file in
// parallel cannot collide with this one.
//
// THE BUG: `if (scroll < 0.0f) return 0.0f;` followed by `return scroll > max ? max : scroll;`.
// Both comparisons are false for a NaN `scroll`, so a NaN used to fall through BOTH and come
// back out unclamped — exactly the shape already fixed in uiPaletteCols, just written as a
// clamp instead of an early-out. uiPaletteScrollClamp's own header says callers hand it "their
// raw drag delta", making it the one function in the module documented to see untrusted input,
// and a NaN escaping it reaches `(int)floorf(...)` casts in uiPaletteVisible and uiPaletteHit
// downstream — UB on ARM, and in uiPaletteHit's case a garbage array index. See the fix's own
// comment in source/sim/uilayout.c for why that downstream risk is closed here and not
// separately in each of those functions, and why it is NOT reachable today (scene/editor.c
// never feeds a raw, unclamped value into `s_scroll`).
//
// The fix: `if (scroll < 0.0f) return 0.0f;` became `if (!(scroll > 0.0f)) return 0.0f;`,
// which rejects NaN alongside every negative value while leaving 0 and every ordinary in-range
// or over-range scroll exactly as before — the three cases test_uilayout.c already asserts
// (-50 -> 0, 1000 -> the max, 30 unchanged) are re-asserted here as the control, so a
// regression that broke the ordinary path would show up in THIS suite even without re-reading
// the other one.

#include <math.h>

#include "../source/sim/uilayout.h"
#include "test.h"

// Same fixture as test_uilayout.c's main layout: x 0, y 40, 320x200, 56 px cells, 8 px gap.
// Thirteen items so uiPaletteScrollMax(&L, N) is a real, nonzero 64.0f and not the degenerate
// "a short list never scrolls" 0.0f every clamp trivially satisfies.
static const UiPaletteLayout L = { 0.0f, 40.0f, 320.0f, 200.0f, 56.0f, 56.0f, 8.0f };
#define N 13

void test_uilayout_nan(void);

void test_uilayout_nan(void)
{
	printf("\n-- uilayout NaN sweep (P24, wave 7) --\n");

	// ---- the control: ordinary clamping still works ------------------------------------
	CHECK_NEAR_F("control: clamp below zero",
	             uiPaletteScrollClamp(&L, N, -50.0f), 0.0f, 0.001f);
	CHECK_NEAR_F("control: clamp past the end",
	             uiPaletteScrollClamp(&L, N, 1000.0f), 64.0f, 0.001f);
	CHECK_NEAR_F("control: clamp leaves the middle alone",
	             uiPaletteScrollClamp(&L, N, 30.0f), 30.0f, 0.001f);
	CHECK_NEAR_F("control: zero scroll stays zero",
	             uiPaletteScrollClamp(&L, N, 0.0f), 0.0f, 0.001f);
	CHECK_NEAR_F("control: scroll exactly at the max stays at the max",
	             uiPaletteScrollClamp(&L, N, 64.0f), 64.0f, 0.001f);

	// ---- the bug: a NaN scroll must not survive the clamp -------------------------------
	{
		const float result = uiPaletteScrollClamp(&L, N, (float)NAN);
		CHECK_TRUE("a NaN scroll does not come back out as NaN", isfinite(result));
		CHECK_NEAR_F("a NaN scroll clamps to zero, not left to sail through",
		             result, 0.0f, 0.001f);
	}

	// A NaN scroll against a list that does not scroll at all (max == 0) — the degenerate
	// case where a clamp bug is easiest to miss because 0 was already the answer either way.
	{
		const float result = uiPaletteScrollClamp(&L, 4, (float)NAN);
		CHECK_TRUE("a NaN scroll on a non-scrolling list is still finite", isfinite(result));
		CHECK_NEAR_F("...and is zero", result, 0.0f, 0.001f);
	}

	// ---- +/-infinity: not the bug, but the natural neighbouring case to confirm ----------
	// `x > 0.0f` and `x > max` are both well-defined for an infinite x, so these were never
	// broken — asserted anyway so a future change to the guard's shape cannot quietly break
	// the infinite case while fixing something else.
	CHECK_NEAR_F("a +infinity scroll clamps to the max",
	             uiPaletteScrollClamp(&L, N, (float)INFINITY), 64.0f, 0.001f);
	CHECK_NEAR_F("a -infinity scroll clamps to zero",
	             uiPaletteScrollClamp(&L, N, -(float)INFINITY), 0.0f, 0.001f);

	// ---- downstream: a clamped-away NaN cannot reach the int casts below it --------------
	// uiPaletteScrollClamp's whole job is to be the one place that sanitises a raw scroll
	// before it reaches uiPaletteItemRect/uiPaletteHit/uiPaletteVisible's own arithmetic —
	// this is the round-trip check that the sanitised value is actually safe to feed them,
	// not just finite in isolation.
	{
		const float safe = uiPaletteScrollClamp(&L, N, (float)NAN);
		UiRect r;
		CHECK_TRUE("a rect built from the sanitised scroll exists",
		           uiPaletteItemRect(&L, N, 0, safe, &r));
		CHECK_TRUE("...and its y is finite, not poisoned by the original NaN",
		           isfinite(r.y));

		int first = -1, last = -1;
		const int visible = uiPaletteVisible(&L, N, safe, &first, &last);
		CHECK_TRUE("uiPaletteVisible on the sanitised scroll reports a sane count",
		           visible >= 0 && visible <= N);
	}
}
