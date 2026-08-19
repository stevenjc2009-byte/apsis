// APSIS — Phase 4.3. The terrain contact window (C17).
//
// At Phase 4.3 the craft sits still on the pad, so nothing on the device ever asks this
// module for a second window. That is exactly why it is tested here: the rebuild path
// cannot be exercised in the emulator until 4.4 gives the rocket thrust, and by then a
// wrong window is a rocket falling through the floor halfway through a launch rather than
// a red line before it ever flies.
//
// The winding assertion is the one that would otherwise cost a day. Box2D takes an edge's
// normal from its direction, so a window whose points run the wrong way is a floor that
// pushes DOWN — and it looks, on screen, exactly like the ground not being solid.

#include <math.h>
#include <stdio.h>

#include "sim/groundwin.h"
#include "test.h"

#define R    318550.0
#define SEED 0x5f3759dfU

static Terrain     s_t;
static PhysFrame   s_f;
static GroundWindow s_w;

void test_groundwin(void);

void test_groundwin(void)
{
	printf("\n-- terrain contact window, C17 (4.3) --\n");

	// The same planet scene/world.c builds, so the numbers here are the numbers the device
	// will see rather than a smooth sphere that hides every relief problem.
	terrainInit(&s_t, R, SEED);

	const double pad = 0.0;
	physFrameSet(&s_f, pad, terrainRadiusAt(&s_t, pad));

	// ---- a refusal is a refusal, never a quiet clamp ---------------------------------
	CHECK_EQ_INT("one point is not a polyline", groundWinBuild(&s_w, &s_t, &s_f, pad, 30.0f, 1), 0);
	CHECK_EQ_INT("a refused window reports no points", s_w.count, 0);
	CHECK_EQ_INT("more points than the chain can hold is refused",
	             groundWinBuild(&s_w, &s_t, &s_f, pad, 30.0f, GROUNDWIN_MAX + 1), 0);
	CHECK_EQ_INT("a zero-width window is refused",
	             groundWinBuild(&s_w, &s_t, &s_f, pad, 0.0f, 16), 0);
	CHECK_TRUE("a refused window covers nothing", !groundWinCovers(&s_w, 0.0f, 1.0f));
	CHECK_EQ_INT("the largest window the chain can hold is accepted",
	             groundWinBuild(&s_w, &s_t, &s_f, pad, 30.0f, GROUNDWIN_MAX), GROUNDWIN_MAX);

	// ---- the real one ----------------------------------------------------------------
	const int n = groundWinBuild(&s_w, &s_t, &s_f, pad, 28.0f, 48);
	CHECK_EQ_INT("48 points requested, 48 written", n, 48);

	// THE winding assertion. Physics x must run strictly downhill across the array or the
	// ground pushes the wrong way.
	{
		int descending = 0;
		for (int i = 1; i < n; i++)
			if (s_w.xy[i * 2] < s_w.xy[(i - 1) * 2])
				descending++;
		CHECK_EQ_INT("every step runs in DECREASING physics x", descending, n - 1);
		CHECK_TRUE("hi_x is the first point", s_w.hi_x == s_w.xy[0]);
		CHECK_TRUE("lo_x is the last point", s_w.lo_x == s_w.xy[(n - 1) * 2]);
		CHECK_TRUE("the window straddles the frame origin", s_w.lo_x < 0.0f && s_w.hi_x > 0.0f);
	}

	// The span is what was asked for, to within the flat-arc approximation the header
	// admits to. 56 m of window at 318 km of radius: a metre of tolerance is generous and
	// still catches a factor-of-two or a half-width/full-width mix-up.
	CHECK_NEAR_F("the window spans twice the half-width", s_w.hi_x - s_w.lo_x, 56.0f, 1.0f);

	// ---- every point is ON the terrain, not near it -----------------------------------
	// Converted back to the planet frame and compared against terrainRadiusAt at that
	// point's own longitude. This is the assertion that the frame conversion did not
	// quietly move the ground, and it is checked at the millimetre.
	{
		int on = 0;
		double worst = 0.0;
		for (int i = 0; i < n; i++) {
			const wvec2  p  = physFrameToWorld(&s_f, v2(s_w.xy[i * 2], s_w.xy[i * 2 + 1]));
			const double th = atan2(p.y, p.x);
			const double d  = fabs(wvLen(p) - terrainRadiusAt(&s_t, th));
			if (d > worst)
				worst = d;
			if (d < 0.01)
				on++;
		}
		if (on != n)
			printf("      worst radial error %.4f m over %d points\n", worst, n);
		CHECK_EQ_INT("every window point sits on the terrain surface", on, n);
	}

	// The frame was planted on the surface at the pad longitude, so the middle of the
	// window is by construction at physics y = 0. A window that came back 30 m up would
	// leave the rocket hovering, and it would look completely normal.
	CHECK_NEAR_F("the centre of the window is at the frame's own ground level",
	             s_w.xy[(n / 2) * 2 + 1], 0.0f, 1.0f);

	// ---- coverage, which is what decides when to rebuild -------------------------------
	{
		const float margin = 5.0f;
		CHECK_TRUE("a craft at the centre is covered", groundWinCovers(&s_w, 0.0f, margin));
		CHECK_TRUE("a craft 20 m along is still covered", groundWinCovers(&s_w, 20.0f, margin));
		CHECK_TRUE("a craft 20 m the other way is still covered",
		           groundWinCovers(&s_w, -20.0f, margin));
		CHECK_TRUE("a craft whose NOSE is past the edge is not covered",
		           !groundWinCovers(&s_w, s_w.hi_x - 1.0f, margin));
		CHECK_TRUE("a craft past the far edge is not covered",
		           !groundWinCovers(&s_w, s_w.lo_x + 1.0f, margin));
		CHECK_TRUE("a craft well outside is not covered", !groundWinCovers(&s_w, 500.0f, margin));

		// The margin has to actually do something, or "cover the whole rocket" is a comment
		// rather than a behaviour.
		CHECK_TRUE("the same position with no margin IS covered",
		           groundWinCovers(&s_w, s_w.hi_x - 1.0f, 0.0f));
	}

	// ---- rebuilt around a new centre, the way 4.4 will use it --------------------------
	// A craft that has flown 100 m gets a window centred where it now is, and that window
	// must cover it.
	{
		const double moved = physFrameLongitudeAt(&s_f, -100.0f, R);
		CHECK_TRUE("flying to negative x means a HIGHER longitude", moved > pad);

		const int m = groundWinBuild(&s_w, &s_t, &s_f, moved, 28.0f, 48);
		CHECK_EQ_INT("the rebuilt window is the same size", m, 48);
		CHECK_TRUE("the rebuilt window is centred on the craft, not the pad",
		           groundWinCovers(&s_w, -100.0f, 5.0f));
		CHECK_TRUE("and no longer covers the pad it came from",
		           !groundWinCovers(&s_w, 0.0f, 5.0f));

		int descending = 0;
		for (int i = 1; i < m; i++)
			if (s_w.xy[i * 2] < s_w.xy[(i - 1) * 2])
				descending++;
		CHECK_EQ_INT("the rebuilt window winds the same way", descending, m - 1);
	}
}
