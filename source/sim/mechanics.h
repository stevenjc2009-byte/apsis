// APSIS — parachutes and landing legs. Phase 6, constraint banner CHUTES/LEGS (P6).
//
// PURE SIM, in the exact sense sim/heating.h and sim/rcs.h are: no Box2D, no parts, no
// input, no atmosphere struct. Every function takes explicit numbers — density, velocity,
// area, state timers — so the host suite can drive them without building a world, and
// phys/craftbody.c is the only caller that has any of the machinery those numbers come
// from. The state machines here hold no opinion about WHO advances them or WHERE the
// resulting force gets applied.
//
// THE TWO ACTUATORS AND WHY THEY SHARE A FILE
// -------------------------------------------
// Both answer the same player need — survive the arrival — from opposite ends. The chute
// spends altitude to buy a slow vertical speed; the legs spend structure to absorb what is
// left. They also share their whole numeric diet: both forces are computed from quantities
// the 4.5 drag pass already holds in its hands (rho, the body's velocity, the frame's up),
// and neither invents a new source for any of them.
//
// WHAT IS DELIBERATELY NOT HERE
// ------------------------------
// No canopy rendering, and no cut-away/refail logic: a chute that
// opens stays open for the life of its body (staging a fresh split starts packed again),
// and a leg that takes a hit has nothing to say about it — sim/damage.h already owns
// breakage, and a second failure model is exactly the thing that file's header forbids.
// The leg extension FRACTION (P14) is the one piece of gear state here, and it is still
// a number rather than a drawing: this module advances it and hands it to whoever draws
// the craft and to the one contact site in phys/craftbody.c, with no opinion about either.
//
// P17 ADDED TWO MORE SUCH NUMBERS, AND NO DRAWING
// ------------------------------------------------
// steve, 2026-08-23: *"Make sure parachutes actually function, deploy, have an animation,
// and wobble."* An audit of this module against that sentence found the first two true and
// the last two absent: the phase snapped between PACKED, DROGUE and FULL in one frame, and
// nothing anywhere swung. So `inflate` and `sway` join `leg_frac` as gear state — an
// INFLATION fraction that opens the canopy over a fifth of a second instead of instantly,
// and a SWAY angle that hangs the canopy off its risers like a pendulum and never quite
// settles. Both are still numbers, advanced here and drawn by scene/world.c, for the reason
// the leg fraction is: the host suite can run a whole descent in a loop and assert that the
// canopy inflates monotonically and that the swing stays inside its limit, and neither of
// those is a question anybody should have to answer by looking at a handheld.
//
// P18 MADE THE INFLATION FRACTION THE DRAG, AND ADDED A WAY TO LOSE THE CANOPY
// -----------------------------------------------------------------------------
// P17 left a scope line here saying the drawn inflation deliberately did NOT touch the
// drag, and that `mechChuteArea` still stepped with the PHASE. That was defensible while
// the canopy was only being animated. It is not defensible as physics, and steve's
// 2026-08-24 brief — *"Make sure there are parachutes and drogue chutes that fully deploy
// and work"*, *"Aerodynamics work properly as well as air resistance"* — is about the
// physics. Stepping the AREA with the phase meant the drag force multiplied by exactly
// four (1/MECH_CHUTE_DROGUE_FRACTION) inside a single 1/60 s substep at the drogue-to-full
// transition, and by infinity-from-zero at deployment. A step change in force is the one
// input an explicit integrator cannot take: it is what the clamp in phys/craftbody.c spent
// its whole comment block apologising for, and the craft visibly jerked.
//
// So `inflate` is now the single source of canopy size, the physics reads it, and it is
// advanced by mechChuteUpdate rather than by mechChuteAnimate — the state machine owns it,
// so a caller that runs the machine cannot get a canopy with no area. Area is `inflate`
// SQUARED because `inflate` is a linear size: a settled drogue is 0.5 linear and therefore
// 0.25 of the area, which is MECH_CHUTE_DROGUE_FRACTION exactly, and a settled main is 1
// and 1. Both endpoints are bit-identical to what P17 shipped; only the path between them
// changed, from a step to a ramp about a tenth of a second long.
//
// The second half is MECH_CHUTE_TORN. A canopy that got through the deployment gates and
// was then driven back up — a powered dive under chute, an aerobraking pass into thicker
// air — used to survive any speed at all, for ever, because the gates were only ever
// checked once at deployment. It now tears at MECH_CHUTE_RIP_Q and collapses; see there.

