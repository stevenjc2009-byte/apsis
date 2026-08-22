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
	MECH_CHUTE_FULL   = 2    // main canopy out: full area until the body dies
} MechChutePhase;

typedef struct {
	MechChutePhase phase;

	// Seconds accumulated in the CURRENT phase. Meaningless while PACKED (there is no
	// timer to run) and frozen while FULL (nothing is waited for).
	float t_in_phase;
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

// Advance the timer by `dt` seconds. DROGUE transitions to FULL once it has held for
// MECH_CHUTE_FULL_DELAY; every other phase is a no-op. Safe to call at any cadence — the
// timer accumulates whatever the caller feeds it.
void mechChuteUpdate(MechChuteState *cs, float dt);

// Canopy area in m^2 right now: 0 when packed, MECH_CHUTE_DROGUE_FRACTION of `full_area`
// in DROGUE, all of it in FULL.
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
