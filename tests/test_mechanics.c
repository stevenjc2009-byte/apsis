// APSIS — parachutes and landing legs, host tests. Phase 6.
//
// Same discipline as test_aero.c: every expected number below is hand-computed from the
// constants in sim/mechanics.h with a calculator, not recomputed from the code. Where a
// check pins a DERIVATION rather than a value (the safe-speed gate), the arithmetic of
// the derivation is written out next to it, because a test that only re-runs the header's
// formula would pass even if the header's reasoning were nonsense.
//
// Everything here runs against the pure module: no Box2D, no craft, no atmosphere struct.
// That is the point of mechanics.h taking explicit numbers, and it means this file needs
// no fixture beyond a few local structs.

#include "test.h"

#include <math.h>   // P24: NAN and isnan, for the hostile-input suite at the bottom

#include "sim/mechanics.h"

// -------------------------------------------------------------------------------
// Deployment gates
// -------------------------------------------------------------------------------

static void test_chute_gates(void)
{
	// A normal descent state: inside the atmosphere, well under the cap.
	CHECK_TRUE("gate opens under both limits",
	           mechChuteCanDeploy(1000.0f, 100.0f));

	// Altitude is STRICTLY below 300 km — the boundary itself refuses, because "below"
	// was the spec and an inclusive boundary would let a chute command issued at the
	// ceiling claim to be somewhere it is not.
	CHECK_TRUE("gate refuses above the altitude ceiling",
	           !mechChuteCanDeploy(300001.0f, 100.0f));
	CHECK_TRUE("the altitude ceiling itself refuses",
	           !mechChuteCanDeploy(MECH_CHUTE_MAX_ALTITUDE, 100.0f));
	CHECK_TRUE("just under the ceiling is fine",
	           mechChuteCanDeploy(MECH_CHUTE_MAX_ALTITUDE - 1.0f, 100.0f));

	// Airspeed likewise strictly below. 250 m/s is the derived glow-margin cap; see the
	// derivation pin further down for why THAT number and not another.
	CHECK_TRUE("gate refuses at the airspeed cap",
	           !mechChuteCanDeploy(299999.0f, MECH_CHUTE_SAFE_SPEED));
	CHECK_TRUE("gate refuses above the airspeed cap",
	           !mechChuteCanDeploy(299999.0f, 400.0f));
	CHECK_TRUE("just under the airspeed cap is fine",
	           mechChuteCanDeploy(299999.0f, MECH_CHUTE_SAFE_SPEED - 1.0f));
}

// -------------------------------------------------------------------------------
// State machine: PACKED -> DROGUE -> FULL
// -------------------------------------------------------------------------------

static void test_chute_state(void)
{
	MechChuteState cs = { MECH_CHUTE_PACKED, 0.0f };

	// Still air for the whole of this suite: nothing here is about the P18 rip limit, and
	// a zero density means the rip check cannot fire whatever else the state does. The rip
	// gets its own suite below, where it is the only variable.
	const float STILL = 0.0f;
	const float VAC   = 0.0f;

	// Packed contributes nothing and goes nowhere on its own: time alone must never
	// open a canopy — deployment is a command's job (see mechanics.c).
	CHECK_TRUE("packed has no area", mechChuteArea(&cs, 150.0f) == 0.0f);
	mechChuteUpdate(&cs, STILL, VAC, 100.0f);
	CHECK_EQ_INT("time alone cannot deploy a packed chute", cs.phase,
	             MECH_CHUTE_PACKED);

	// Refused commands change nothing.
	CHECK_TRUE("too fast is refused",
	           !mechChuteTryDeploy(&cs, 1000.0f, MECH_CHUTE_SAFE_SPEED + 10.0f));
	CHECK_EQ_INT("refusal leaves the chute packed", cs.phase, MECH_CHUTE_PACKED);

	// The happy path: PACKED -> DROGUE, and the timer starts from zero.
	CHECK_TRUE("deployment accepted under the gates",
	           mechChuteTryDeploy(&cs, 1000.0f, 100.0f));
	CHECK_EQ_INT("deployment enters DROGUE", cs.phase, MECH_CHUTE_DROGUE);

	// P18: the canopy is NOT a quarter of the declared area the instant the command lands.
	// It is a bag being pulled out of a can. Nothing has been ticked yet, so it is nothing.
	CHECK_TRUE("a just-commanded canopy has not filled yet",
	           mechChuteArea(&cs, 150.0f) == 0.0f);

	// A fifth of a second later it has, and it settles on EXACTLY the quarter the old
	// step-with-the-phase code snapped to — 0.5 linear, squared. MECH_CHUTE_INFLATE_RATE is
	// 4.5/s, so 0.5 takes 1/9 s and twelve 60 Hz ticks is comfortably past it; the ease
	// lands ON the stop rather than near it, which is why == is the right comparison here.
	for (int i = 0; i < 12; i++)
		mechChuteUpdate(&cs, STILL, VAC, 1.0f / 60.0f);
	CHECK_TRUE("drogue settles at a quarter of the declared canopy",
	           mechChuteArea(&cs, 150.0f) == 37.5f);

	// Re-deploying mid-drogue is refused: the drogue IS deployed.
	CHECK_TRUE("re-deploy during drogue is refused",
	           !mechChuteTryDeploy(&cs, 100.0f, 50.0f));
	CHECK_EQ_INT("drogue survives a refused re-deploy", cs.phase, MECH_CHUTE_DROGUE);

	// Just under 2.5 s of drogue IN TOTAL, still drogue. The twelve filling ticks above
	// were drogue time too, so what is left is the delay minus the 0.2 s already spent.
	mechChuteUpdate(&cs, STILL, VAC, MECH_CHUTE_FULL_DELAY - 0.2f - 0.01f);
	CHECK_EQ_INT("drogue holds until the delay elapses", cs.phase, MECH_CHUTE_DROGUE);

	// Crossing it opens the main canopy.
	mechChuteUpdate(&cs, STILL, VAC, 0.02f);
	CHECK_EQ_INT("FULL arrives once the delay is spent", cs.phase, MECH_CHUTE_FULL);

	// AND THIS IS THE P18 FIX. On the tick the phase changed, the area has NOT quadrupled.
	// It used to: mechChuteArea read the phase, so the drag force multiplied by exactly
	// 1/MECH_CHUTE_DROGUE_FRACTION inside one 1/60 s substep, which is the one input an
	// explicit integrator cannot take. Now the main canopy fills at the rate the drogue did.
	CHECK_TRUE("the main canopy does not snap to full area",
	           mechChuteArea(&cs, 150.0f) < 150.0f * 0.5f);

	for (int i = 0; i < 12; i++)
		mechChuteUpdate(&cs, STILL, VAC, 1.0f / 60.0f);
	CHECK_TRUE("full canopy settles at the whole declared area",
	           mechChuteArea(&cs, 150.0f) == 150.0f);

	// FULL is terminal: more updates neither revert nor re-time it.
	mechChuteUpdate(&cs, STILL, VAC, 100.0f);
	CHECK_EQ_INT("full is terminal", cs.phase, MECH_CHUTE_FULL);

	// And a NULL state must simply survive, matching the module's other guards.
	//
	// SMOKE TEST, not a falsifiable check: mechChuteUpdate(MechChuteState *cs, ...) has
	// exactly one pointer parameter, it is what is NULL here, and the function's only
	// job with it is `if (!cs) return;` (sim/mechanics.c). There is no OTHER pointer,
	// return value, or static/global state for the guard to leave a trace in — nothing
	// this call touches survives past the `return` for a later CHECK to read back. The
	// one real way this guard can fail is a crash, and a literal argument cannot turn a
	// crash into a red CHECK line (the process is gone before the next line runs); the
	// suite's own exit code / abrupt stop is what would catch that, not this assertion.
	// This line exists so the call site is exercised at all, and to document why a
	// smarter literal was deliberately not written here.
	mechChuteUpdate(NULL, STILL, VAC, 1.0f);
	CHECK_TRUE("NULL update is tolerated (smoke test — see comment above)", 1);
}

