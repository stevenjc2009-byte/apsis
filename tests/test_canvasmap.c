// Canvas coordinate mapping — the build editor's touch->craft and craft->screen pair.
//
// The test that matters here is the ROUND TRIP: canvasTouchToCraft and
// canvasCraftToScreen are exact inverses across the TWO PIXEL FRAMES — touch px are
// top-left origin (+y down), GPU px bottom-left origin (+y up) — so a touch at
// (tx, ty) reappears from craft space at (tx, h - ty): same physical pixel, opposite
// datum.  The suite asserts that on a grid of sample points across both the 400-wide
// (old) and 320-wide (current) layouts.  The camera position helper is pinned to the
// value editorInit feeds s_cam for the 320-wide layout.

#include "../source/sim/canvasmap.h"
#include "test.h"

void test_canvasmap(void);

void test_canvasmap(void)
{
	printf("\n-- canvasmap --\n");

	// ---- craft (0,0) maps to (w/2, origin_y) for both layouts --------------------
	{
		// Craft (0,0) is NOT touch (0,0): touch (0,0) -> canvas (0, h) ->
		// craft ((0 - w/2)/ppm, (h - origin_y)/ppm).  Craft (0,0) is reached from
		// touch (w/2, h - origin_y).  So the datum pin goes through the inverse:
		// craft (0,0) -> screen must land on (w/2, origin_y).
		float sx, sy;
		canvasCraftToScreen(400.0f, 12.0f, 48.0f, 0.0f, 0.0f, &sx, &sy);
		CHECK_NEAR_F("canvasmap 400w: craft(0,0) -> screen_x", sx, 200.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap 400w: craft(0,0) -> screen_y", sy, 48.0f, 1e-4f);
	}
	{
		float sx, sy;
		canvasCraftToScreen(320.0f, 12.0f, 48.0f, 0.0f, 0.0f, &sx, &sy);
		CHECK_NEAR_F("canvasmap 320w: craft(0,0) -> screen_x", sx, 160.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap 320w: craft(0,0) -> screen_y", sy, 48.0f, 1e-4f);
	}

	// ---- touchToCraft and craftToScreen are exact inverses ------------------------
	// Grid of sample points: several x values and several y values, for both layouts.
	// The pair inverts ACROSS FRAMES: touch px count +y down from the top-left,
	// canvasCraftToScreen's output counts +y up from the bottom-left (that is the
	// frame the draw pass consumes — see the header).  One physical pixel is
	// therefore expected to come back at y' = h - y, not y' = y; pinning that flip
	// here guards its direction exactly as much as the round trip itself.
	{
		static const float ww[2] = { 400.0f, 320.0f };
		static const float hh = 240.0f;
		static const float pp = 12.0f;
		static const float oy = 48.0f;
		int mismatches = 0;
		int probed     = 0;

		for (int lw = 0; lw < 2; lw++) {
			const float sw = ww[lw];
			// Sample touch-space points: edges, centre, a few off-centre.
			const float txs[6] = { 0.0f, sw * 0.25f, sw * 0.5f,
			                       sw * 0.75f, sw - 1.0f, sw * 0.33f };
			const float tys[6] = { 0.0f, 30.0f, hh * 0.5f,
			                       hh - 48.0f, hh - 1.0f, 77.0f };

			for (int ix = 0; ix < 6; ix++) {
				for (int iy = 0; iy < 6; iy++) {
					const float tx = txs[ix];
					const float ty = tys[iy];
					float mx, my;
					canvasTouchToCraft(sw, hh, pp, oy, tx, ty, &mx, &my);
					float sx, sy;
					canvasCraftToScreen(sw, pp, oy, mx, my, &sx, &sy);

					// touch (tx, ty) -> craft -> GPU should land back on the same
					// pixel, expressed in the GPU frame: (tx, hh - ty).
					const float dx = sx - tx;
					const float dy = sy - (hh - ty);
					if (fabsf(dx) > 1e-4f || fabsf(dy) > 1e-4f)
						mismatches++;
					probed++;
				}
			}
		}
		CHECK_TRUE("canvasmap: round-trip probed a meaningful number of points", probed > 60);
		CHECK_EQ_INT("canvasmap: touch->craft->GPU round-trip is exact across frames",
		             mismatches, 0);
	}

	// ---- y-flip direction: touch (0,0) is top-left of screen ----------------------
	// In craft space, top-left means +x is RIGHT and +y is UP from the centre.
	// touch (0,0) -> canvas (0, h) -> craft: x = (0 - w/2)/ppm < 0, y = (h - oy)/ppm > 0
	// touch (0,h) -> canvas (0, 0) -> craft: x = (0 - w/2)/ppm < 0, y = (0 - oy)/pm < 0
	{
		float tlx, tly, blx, bly, trx, try_;
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 0.0f, 0.0f,   &tlx, &tly);
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 0.0f, 240.0f, &blx, &bly);
		CHECK_TRUE("canvasmap: touch top-left has positive craft y", tly > 0.0f);
		CHECK_TRUE("canvasmap: touch bottom-left has negative craft y", bly < 0.0f);
		// Both are at the left edge, so both have negative craft x.
		CHECK_TRUE("canvasmap: touch left edge has negative craft x", tlx < 0.0f);
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 320.0f, 0.0f, &trx, &try_);
		CHECK_TRUE("canvasmap: touch right edge has positive craft x", trx > 0.0f);
	}

	// ---- camPosY reproduces the value editorInit feeds s_cam ----------------------
	// For the 320-wide layout: h=240, ppm=12, origin_y=48 -> (120 - 48)/12 = 6.0 m.
	{
		const float cam_y = canvasCamPosY(240.0f, 12.0f, 48.0f);
		CHECK_NEAR_F("canvasmap: camPosY for 320w layout", cam_y, 6.0f, 1e-4f);
	}
}
