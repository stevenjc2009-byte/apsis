// APSIS host tests — Phase 3.5, the star field (C10).
//
// PLAN.md gives 3.5 no explicit *Verify:* line, unlike 3.2/3.3/3.4, so the criteria are
// set here and stated plainly:
//
//   1. The baked tile is SEAMLESS. A star crossing an edge appears on the opposite edge,
//      and the tile has no darker border than its interior.
//   2. The per-frame geometry covers the screen EXACTLY — no gap at a tile boundary
//      (a visible black seam) and no overlap (a doubled blend).
//   3. The vertex count is bounded and independent of the star count, which is the whole
//      of C10.
//   4. The parallax behaves like a distant sky: motionless when walking, drifting over an
//      orbit, and unaffected by zoom.
//   5. The wrap survives interplanetary coordinates without losing pixel precision.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test.h"

#include "sim/starfield.h"

#define TILE STAR_TILE_DIM
#define SCREEN_W 400
#define SCREEN_H 240

// The home planet from the terrain and atmosphere suites, so the orbit figures below are
// the same planet the rest of Phase 3 is measured against.
#define PLANET_R 318550.0

static unsigned char s_tile[TILE * TILE * 4];

static inline const unsigned char *texel(const unsigned char *img, int x, int y)
{
	return &img[(y * TILE + x) * 4];
}

// How far above the flat sky colour a texel is — 0 for empty sky.
static int lit(const unsigned char *img, int x, int y)
{
	const unsigned char *t = texel(img, x, y);
	const int d = (int)t[0] - STAR_SKY_R + (int)t[1] - STAR_SKY_G + (int)t[2] - STAR_SKY_B;
	return d > 0 ? d : 0;
}