// -------------------------------------------------------------------------------
// Drag: F = 0.5 * rho * v^2 * Cd * A(phase), opposite the velocity
// -------------------------------------------------------------------------------

static void test_chute_drag(void)
{
	const MechChuteState packed = { MECH_CHUTE_PACKED, 0.0f };
	const vec2 zero_f = mechChuteDrag(&packed, 150.0f, v2(0.0f, -10.0f), 1.225f);
	CHECK_NEAR_F("packed chute makes no drag", v2Len(zero_f), 0.0f, 0.0f);

	// SETTLED canopies: phase, seconds in phase, and the inflation fraction that phase
	// commands. P18 made mechChuteArea read the third field, so a drogue written without it
	// is a canopy that has been commanded and has not yet filled — which is a real state,
	// and not the one these hand-computed force numbers are about. The two fractions are
	// the module's own constants rather than 0.5 and 1.0 spelled out, so a change to either
	// fails here instead of quietly moving every force below.
	const MechChuteState drogue = { MECH_CHUTE_DROGUE, 1.0f, MECH_CHUTE_DROGUE_SCALE };
	const MechChuteState full   = { MECH_CHUTE_FULL,   1.0f, 1.0f };

	// No air, no force — the same guard aeroDrag keeps, so the normalise can never
	// divide by nothing.
	const vec2 vacuum = mechChuteDrag(&drogue, 150.0f, v2(0.0f, -10.0f), 0.0f);
	CHECK_NEAR_F("no density means no drag", v2Len(vacuum), 0.0f, 0.0f);

	// No motion, nothing to oppose.
	const vec2 parked = mechChuteDrag(&full, 150.0f, v2(0.0f, 0.0f), 1.225f);
	CHECK_NEAR_F("no velocity means no drag", v2Len(parked), 0.0f, 0.0f);

	// Hand-computed: drogue area 150 * 0.25 = 37.5 m^2, sea-level air, 10 m/s straight
	// down. F = 0.5 * 1.225 * 10^2 * 1.4 * 37.5 = 3215.625 N, straight UP.
	const vec2 down = mechChuteDrag(&drogue, 150.0f, v2(0.0f, -10.0f), 1.225f);
	CHECK_NEAR_F("drogue magnitude (hand-computed)", down.y, 3215.625f, 0.01f);
	CHECK_NEAR_F("straight fall gets no sideways force", down.x, 0.0f, 0.000001f);

	// Quadratic in speed: twice as fast, four times the force.
	// 0.5 * 1.225 * 20^2 * 1.4 * 37.5 = 12862.5 N.
	const vec2 faster = mechChuteDrag(&drogue, 150.0f, v2(0.0f, -20.0f), 1.225f);
	CHECK_NEAR_F("drag grows with v^2", faster.y, 12862.5f, 0.04f);

	// Linear in density: twice the air, twice the force.
	// 0.5 * 2.45 * 10^2 * 1.4 * 37.5 = 6431.25 N.
	const vec2 thicker = mechChuteDrag(&drogue, 150.0f, v2(0.0f, -10.0f), 2.45f);
	CHECK_NEAR_F("drag grows linearly with density", thicker.y, 6431.25f, 0.01f);

	// Direction is OPPOSITE the velocity, whatever way it points. Velocity (3, -4),
	// speed 5, full canopy 150: F = 0.5 * 1.225 * 5^2 * 1.4 * 150 = 3215.625 N along
	// (-3, +4)/5 = (-1929.375, +2572.5).
	const vec2 across = mechChuteDrag(&full, 150.0f, v2(3.0f, -4.0f), 1.225f);
	CHECK_NEAR_F("opposing force x (hand-computed)", across.x, -1929.375f, 0.01f);
	CHECK_NEAR_F("opposing force y (hand-computed)", across.y, 2572.5f, 0.01f);
}