// -------------------------------------------------------------------------------
// P17 chute animation and wobble
// -------------------------------------------------------------------------------
//
// The canopy's linear size in the drogue phase. It is the SQUARE ROOT of
// MECH_CHUTE_DROGUE_FRACTION, and it is written as a separate constant with that fact stated
// rather than as a sqrtf() call, because 0.5f is exact in binary and sqrtf(0.25f) is a
// function call in a header's worth of comment: the identity is the thing worth pinning, and
// tests/test_mechanics.c pins it. P17 called this "the DRAWN canopy's" size because the
// renderer was its only reader; since P18 it is also the size mechChuteArea squares, so the
// drawn drogue and the integrated drogue are the same number by construction rather than by
// two constants agreeing.
#define MECH_CHUTE_DROGUE_SCALE 0.5f

// Inflation travel in linear-size fractions per second. A real canopy fills in a few tenths
// of a second — fast enough to read as a snatch, slow enough to have frames in it. At 4.5/s
// a main goes drogue-to-full (0.5 to 1.0) in ~0.11 s and packed-to-drogue in the same, which
// is six or seven frames on a 60 Hz handheld: an animation rather than a teleport, and short
// enough that it still feels like something let go rather than unfolded.
#define MECH_CHUTE_INFLATE_RATE 4.5f

// Largest swing off the risers, radians. 0.30 rad is 17 degrees — the top of what a stable
// canopy actually does, and past which the drawn canopy starts to lie about where its drag
// is coming from (the force is applied along the riser in phys/craftbody.c, and this angle
// deliberately does NOT feed back into it — see WOBBLE IS A DRAWING below).
#define MECH_CHUTE_SWAY_MAX 0.30f

// Lateral airspeed, m/s, that deflects the canopy fully to MECH_CHUTE_SWAY_MAX. A descent
// under canopy in still air is a few m/s of drift; 25 m/s is a genuine crosswind-equivalent,
// so ordinary descents use a fraction of the range and a craft still moving sideways fast
// after deployment pins it over. Linear to the cap rather than quadratic: this is a picture
// of a hanging load, not a drag law.
#define MECH_CHUTE_SWAY_REF 25.0f

// The pendulum itself. A canopy-and-payload hangs on risers metres long, which puts its
// natural swing under half a hertz — slow enough to watch. Damping is deliberately LIGHT
// (zeta 0.12): a well-damped canopy stops swinging within a second and then hangs dead
// straight, which is precisely the "no wobble" this was written to fix.
#define MECH_CHUTE_SWAY_HZ   0.45f
#define MECH_CHUTE_SWAY_ZETA 0.12f

// And the thing that keeps it moving once the lateral speed has bled off. A real canopy
// never hangs still — it sheds vortices off its own rim — so a small oscillating term is
// added to the target angle. Its frequency is deliberately NOT the natural one: at 0.31 Hz
// against a 0.45 Hz pendulum the two beat against each other and the swing never repeats on
// a period the eye can catch, which is what separates a wobble from a metronome.
//
// DETERMINISTIC, NOT RANDOM. rand() would make two runs of the same descent differ, which
// would make every screenshot comparison in tools/ useless, and the beat above already buys
// the irregularity randomness would have.
#define MECH_CHUTE_DRIVE_HZ  0.31f
#define MECH_CHUTE_DRIVE_RAD 0.12f

#pragma once

#include <stdbool.h>

#include "sim/heating.h"
#include "sim/vec2.h"

// -------------------------------------------------------------------------------
// The constants, each with the arithmetic that produced it
// -------------------------------------------------------------------------------

// Deployment ceiling, metres. The master spec fixes this at 300 km; every atmosphere in
// data/bodies.c tops out far below it (Venus, the tallest, ends at 125 km), so inside an
// atmosphere the gate never binds and the AIRSPEED gate below is the real safety. What
// the ceiling buys is honesty off-planet: a chute command pressed in vacuum around another
// body is refused rather than accepted-and-inert.
#define MECH_CHUTE_MAX_ALTITUDE 300000.0f