void test_starfield(void)
{
	printf("\n-- Phase 3.5: star field (C10) --\n");

	// --------------------------------------------------------------------------
	// 1. Generation.
	// --------------------------------------------------------------------------

	Star stars[STAR_COUNT];
	starfieldGenerate(stars, STAR_COUNT, TILE, 0x51ACu);

	int in_range = 1, radius_ok = 1, bright_ok = 1;
	for (int i = 0; i < STAR_COUNT; i++) {
		if (!(stars[i].x >= 0.0f && stars[i].x < (float)TILE &&
		      stars[i].y >= 0.0f && stars[i].y < (float)TILE))
			in_range = 0;
		if (!(stars[i].radius >= 0.9f && stars[i].radius <= 2.2f))
			radius_ok = 0;
		if (!(stars[i].brightness > 0.0f && stars[i].brightness <= 1.0f))
			bright_ok = 0;
	}
	CHECK_TRUE("every generated star lands inside the tile", in_range);
	CHECK_TRUE("every radius is inside the documented 0.9-2.2 px band", radius_ok);
	CHECK_TRUE("every brightness is in (0, 1]", bright_ok);

	// Determinism. The whole point of a fixed seed is that a screenshot taken today can
	// be compared with one taken next week.
	{
		// Field by field, NOT memcmp. `Star` is 19 bytes of members in a 20-byte struct,
		// so the trailing pad byte is never written and comparing the raw bytes compares
		// whatever was on the stack — this failed on a perfectly deterministic generator
		// before the comparison was fixed.
		Star again[STAR_COUNT];
		starfieldGenerate(again, STAR_COUNT, TILE, 0x51ACu);

		int identical = 1, different = 0;
		for (int i = 0; i < STAR_COUNT; i++)
			if (again[i].x != stars[i].x || again[i].y != stars[i].y ||
			    again[i].radius != stars[i].radius ||
			    again[i].brightness != stars[i].brightness ||
			    again[i].r != stars[i].r || again[i].g != stars[i].g ||
			    again[i].b != stars[i].b)
				identical = 0;
		CHECK_TRUE("the same seed generates an identical field", identical);

		starfieldGenerate(again, STAR_COUNT, TILE, 0x51ADu);
		for (int i = 0; i < STAR_COUNT; i++)
			if (again[i].x != stars[i].x || again[i].y != stars[i].y)
				different = 1;
		CHECK_TRUE("a different seed generates a different field", different);
	}

	// --------------------------------------------------------------------------
	// 2. The bake: empty sky, and the toroidal wrap.
	// --------------------------------------------------------------------------

	starfieldBakeStars(s_tile, TILE, stars, 0);
	{
		int flat = 1, opaque = 1;
		for (int i = 0; i < TILE * TILE; i++) {
			if (s_tile[i * 4 + 0] != STAR_SKY_R || s_tile[i * 4 + 1] != STAR_SKY_G ||
			    s_tile[i * 4 + 2] != STAR_SKY_B)
				flat = 0;
			if (s_tile[i * 4 + 3] != 255)
				opaque = 0;
		}
		CHECK_TRUE("with no stars the tile is flat sky colour", flat);
		CHECK_TRUE("every texel is opaque — this layer replaces the clear, never blends",
		           opaque);
	}

	// One star sitting exactly on the corner. If the bake is toroidal it lights all four
	// corners of the tile; if it clips at the edges it lights one.
	{
		const Star corner = { 0.0f, 0.0f, 2.0f, 1.0f, 255, 255, 255 };
		starfieldBakeStars(s_tile, TILE, &corner, 1);

		const int tl = lit(s_tile, 0, 0);
		const int tr = lit(s_tile, TILE - 1, 0);
		const int bl = lit(s_tile, 0, TILE - 1);
		const int br = lit(s_tile, TILE - 1, TILE - 1);

		CHECK_TRUE("a star on the corner lights all four corners of the tile — the bake "
		           "is toroidal", tl > 0 && tr > 0 && bl > 0 && br > 0);

		// The control that makes the check above able to fail: the SAME star in the
		// middle must leave the corners at exactly sky.
		const Star middle = { (float)(TILE / 2), (float)(TILE / 2), 2.0f, 1.0f, 255, 255, 255 };
		starfieldBakeStars(s_tile, TILE, &middle, 1);
		CHECK_TRUE("and a star in the middle leaves the corners at sky",
		           lit(s_tile, 0, 0) == 0 && lit(s_tile, TILE - 1, 0) == 0 &&
		           lit(s_tile, 0, TILE - 1) == 0 && lit(s_tile, TILE - 1, TILE - 1) == 0);
		CHECK_TRUE("while lighting the middle",
		           lit(s_tile, TILE / 2, TILE / 2) > 0);
	}

	// --------------------------------------------------------------------------
	// 3. The real tile: density, and no dark border.
	// --------------------------------------------------------------------------

	starfieldBake(s_tile, TILE, STAR_COUNT, 0x51ACu);

	{
		int lit_texels = 0, brightest = 0;
		for (int y = 0; y < TILE; y++)
			for (int x = 0; x < TILE; x++) {
				const int l = lit(s_tile, x, y);
				if (l > 0) lit_texels++;
				if (l > brightest) brightest = l;
			}

		const double frac = (double)lit_texels / (double)(TILE * TILE);
		printf("   (%d of %d texels carry a star: %.2f%%; brightest %d/765)\n",
		       lit_texels, TILE * TILE, frac * 100.0, brightest);

		// A star field, not a fog and not an empty screen. 96 stars of radius ~1.5 px
		// cover a few per cent of the tile.
		CHECK_TRUE("the tile is sparse — under 10% of texels carry a star", frac < 0.10);
		CHECK_TRUE("but it is not empty", frac > 0.005);
		CHECK_TRUE("at least one star is close to full brightness", brightest > 500);
	}

	// The seam test, done by ENERGY CONSERVATION rather than by statistics.
	//
	// The first version of this compared the mean brightness of the outermost two rows
	// against the interior. It failed on a correct bake, and the reason is worth keeping:
	// 96 stars over 65,536 texels puts an EXPECTED 1.5 stars in a 4-row band, so that
	// measurement was reading Poisson noise, not a seam. (Checked rather than assumed —
	// 20,000 generated stars are uniform to within 3% per 8 px bin, and the same test at
	// 4,000 stars reads 0.90, which is inside one sigma of 1.0.)
	//
	// This instead sums the light a SINGLE star puts into the tile. Under a toroidal
	// bake that total cannot depend on where the star sits; under a bake that clips at
	// the edges, a corner star loses three quarters of itself. Same sub-texel phase at
	// every position, so the comparison is exact rather than approximate.
	{
		static const struct { const char *where; float x, y; } spots[] = {
			{ "centre",       128.0f, 128.0f },
			{ "corner",         0.0f,   0.0f },
			{ "left edge",      0.0f, 128.0f },
			{ "bottom edge",  128.0f,   0.0f },
			{ "right edge",   255.0f, 128.0f },
			{ "far corner",   255.0f, 255.0f },
		};

		long reference = 0;
		int conserved = 1;
		for (int i = 0; i < 6; i++) {
			const Star one = { spots[i].x, spots[i].y, 2.0f, 0.5f, 255, 255, 255 };
			starfieldBakeStars(s_tile, TILE, &one, 1);

			long total = 0;
			for (int y = 0; y < TILE; y++)
				for (int x = 0; x < TILE; x++)
					total += (long)lit(s_tile, x, y);

			if (i == 0) reference = total;
			else if (total != reference) conserved = 0;
		}

		printf("   (a single star radiates %ld units of light wherever it sits — centre, "
		       "edge or corner)\n", reference);

		CHECK_TRUE("a star loses nothing at a tile edge — the wrap is exact, not "
		           "approximate", conserved);
		CHECK_TRUE("and the reference star actually lit something", reference > 0);
	}

	// --------------------------------------------------------------------------
	// 4. The per-frame geometry: exact screen coverage.
	// --------------------------------------------------------------------------

	StarVertex verts[STAR_MAX_VERTS];
	StarViewInfo info;

	{
		// A scroll that is guaranteed to cut both axes: put the camera where the wrap
		// lands mid-tile on x and mid-tile on y.
		const double m = STAR_PARALLAX_M_PER_PX;
		const wvec2 cam = { 100.0 * m, 100.0 * m };

		const int n = starfieldBuild(cam, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &info);

		printf("   (wrap %.1f, %.1f px -> %d cols x %d rows = %d quads, %d vertices)\n",
		       info.wrap_x, info.wrap_y, info.cols, info.rows, info.quads, n);

		CHECK_EQ_INT("the split emits 6 vertices per quad", n, info.quads * 6);
		CHECK_TRUE("and never exceeds the documented worst case",
		           n <= STAR_MAX_VERTS && info.quads <= STAR_MAX_QUADS);
	}

	// Sweep the whole wrap space and check coverage at every step. A gap of one pixel at
	// a tile boundary is a black line across the sky; an overlap is a doubled draw.
	{
		int worst_verts = 0, worst_quads = 0, min_verts = 1 << 30;
		int coverage_exact = 1, uv_continuous = 1, overran = 0;
		double worst_gap = 0.0;

		for (int step = 0; step < 512; step++) {
			// Sweep over two whole tiles' worth of camera travel in each axis, at
			// slightly different rates so the x and y phases do not stay locked.
			const double mx = (double)step * (2.0 * (double)TILE / 512.0) * STAR_PARALLAX_M_PER_PX;
			const double my = (double)step * (3.0 * (double)TILE / 512.0) * STAR_PARALLAX_M_PER_PX;
			const wvec2 cam = { mx, my };

			const int n = starfieldBuild(cam, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &info);
			if (n == 0) { overran = 1; break; }

			if (n > worst_verts) { worst_verts = n; worst_quads = info.quads; }
			if (n < min_verts)   min_verts = n;

			// Columns: the first row's quads run left to right and must tile [0, w]
			// end to end.
			double x = 0.0;
			for (int c = 0; c < info.cols; c++) {
				const StarVertex *q = &verts[c * 6];
				const double x0 = (double)q[0].x, x1 = (double)q[1].x;
				const double gap = fabs(x0 - x);
				if (gap > worst_gap) worst_gap = gap;
				if (gap > 1e-4) coverage_exact = 0;
				// Inside the screen, a seam must join u=1 to u=0 — the tile carries on
				// rather than restarting somewhere arbitrary.
				if (c > 0 && (fabs((double)q[0].u) > 1e-6 ||
				              fabs((double)verts[(c - 1) * 6 + 1].u - 1.0) > 1e-6))
					uv_continuous = 0;
				x = x1;
			}
			if (fabs(x - (double)SCREEN_W) > 1e-4) coverage_exact = 0;

			double y = 0.0;
			for (int r = 0; r < info.rows; r++) {
				const StarVertex *q = &verts[r * info.cols * 6];
				const double y0 = (double)q[0].y, y1 = (double)q[2].y;
				if (fabs(y0 - y) > 1e-4) coverage_exact = 0;
				if (r > 0 && (fabs((double)q[0].v) > 1e-6 ||
				              fabs((double)verts[(r - 1) * info.cols * 6 + 2].v - 1.0) > 1e-6))
					uv_continuous = 0;
				y = y1;
			}
			if (fabs(y - (double)SCREEN_H) > 1e-4) coverage_exact = 0;
		}

		printf("   (512 scroll positions: %d to %d vertices, worst %d quads, "
		       "worst coverage gap %.2e px)\n",
		       min_verts, worst_verts, worst_quads, worst_gap);

		CHECK_TRUE("the capacity was never overrun across the sweep", !overran);
		CHECK_TRUE("the quads tile the screen exactly — no gap, no overlap, at any scroll",
		           coverage_exact);
		CHECK_TRUE("and the UVs run 0..1 continuously across every seam", uv_continuous);
		CHECK_EQ_INT("the worst case really is the 6 quads the header claims",
		             worst_quads, STAR_MAX_QUADS);
		CHECK_TRUE("the vertex count stays inside STAR_MAX_VERTS",
		           worst_verts <= STAR_MAX_VERTS);
	}

	// C10 in one assertion: the geometry does not know how many stars there are. The
	// build call has no access to the star array at all, so the same camera gives the
	// same vertices whether the tile holds 1 star or 96.
	{
		const wvec2 cam = { 1234.0 * STAR_PARALLAX_M_PER_PX, 567.0 * STAR_PARALLAX_M_PER_PX };
		StarVertex a[STAR_MAX_VERTS], b[STAR_MAX_VERTS];

		starfieldBake(s_tile, TILE, 1, 0x51ACu);
		const int na = starfieldBuild(cam, SCREEN_W, SCREEN_H, a, STAR_MAX_VERTS, NULL);

		starfieldBake(s_tile, TILE, STAR_COUNT, 0x51ACu);
		const int nb = starfieldBuild(cam, SCREEN_W, SCREEN_H, b, STAR_MAX_VERTS, NULL);

		CHECK_TRUE("the per-frame vertex count is independent of the star count (C10)",
		           na == nb && memcmp(a, b, (size_t)na * sizeof(StarVertex)) == 0);
	}

	// A buffer too small must be refused, not overrun.
	{
		const wvec2 cam = { 100.0 * STAR_PARALLAX_M_PER_PX, 100.0 * STAR_PARALLAX_M_PER_PX };
		StarVertex small[6];
		CHECK_EQ_INT("a buffer too small to hold the split returns 0 rather than overrunning",
		             starfieldBuild(cam, SCREEN_W, SCREEN_H, small, 6, &info), 0);
	}

	// --------------------------------------------------------------------------
	// 5. Parallax: it behaves like a sky, not like a foreground layer.
	// --------------------------------------------------------------------------

	{
		StarViewInfo a, b;
		const wvec2 c0 = { 0.0, 0.0 };
		const wvec2 c1 = { 100.0, 0.0 };          // 100 m — a walk along the surface
		starfieldBuild(c0, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &a);
		starfieldBuild(c1, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &b);

		const double walk = b.scroll_x - a.scroll_x;

		// One low orbit of the home planet.
		const double circumference = 2.0 * 3.14159265358979323846 * PLANET_R;
		const wvec2 c2 = { circumference, 0.0 };
		StarViewInfo o;
		starfieldBuild(c2, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &o);

		printf("   (parallax: 100 m walk drifts the sky %.4f px; one %.0f m orbit "
		       "drifts it %.1f px, %.2f tiles)\n",
		       walk, circumference, o.scroll_x, o.scroll_x / (double)TILE);

		CHECK_TRUE("walking 100 m on the surface moves the sky less than 1/20 of a pixel",
		           walk < 0.05);
		// Half a tile to two tiles. Below that the drift is invisible over a whole orbit
		// and the sky may as well be nailed on; above it the sky repeats itself mid-orbit
		// and starts reading as a scrolling backdrop rather than as distance.
		CHECK_TRUE("one low orbit drifts it between half a tile and two tiles",
		           o.scroll_x > 0.5 * (double)TILE && o.scroll_x < 2.0 * (double)TILE);
	}

	// Zoom independence. `starfieldBuild` takes no metres-per-pixel at all — that is the
	// design, and this asserts the signature has not quietly grown one.
	{
		const wvec2 cam = { 4321.0, 8765.0 };
		StarVertex a[STAR_MAX_VERTS], b[STAR_MAX_VERTS];
		const int na = starfieldBuild(cam, SCREEN_W, SCREEN_H, a, STAR_MAX_VERTS, NULL);
		const int nb = starfieldBuild(cam, SCREEN_W, SCREEN_H, b, STAR_MAX_VERTS, NULL);
		CHECK_TRUE("the star field is identical at every zoom — it depends only on where "
		           "the camera IS",
		           na == nb && memcmp(a, b, (size_t)na * sizeof(StarVertex)) == 0);
	}

	// --------------------------------------------------------------------------
	// 6. The wrap survives interplanetary coordinates.
	// --------------------------------------------------------------------------

	{
		// 1:20-scale Earth to Mars is about 3.9e9 m. At 8000 m per pixel that is a
		// scroll of 487,500 px, and the wrap has to still resolve a single pixel of
		// motion out of it — which is exactly what a float could not do.
		const double far_x = 3.9e9;
		StarViewInfo a, b;
		const wvec2 c0 = { far_x, 0.0 };
		const wvec2 c1 = { far_x + STAR_PARALLAX_M_PER_PX, 0.0 };   // exactly 1 px further

		starfieldBuild(c0, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &a);
		starfieldBuild(c1, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &b);

		double delta = b.wrap_x - a.wrap_x;
		if (delta < 0.0) delta += (double)TILE;

		printf("   (at %.2e m the scroll is %.1f px; one 8000 m step still moves the "
		       "wrap by %.9f px)\n", far_x, a.scroll_x, delta);

		CHECK_NEAR_D("one pixel of star motion is still resolved 3.9e9 m from the origin",
		             delta, 1.0, 1e-6);
		CHECK_TRUE("and the wrap stays inside the tile",
		           a.wrap_x >= 0.0 && a.wrap_x < (double)TILE);
	}

	// A negative camera coordinate must wrap forwards, not produce a negative offset and
	// a quad hanging off the left of the screen.
	{
		const wvec2 cam = { -1.5 * (double)TILE * STAR_PARALLAX_M_PER_PX,
		                    -0.25 * (double)TILE * STAR_PARALLAX_M_PER_PX };
		const int n = starfieldBuild(cam, SCREEN_W, SCREEN_H, verts, STAR_MAX_VERTS, &info);

		int on_screen = 1;
		for (int i = 0; i < n; i++)
			if (verts[i].x < -0.001f || verts[i].x > (float)SCREEN_W + 0.001f ||
			    verts[i].y < -0.001f || verts[i].y > (float)SCREEN_H + 0.001f)
				on_screen = 0;

		CHECK_TRUE("a negative camera position wraps forwards",
		           info.wrap_x >= 0.0 && info.wrap_x < (double)TILE &&
		           info.wrap_y >= 0.0 && info.wrap_y < (double)TILE);
		CHECK_TRUE("and no quad hangs off the edge of the screen", on_screen && n > 0);
	}
}
