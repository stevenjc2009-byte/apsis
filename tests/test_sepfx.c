// APSIS — Phase 20. The decoupler puff: its life, its fan, and its fade.
//
// steve, 2026-08-24: *"particles when you use a separator"*. What can go wrong with a
// particle pool is not what it looks like — it is that a blob never dies, or that a full
// pool refuses the separation the player just watched, or that the alpha reaches zero one
// frame after the blob has already been retired so the last frame of every puff is a hard
// edge snapping out. None of those is visible in a screenshot and all of them are one
// comparison here.
//
// Every expected number is hand-computed from sim/sepfx.h's constants.

#include <math.h>
#include <stdio.h>

#include "sim/sepfx.h"
#include "test.h"

// engine-era decoupler width, metres — data/parts.txt's `decoupler` is 1.6 m, which is the
// reference the scale constants are written for, so this craft gets scale exactly 1.
#define REF_W 1.6f

void test_sepfx(void);

void test_sepfx(void)
{
	printf("\n-- separation puffs (P20) --\n");

	SepFxPool p;
	sepfxInit(&p);

	// ---- an empty pool ------------------------------------------------------------------
	CHECK_TRUE("a fresh pool is empty", sepfxLive(&p) == 0);
	{
		wvec2 pos; float rm, r, g, b, a;
		CHECK_TRUE("...and nothing in it can be sampled",
		           !sepfxSample(&p, 0, 0, &pos, &rm, &r, &g, &b, &a));
	}
	// A null pool is a caller bug, but this runs in a draw path where a crash is the worst
	// possible answer — the same defensive rule sim/explosion.c follows.
	CHECK_TRUE("a null pool is empty rather than a crash", sepfxLive(NULL) == 0);

	// ---- one separation -----------------------------------------------------------------
	const int slot = sepfxSpawn(&p, wv(1000.0, 2000.0), 0.0f, REF_W);
	CHECK_TRUE("a separation takes a slot", slot >= 0 && slot < SEPFX_MAX);
	CHECK_TRUE("...and exactly one", sepfxLive(&p) == 1);

	// Every blob of it is readable, and the count is the one the header promises. An
	// off-by-one at either end is a blob that never draws or a read past the array.
	{
		int n = 0;
		for (int k = 0; k < SEPFX_PUFFS; k++) {
			wvec2 pos; float rm, r, g, b, a;
			if (sepfxSample(&p, slot, k, &pos, &rm, &r, &g, &b, &a))
				n++;
		}
		CHECK_TRUE("all its blobs are readable", n == SEPFX_PUFFS);

		wvec2 pos; float rm, r, g, b, a;
		CHECK_TRUE("...and one past the end is not",
		           !sepfxSample(&p, slot, SEPFX_PUFFS, &pos, &rm, &r, &g, &b, &a));
		CHECK_TRUE("...and neither is a negative index",
		           !sepfxSample(&p, slot, -1, &pos, &rm, &r, &g, &b, &a));
	}

	// ---- the fan ------------------------------------------------------------------------
	// At age zero every blob is still at the seam, so the SHAPE has to be read a moment
	// later. Two things have to be true and the second is the one that was WRONG on the first
	// device run: half the blobs go one way and half the other, AND the way they go is across
	// the stack rather than along it.
	//
	// The craft here is rot 0, and craft space puts +y along the rocket. So the gas must
	// spread along X. An "opposite ways" assertion alone passes happily on a fan that throws
	// gas straight up into the stage above it, which is exactly what scratchpad/p20sep/t090_A
	// photographed — see the note in sim/sepfx.c's puffAngle.
	sepfxStep(&p, 0.10f);
	{
		int port = 0, starboard = 0;
		float far_out = 0.0f;
		for (int k = 0; k < SEPFX_PUFFS; k++) {
			wvec2 pos;
			if (!sepfxSample(&p, slot, k, &pos, NULL, NULL, NULL, NULL, NULL))
				continue;
			const double dx = pos.x - 1000.0, dy = pos.y - 2000.0;
			if (dx > 0.0) starboard++;
			if (dx < 0.0) port++;
			CHECK_TRUE("gas leaves ACROSS the stack, not along it", fabs(dx) > fabs(dy));
			if ((float)fabs(dx) > far_out)
				far_out = (float)fabs(dx);
		}
		CHECK_TRUE("half the gas goes to port", port == SEPFX_PUFFS / 2);
		CHECK_TRUE("...and half to starboard", starboard == SEPFX_PUFFS / 2);

		// Closed-form exponential drag: (v0/c)(1 - e^-ct) = (9/3)(1 - e^-0.3) = 0.7775 m.
		CHECK_NEAR_F("and it has moved about 0.78 m in 0.1 s", far_out, 0.7775f, 0.01f);
	}

	// ---- growth and fade ----------------------------------------------------------------
	// The alpha must be solid early, falling in the middle, and AT ZERO by the last readable
	// frame — a puff that is still 20% opaque when it is retired snaps out of existence, and
	// that reads as a dropped frame rather than as gas dispersing.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W);

		float first_r = 0.0f, first_a = 0.0f;
		sepfxSample(&p, 0, 0, NULL, &first_r, NULL, NULL, NULL, &first_a);
		CHECK_NEAR_F("a blob is born at R0", first_r, SEPFX_R0, 1e-4f);
		CHECK_NEAR_F("...fully opaque", first_a, 1.0f, 1e-4f);

		float prev_r = first_r, prev_a = first_a, last_a = first_a, last_r = first_r;
		bool grows = true, fades = true;
		for (int i = 0; i < 200; i++) {
			sepfxStep(&p, 0.005f);
			float rm, a;
			if (!sepfxSample(&p, 0, 0, NULL, &rm, NULL, NULL, NULL, &a))
				break;
			if (rm < prev_r)        grows = false;   // never shrinks
			if (a  > prev_a + 1e-6f) fades = false;  // never brightens
			prev_r = rm; prev_a = a;
			last_a = a;  last_r = rm;
		}
		CHECK_TRUE("a blob never shrinks", grows);
		CHECK_TRUE("...and never brightens", fades);
		CHECK_TRUE("...and is transparent by the time it is retired", last_a < 0.02f);
		// R1 * scale = 1.60 m; the last readable sample is a hair short of the full life.
		CHECK_TRUE("...and has reached nearly its full size", last_r > SEPFX_R1 * 0.97f);
	}

	// ---- the life -----------------------------------------------------------------------
	// It has to actually end. A pool whose slots never free is a pool that stops accepting
	// separations after four stages, which on an eight-stage rocket is a bug the player only
	// meets halfway to orbit.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W);
		CHECK_TRUE("a puff is alive at half its life", (sepfxStep(&p, SEPFX_LIFE * 0.5f),
		                                               sepfxLive(&p) == 1));
		sepfxStep(&p, SEPFX_LIFE * 0.6f);
		CHECK_TRUE("...and gone past the end of it", sepfxLive(&p) == 0);

		wvec2 pos;
		CHECK_TRUE("...and cannot be sampled afterwards",
		           !sepfxSample(&p, 0, 0, &pos, NULL, NULL, NULL, NULL, NULL));
	}

	// A zero or negative dt advances nothing. Both are real: the scene steps this on a paused
	// frame, and a step that aged a puff on a paused frame would make the pause visible.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W);
		float r0 = 0.0f, r1 = 0.0f;
		sepfxSample(&p, 0, 0, NULL, &r0, NULL, NULL, NULL, NULL);
		sepfxStep(&p, 0.0f);
		sepfxStep(&p, -1.0f);
		sepfxSample(&p, 0, 0, NULL, &r1, NULL, NULL, NULL, NULL);
		CHECK_NEAR_F("a paused frame does not age a puff", r1, r0, 0.0f);
	}

	// ---- eviction -----------------------------------------------------------------------
	// A full pool evicts its OLDEST rather than refusing. See the header: this puff IS the
	// feedback that the stage let go, so a separation that happened must always be a
	// separation that was seen.
	{
		sepfxInit(&p);
		for (int i = 0; i < SEPFX_MAX; i++) {
			sepfxSpawn(&p, wv((double)i, 0.0), 0.0f, REF_W);
			sepfxStep(&p, 0.02f);   // each is a little older than the next
		}
		CHECK_TRUE("the pool fills", sepfxLive(&p) == SEPFX_MAX);

		const int reused = sepfxSpawn(&p, wv(99.0, 0.0), 0.0f, REF_W);
		CHECK_TRUE("a full pool still accepts a separation", reused >= 0);
		CHECK_TRUE("...and stays full rather than growing", sepfxLive(&p) == SEPFX_MAX);

		// It took slot 0 — the first one spawned, and therefore the oldest and faintest.
		CHECK_TRUE("...by evicting the oldest", reused == 0);

		wvec2 pos;
		sepfxSample(&p, reused, 0, &pos, NULL, NULL, NULL, NULL, NULL);
		CHECK_TRUE("...and the new puff is at the new seam", pos.x > 90.0);
	}

	// ---- scale --------------------------------------------------------------------------
	// A wider decoupler makes a bigger bang, with no second field in data/parts.txt. Clamped
	// at both ends so a probe-sized separator is still visible and a 5 m one does not throw
	// gas across the screen.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W);        // slot 0, scale 1
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W * 2.0f); // slot 1, scale 2
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, 0.05f);        // slot 2, clamped up to the floor
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, 90.0f);        // slot 3, clamped down to the ceiling
		sepfxStep(&p, 0.20f);

		float r_ref = 0.0f, r_big = 0.0f, r_tiny = 0.0f, r_huge = 0.0f;
		sepfxSample(&p, 0, 0, NULL, &r_ref,  NULL, NULL, NULL, NULL);
		sepfxSample(&p, 1, 0, NULL, &r_big,  NULL, NULL, NULL, NULL);
		sepfxSample(&p, 2, 0, NULL, &r_tiny, NULL, NULL, NULL, NULL);
		sepfxSample(&p, 3, 0, NULL, &r_huge, NULL, NULL, NULL, NULL);

		CHECK_NEAR_F("twice the decoupler is twice the puff", r_big, r_ref * 2.0f, 1e-4f);
		CHECK_TRUE("a tiny decoupler still makes a visible puff", r_tiny > r_ref * 0.4f);
		CHECK_TRUE("...and a huge one is capped", r_huge < r_ref * 2.5f);
	}

	// ---- rotation -----------------------------------------------------------------------
	// The fan follows the decoupler's own rotation, so a radial separator mounted on its side
	// throws gas away from the booster rather than into it. Rotating the seam by 90 degrees
	// must rotate the whole fan with it — the spread swaps from X to Y.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 1.5707963268f, REF_W);
		sepfxStep(&p, 0.10f);
		bool ok = true;
		for (int k = 0; k < SEPFX_PUFFS; k++) {
			wvec2 pos;
			if (!sepfxSample(&p, 0, k, &pos, NULL, NULL, NULL, NULL, NULL))
				continue;
			if (!(fabs(pos.y) > fabs(pos.x)))   // turned a quarter turn, so now along y
				ok = false;
		}
		CHECK_TRUE("the fan turns with the decoupler", ok);
	}

	// ---- colour -------------------------------------------------------------------------
	// White-hot to pale grey, and never out of range. A channel above 1 is a colour the
	// vertex packer wraps rather than clamps, which shows up as a puff that flashes the wrong
	// hue for one frame.
	{
		sepfxInit(&p);
		sepfxSpawn(&p, wv(0.0, 0.0), 0.0f, REF_W);

		float r0 = 0.0f, g0 = 0.0f, b0 = 0.0f;
		sepfxSample(&p, 0, 0, NULL, NULL, &r0, &g0, &b0, NULL);
		CHECK_TRUE("a puff starts white-hot", r0 > 0.9f && g0 > 0.9f && b0 > 0.9f);

		bool in_range = true;
		float r = r0;
		for (int i = 0; i < 100; i++) {
			sepfxStep(&p, SEPFX_LIFE / 110.0f);
			float rr, gg, bb;
			if (!sepfxSample(&p, 0, 0, NULL, NULL, &rr, &gg, &bb, NULL))
				break;
			if (rr < 0.0f || rr > 1.0f || gg < 0.0f || gg > 1.0f || bb < 0.0f || bb > 1.0f)
				in_range = false;
			r = rr;
		}
		CHECK_TRUE("...and every colour it passes through is in range", in_range);
		CHECK_TRUE("...and it ends up grey, not still white", r < 0.7f);
	}
}