// -------------------------------------------------------------------------------
// The safe-speed gate, pinned to the heating numbers it was derived from
// -------------------------------------------------------------------------------

static void test_safe_speed_derivation(void)
{
	// The glow power budget, straight out of heating.h's equilibrium solved for P/m:
	// T_glow = INTO_CRAFT * P / (m * SKIN_C * COOL)  =>  P/m = 300 * 9 * 0.05 / 0.02
	//        = 6750 W per kilogram.
	const float budget = HEAT_GLOW_T * HEAT_SKIN_C * HEAT_COOL / HEAT_INTO_CRAFT;
	CHECK_NEAR_F("glow power budget is 6750 W/kg", budget, 6750.0f, 0.001f);

	// The reference hull from the derivation: the lightest sensible chute craft,
	// parachute_small + wet tank_tiny + engine_small = 60 + 1000 + 300 kg, presenting
	// Cd*A = 2.0 m * 0.30 = 0.6. At the deployment cap, in the densest air there is,
	// its OWN hull must sit under the budget — the canopy only ever adds to this.
	const float v     = MECH_CHUTE_SAFE_SPEED;
	const float p_ref = 0.5f * 1.225f * v * v * v * 0.6f / 1360.0f;
	CHECK_TRUE("hull drag power at the cap stays under the glow budget",
	           p_ref < budget);

	// And the speed at which that hull would REACH the budget — the cube root of the
	// budget rearranged — must be above the cap, which is the whole claim the constant
	// makes. Hand-checked: ~292 m/s.
	const float v_glow = cbrtf(2.0f * budget * 1360.0f / (1.225f * 0.6f));
	CHECK_TRUE("glow-onset speed sits above the deployment cap", v_glow > v);
}

// -------------------------------------------------------------------------------
// Landing leg spring-damper
// -------------------------------------------------------------------------------

static void test_leg_force(void)
{
	// Pure spring: k * pen with no closing motion. 320000 * 0.1 = 32000 N.
	CHECK_NEAR_F("spring alone (hand-computed)",
	             mechLegGroundForce(0.1f, 0.0f), 32000.0f, 0.001f);

	// Spring plus damper while CLOSING: the damper resists the compression, so the slam
	// is the HARDER arrival, never the softer one. 320000 * 0.25 + 18000 * 1 = 98000 N.
	CHECK_NEAR_F("closing adds damper force (hand-computed)",
	             mechLegGroundForce(0.25f, 1.0f), 98000.0f, 0.001f);
	CHECK_TRUE("a slam is never gentler than a set-down at the same depth",
	           mechLegGroundForce(0.25f, 10.0f) > mechLegGroundForce(0.25f, 0.0f));

	// Extending back out subtracts the same term — and once extension outruns the
	// spring the strut must LET GO rather than pull: 320000 * 0.01 - 18000 * 3 < 0.
	CHECK_NEAR_F("fast extension releases the foot",
	             mechLegGroundForce(0.01f, -3.0f), 0.0f, 0.0f);

	// No touch, no force, however hard the approach.
	CHECK_NEAR_F("clear foot makes no force",
	             mechLegGroundForce(0.0f, 7.0f), 0.0f, 0.0f);
	CHECK_NEAR_F("negative depth is clear too",
	             mechLegGroundForce(-0.05f, 7.0f), 0.0f, 0.0f);
}

// Settles a sample impact WITHOUT OSCILLATION: one foot carrying a 1000 kg lander that
// touches down at 7 m/s — the speed data/parts.txt's strength analysis calls survivable.
// Integrated here with semi-implicit Euler at the game's own fixed substep, which is the
// scheme Box2D effectively applies the force with; if the constants were tuned past what
// explicit stepping tolerates, THIS is where it would show up.
static void test_leg_settles(void)
{
	const float m    = 1000.0f;
	const float dt   = 1.0f / 60.0f;
	const float g    = 9.81f;
	const float y_eq = m * g / MECH_LEG_SPRING_K;   // static squat: mg/k = 3.066 cm

	float y = 0.0f;      // compression depth, metres, positive into the ground
	float v = 7.0f;      // closing speed, metres per second, positive downward
	float peak = 0.0f;
	int   hard_flips = 0;
	int   quiet = 0;     // consecutive tail steps with no measurable motion

	for (int i = 0; i < 360; i++) {          // six simulated seconds
		const float f = mechLegGroundForce(y, v);
		const float a = g - f / m;

		const float v_before = v;
		v += a * dt;                     // semi-implicit: velocity first...
		if (((v_before > 0.0f) != (v > 0.0f)) && fabsf(v) > 0.01f)
			hard_flips++;
		y += v * dt;                     // ...then position with the NEW velocity
		if (y < 0.0f)
			y = 0.0f;                // the foot has left the ground; free flight
		if (y > peak)
			peak = y;

		// The tail check is the actual "without oscillation" claim. A foot that has
		// truly settled sits still; an underdamped or numerically unstable one keeps
		// producing measurable motion forever, however small each hop looks.
		if (fabsf(v) < 0.005f && fabsf(y - y_eq) < 0.002f)
			quiet++;
		else
			quiet = 0;
	}

	// Energy bound: with every impact arriving at 7 m/s, spring ALONE could never push
	// the squat past sqrt(m*v0^2/k) = 39.1 cm — the damper only removes more. Bottoming
	// out the 0.8 m strut would mean the design numbers are lies.
	CHECK_TRUE("impact stays inside the spring-only energy bound",
	           peak <= sqrtf(m * 49.0f / MECH_LEG_SPRING_K));
	CHECK_TRUE("impact never bottoms out the strut", peak <= MECH_LEG_REACH);

	// Without oscillation, in the two senses that matter: the response above a noise
	// floor is ONE rebound (down, up, coming back, done — measured at ~0.76 m/s off the
	// first touch, ~0.07 off the second), not a sustained ring; and the last two seconds
	// of the run are dead still at the static squat. Counting raw zero-crossings instead
	// would count the float dust once |v| drops below 1e-15: a craft at rest alternately
	// a hair above and below true rest is rest, not ringing.
	CHECK_TRUE("response is a single rebound, not a ring", hard_flips <= 4);
	CHECK_TRUE("the tail is quiescent", quiet >= 120);

	// Settled: sitting at the static squat height, essentially motionless, well before
	// the six seconds are out.
	CHECK_NEAR_F("settled onto the static squat", y, y_eq, 0.002f);
	CHECK_NEAR_F("velocity fully arrested", v, 0.0f, 0.02f);
}

