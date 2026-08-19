// APSIS — tests for sim/mapview (Phase 6.3): C2's LOD collapse, C3's sub-pixel reject,
// C13's body dots, and the two visibility predicates the map layer culls with.
//
// The hard cases are deliberately at the top of each block, because the easy ones pass
// under a wrong implementation too. Specifically:
//
//   - a ring that ENCLOSES the whole screen must be rejected, and a disc in the same
//     position must be kept. Any implementation that treats both as "circle vs rectangle"
//     gets one of those two wrong, and the one it gets wrong is the SOI ring of the planet
//     you are standing on — i.e. the case that happens every single frame at surface zoom.
//   - a pinned object below the reject threshold must come back as a DOT, not as NONE. The
//     obvious `if (size < reject) return MAP_LOD_NONE;` reads correctly and makes the craft
//     disappear the moment the player zooms out to look at their orbit.

#include "test.h"

#include "sim/mapview.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Thresholds used throughout. Descending, as MapLodPolicy requires.
static const MapLodPolicy POL = { 12.0, 3.0, 1.0 };

void test_mapview(void)
{
	printf("\n-- mapview: projected size --\n");

	CHECK_NEAR_D("20 m at 0.25 m/px is 80 px", mapProjectedPx(20.0, 0.25), 80.0, 1e-9);
	CHECK_NEAR_D("20 m at 12000 m/px is 0.00167 px",
	             mapProjectedPx(20.0, 12000.0), 20.0 / 12000.0, 1e-12);
	CHECK_NEAR_D("637100 m planet at 12000 m/px is 53.1 px",
	             mapProjectedPx(2.0 * 318550.0, 12000.0), 2.0 * 318550.0 / 12000.0, 1e-9);

	// A zoom of zero would divide to infinity, and every caller's next move is a
	// comparison — an infinity silently means "draw it in full", which is the worst
	// possible failure mode for a cull.
	CHECK_NEAR_D("a zero zoom projects to 0, not infinity", mapProjectedPx(20.0, 0.0), 0.0, 0.0);
	CHECK_NEAR_D("a negative zoom projects to 0", mapProjectedPx(20.0, -1.0), 0.0, 0.0);
	CHECK_NEAR_D("a NaN size projects to 0", mapProjectedPx(NAN, 1.0), 0.0, 0.0);

	printf("\n-- mapview: the LOD ladder (C2) --\n");

	CHECK_EQ_INT("80 px is drawn in full",           mapLod(80.0, &POL, true),  MAP_LOD_FULL);
	CHECK_EQ_INT("exactly at quad_px is still full", mapLod(12.0, &POL, true),  MAP_LOD_FULL);
	CHECK_EQ_INT("just under quad_px collapses to one quad",
	             mapLod(11.999, &POL, true), MAP_LOD_QUAD);
	CHECK_EQ_INT("exactly at dot_px is still a quad", mapLod(3.0, &POL, true),  MAP_LOD_QUAD);
	CHECK_EQ_INT("just under dot_px collapses to a dot",
	             mapLod(2.999, &POL, true), MAP_LOD_DOT);
	CHECK_EQ_INT("exactly at reject_px is still a dot", mapLod(1.0, &POL, true), MAP_LOD_DOT);

	// The tiers must be monotone in size: zooming out can never promote something to a
	// MORE detailed tier. Checked across the whole range rather than at the boundaries,
	// because a swapped pair of thresholds passes every individual boundary test above.
	{
		MapLod worst = MAP_LOD_FULL;
		int monotone = 1;
		for (int i = 200; i >= 0; i--) {
			const MapLod l = mapLod((double)i * 0.1, &POL, true);
			if (l < worst) monotone = 0;
			worst = l;
		}
		CHECK_TRUE("the ladder never runs backwards as size falls", monotone);
	}

	printf("\n-- mapview: the sub-pixel reject (C3) --\n");

	CHECK_EQ_INT("unpinned and under a pixel: not drawn at all",
	             mapLod(0.5, &POL, false), MAP_LOD_NONE);
	CHECK_EQ_INT("PINNED and under a pixel: promoted to a fixed-size dot",
	             mapLod(0.5, &POL, true), MAP_LOD_DOT);
	CHECK_EQ_INT("pinned at map zoom (0.0017 px) is still a dot",
	             mapLod(mapProjectedPx(20.0, 12000.0), &POL, true), MAP_LOD_DOT);
	CHECK_EQ_INT("unpinned debris at map zoom disappears",
	             mapLod(mapProjectedPx(20.0, 12000.0), &POL, false), MAP_LOD_NONE);
	CHECK_EQ_INT("a NaN size is treated as too small, not as full detail",
	             mapLod(NAN, &POL, false), MAP_LOD_NONE);
	CHECK_EQ_INT("a NaN size on a pinned object still yields a dot",
	             mapLod(NAN, &POL, true), MAP_LOD_DOT);
	CHECK_EQ_INT("no policy means draw it — a missing policy must not silently cull",
	             mapLod(80.0, NULL, false), MAP_LOD_FULL);

	printf("\n-- mapview: disc visibility --\n");

	const float W = 400.0f, H = 240.0f;

	CHECK_TRUE("a disc in the middle of the screen is visible",
	           mapDiscVisible(v2(200.0f, 120.0f), 10.0f, W, H));
	CHECK_TRUE("a disc whose edge just reaches the left border is visible",
	           mapDiscVisible(v2(-9.0f, 120.0f), 10.0f, W, H));
	CHECK_TRUE("a disc that ENCLOSES the whole screen is visible",
	           mapDiscVisible(v2(200.0f, 120.0f), 5000.0f, W, H));
	CHECK_TRUE("a disc past the right border by more than its radius is not",
	           !mapDiscVisible(v2(420.0f, 120.0f), 10.0f, W, H));
	// The corner case in the literal sense: a disc off the corner diagonally whose radius
	// clears each axis separately but not the diagonal. An axis-by-axis test keeps it.
	CHECK_TRUE("a disc off the corner whose radius clears each axis but not the diagonal is not visible",
	           !mapDiscVisible(v2(-9.0f, -9.0f), 12.0f, W, H));
	CHECK_TRUE("a zero-radius disc inside the screen is visible",
	           mapDiscVisible(v2(200.0f, 120.0f), 0.0f, W, H));
	CHECK_TRUE("a negative radius is not visible",
	           !mapDiscVisible(v2(200.0f, 120.0f), -1.0f, W, H));

	printf("\n-- mapview: ring visibility (the SOI cull) --\n");

	CHECK_TRUE("a ring passing across the screen is visible",
	           mapRingVisible(v2(200.0f, 120.0f), 100.0f, 1.0f, W, H));
	// THE case this predicate exists for. The primary's SOI at surface zoom is a circle
	// hundreds of screens across, centred on the planet, with no fragment anywhere in view.
	CHECK_TRUE("a ring enclosing the entire screen is NOT visible",
	           !mapRingVisible(v2(200.0f, 120.0f), 5000.0f, 1.0f, W, H));
	CHECK_TRUE("...but a DISC in exactly that position IS — the two are different questions",
	           mapDiscVisible(v2(200.0f, 120.0f), 5000.0f, W, H));
	CHECK_TRUE("a ring entirely off to one side is not visible",
	           !mapRingVisible(v2(2000.0f, 120.0f), 100.0f, 1.0f, W, H));
	// The enclosing ring becomes visible again once it is thick enough to reach back.
	CHECK_TRUE("an enclosing ring wide enough to reach the corner IS visible",
	           mapRingVisible(v2(200.0f, 120.0f), 5000.0f, 4800.0f, W, H));
	// Centred on the screen's own corner, so the farthest point of the rectangle is the
	// OPPOSITE corner, 466.05 px away. A ring just short of that still cuts the rectangle;
	// a ring just past it has swallowed the whole screen and has nothing to draw.
	//
	// The first version of this pair asserted the opposite and was WRONG, not the code:
	// "just inside the corner" is still ON the screen when the centre is a corner. The
	// enclosure test is against the FARTHEST point, not the nearest.
	CHECK_TRUE("a ring just short of the far corner is visible",
	           mapRingVisible(v2(0.0f, 0.0f), 466.0f, 1.0f, W, H));
	CHECK_TRUE("a ring just past the far corner has enclosed the screen and is not",
	           !mapRingVisible(v2(0.0f, 0.0f), 470.0f, 1.0f, W, H));

	printf("\n-- mapview: ring tessellation --\n");

	CHECK_EQ_INT("a tiny ring uses the minimum segment count",
	             mapRingSegments(2.0, 0.5), MAP_RING_MIN_SEG);
	CHECK_EQ_INT("a screen-sized ring uses more than the minimum",
	             mapRingSegments(200.0, 0.5) > MAP_RING_MIN_SEG, 1);
	CHECK_EQ_INT("an enormous ring is capped, not unbounded",
	             mapRingSegments(1.0e9, 0.5), MAP_RING_MAX_SEG);
	CHECK_EQ_INT("a degenerate radius falls back to the minimum",
	             mapRingSegments(0.0, 0.5), MAP_RING_MIN_SEG);
	CHECK_EQ_INT("a degenerate tolerance falls back to the minimum",
	             mapRingSegments(100.0, 0.0), MAP_RING_MIN_SEG);
	{
		// Monotone in radius: a bigger ring never needs fewer segments for the same sag.
		int monotone = 1, prev = 0;
		for (double r = 1.0; r < 4000.0; r *= 1.3) {
			const int n = mapRingSegments(r, 0.5);
			if (n < prev) monotone = 0;
			prev = n;
		}
		CHECK_TRUE("segment count never falls as the ring grows", monotone);
	}
	{
		// And the sag it promises is actually delivered, which is the only thing the
		// caller cares about. Checked at a radius where the count is neither clamp.
		const double r = 300.0, tol = 0.5;
		const int    n = mapRingSegments(r, tol);
		const double sag = r * (1.0 - cos(M_PI / (double)n));
		CHECK_TRUE("the chosen segment count really holds the sag under tolerance",
		           n > MAP_RING_MIN_SEG && n < MAP_RING_MAX_SEG && sag <= tol);
	}

	printf("\n-- mapview: the whole point, in numbers --\n");
	{
		// A 200-part station and a 6-part rocket at map zoom must cost the same, and that
		// cost must be one dot. This is C2's claim stated as a test rather than as prose.
		const double station_m = 60.0, rocket_m = 20.0, mpp = 12000.0;
		CHECK_EQ_INT("a 200-part station at map zoom is one dot",
		             mapLod(mapProjectedPx(station_m, mpp), &POL, true), MAP_LOD_DOT);
		CHECK_EQ_INT("a 6-part rocket at map zoom is the same one dot",
		             mapLod(mapProjectedPx(rocket_m, mpp), &POL, true), MAP_LOD_DOT);
		// And at launch zoom both are drawn in full, so the collapse is a function of the
		// camera and not a permanent downgrade.
		CHECK_EQ_INT("the same station at launch zoom is drawn in full",
		             mapLod(mapProjectedPx(station_m, 0.25), &POL, true), MAP_LOD_FULL);
	}
}