// Deployment airspeed cap, m/s, derived from the heating model's own numbers rather than
// picked for feel. sim/heating.h's equilibrium,
//
//     T_eq = HEAT_INTO_CRAFT * P / (mass * HEAT_SKIN_C * HEAT_COOL),   P = drag * speed
//
// crosses HEAT_GLOW_T when the drag power reaches 300 * 9 * 0.05 / 0.02 = 6750 W per kg.
// The lightest craft worth putting a chute on — parachute_small atop tank_tiny (wet) and
// engine_small, 60 + 1000 + 300 = 1360 kg, hull cross-section Cd*A = 2.0 m * 0.30 = 0.6 —
// generates that much power with its OWN hull alone at
//
//     v_glow = (2 * 6750 * 1360 / (1.225 * 0.6))^(1/3) = ~292 m/s
//
// at sea level, the densest air deployment can ever happen in (power scales with rho, so
// thinner air is proportionally safer at the same speed). Opening a canopy adds drag power
// on top of the hull's, so deployment is capped below that onset: 250 m/s runs the
// reference hull at ~62% of the glow power budget — a ~37% margin, since power goes as
// v^3 — and at about a tenth of the HEAT_FAIL_T budget, whose allowance is six times the
// glow one. A number pulled from the same constants the heat glow reads is a number that
// cannot quietly disagree with it.
#define MECH_CHUTE_SAFE_SPEED 250.0f

// Seconds the drogue must fly before the canopy comes out. Real cluster deployments hang a
// drogue for seconds, not frames: it must be seen to steady the load before the main
// snatches, and a snatch timed to zero frames would be indistinguishable from a bug.
#define MECH_CHUTE_FULL_DELAY 2.5f

// Drag coefficient of the deployed canopy. A ribbon/hemispherical cup runs about 1.4
// (Hoerner); the hull `cd` field on the part is the PACKED canister's and is not reused,
// because a canopy is not shaped like anything else on the rocket.
#define MECH_CHUTE_CD 1.4f

// The DEPLOYED (drogue) phase flies at this fraction of the part's full canopy area; FULL
// is therefore 4x the drogue. Stated as the fraction rather than two areas so data/parts.txt
// declares ONE number (the full canopy) and the ladder between phases is fixed physics.
#define MECH_CHUTE_DROGUE_FRACTION 0.25f

// P18. Dynamic pressure, pascals, at which an OPEN canopy tears away and stops being a
// parachute. Expressed as q rather than as a speed on purpose: fabric fails to LOAD, not
// to velocity, and a chute streaming at 400 m/s through the top of Mars' atmosphere is
// carrying less than one at 120 m/s at Earth sea level. A speed limit would rip the first
// and spare the second, which is backwards.
//
// The number is a structural margin over the worst opening the gates can legally allow.
// mechChuteCanDeploy lets a canopy out at up to MECH_CHUTE_SAFE_SPEED, and the densest air
// in the game is Earth sea level, rho 1.225 — so the hardest legal opening load is
//
//     q_open = 0.5 * 1.225 * 250^2 = 38,281 Pa
//
// and the canopy must obviously survive that, because the game hands it out. Doubling it
// is the ordinary way a fabric structure is rated — design load, then a factor of two —
// and it lands at 76,562 Pa, which the same craft reaches at about 354 m/s at sea level.
// So a chute opened inside the rules is never at risk from its own deployment, and one
// driven back up past roughly 1.4x the deployment cap in dense air is gone. Both halves
// of that sentence are what makes this a rule rather than a punishment.
#define MECH_CHUTE_RIP_Q 76562.5f

// Metres a deployed leg's foot sits below the part's own hull bottom. Measured from the
// LEG's hull, not the craft's: wherever the builder mounts legs_small, its feet reach 0.8 m
// below THAT PART, which is the only geometry the part can honestly promise.
#define MECH_LEG_REACH 0.8f

// LEG DEPLOY (P14). Foot SPLAY at full extension, as a multiple of the leg part's own
// half-width. The drawn feet land outside the hull silhouette so the deployed pose reads
// as a splayed gear rather than as two telescoping pins, and they scale sideways with the
// SAME fraction that drops them, so a half-folded leg slides out-and-down instead of
// snapping open like an umbrella. Lives beside MECH_LEG_REACH because together they ARE
// the gear's pose contract: the flight scene, the editor preview and anything after them
// derive the feet from these two numbers plus the part's own hull, and nowhere else.
#define MECH_LEG_SPREAD 1.4f