// -------------------------------------------------------------------------------
// LEG DEPLOY (P14): the extension fraction's animation
// -------------------------------------------------------------------------------

static void test_leg_step(void)
{
	const float dt          = 1.0f / 60.0f;
	const float cruise_step = MECH_LEG_RATE * dt;   // 1.5/60 = 0.025 of travel, exactly

	// Outside the ease band the strut simply cruises: one substep buys RATE*dt of
	// travel, deploying or retracting alike — folding is the same mechanism backwards,
	// so the speeds must agree. Both starts are mid-travel so neither is inside the
	// band (a retract from 0.1 would be — it is already near its stop).
	CHECK_NEAR_F("deploying cruises at RATE per second",
	             mechLegStep(0.50f, true, dt) - 0.50f, cruise_step, 0.000001f);
	CHECK_NEAR_F("retracting cruises at the same speed",
	             0.50f - mechLegStep(0.50f, false, dt), cruise_step, 0.000001f);

	// And a retract that STARTS inside the band is eased exactly like the deploy case
	// below: at remain = 0.10 one substep buys RATE * sqrt(0.10/EASE) * dt = 0.015811.
	CHECK_NEAR_F("an early retract is eased too (hand-computed)",
	             0.10f - mechLegStep(0.10f, false, dt),
	             MECH_LEG_RATE * dt * sqrtf(0.10f / MECH_LEG_EASE), 0.000001f);

	// The EASE-OUT, pinned as the physics story it tells rather than as a curve someone
	// liked: inside the band the speed is uniform deceleration to zero AT the stop,
	// v(remain) = RATE * sqrt(remain/EASE). At remain = 0.10 that is
	// 1.5 * sqrt(0.10/0.25) = 0.9487 fractions/s, so one substep buys 0.015811.
	const float late_a = mechLegStep(0.90f, true, dt);
	CHECK_NEAR_F("ease is constant deceleration (hand-computed)",
	             late_a - 0.90f,
	             MECH_LEG_RATE * dt * sqrtf(0.10f / MECH_LEG_EASE), 0.000001f);

	// ...and because that speed falls monotonically in the remaining distance,
	// consecutive steps INSIDE the band each buy strictly less than the one before.
	const float late_b = mechLegStep(late_a, true, dt);
	const float late_c = mechLegStep(late_b, true, dt);
	CHECK_TRUE("deltas shrink near the end",
	           (late_b - late_a) < (late_a - 0.90f)
	           && (late_c - late_b) < (late_b - late_a));

	// Arrival. Hand-computed total: cruise covers 1 - EASE at RATE (30 substeps) and
	// braking covers EASE under constant deceleration to zero (2*EASE/RATE analytic =
	// another 20), so (1+EASE)/RATE = 0.833 s — 50 substeps at 60 Hz, plus at most the
	// one frame the final snap lands in and a little float dust. A floor matters too:
	// an implementation that snaps instantly would pass any ceiling-only check.
	float f = 0.0f;
	int   frames = 0;
	while (f < 1.0f && frames < 400) {
		f = mechLegStep(f, true, dt);
		frames++;
	}
	CHECK_TRUE("deployment reaches EXACTLY 1.0", f == 1.0f);
	CHECK_TRUE("arrival lands in the expected window", frames >= 45 && frames <= 53);

	// Retracting mirrors deploying frame for frame: same rate, same ease, same window.
	float r = 1.0f;
	int   rframes = 0;
	while (r > 0.0f && rframes < 400) {
		r = mechLegStep(r, false, dt);
		rframes++;
	}
	CHECK_TRUE("retract reaches EXACTLY 0.0", r == 0.0f);
	CHECK_TRUE("retract timing mirrors deploy", rframes >= 45 && rframes <= 53);

	// Never outside [0..1], whatever dt does. A warp frame hands craftBodyStep dt of
	// whole seconds, and a slow-motion host run may feed 1/240ths; every combination of
	// start fraction and target must stay inside the range the renderer scales with.
	static const float dts[] = { 1.0f / 240.0f, dt, 0.05f, 0.5f, 3.0f };
	bool in_range = true;
	for (int ti = 0; ti < (int)(sizeof(dts) / sizeof(dts[0])); ti++) {
		for (float s = 0.0f; s <= 1.0001f; s += 0.037f) {
			float up   = s;
			float down = s;
			for (int k = 0; k < 64; k++) {
				up   = mechLegStep(up, true,  dts[ti]);
				down = mechLegStep(down, false, dts[ti]);
				if (!(up >= 0.0f && up <= 1.0f)) in_range = false;
				if (!(down >= 0.0f && down <= 1.0f)) in_range = false;
			}
		}
	}
	CHECK_TRUE("the fraction never leaves [0..1]", in_range);

	// Holding: at either end stop the step is an exact no-Op however long dt is — this
	// is what lets the draw path compare against literal 0/1 and skip geometry.
	CHECK_NEAR_F("holds at deployed", mechLegStep(1.0f, true, 2.0f), 1.0f, 0.0f);
	CHECK_NEAR_F("holds at packed", mechLegStep(0.0f, false, 2.0f), 0.0f, 0.0f);

	// And a non-positive dt moves nothing — a paused frame is not a teleport.
	CHECK_NEAR_F("zero dt is a no-op", mechLegStep(0.3f, true, 0.0f), 0.3f, 0.0f);
}

