// APSIS — the astronaut outside the rocket, host tests. P23.
//
// Every expected number below is hand-computed from sim/eva.h's constants, not recomputed
// from eva.c. That distinction is the whole value of the file: a test that re-ran the
// implementation's own arithmetic would stay green through a sign flip, and the sign is the
// one thing here that is easy to get wrong (see the header's SIGN CONVENTION note).
//
// The radius used throughout is a round 1000 m rather than a real planet's, so that "metres
// of ground" and "radians" convert by a factor the reader can do in their head: 1 m of ground
// is exactly 0.001 rad.

#include "test.h"

#include "sim/eva.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R 1000.0   // the test planet's radius, chosen so 1 m == 0.001 rad

// -------------------------------------------------------------------------------
// Reset and the closed hatch
// -------------------------------------------------------------------------------

static void test_eva_reset(void)
{
	Eva e;
	e.on = true; e.theta = 7.0; e.facing = -1.0f; e.step = 0.4f;
	evaReset(&e);

	CHECK_TRUE("reset puts the astronaut back inside", !e.on);
	CHECK_NEAR_D("reset clears the longitude", e.theta, 0.0, 1e-12);
	CHECK_NEAR_F("reset faces right", e.facing, 1.0f, 1e-6f);
	CHECK_NEAR_F("reset clears the stride", e.step, 0.0f, 1e-6f);

	// Walking while inside must do nothing at all. This is not a formality: worldUpdate
	// calls evaWalk from the same place every frame and relies on the module to ignore it.
	evaWalk(&e, 1.0f, 1.0f, R);
	CHECK_NEAR_D("a stick press inside the craft moves nothing", e.theta, 0.0, 1e-12);
	CHECK_TRUE("a stick press inside the craft does not open the hatch", !e.on);

	// And boarding while already aboard is a refusal, not a crash or a silent success.
	CHECK_TRUE("boarding while already aboard refuses", !evaBoard(&e, 0.0, R));
}

// -------------------------------------------------------------------------------
// Leaving the pod
// -------------------------------------------------------------------------------

static void test_eva_exit(void)
{
	Eva e;
	evaReset(&e);

	// Craft at theta = 2.0 rad. Screen-right is DECREASING theta, and EVA_EXIT_M is 5 m,
	// so the astronaut appears at 2.0 - 5/1000 = 1.995 rad. Written out rather than
	// derived from the constant, so a change to the sign shows up here as a failure.
	evaExit(&e, 2.0, R);
	CHECK_TRUE("the hatch opens", e.on);
	CHECK_NEAR_D("the astronaut steps out to SCREEN-RIGHT, i.e. lower theta",
	             e.theta, 1.995, 1e-9);
	CHECK_NEAR_F("stepping out faces right", e.facing, 1.0f, 1e-6f);

	// The arc back to the craft is the offset, and it is POSITIVE whichever side it is on.
	CHECK_NEAR_D("the arc back to the craft is the exit offset",
	             evaArcToCraft(&e, 2.0, R), 5.0, 1e-6);

	// Re-exiting must NOT teleport a walker home. Walk 3 m first, then try.
	evaWalk(&e, 1.0f, 3.0f / EVA_WALK_MPS, R);
	const double after_walk = e.theta;
	evaExit(&e, 2.0, R);
	CHECK_NEAR_D("re-exiting while already outside is ignored", e.theta, after_walk, 1e-12);
}

// -------------------------------------------------------------------------------
// Walking, and the sign that makes it right
// -------------------------------------------------------------------------------