// Spring stiffness per foot, N/m. Sized on the shipping upper assembly: data/parts.txt's
// strength analysis calls ~7 m/s a survivable touchdown, and arresting 4300 kg arriving at
// 7 m/s on TWO legs inside a comfortable stop distance means
//
//     E/leg = 0.5 * 4300 * 49 / 2      = ~52.7 kJ
//     stop  = sqrt(2 * E / k)          = ~0.57 m   of MECH_LEG_REACH's 0.8 m
//
// Softer than that and the heavy stack bottoms out; stiffer and the light lander below
// turns every touchdown into a hammer blow.
#define MECH_LEG_SPRING_K 320000.0f

// Damper per foot, N*s/m. Tuned NEAR-CRITICAL FOR THE LIGHT CRAFT, not the heavy one,
// because of how the force is integrated: phys/craftbody.c applies it explicitly once per
// CRAFTBODY_STEP (1/60 s), and an explicit damping term is only stable while dt < 2m/c.
// For a ~1000 kg lander on two legs (500 kg per foot), c_crit = 2*sqrt(k*m) = ~25.3e3, so
// 18e3 lands at zeta ~= 0.71 — no ringing — while keeping the explicit bound (2m/c ~ 56 ms)
// almost four substeps wide. Damping tuned critical for the 4300 kg case would put that
// bound UNDER one substep for the light craft and shake it apart numerically.
#define MECH_LEG_DAMP_C 18000.0f

// LEG DEPLOY (P14). Strut travel speed while deploying or retracting, in extension
// FRACTIONS per second so it reads directly against the [0..1] fraction mechLegStep
// advances: at 1.5/s a strut covers its full sweep in ~0.67 s of cruising. One number
// drives both directions because folding is the same mechanism run backwards, and a gear
// that snapped out twice as fast as it folded would be inventing an asymmetry nothing in
// data/parts.txt declares. Slower than this reads as sluggish on a craft that may still
// be falling while it deploys; faster starts to look like a teleport between frames.
#define MECH_LEG_RATE 1.5f

// The last slice of travel over which a leg BRAKES instead of cruising, as a fraction of
// the sweep. Springs do not stop instantly and neither does the actuator winding them:
// an extension that jumped from 0.9 to 1.0 between two frames would read on screen as a
// snap and read in the physics as a foot jumping 8 cm under load in one substep. Inside
// the band the strut decelerates UNIFORMLY to exactly zero speed AT the end stop — see
// mechLegStep for the profile — so the whole cruise-plus-brake trip takes
//
//     (1 + MECH_LEG_EASE) / MECH_LEG_RATE  =  1.25/1.5  =  0.833 s
//
// either way. Stated as a fraction like MECH_LEG_RATE rather than in metres so the pair
// stays meaningful if MECH_LEG_REACH ever grows.
#define MECH_LEG_EASE 0.25f

// -------------------------------------------------------------------------------
// Parachute state machine
// -------------------------------------------------------------------------------

typedef enum {
	MECH_CHUTE_PACKED = 0,   // stowed; contributes no area, refuses nothing
	MECH_CHUTE_DROGUE = 1,   // small canopy out: stabilises, then buys time
	MECH_CHUTE_FULL   = 2,   // main canopy out: full area until the body dies
	// P18. Torn off at MECH_CHUTE_RIP_Q. Terminal and IRRECOVERABLE — mechChuteTryDeploy
	// refuses it exactly as it refuses DROGUE and FULL, because a chute you can re-pack in
	// flight is a chute the rip limit costs nothing to hit. Appended rather than inserted
	// so PACKED/DROGUE/FULL keep the integers phys/craftbody.h's craftBodyChutePhase has
	// been handing to the HUD since P6.
	MECH_CHUTE_TORN   = 3
} MechChutePhase;