// -------------------------------------------------------------------------------
// P17: the canopy's appearance — inflation and wobble
//
// Steve's audit ask was that parachutes "actually function, deploy, have an animation, and
// wobble". Functioning and deploying were already covered by the three suites above and are
// deliberately untouched. These two are the new half, and the FIRST thing checked here is
// that adding them did not move the drag — the wobble is a drawing, not a force, and a
// version of it that fed back into mechChuteArea would change flight behaviour steve did not
// ask to have changed.
// -------------------------------------------------------------------------------

static void test_chute_animation(void)
{
	printf("\n-- P17: canopy inflation --\n");

	MechChuteState cs = { 0 };

	// Still air throughout — see test_chute_state. The inflation is what is under test here
	// and the rip limit must not be able to interfere with it.
	const float STILL = 0.0f;
	const float VAC   = 0.0f;

	// A packed canopy has no size, and never grows on its own however long it is stepped.
	// Deployment is a command's job — the same contract mechChuteUpdate keeps for the phase.
	CHECK_NEAR_F("a packed canopy is not inflated", mechChuteInflation(&cs), 0.0f, 0.0f);
	for (int i = 0; i < 200; i++)
		mechChuteUpdate(&cs, STILL, VAC, 1.0f / 60.0f);
	CHECK_NEAR_F("and stays that way for three seconds of stepping",
	             mechChuteInflation(&cs), 0.0f, 0.0f);

	// THE SETTLED AREAS ARE UNCHANGED, and that is the whole claim P18 has to make about not
	// having moved the flight model. MECH_CHUTE_DROGUE_FRACTION is 0.25, so a 100 m^2 canopy
	// settled at drogue is 25 m^2 — the same number the three suites above have pinned since
	// P6, now arrived at by squaring an inflation fraction instead of by reading a phase.
	cs.phase = MECH_CHUTE_DROGUE;
	for (int i = 0; i < 60; i++)
		mechChuteUpdate(&cs, STILL, VAC, 1.0f / 60.0f);
	CHECK_NEAR_F("a settled drogue is still a quarter of the canopy",
	             mechChuteArea(&cs, 100.0f), 25.0f, 0.001f);

	// The canopy's size is the square root of its area fraction, because area goes as the
	// square of a linear dimension: sqrt(0.25) = 0.5. A canopy at 0.25 of full width would
	// be a quarter the width for a quarter the area, which is wrong by a factor of two.
	CHECK_NEAR_F("a settled drogue is half size", mechChuteInflation(&cs), 0.5f, 0.001f);

	// Full: the same rate carries it the rest of the way, and it ARRIVES exactly rather than
	// creeping. Both the draw path and mechChuteArea compare against literal 1 — mechanics.h
	// says so — so "near enough" is not the same answer.
	cs.phase = MECH_CHUTE_FULL;
	for (int i = 0; i < 60; i++)
		mechChuteUpdate(&cs, STILL, VAC, 1.0f / 60.0f);
	CHECK_NEAR_F("a settled full canopy is exactly 1", mechChuteInflation(&cs), 1.0f, 0.0f);
	CHECK_NEAR_F("and the full area is the full area",
	             mechChuteArea(&cs, 100.0f), 100.0f, 0.001f);

	// THE ANIMATION IS AN ANIMATION. The thing steve actually asked for is that it is not a
	// snap: at MECH_CHUTE_INFLATE_RATE = 4.5 per second, going 0 -> 0.5 takes 0.111 s, which
	// is between six and seven frames at 60 Hz. One frame in it must be part way — a snap
	// would already be at 0.5, and this check is what tells them apart.
	{
		MechChuteState a = { 0 };
		a.phase = MECH_CHUTE_DROGUE;
		mechChuteUpdate(&a, STILL, VAC, 1.0f / 60.0f);
		const float f1 = mechChuteInflation(&a);
		CHECK_TRUE("one frame in, the canopy is part way open", f1 > 0.0f && f1 < 0.5f);
		CHECK_NEAR_F("and it moved by exactly one frame of the rate",
		             f1, 4.5f / 60.0f, 0.001f);

		// P18. And the AREA is part way too, which is the half of it that reaches the
		// solver. A quarter of the way open in linear size is a sixteenth of the area, so
		// this is emphatically not "nearly the drogue's 25 m^2" — the ramp is real.
		CHECK_TRUE("and so is the area the physics sees",
		           mechChuteArea(&a, 100.0f) > 0.0f && mechChuteArea(&a, 100.0f) < 5.0f);
	}

	// A zero dt is a paused frame and moves nothing.
	{
		MechChuteState a = { 0 };
		a.phase   = MECH_CHUTE_FULL;
		a.inflate = 0.4f;
		mechChuteUpdate(&a, STILL, VAC, 0.0f);
		CHECK_NEAR_F("a paused frame does not inflate a canopy",
		             mechChuteInflation(&a), 0.4f, 0.0f);
	}

	// Returning to packed collapses it, rather than leaving it hanging open for ever.
	{
		MechChuteState a = { 0 };
		a.inflate = 1.0f;
		a.phase   = MECH_CHUTE_PACKED;
		for (int i = 0; i < 60; i++)
			mechChuteUpdate(&a, STILL, VAC, 1.0f / 60.0f);
		CHECK_NEAR_F("a re-packed canopy collapses to nothing",
		             mechChuteInflation(&a), 0.0f, 0.0f);
		CHECK_TRUE("and brakes nothing while it does",
		           mechChuteArea(&a, 100.0f) == 0.0f);
	}
}

