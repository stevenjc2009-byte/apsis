// APSIS host tests — engine aiming and the resultant wrench (Phase 5.5).
//
// Three things are being graded, and they fail in different ways:
//
//   1. The gimbal CLAMPS — an analog stick reads past its own limit and a non-gimballed
//      engine must ignore the command entirely rather than deflect a little.
//   2. The direction is RIGHT WAY ROUND — an engine with no deflection pushes the rocket
//      along its own +Y, and a positive command rotates that counter-clockwise.
//   3. The torque has the RIGHT SIGN. This is the one worth the file. A nozzle below the
//      centre of mass swinging counter-clockwise pitches the NOSE clockwise, so a control
//      scheme written from intuition rather than from a cross product steers backwards —
//      and backwards steering looks exactly like correct steering in a still screenshot.
//
// Every number below is craft space: origin at the root part's centre, +Y along the way
// the engines push, torque positive counter-clockwise.

#include "sim/thrust.h"

#include "test.h"

#define PI_F 3.14159265358979323846f

void test_thrust(void)
{
	printf("\n-- sim/thrust (5.5) --\n");

	// -- thrustGimbalAngle: clamps -----------------------------------------------------
	{
		const float range = 0.1f;   // radians, about 5.7 degrees — a realistic gimbal

		CHECK_NEAR_F("no command, no deflection",
		             thrustGimbalAngle(0.0f, range), 0.0f, 1e-6f);
		CHECK_NEAR_F("full command gives the full range",
		             thrustGimbalAngle(1.0f, range), range, 1e-6f);
		CHECK_NEAR_F("full negative command mirrors it",
		             thrustGimbalAngle(-1.0f, range), -range, 1e-6f);
		CHECK_NEAR_F("half command, half range",
		             thrustGimbalAngle(0.5f, range), range * 0.5f, 1e-6f);

		// An analog axis that reads slightly past its own extreme is normal input, not a
		// caller error — it must saturate, not extrapolate.
		CHECK_NEAR_F("command past +1 saturates",
		             thrustGimbalAngle(4.2f, range), range, 1e-6f);
		CHECK_NEAR_F("command past -1 saturates",
		             thrustGimbalAngle(-4.2f, range), -range, 1e-6f);

		// A fixed engine handed a full-deflection command. Zero, not "a small angle".
		CHECK_NEAR_F("no gimbal range ignores the command",
		             thrustGimbalAngle(1.0f, 0.0f), 0.0f, 1e-6f);
		CHECK_NEAR_F("a negative range is not a mirror image",
		             thrustGimbalAngle(1.0f, -0.3f), 0.0f, 1e-6f);
	}

	// -- thrustGimbalAngle: the clamp above must actually BOUND a NaN ---------------------
	//
	// The clamp cases above look like they cover this and do not. `command < -1.0f` and
	// `command > 1.0f` are BOTH false when command is NaN, so the two lines that exist to
	// bound this value used to let a NaN through untouched; `range_rad <= 0.0f` is false for
	// NaN too, so a NaN range skipped the early return. Either one returned NaN, which
	// becomes the gimbal angle, which rotates the thrust vector, which goes to Box2D as a
	// force — and from that step on the craft's position and velocity are NaN with no error
	// raised anywhere.
	//
	// Asserting isfinite() rather than a value: the point is that nothing non-finite leaves
	// this function, and 0.0f (centred / no gimbal) is the specific safe answer it gives.
	{
		const float range = 0.1f;
		const float nan_f = (float)NAN;
		const float inf_f = (float)INFINITY;

		CHECK_TRUE("a NaN command comes back finite",
		           isfinite(thrustGimbalAngle(nan_f, range)));
		CHECK_NEAR_F("...and centred, not deflected",
		             thrustGimbalAngle(nan_f, range), 0.0f, 1e-6f);

		CHECK_TRUE("a NaN gimbal range comes back finite",
		           isfinite(thrustGimbalAngle(1.0f, nan_f)));
		CHECK_NEAR_F("...and is treated as no gimbal at all",
		             thrustGimbalAngle(1.0f, nan_f), 0.0f, 1e-6f);

		CHECK_TRUE("both arguments NaN still comes back finite",
		           isfinite(thrustGimbalAngle(nan_f, nan_f)));

		// Infinity is the other half of non-finite, and it USED to fail differently from
		// NaN: +inf trips `command > 1.0f`, so the old clamp saturated it to full
		// deflection, while an infinite RANGE cleared `range_rad <= 0.0f` and multiplied
		// out to an infinite angle.
		//
		// The finiteness guards deliberately changed the first of those. An infinite
		// command now returns 0.0f (centred) rather than full deflection, because "this
		// input is garbage, so steer neutral" is the same answer NaN gets, and one rule for
		// all non-finite input is easier to keep true than two. Full deflection is a
		// COMMITTED control action to have taken on the strength of a corrupt number.
		// Neither case is reachable today — both call sites pass provably finite values —
		// so this changes no in-game behaviour, only what happens if that ever stops
		// being true.
		CHECK_NEAR_F("an infinite command centres rather than saturating",
		             thrustGimbalAngle(inf_f, range), 0.0f, 1e-6f);
		CHECK_NEAR_F("...and so does a negative infinity",
		             thrustGimbalAngle(-inf_f, range), 0.0f, 1e-6f);
		CHECK_TRUE("an infinite gimbal range comes back finite",
		           isfinite(thrustGimbalAngle(1.0f, inf_f)));
		CHECK_NEAR_F("...treated as no gimbal, not an infinite one",
		             thrustGimbalAngle(1.0f, inf_f), 0.0f, 1e-6f);
	}

	// -- thrustDirection: which way the reaction acts ----------------------------------
	{
		// An upright engine with no deflection pushes the rocket along its own +Y. If this
		// one is ever wrong the rocket drives itself into the pad.
		const vec2 up = thrustDirection(0.0f, 0.0f);
		CHECK_NEAR_F("undeflected engine pushes along +Y (x)", up.x, 0.0f, 1e-6f);
		CHECK_NEAR_F("undeflected engine pushes along +Y (y)", up.y, 1.0f, 1e-6f);

		// A positive gimbal is counter-clockwise, so the thrust vector tips towards -X.
		const vec2 ccw = thrustDirection(0.0f, PI_F * 0.5f);
		CHECK_NEAR_F("a +90 degree gimbal points along -X (x)", ccw.x, -1.0f, 1e-5f);
		CHECK_NEAR_F("a +90 degree gimbal points along -X (y)", ccw.y,  0.0f, 1e-5f);

		// The part's own mounting rotation and the gimbal add, so an engine bolted on at an
		// angle steers from where it is rather than from vertical.
		const vec2 sum = thrustDirection(PI_F * 0.25f, PI_F * 0.25f);
		CHECK_NEAR_F("mount rotation and gimbal add (x)", sum.x, -1.0f, 1e-5f);
		CHECK_NEAR_F("mount rotation and gimbal add (y)", sum.y,  0.0f, 1e-5f);

		// Still a unit vector at an awkward angle — the force magnitude must come from the
		// engine, never from a direction that quietly grew.
		const vec2 odd = thrustDirection(0.37f, -0.11f);
		CHECK_NEAR_F("the direction stays unit length",
		             v2Len(odd), 1.0f, 1e-6f);
	}

	// -- thrustResultant: the empty and degenerate cases --------------------------------
	{
		Wrench w = thrustResultant(NULL, 3, v2(0.0f, 0.0f));
		CHECK_NEAR_F("NULL array gives no force (x)", w.force.x, 0.0f, 1e-6f);
		CHECK_NEAR_F("NULL array gives no force (y)", w.force.y, 0.0f, 1e-6f);
		CHECK_NEAR_F("NULL array gives no torque",    w.torque,  0.0f, 1e-6f);

		ThrustPoint tp = { .at = v2(0.0f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 1000.0f };
		w = thrustResultant(&tp, 0, v2(0.0f, 0.0f));
		CHECK_NEAR_F("zero count gives no force", w.force.y, 0.0f, 1e-6f);
		w = thrustResultant(&tp, -2, v2(0.0f, 0.0f));
		CHECK_NEAR_F("negative count gives no force", w.force.y, 0.0f, 1e-6f);

		// An engine that is off: it is in the list, it contributes nothing.
		ThrustPoint off = { .at = v2(1.0f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 0.0f };
		w = thrustResultant(&off, 1, v2(0.0f, 0.0f));
		CHECK_NEAR_F("a shut-down engine adds no force",  w.force.y, 0.0f, 1e-6f);
		CHECK_NEAR_F("a shut-down engine adds no torque", w.torque,  0.0f, 1e-6f);
	}

	// -- thrustResultant: one engine on the centreline ----------------------------------
	{
		// The nominal case: one engine 4 m below the centre of mass, pushing straight up.
		// No torque, because the line of action passes through the centre.
		ThrustPoint tp = { .at = v2(0.0f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 120000.0f };
		const Wrench w = thrustResultant(&tp, 1, v2(0.0f, 0.0f));

		CHECK_NEAR_F("centreline engine, no side force", w.force.x, 0.0f, 1e-3f);
		CHECK_NEAR_F("centreline engine, full thrust up", w.force.y, 120000.0f, 1e-3f);
		CHECK_NEAR_F("centreline engine, no torque",      w.torque, 0.0f, 1e-2f);

		// And the axial helper reports the whole of it.
		CHECK_NEAR_F("axial thrust is the full force", thrustAxial(w), 120000.0f, 1e-3f);
	}

	// -- thrustResultant: THE SIGN. A gimballed engine below the centre of mass ---------
	{
		// This is the case the whole file exists for. Engine 4 m below the centre, deflected
		// by +0.1 rad (counter-clockwise). The nozzle swings counter-clockwise; the rocket
		// must pitch CLOCKWISE, i.e. NEGATIVE torque.
		const float f   = 120000.0f;
		const float ang = 0.1f;
		ThrustPoint tp = { .at = v2(0.0f, -4.0f), .dir = thrustDirection(0.0f, ang), .force = f };
		const Wrench w = thrustResultant(&tp, 1, v2(0.0f, 0.0f));

		CHECK_TRUE("a +gimbal below the CoM gives NEGATIVE torque", w.torque < 0.0f);

		// tau = r x F with r = (0,-4) and F = f*(-sin a, cos a):
		//   tau = r.x*F.y - r.y*F.x = 0 - (-4)*(-f sin a) = -4 f sin a
		CHECK_NEAR_F("and its size is r * F * sin(angle)",
		             w.torque, -4.0f * f * 0.09983342f, 1.0f);

		// The mirrored command mirrors the torque exactly.
		ThrustPoint mt = { .at = v2(0.0f, -4.0f), .dir = thrustDirection(0.0f, -ang), .force = f };
		const Wrench m = thrustResultant(&mt, 1, v2(0.0f, 0.0f));
		CHECK_TRUE("a -gimbal below the CoM gives POSITIVE torque", m.torque > 0.0f);
		CHECK_NEAR_F("and the two are equal and opposite",
		             m.torque, -w.torque, 1.0f);

		// The axial component is what damage.h wants, and it is LESS than the magnitude —
		// using the magnitude would over-report the stress on every join under gimbal.
		CHECK_NEAR_F("axial thrust falls off as cos(angle)",
		             thrustAxial(w), f * 0.99500417f, 1.0f);
		CHECK_TRUE("axial thrust is less than the engine's own force",
		           thrustAxial(w) < f);
	}

	// -- thrustResultant: an engine ABOVE the centre of mass flips the sign -------------
	{
		// The same deflection with the engine on the other side of the centre. A rocket that
		// has burnt its lower tanks dry moves its centre of mass DOWN past an engine, and
		// the steering reverses — which is a real behaviour and one that a test asserting
		// only "torque is negative" would have hidden.
		const float f = 120000.0f;
		ThrustPoint tp = { .at = v2(0.0f, 4.0f), .dir = thrustDirection(0.0f, 0.1f), .force = f };
		const Wrench w = thrustResultant(&tp, 1, v2(0.0f, 0.0f));

		CHECK_TRUE("the same gimbal ABOVE the CoM gives POSITIVE torque", w.torque > 0.0f);
	}

	// -- thrustResultant: the centre argument is really used ----------------------------
	{
		// The same engine, measured about a different centre, gives a different torque. If
		// this ever stops being true the centre has been ignored and every torque in the
		// game is about the craft ORIGIN rather than about the mass.
		ThrustPoint tp = { .at = v2(1.0f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 1000.0f };

		const Wrench about_origin = thrustResultant(&tp, 1, v2(0.0f, 0.0f));
		const Wrench about_engine = thrustResultant(&tp, 1, v2(1.0f, 0.0f));

		CHECK_NEAR_F("off-centre engine about the origin: r x F = 1 * 1000",
		             about_origin.torque, 1000.0f, 1e-2f);
		CHECK_NEAR_F("the same engine about its own line of action: none",
		             about_engine.torque, 0.0f, 1e-2f);
	}

	// -- thrustResultant: MULTI-ENGINE, which is 5.5's headline -------------------------
	{
		// Two engines, symmetric about the centreline, both upright. Forces add; the two
		// torques cancel exactly. A craft that yaws on the pad with symmetric engines is
		// this cancelling having failed.
		ThrustPoint pair[2] = {
			{ .at = v2(-1.5f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 120000.0f },
			{ .at = v2( 1.5f, -4.0f), .dir = v2(0.0f, 1.0f), .force = 120000.0f },
		};
		Wrench w = thrustResultant(pair, 2, v2(0.0f, 0.0f));
		CHECK_NEAR_F("two symmetric engines double the thrust", w.force.y, 240000.0f, 1e-3f);
		CHECK_NEAR_F("two symmetric engines cancel their torque", w.torque, 0.0f, 1e-2f);

		// One of the pair flames out. The survivor's torque is now unopposed, and the craft
		// yaws towards the dead side — the behaviour 4.4's per-engine application was for.
		pair[0].force = 0.0f;
		w = thrustResultant(pair, 2, v2(0.0f, 0.0f));
		CHECK_NEAR_F("one engine out leaves half the thrust", w.force.y, 120000.0f, 1e-3f);
		CHECK_TRUE("and an unopposed torque", w.torque != 0.0f);
		CHECK_NEAR_F("of exactly r x F", w.torque, 1.5f * 120000.0f, 1.0f);

		// DIFFERENTIAL THROTTLE: both engines lit, both upright, one pushing harder. This
		// is steering with no gimbal at all, and it must fall out of the same sum.
		pair[0].force = 100000.0f;
		pair[1].force = 120000.0f;
		w = thrustResultant(pair, 2, v2(0.0f, 0.0f));
		CHECK_NEAR_F("differential throttle still sums the force", w.force.y, 220000.0f, 1e-3f);
		CHECK_TRUE("and produces a torque towards the weaker side", w.torque > 0.0f);

		// GIMBALLING THE PAIR TOGETHER: both deflected the same way, so the forces stay
		// symmetric and the torques ADD rather than cancel. This is what a player holding
		// the stick over is actually asking for.
		const float ang = 0.1f;
		ThrustPoint both[2] = {
			{ .at = v2(-1.5f, -4.0f), .dir = thrustDirection(0.0f, ang), .force = 120000.0f },
			{ .at = v2( 1.5f, -4.0f), .dir = thrustDirection(0.0f, ang), .force = 120000.0f },
		};
		w = thrustResultant(both, 2, v2(0.0f, 0.0f));
		CHECK_TRUE("a gimballed pair still pitches the nose clockwise", w.torque < 0.0f);
		CHECK_NEAR_F("with twice one engine's torque",
		             w.torque, -2.0f * 4.0f * 120000.0f * 0.09983342f, 2.0f);
		// The side forces do NOT cancel — both nozzles point the same way, so the craft is
		// pushed sideways as well as pitched. That is correct and worth pinning down.
		CHECK_TRUE("and a real side force", both[0].dir.x < 0.0f && w.force.x < 0.0f);
	}
}