static void test_eva_walk(void)
{
	Eva e;
	evaReset(&e);
	evaExit(&e, 0.0, R);
	const double start = e.theta;   // -0.005 rad

	// Full stick right for exactly one second covers EVA_WALK_MPS metres of ground, which
	// at R = 1000 is EVA_WALK_MPS/1000 radians, DOWNWARD.
	evaWalk(&e, 1.0f, 1.0f, R);
	CHECK_NEAR_D("full stick right walks screen-right, i.e. theta down",
	             e.theta, start - (double)EVA_WALK_MPS / R, 1e-9);
	CHECK_NEAR_F("walking right faces right", e.facing, 1.0f, 1e-6f);

	// And back the other way, which must land exactly where it started — the walk is
	// symmetric or the astronaut drifts every time the player wiggles the stick.
	evaWalk(&e, -1.0f, 1.0f, R);
	CHECK_NEAR_D("full stick left returns to the start", e.theta, start, 1e-9);
	CHECK_NEAR_F("walking left faces left", e.facing, -1.0f, 1e-6f);

	// Half stick is half the ground in the same time. A test worth having because the
	// obvious wrong implementation — normalise the stick, walk at full speed — passes
	// every check above it.
	const double before_half = e.theta;
	evaWalk(&e, 0.5f, 1.0f, R);
	CHECK_NEAR_D("half stick covers half the ground",
	             before_half - e.theta, 0.5 * (double)EVA_WALK_MPS / R, 1e-9);

	// A released stick moves nothing AND leaves the facing alone: an astronaut who snapped
	// back to a default heading on every stop would flicker on every step.
	const double before_stop = e.theta;
	evaWalk(&e, 0.0f, 1.0f, R);
	CHECK_NEAR_D("a released stick walks nowhere", e.theta, before_stop, 1e-12);
	CHECK_NEAR_F("a released stick keeps the last facing", e.facing, 1.0f, 1e-6f);

	// dt of zero likewise. worldUpdate can hand one over on the frame a load finishes.
	evaWalk(&e, 1.0f, 0.0f, R);
	CHECK_NEAR_D("a zero dt walks nowhere", e.theta, before_stop, 1e-12);
}

static void test_eva_stride(void)
{
	Eva e;
	evaReset(&e);
	evaExit(&e, 0.0, R);
	CHECK_NEAR_F("a fresh hatch starts on a clean stride", e.step, 0.0f, 1e-6f);

	// Exactly one stride's worth of ground puts the phase back at zero, having wrapped.
	// EVA_STRIDE_M metres at EVA_WALK_MPS takes EVA_STRIDE_M/EVA_WALK_MPS seconds.
	evaWalk(&e, 1.0f, EVA_STRIDE_M / EVA_WALK_MPS, R);
	CHECK_NEAR_F("one stride of ground wraps the phase to zero", e.step, 0.0f, 1e-4f);

	// Half a stride is half the phase — and it is DISTANCE that does it, so half stick for
	// twice the time gets to the same place. That equivalence is the property the header
	// claims and the reason `step` is not simply advanced by dt.
	Eva a, b;
	evaReset(&a); evaExit(&a, 0.0, R);
	evaReset(&b); evaExit(&b, 0.0, R);
	evaWalk(&a, 1.0f, 0.5f * EVA_STRIDE_M / EVA_WALK_MPS, R);
	evaWalk(&b, 0.5f, 1.0f * EVA_STRIDE_M / EVA_WALK_MPS, R);
	CHECK_NEAR_F("the stride is driven by distance, not by time", a.step, b.step, 1e-4f);
	CHECK_NEAR_F("half a stride is half the phase", a.step, 0.5f, 1e-4f);

	// Walking BACKWARDS still advances the cycle: legs swing either way, and a negative
	// phase would index the draw code's sine off the end of its intended range.
	const float was = a.step;
	evaWalk(&a, -1.0f, 0.25f * EVA_STRIDE_M / EVA_WALK_MPS, R);
	CHECK_TRUE("walking backwards still advances the stride", a.step > was);
	CHECK_TRUE("the stride phase stays inside 0..1", a.step >= 0.0f && a.step < 1.0f);
}

// -------------------------------------------------------------------------------
// Boarding
// -------------------------------------------------------------------------------