// -------------------------------------------------------------------------------
// P18: the canopy fills instead of snapping, and it can be torn off
//
// Two defects, both of the same shape: the canopy's area was a function of the PHASE, and a
// phase is a thing that changes in zero seconds. That made the drag force a step function —
// zero to a quarter at deployment, and a quarter to all of it at the drogue-to-full
// transition, the latter being an exact 4x inside one 1/60 s substep. It also meant the
// deployment gates in mechChuteCanDeploy were the only speed check a canopy ever faced: pass
// them once and the chute was indestructible for the rest of the flight, however fast the
// craft was later driven.
// -------------------------------------------------------------------------------

static void test_chute_ramp_and_rip(void)
{
	printf("\n-- P18: canopy ramp and rip --\n");

	const float DT = 1.0f / 60.0f;

	// --- THE RAMP -------------------------------------------------------------------
	//
	// Walk a whole deployment at 60 Hz in still air and watch the AREA, not the phase. Two
	// things must hold across every consecutive pair of samples: the area never goes down
	// (a canopy coming out does not partly go back in), and no ONE tick adds more than a
	// fifth of the full canopy.
	//
	// That second number is not a taste judgement. Area is inflate^2 and inflate moves at
	// MECH_CHUTE_INFLATE_RATE, so the largest possible step is
	//
	//     d(area)/dt = 2 * inflate * rate * full_area  <=  2 * 1 * 4.5 * 100 = 900 m^2/s
	//
	// which over a 1/60 s tick is 15 m^2 — under the 20 m^2 bound, with the margin covering
	// the tick that straddles the arrival. The OLD code's drogue-to-full transition stepped
	// this same quantity by 75 m^2 in one tick, so the bound is not merely satisfied by the
	// fix, it is violated by nearly four times without it.
	{
		MechChuteState cs = { 0 };
		CHECK_TRUE("the walk starts from a packed canopy",
		           mechChuteTryDeploy(&cs, 1000.0f, 100.0f));

		float prev     = mechChuteArea(&cs, 100.0f);
		float worst    = 0.0f;
		int   drops    = 0;
		int   saw_full = 0;

		// 4 s at 60 Hz: past the 2.5 s drogue delay and past both fill ramps.
		for (int i = 0; i < 240; i++) {
			mechChuteUpdate(&cs, 0.0f, 0.0f, DT);
			const float now  = mechChuteArea(&cs, 100.0f);
			const float step = now - prev;

			if (step < -0.0001f)
				drops++;
			if (step > worst)
				worst = step;
			if (cs.phase == MECH_CHUTE_FULL)
				saw_full = 1;
			prev = now;
		}

		CHECK_EQ_INT("the canopy never shrinks on the way out", drops, 0);
		CHECK_TRUE("and it reached FULL inside four seconds", saw_full);
		CHECK_NEAR_F("and ends at the whole declared canopy", prev, 100.0f, 0.0f);
		CHECK_TRUE("and no single tick steps the drag area by a fifth of the canopy",
		           worst <= 20.0f);
	}

	// --- THE RIP --------------------------------------------------------------------
	//
	// Sea-level air, and a speed either side of the limit MECH_CHUTE_RIP_Q describes. The
	// two arms differ ONLY in that speed, so a pass on one and a fail on the other cannot
	// be anything but the rip check.
	{
		// q = 0.5 * 1.225 * v^2 = MECH_CHUTE_RIP_Q at v = sqrt(2 * 76562.5 / 1.225)
		//   = sqrt(125000) = 353.55 m/s.
		const float RHO  = 1.225f;
		const float SAFE = 340.0f;   // q = 70,805 Pa — under the limit
		const float RIP  = 370.0f;   // q = 83,841 Pa — over it

		MechChuteState under = { MECH_CHUTE_FULL, 5.0f, 1.0f };
		for (int i = 0; i < 60; i++)
			mechChuteUpdate(&under, SAFE, RHO, DT);
		CHECK_EQ_INT("a canopy under the limit survives a second of it",
		             under.phase, MECH_CHUTE_FULL);
		CHECK_NEAR_F("and is still braking with all of itself",
		             mechChuteArea(&under, 100.0f), 100.0f, 0.0f);

		MechChuteState over = { MECH_CHUTE_FULL, 5.0f, 1.0f };
		mechChuteUpdate(&over, RIP, RHO, DT);
		CHECK_EQ_INT("one tick over the limit tears the canopy off",
		             over.phase, MECH_CHUTE_TORN);

		// It collapses rather than vanishing — the tear is something the player sees — but
		// it is GONE within the same tenth of a second the canopy took to fill.
		CHECK_TRUE("a torn canopy is still collapsing on the tick it tore",
		           mechChuteArea(&over, 100.0f) > 0.0f);
		for (int i = 0; i < 30; i++)
			mechChuteUpdate(&over, RIP, RHO, DT);
		CHECK_NEAR_F("and half a second later it is doing nothing at all",
		             mechChuteArea(&over, 100.0f), 0.0f, 0.0f);

		// Terminal. This is the one that stops the rip limit from being free: a chute you
		// can re-pack in flight costs nothing to lose.
		CHECK_TRUE("a torn chute cannot be re-deployed",
		           !mechChuteTryDeploy(&over, 1000.0f, 50.0f));
		CHECK_EQ_INT("and stays torn", over.phase, MECH_CHUTE_TORN);
	}

	// A DROGUE tears too — it is fabric in the airflow like any other.
	{
		MechChuteState d = { MECH_CHUTE_DROGUE, 0.5f, MECH_CHUTE_DROGUE_SCALE };
		mechChuteUpdate(&d, 400.0f, 1.225f, DT);
		CHECK_EQ_INT("a drogue tears at the same load", d.phase, MECH_CHUTE_TORN);
	}

	// A PACKED chute is inside its canister and cannot tear, however fast the craft goes.
	// This is what stops the rip limit from quietly becoming a second deployment gate that
	// destroys chutes on the way UP.
	{
		MechChuteState p = { 0 };
		for (int i = 0; i < 600; i++)
			mechChuteUpdate(&p, 2000.0f, 1.225f, DT);
		CHECK_EQ_INT("a packed chute rides out any speed", p.phase, MECH_CHUTE_PACKED);
		CHECK_TRUE("and still deploys afterwards when the craft slows down",
		           mechChuteTryDeploy(&p, 5000.0f, 100.0f));
	}

	// AND THE LIMIT IS A LOAD, NOT A SPEED. The same 400 m/s that tore the drogue above is
	// harmless in air a hundredth as thick — which is the whole reason MECH_CHUTE_RIP_Q is
	// written as a dynamic pressure. A speed limit would get this backwards.
	{
		MechChuteState thin = { MECH_CHUTE_FULL, 5.0f, 1.0f };
		for (int i = 0; i < 60; i++)
			mechChuteUpdate(&thin, 400.0f, 0.01225f, DT);
		CHECK_EQ_INT("400 m/s through thin air does not tear anything",
		             thin.phase, MECH_CHUTE_FULL);
	}

	// A paused frame does not save a canopy that is over the load, and a vacuum cannot tear
	// one however fast it is moving. Both are the guards mechChuteUpdate documents.
	{
		MechChuteState paused = { MECH_CHUTE_FULL, 5.0f, 1.0f };
		mechChuteUpdate(&paused, 400.0f, 1.225f, 0.0f);
		CHECK_EQ_INT("a paused frame still tears an overloaded canopy",
		             paused.phase, MECH_CHUTE_TORN);

		MechChuteState vac = { MECH_CHUTE_FULL, 5.0f, 1.0f };
		mechChuteUpdate(&vac, 8000.0f, 0.0f, DT);
		CHECK_EQ_INT("and vacuum tears nothing at orbital speed",
		             vac.phase, MECH_CHUTE_FULL);
	}
}

