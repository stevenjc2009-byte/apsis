// APSIS — Phase 4.3. The physics frame.
//
// Phase 4.2 shipped a rocket lying on its side, and the reason was a frame conversion that
// was rotated a quarter turn. Nothing caught it; a screenshot did. Everything in this file
// exists so that the same class of mistake is a red line in the terminal instead.
//
// The assertions are written as PROPERTIES rather than as recomputations of the code:
// round trips, orthonormality, handedness, and — the important one — the two independent
// routes from a body angle to a drawn rotation agreeing with each other. A test that just
// re-derives the implementation's own arithmetic would pass whatever the implementation
// did, which is worth nothing.

#include <math.h>
#include <stdio.h>

#include "sim/frame.h"
#include "test.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// The same planet radius scene/world.c uses. A frame conversion that is exact at radius 1
// and loses metres at radius 318,550 is the bug this project's precision split exists to
// prevent, so the tests run at the real number.
#define R 318550.0

void test_frame(void);

void test_frame(void)
{
	printf("\n-- physics frame (4.3) --\n");

	PhysFrame f;

	// ---- planted at longitude 0, where every number is checkable by inspection --------
	physFrameSet(&f, 0.0, R);
	CHECK_NEAR_D("anchor at longitude 0 is (R, 0) in x", f.anchor.x, R, 1e-6);
	CHECK_NEAR_D("anchor at longitude 0 is (R, 0) in y", f.anchor.y, 0.0, 1e-6);
	CHECK_NEAR_D("up at longitude 0 points along +x", f.up.x, 1.0, 1e-12);
	CHECK_NEAR_D("up at longitude 0 has no y", f.up.y, 0.0, 1e-12);
	CHECK_NEAR_D("right at longitude 0 has no x", f.right.x, 0.0, 1e-12);
	CHECK_NEAR_D("right at longitude 0 points along -y", f.right.y, -1.0, 1e-12);

	{
		const vec2 o = physFrameToLocal(&f, f.anchor);
		CHECK_NEAR_F("the anchor is the physics origin (x)", o.x, 0.0f, 1e-4f);
		CHECK_NEAR_F("the anchor is the physics origin (y)", o.y, 0.0f, 1e-4f);
	}
	{
		// 10 m further from the planet centre is 10 m up, and nothing else.
		const vec2 o = physFrameToLocal(&f, wv(R + 10.0, 0.0));
		CHECK_NEAR_F("straight up is +y and only +y (y)", o.y, 10.0f, 1e-3f);
		CHECK_NEAR_F("straight up is +y and only +y (x)", o.x, 0.0f, 1e-3f);
	}

	// ---- orthonormal and RIGHT-handed, at angles chosen to catch a sign flip ----------
	// cross(right, up) = +1 means up is right rotated by +90. If it came out -1 the frame
	// would be mirrored: gravity would still look correct, and every torque — every gravity
	// turn, every tumble — would go the wrong way round.
	{
		const double a[6] = { 0.0, 0.7, M_PI * 0.5, 2.4, M_PI, -1.3 };
		int unit = 0, orth = 0, hand = 0;
		for (int i = 0; i < 6; i++) {
			physFrameSet(&f, a[i], R);
			if (fabs(wvLen(f.up) - 1.0) < 1e-12 && fabs(wvLen(f.right) - 1.0) < 1e-12)
				unit++;
			if (fabs(wvDot(f.up, f.right)) < 1e-12)
				orth++;
			if (fabs(wvCross(f.right, f.up) - 1.0) < 1e-12)
				hand++;
		}
		CHECK_EQ_INT("the basis is unit length at every angle", unit, 6);
		CHECK_EQ_INT("the basis is orthogonal at every angle", orth, 6);
		CHECK_EQ_INT("the basis is right-handed at every angle", hand, 6);
	}

	// ---- round trip, at a longitude with no special structure -------------------------
	// Tolerance is a MILLIMETRE at a radius of 318 km. The intermediate is a float, so a
	// conversion that dropped to float too early would be out by tens of centimetres and
	// this would go red.
	{
		physFrameSet(&f, 0.7, R);
		const vec2 pts[5] = { {0,0}, {12.5f,-3.25f}, {-40.0f,80.0f},
		                      {200.0f,0.0f}, {-7.5f,-1.5f} };
		int ok = 0;
		for (int i = 0; i < 5; i++) {
			const wvec2 w = physFrameToWorld(&f, pts[i]);
			const vec2  b = physFrameToLocal(&f, w);
			if (fabsf(b.x - pts[i].x) < 1e-3f && fabsf(b.y - pts[i].y) < 1e-3f)
				ok++;
			else
				printf("      (%.3f, %.3f) round-tripped to (%.3f, %.3f)\n",
				       (double)pts[i].x, (double)pts[i].y, (double)b.x, (double)b.y);
		}
		CHECK_EQ_INT("every point survives world -> local -> world", ok, 5);
	}

	// ---- a DIRECTION must not pick up the anchor --------------------------------------
	// Using the point transform on a direction is off by the anchor, which is 318 km. It is
	// invisible near the origin and enormous anywhere else, so it is asserted at both.
	{
		physFrameSet(&f, 0.7, R);
		const wvec2 z = physFrameDirToWorld(&f, v2(0.0f, 0.0f));
		CHECK_NEAR_D("the zero direction maps to the zero direction", wvLen(z), 0.0, 1e-9);

		const wvec2 u = physFrameDirToWorld(&f, v2(0.0f, 1.0f));
		CHECK_NEAR_D("physics +y is the frame's up (x)", u.x, f.up.x, 1e-6);
		CHECK_NEAR_D("physics +y is the frame's up (y)", u.y, f.up.y, 1e-6);

		const wvec2 r = physFrameDirToWorld(&f, v2(1.0f, 0.0f));
		CHECK_NEAR_D("physics +x is the frame's right (x)", r.x, f.right.x, 1e-6);
		CHECK_NEAR_D("physics +x is the frame's right (y)", r.y, f.right.y, 1e-6);
	}

	// ---- screen right is DECREASING longitude -----------------------------------------
	// sim/camera.h says so, and physFrameLongitudeAt has to agree with it or the terrain
	// window under the craft gets sampled on the wrong side — which reads as the ground
	// simply not being there.
	{
		physFrameSet(&f, 0.0, R);
		const vec2 o = physFrameToLocal(&f, wv(R * cos(0.001), R * sin(0.001)));
		CHECK_TRUE("a point at HIGHER longitude sits at NEGATIVE physics x", o.x < 0.0f);
		CHECK_NEAR_F("and at the arc distance R * dtheta", o.x, -(float)(R * 0.001), 1.0f);

		CHECK_NEAR_D("longitude at x = 0 is the frame's own",
		             physFrameLongitudeAt(&f, 0.0f, R), 0.0, 1e-12);
		CHECK_NEAR_D("longitude at x = -R/1000 is +0.001",
		             physFrameLongitudeAt(&f, -(float)(R * 0.001), R), 0.001, 1e-6);
		CHECK_NEAR_D("a zero radius cannot divide by zero",
		             physFrameLongitudeAt(&f, 123.0f, 0.0), 0.0, 0.0);
	}

	// ---- the draw rotation, cross-checked against the direction transform --------------
	// THE assertion of this file. `physFrameDrawRot` and `physFrameDirToWorld` are two
	// independent routes from "the body is at angle b" to "the craft points that way in the
	// planet frame", and 4.2's sideways rocket was exactly these two disagreeing.
	//
	// gfx/partdraw.c draws the craft's up as v2Rot(v2(0,1), rot), which is (-sin rot,
	// cos rot). The physics says the craft's up is the body's local +y put through the
	// frame. Those two vectors must be the same vector.
	{
		const double angles[4] = { 0.0, 0.7, 2.4, -1.3 };
		const float  bodies[4] = { 0.0f, 0.3f, -1.1f, 3.0f };
		int agree = 0;
		for (int i = 0; i < 4; i++) {
			physFrameSet(&f, angles[i], R);
			for (int k = 0; k < 4; k++) {
				const float rot = physFrameDrawRot(&f, bodies[k]);
				const wvec2 drawn = wv(-sin((double)rot), cos((double)rot));
				const wvec2 phys  = physFrameDirToWorld(&f, v2Rot(v2(0.0f, 1.0f), bodies[k]));
				if (fabs(drawn.x - phys.x) < 1e-5 && fabs(drawn.y - phys.y) < 1e-5)
					agree++;
				else
					printf("      frame %.2f body %.2f: drawn (%.4f, %.4f) vs "
					       "physics (%.4f, %.4f)\n", angles[i], (double)bodies[k],
					       drawn.x, drawn.y, phys.x, phys.y);
			}
		}
		CHECK_EQ_INT("the drawn up and the physical up are the same direction", agree, 16);
	}

	// The one hand-computed value, and it is the one already proven on a screen: the 4.2
	// stand-in craft rendered upright with rot = PAD_ANGLE - PI/2 at PAD_ANGLE = 0.
	physFrameSet(&f, 0.0, R);
	CHECK_NEAR_F("an upright body at longitude 0 draws at -PI/2",
	             physFrameDrawRot(&f, 0.0f), (float)(-M_PI * 0.5), 1e-6f);

	// ---- 4.4: the direction transform back, and the re-anchor it exists for ----------
	//
	// Re-anchoring is the one operation that can silently teleport or spin a flying rocket,
	// and it happens mid-ascent where nobody is watching the pad. So the whole round trip is
	// done here exactly as phys/craftbody.c does it: take a body's state in one frame, lift
	// it to the planet frame, replant the frame somewhere else, bring it back — and assert
	// that the rocket has not moved, changed speed, or turned.
	{
		physFrameSet(&f, 0.4, R);
		const wvec2 d    = wv(-31.0, 17.0);
		const vec2  l    = physFrameDirToLocal(&f, d);
		const wvec2 back = physFrameDirToWorld(&f, l);
		CHECK_NEAR_D("a direction survives the round trip in x", back.x, d.x, 1e-3);
		CHECK_NEAR_D("a direction survives the round trip in y", back.y, d.y, 1e-3);

		// The anchor is 318 km from the origin. If the direction transform picked it up, this
		// goes red by that whole distance rather than by a rounding bit.
		CHECK_TRUE("and did not pick up the 318 km anchor",
		           fabs(back.x - d.x) < 1.0 && fabs(back.y - d.y) < 1.0);

		PhysFrame a, b;
		physFrameSet(&a, 0.4, R);

		const vec2  pos_a = v2(1200.0f, 3400.0f);   // far enough out to want re-anchoring
		const vec2  vel_a = v2(-40.0f, 260.0f);     // an ascending, downrange rocket
		const float ang_a = 0.35f;

		const wvec2 wp  = physFrameToWorld(&a, pos_a);
		const wvec2 wvl = physFrameDirToWorld(&a, vel_a);

		const double th = atan2(wp.y, wp.x);        // replant under where the craft now is
		physFrameSet(&b, th, R);

		const vec2  pos_b = physFrameToLocal(&b, wp);
		const vec2  vel_b = physFrameDirToLocal(&b, wvl);
		const float ang_b = ang_a + (float)(a.angle - b.angle);

		// Position: the same planet-frame point, to the millimetre.
		const wvec2 wp2 = physFrameToWorld(&b, pos_b);
		CHECK_NEAR_D("a re-anchor does not move the craft in x", wp2.x, wp.x, 1e-3);
		CHECK_NEAR_D("a re-anchor does not move the craft in y", wp2.y, wp.y, 1e-3);

		// Speed: same magnitude, same planet-frame direction.
		const wvec2 wv2 = physFrameDirToWorld(&b, vel_b);
		CHECK_NEAR_D("a re-anchor does not change the speed", wvLen(wv2), wvLen(wvl), 1e-3);
		CHECK_NEAR_D("a re-anchor does not turn the velocity in x", wv2.x, wvl.x, 1e-3);
		CHECK_NEAR_D("a re-anchor does not turn the velocity in y", wv2.y, wvl.y, 1e-3);

		// Heading: the drawn rotation is what the player sees, so that is what must not jump.
		CHECK_NEAR_F("a re-anchor does not rotate the craft on screen",
		             physFrameDrawRot(&b, ang_b), physFrameDrawRot(&a, ang_a), 1e-4f);

		// And the point of doing it at all. Re-anchoring plants the frame at the craft's own
		// longitude, so it zeroes the DOWNRANGE offset — not the altitude, which is real and
		// has to stay. A craft 1.2 km downrange and 3.4 km up ends up directly over the new
		// anchor, still 3.4 km up.
		CHECK_TRUE("the downrange offset is gone", fabsf(pos_b.x) < 0.01f);
		CHECK_NEAR_F("and the altitude is untouched", pos_b.y,
		             (float)(wvLen(wp) - R), 0.01f);
	}
}