typedef struct {
	MechChutePhase phase;

	// Seconds accumulated in the CURRENT phase. Meaningless while PACKED (there is no
	// timer to run) and frozen while FULL (nothing is waited for).
	float t_in_phase;

	// The canopy's linear size, 0 packed to 1 fully out, eased toward whatever the phase
	// commands. A separate number from `phase` for the same reason `leg_frac` is separate
	// from `legs_out`: the command is instant and the fabric is not.
	//
	// P18 moved its advance out of mechChuteAnimate and into mechChuteUpdate, and made
	// mechChuteArea read it. It is no longer only a drawing — it is the canopy's size, and
	// the physics squares it. The move is the point: a caller that ticks the state machine
	// and never animates now gets a chute that opens and brakes, where before it would have
	// got one that changed phase with `inflate` stuck at zero.
	float inflate;

	// P17. The pendulum: the canopy's swing off the riser in radians, and its rate in
	// radians per second. Two floats rather than one because a swing that has no velocity
	// is not a swing — it is a value being set, and it stops the moment the thing driving
	// it stops. See MECH_CHUTE_SWAY_HZ.
	float sway;
	float sway_v;

	// P17. Seconds since this chute left PACKED, and unlike `t_in_phase` it never resets
	// or freezes. It exists solely to drive the vortex-shedding term in mechChuteAnimate,
	// which needs a clock that keeps running after the canopy reaches FULL — the exact
	// moment `t_in_phase` stops. Wrapped in mechChuteAnimate rather than left to grow, so
	// a craft that hangs under canopy for an hour keeps its float precision.
	float t_live;
} MechChuteState;

// The deployment gates, as one predicate so the caller and the state machine cannot grow
// different opinions about them. True when `altitude_m` is below MECH_CHUTE_MAX_ALTITUDE
// and `speed_ms` is strictly below MECH_CHUTE_SAFE_SPEED — "below"/"slower than", so the
// boundary values themselves refuse.
bool mechChuteCanDeploy(float altitude_m, float speed_ms);

// Attempt deployment. Only a PACKED chute can deploy (a DROGUE chute is already doing its
// job and a FULL one is fully out), and only through mechChuteCanDeploy's gates. Returns
// whether the phase changed, because a refused command is worth reporting to whoever
// pressed the button.
bool mechChuteTryDeploy(MechChuteState *cs, float altitude_m, float speed_ms);

// Advance the state machine by `dt` seconds through air of density `rho` kg/m^3 at an
// airspeed of `speed_ms`. Three things happen here, in this order:
//
//   1. THE RIP CHECK, first, because a canopy that tore this tick must not also spend the
//      tick inflating. An open chute at a dynamic pressure above MECH_CHUTE_RIP_Q goes to
//      MECH_CHUTE_TORN and never comes back. A PACKED chute is not exposed to the airflow
//      and cannot tear, whatever the craft is doing.
//   2. THE TIMER. DROGUE transitions to FULL once it has held for MECH_CHUTE_FULL_DELAY;
//      every other phase has nowhere to go. Safe to call at any cadence — the timer
//      accumulates whatever the caller feeds it.
//   3. THE INFLATION, eased toward the size the (possibly just-changed) phase commands at
//      MECH_CHUTE_INFLATE_RATE. P18 moved this here from mechChuteAnimate because
//      mechChuteArea now reads it and the physics must not depend on the renderer's tick.
//
// A non-positive `dt` still runs the rip check — a chute does not survive a paused frame by
// being paused — but advances neither the timer nor the inflation.
void mechChuteUpdate(MechChuteState *cs, float speed_ms, float rho, float dt);

// Canopy area in m^2 right now: `full_area` scaled by the SQUARE of the inflation fraction,
// because that fraction is a linear size. A settled drogue is 0.5 linear and so exactly
// MECH_CHUTE_DROGUE_FRACTION of the area; a settled main is exactly all of it; and the ramp
// between them takes about a tenth of a second instead of one substep. Zero when PACKED,
// whatever `inflate` holds, so a chute that has never been ticked cannot brake.
float mechChuteArea(const MechChuteState *cs, float full_area);

// Chute drag in newtons, opposite `vel`, through air of density `rho` kg/m^3:
//
//     F = 0.5 * rho * v^2 * MECH_CHUTE_CD * area(phase)
//
// Zero when the chute is packed, the air is gone (rho <= 0) or the body is at rest — the
// same guards aeroDrag keeps, for the same reason: a normalise must not divide by nothing.
// The direction convention matches aero.h's: pass the SAME velocity vector you got from
// the solver, get back a force that opposes it.
vec2 mechChuteDrag(const MechChuteState *cs, float full_area, vec2 vel, float rho);