static void test_chute_wobble(void)
{
	printf("\n-- P17: canopy wobble --\n");

	// A packed canopy hangs straight. Nothing to swing.
	{
		MechChuteState cs = { 0 };
		for (int i = 0; i < 120; i++)
			mechChuteAnimate(&cs, 30.0f, 1.0f / 60.0f);
		CHECK_NEAR_F("a packed canopy does not swing", mechChuteSway(&cs), 0.0f, 0.0f);
	}

	// THE WOBBLE EXISTS. In dead-still air — no crosswind at all — the canopy must still
	// move, because a parachute that only swings when pushed is not wobbling, it is being
	// blown. This is the check that would go red if the vortex-shedding drive term were
	// removed and only the lateral lean were left.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = 1.0f;

		float lo = 1e9f, hi = -1e9f;
		for (int i = 0; i < 600; i++) {          // ten seconds
			mechChuteAnimate(&cs, 0.0f, 1.0f / 60.0f);
			const float s = mechChuteSway(&cs);
			if (s < lo) lo = s;
			if (s > hi) hi = s;
		}
		CHECK_TRUE("an open canopy swings even in still air", hi - lo > 0.02f);
		CHECK_TRUE("and it swings BOTH ways", lo < 0.0f && hi > 0.0f);
	}

	// It leans AWAY from the sideways air, because the load trails the canopy. A sign error
	// here is a canopy that leads its capsule into the wind, which looks wrong and is the
	// kind of wrong nobody can name from a screenshot.
	{
		MechChuteState l = { 0 }, r = { 0 };
		l.phase = MECH_CHUTE_FULL; l.inflate = 1.0f;
		r.phase = MECH_CHUTE_FULL; r.inflate = 1.0f;

		float lsum = 0.0f, rsum = 0.0f;
		for (int i = 0; i < 600; i++) {
			mechChuteAnimate(&l,  25.0f, 1.0f / 60.0f);
			mechChuteAnimate(&r, -25.0f, 1.0f / 60.0f);
			lsum += mechChuteSway(&l);
			rsum += mechChuteSway(&r);
		}
		// Averaged over ten seconds so the shedding term, which is symmetric about zero,
		// integrates out and only the lean is left.
		CHECK_TRUE("moving one way leans the canopy the other", lsum < 0.0f);
		CHECK_TRUE("and the opposite crosswind leans it the opposite way", rsum > 0.0f);
	}

	// THE CLAMP HOLDS, under an absurd crosswind, for a long time. The angle reaches a
	// rotation in the draw path: an unbounded swing takes the canopy off screen.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = 1.0f;

		int inside = 1;
		for (int i = 0; i < 3000; i++) {
			mechChuteAnimate(&cs, (i & 64) ? 4000.0f : -4000.0f, 1.0f / 60.0f);
			const float s = mechChuteSway(&cs);
			if (!(s >= -MECH_CHUTE_SWAY_MAX && s <= MECH_CHUTE_SWAY_MAX))
				inside = 0;
		}
		CHECK_TRUE("the swing never leaves its clamp, even under 4 km/s of crosswind", inside);
	}

	// A long run does not drift into NaN or wind itself up. Semi-implicit Euler is what
	// makes that true of a lightly-damped oscillator; plain explicit Euler would pump energy
	// in, and this is the check that would catch a well-meaning reordering.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = 1.0f;
		for (int i = 0; i < 30000; i++)      // over eight minutes of hanging under a chute
			mechChuteAnimate(&cs, 3.0f, 1.0f / 60.0f);

		const float s = mechChuteSway(&cs);
		CHECK_TRUE("eight minutes of swinging is still a finite angle",
		           s == s && s >= -MECH_CHUTE_SWAY_MAX && s <= MECH_CHUTE_SWAY_MAX);
	}
}