static void test_eva_board(void)
{
	Eva e;
	evaReset(&e);
	evaExit(&e, 0.0, R);

	// Straight back in from the exit offset. EVA_BOARD_M is larger than EVA_EXIT_M
	// precisely so that this press cannot fail; see the header.
	CHECK_TRUE("boarding from the exit offset works", evaBoard(&e, 0.0, R));
	CHECK_TRUE("boarding puts the astronaut inside", !e.on);

	// Out again, then walk well past the boarding radius. EVA_BOARD_M is 7 m and the
	// astronaut starts 5 m out, so 10 m further right is 15 m away.
	evaExit(&e, 0.0, R);
	evaWalk(&e, 1.0f, 10.0f / EVA_WALK_MPS, R);
	CHECK_NEAR_D("the walk really did put 15 m of ground between them",
	             evaArcToCraft(&e, 0.0, R), 15.0, 1e-6);
	CHECK_TRUE("boarding from out of range refuses", !evaBoard(&e, 0.0, R));
	CHECK_TRUE("a refused boarding leaves the astronaut outside", e.on);

	// The boundary itself. At exactly EVA_BOARD_M the press is accepted — "> BOARD_M"
	// refuses, so the radius is inclusive, and pinning that stops a later tidy-up from
	// silently making the last centimetre unreachable.
	//
	// The longitude is SET rather than walked to. Walking there was the first attempt and
	// it went red: two metres of ground at a float dt of (7-5)/2.4 lands a few hundred
	// nanometres past seven, so `> EVA_BOARD_M` refused and the failure was the test's
	// arithmetic rather than the code's. A boundary check has to be able to stand ON the
	// boundary, which means putting it there exactly.
	evaReset(&e);
	evaExit(&e, 0.0, R);
	e.theta = -(double)EVA_BOARD_M / R;
	CHECK_NEAR_D("standing exactly on the boarding radius",
	             evaArcToCraft(&e, 0.0, R), (double)EVA_BOARD_M, 1e-9);
	CHECK_TRUE("the boarding radius itself is close enough", evaBoard(&e, 0.0, R));

	// And a hair outside it is not. Without this the check above would pass against a
	// boarding test that had no radius at all.
	evaReset(&e);
	evaExit(&e, 0.0, R);
	e.theta = -((double)EVA_BOARD_M + 0.01) / R;
	CHECK_TRUE("one centimetre past the radius refuses", !evaBoard(&e, 0.0, R));
}

// -------------------------------------------------------------------------------
// The seam, and the divide-by-zero
// -------------------------------------------------------------------------------

static void test_eva_wrap(void)
{
	Eva e;
	evaReset(&e);

	// An astronaut just BELOW the zero meridian and a craft just above it are two metres
	// apart, not two planetary circumferences. Without the wrap this reads as 6283 m and
	// the player can never board, which is the exact bug a walker would hit by strolling
	// once round a small moon.
	//
	// The craft's longitude is written as 2*pi + 0.001 and NOT as 2*pi - 0.001. The second
	// form was the first attempt and it measured zero, correctly: 2*pi - 0.001 IS -0.001,
	// so both were standing in the same spot and there was no gap to take the short way
	// round. A wrap test whose two points are the same point proves nothing.
	evaExit(&e, 0.0, R);
	e.theta = -0.001;         // 1 m screen-right of the meridian
	CHECK_NEAR_D("the arc takes the short way round the planet",
	             evaArcToCraft(&e, 2.0 * M_PI + 0.001, R), 2.0, 1e-6);
	CHECK_TRUE("a craft one wrap away is still boardable", evaBoard(&e, 2.0 * M_PI + 0.001, R));

	// A zero radius must not produce an infinity. The world hands one over on the frame
	// before a primary is adopted, and an astronaut whose theta went to inf never comes
	// back — the arc is inf forever and boarding is impossible for the rest of the session.
	evaReset(&e);
	evaExit(&e, 0.0, 0.0);
	CHECK_TRUE("a zero radius does not produce a non-finite longitude", isfinite(e.theta));
	evaWalk(&e, 1.0f, 1.0f, 0.0);
	CHECK_TRUE("walking on a zero radius stays finite", isfinite(e.theta));
	CHECK_TRUE("the arc on a zero radius stays finite",
	           isfinite(evaArcToCraft(&e, 0.0, 0.0)));

	// And a NULL is a no-op rather than a fault: worldReset can run before the craft
	// exists, and every other sim module in this project tolerates the same call.
	evaReset(NULL);
	evaExit(NULL, 0.0, R);
	evaWalk(NULL, 1.0f, 1.0f, R);
	CHECK_TRUE("a NULL astronaut cannot be boarded", !evaBoard(NULL, 0.0, R));
	CHECK_NEAR_D("a NULL astronaut has no arc", evaArcToCraft(NULL, 0.0, R), 0.0, 1e-12);
}

void test_eva(void)
{
	printf("\n-- eva (P23) --\n");
	test_eva_reset();
	test_eva_exit();
	test_eva_walk();
	test_eva_stride();
	test_eva_board();
	test_eva_wrap();
}