// P17. Advance the canopy's SWING by `dt` seconds under `lateral_ms` — the component of the
// body's airspeed ACROSS the riser, in metres per second, signed, so a craft sliding
// screen-right pushes the canopy screen-left.
//
// P18 took the INFLATION out of here; mechChuteUpdate owns it now, because the physics reads
// it. What is left is the pendulum, which is still nothing but a drawing.
//
// WOBBLE IS A DRAWING, NOT A FORCE. The swing angle is never fed back into mechChuteDrag and
// never reaches phys/craftbody.c's force application: the drag stays along the riser exactly
// as it always has. Making the canopy's swing pull the craft would be a flight-model change
// nobody asked for, and it would put a lightly-damped oscillator inside a solver loop where
// its stability is bounded by the substep rather than by this file's own arithmetic. The
// canopy hangs and swings; the rocket underneath it descends the way it always did.
//
// Separate from mechChuteUpdate rather than folded into it because a caller that skips
// drawing can skip this one and keep the physics bit-identical — which since P18 is a
// stronger claim than it was, and the reason the inflation had to move out of here rather
// than the swing moving in.
//
// A non-positive dt animates nothing, matching mechLegStep: a paused frame must not move.
void mechChuteAnimate(MechChuteState *cs, float lateral_ms, float dt);

// P17. The drawn canopy's linear size right now, 0..1 — `inflate`, clamped, and 0 for a NULL
// state. Named rather than read off the struct so scene/world.c's draw path asks a question
// instead of reaching into gear state it does not own.
float mechChuteInflation(const MechChuteState *cs);

// P17. The canopy's current swing off the riser, radians, positive one way and negative the
// other. Clamped to MECH_CHUTE_SWAY_MAX on the way out rather than only on the way in, so a
// caller drawing from it cannot be handed an angle the header promised could not happen.
float mechChuteSway(const MechChuteState *cs);

// -------------------------------------------------------------------------------
// Landing legs
// -------------------------------------------------------------------------------

// Ground reaction for ONE foot, newtons along the surface's up.
//
// `penetration_m` is how far the foot sits BELOW the terrain surface (0 or negative when
// clear), `closing_speed_ms` is the foot's speed TOWARD the ground — positive closing,
// negative while the strut is extending back out. The response is the textbook damped
// oscillator, m*y'' + c*y' + k*y with y the compression, read as a ground force:
//
//     F = MECH_LEG_SPRING_K * pen  +  MECH_LEG_DAMP_C * closing
//
// clamped at zero from below. The damper term is ADDED on the way in and SUBTRACTS itself
// on the way out: it dissipates by resisting motion, so subtracting it during closing
// would make the hardest slam arrive gentler than a slow set-down. The clamp is what
// keeps that from becoming adhesion in reverse — once extension outruns the spring the
// leg simply lets go. Zero penetration is zero force at any speed — the leg only exists
// where it touches, which is what keeps the parked-craft path cheap.
float mechLegGroundForce(float penetration_m, float closing_speed_ms);

// LEG DEPLOY (P14). Advance one leg's continuous extension fraction `f` — 0.0 fully
// packed, 1.0 fully out — by `dt` seconds toward its target, and return the new
// fraction. PURE like everything above: no body, no part, no renderer, so the host
// suite can drive the animation and phys/craftbody.c can advance it once per frame
// while whoever draws the craft reads the result.
//
// WHY A FRACTION AND NOT THE BOOL. The legs switch is instant and the gear is not:
// drawing from `legs_out` teleports every foot its full reach in one frame, which both
// looks wrong and would let a foot arrive under terrain the solver never saw it cross.
// The fraction is what turns the toggle into an animation, and its arrival is EXACT —
// the step that would cross an end stop returns the stop itself, not a value near it —
// so callers may compare against literal 0/1 to skip work.
//
// Outside MECH_LEG_EASE of the target the strut cruises at MECH_LEG_RATE; inside it,
// speed decays with the square root of the remaining distance (constant deceleration),
// which is the whole ease-out. A non-positive dt moves nothing — a paused frame must
// not animate — and a fraction handed in outside [0..1] is clamped first, so a stale
// save or a future bug gets pulled back into range rather than amplified.
float mechLegStep(float f, bool deployed, float dt);