// -------------------------------------------------------------------------------
// P24, wave 6: what these three functions do when handed a NaN
// -------------------------------------------------------------------------------
//
// Two of this module's guards were written as `x <= 0.0f` and one as a pair of `<` / `>`
// clamps. Every comparison against NaN is FALSE, so all three let a NaN straight through
// and then propagated it: mechChuteArea multiplied it into the area, mechChuteDrag
// multiplied that into a force that phys/craftbody.c applies to a Box2D body, and
// mechLegStep stored it back into the caller's fraction where it stays for ever, because
// the very next call's clamps fail on it too. A single NaN in a leg fraction is permanent.
//
// The module already knows this: mechChuteInflation is spelled `!(cs->inflate > 0.0f)`
// with the comment "NaN-safe", and mechChuteSway calls isnan() outright. These three were
// the ones left over, and this suite is what stops them being written the loose way again.
//
// A NaN reaches here from ordinary play rather than from a corrupt save: air density comes
// out of the atmosphere model, and a craft that has been thrown to an absurd altitude by a
// collision can produce one. It does not have to be common to be worth refusing — the cost
// of refusing is one comparison and the cost of not is a rocket that can never land again.
static void test_nan_inputs(void)
{
	const float nan_f = NAN;

	// A canopy whose inflation has gone bad has NO area. Zero, not NaN — a NaN area is
	// squared into the drag and applied to the body, and Box2D does not recover from that.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = nan_f;

		const float area = mechChuteArea(&cs, 150.0f);
		CHECK_TRUE("a NaN inflation is no area at all", area == 0.0f);
	}

	// And the same canopy produces no force. This is the one that actually reaches the
	// physics, so it is checked separately rather than being assumed from the area above.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = nan_f;

		const vec2 f = mechChuteDrag(&cs, 150.0f, v2(0.0f, -80.0f), 1.225f);
		CHECK_TRUE("a NaN inflation is no drag", f.x == 0.0f && f.y == 0.0f);
	}

	// A NaN air density is the other way in, and it does not come from the canopy at all —
	// it comes from the atmosphere model, so a perfectly healthy chute can be handed one.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = 1.0f;

		const vec2 f = mechChuteDrag(&cs, 150.0f, v2(0.0f, -80.0f), nan_f);
		CHECK_TRUE("a NaN air density is no drag", f.x == 0.0f && f.y == 0.0f);
	}

	// The healthy case still works, so the guards above cannot be passing by refusing
	// everything. Without this the three checks above would all still pass if mechChuteDrag
	// were changed to `return v2(0,0);` unconditionally.
	{
		MechChuteState cs = { 0 };
		cs.phase   = MECH_CHUTE_FULL;
		cs.inflate = 1.0f;

		const vec2 f = mechChuteDrag(&cs, 150.0f, v2(0.0f, -80.0f), 1.225f);
		CHECK_TRUE("a healthy canopy still produces upward drag", f.y > 0.0f);
		CHECK_TRUE("and a healthy canopy still has its full area",
		           mechChuteArea(&cs, 150.0f) == 150.0f);
	}

	// The leg fraction is the worst of the three, because it is FED BACK: mechLegStep's
	// result is stored and handed to the next call. One NaN and the leg is stuck at NaN for
	// the rest of the flight, which the draw path turns into a leg that neither retracts
	// nor extends and the contact path turns into a landing that cannot be detected.
	{
		const float out = mechLegStep(nan_f, true, 1.0f / 60.0f);
		CHECK_TRUE("a NaN leg fraction comes back finite", !isnan(out));
		CHECK_TRUE("and lands inside [0..1]", out >= 0.0f && out <= 1.0f);
	}

	// Recovering is not enough on its own — the recovered value has to keep MOVING in the
	// commanded direction, or a leg that hiccuped once would be frozen at whatever the
	// guard chose. Deployed means it must be heading towards 1.
	{
		float f = mechLegStep(nan_f, true, 1.0f / 60.0f);
		for (int i = 0; i < 240; i++)        // four seconds, far longer than the travel
			f = mechLegStep(f, true, 1.0f / 60.0f);
		CHECK_NEAR_F("and a recovered leg still finishes deploying", f, 1.0f, 0.0f);
	}

	// A NaN dt is the other input, and it must not move the fraction at all: the existing
	// contract is that a non-positive dt is a no-op, and an unknown dt is not a licence to
	// take a step of unknown size.
	{
		const float out = mechLegStep(0.3f, true, nan_f);
		CHECK_NEAR_F("a NaN dt animates nothing", out, 0.3f, 0.0f);
	}
}

void test_mechanics(void)
{
	test_chute_gates();
	test_chute_state();
	test_chute_drag();
	test_safe_speed_derivation();
	test_chute_animation();
	test_chute_ramp_and_rip();
	test_chute_wobble();
	test_leg_force();
	test_leg_settles();
	test_leg_step();
	test_nan_inputs();
}
