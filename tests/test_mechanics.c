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

	// Packed contributes nothing and goes nowhere on its own: time alone must never
	// open a canopy — deployment is a command's job (see mechanics.c).
	CHECK_TRUE("packed has no area", mechChuteArea(&cs, 150.0f) == 0.0f);
	mechChuteUpdate(&cs, 100.0f);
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
	CHECK_TRUE("drogue flies at a quarter of the declared canopy",
	           mechChuteArea(&cs, 150.0f) == 37.5f);

	// Re-deploying mid-drogue is refused: the drogue IS deployed.
	CHECK_TRUE("re-deploy during drogue is refused",
	           !mechChuteTryDeploy(&cs, 100.0f, 50.0f));
	CHECK_EQ_INT("drogue survives a refused re-deploy", cs.phase, MECH_CHUTE_DROGUE);

	// Just under 2.5 s of drogue, still drogue.
	mechChuteUpdate(&cs, MECH_CHUTE_FULL_DELAY - 0.01f);
	CHECK_EQ_INT("drogue holds until the delay elapses", cs.phase, MECH_CHUTE_DROGUE);

	// Crossing it opens the main canopy.
	mechChuteUpdate(&cs, 0.02f);
	CHECK_EQ_INT("FULL arrives once the delay is spent", cs.phase, MECH_CHUTE_FULL);
	CHECK_TRUE("full canopy is the whole declared area",
	           mechChuteArea(&cs, 150.0f) == 150.0f);

	// FULL is terminal: more updates neither revert nor re-time it.
	mechChuteUpdate(&cs, 100.0f);
	CHECK_EQ_INT("full is terminal", cs.phase, MECH_CHUTE_FULL);

	// And a NULL state must simply survive, matching the module's other guards.
	mechChuteUpdate(NULL, 1.0f);
	CHECK_TRUE("NULL update is tolerated", 1);
}

// -------------------------------------------------------------------------------
// Drag: F = 0.5 * rho * v^2 * Cd * A(phase), opposite the velocity
// -------------------------------------------------------------------------------

static void test_chute_drag(void)
{
	const MechChuteState packed = { MECH_CHUTE_PACKED, 0.0f };
	const vec2 zero_f = mechChuteDrag(&packed, 150.0f, v2(0.0f, -10.0f), 1.225f);
	CHECK_NEAR_F("packed chute makes no drag", v2Len(zero_f), 0.0f, 0.0f);

	const MechChuteState drogue = { MECH_CHUTE_DROGUE, 1.0f };
	const MechChuteState full   = { MECH_CHUTE_FULL,   1.0f };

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

void test_mechanics(void)
{
	test_chute_gates();
	test_chute_state();
	test_chute_drag();
	test_safe_speed_derivation();
	test_leg_force();
	test_leg_settles();
}
