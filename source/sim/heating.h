// APSIS — reentry heating. Phase 8.4.
//
// WHAT THIS FILE DOES NOT DO: it does not know about Box2D, the craft's parts, the
// atmosphere model, or how anything is drawn. It takes the aerodynamic power the game is
// ALREADY computing and answers one question — "how hot is this craft" — which is what
// makes it host-testable, the same reasoning sim/warp.h and sim/landing.h next to it use.
//
// THE HEAT SOURCE IS THE DRAG WORK, AND NOTHING NEW
// --------------------------------------------------
// The obvious implementation is a Sutton-Graves stagnation-point flux, q = k*sqrt(rho/Rn)*v^3,
// which needs a nose radius the game does not have and a coefficient nobody could ever check
// against anything in this project. But 4.5 already computes the drag force every frame, and
//
//     P = drag * speed
//
// IS the rate at which the craft is dumping kinetic energy into the air, in watts, exactly.
// It is not an analogy and it is not a fit: it is the same quantity, arrived at from numbers
// aero.c already produces and tests already cover. A fraction of it goes into the vehicle
// instead of into the wake, and that fraction is the only thing this file invents.
//
// So the whole model is one first-order equation:
//
//     dT/dt = HEAT_INTO_CRAFT * (drag * speed) / (mass * HEAT_SKIN_C)  -  HEAT_COOL * T
//
// with T in kelvin ABOVE AMBIENT — a delta, not an absolute temperature, so there is no
// ambient-temperature table to carry per body and a craft sitting on a pad reads exactly 0.
//
// WHY LINEAR COOLING AND NOT STEFAN-BOLTZMANN
// --------------------------------------------
// Radiation really goes as T^4, and the T^4 term is what gives a reentry its characteristic
// plateau. But an explicit T^4 integrated at a fixed timestep is unstable once T is large —
// one hot frame overshoots into a negative temperature and the craft freezes — and the fix
// is either an implicit solve or a substep loop, both of which cost more than the term is
// worth on a 268 MHz core. A linear term is unconditionally stable at any dt AND still has a
// plateau, because it still has an equilibrium:
//
//     T_eq = HEAT_INTO_CRAFT * P / (mass * HEAT_SKIN_C * HEAT_COOL)
//
// What is lost is the SHAPE of the approach to it, not its existence. That is a visual
// difference in a glow, not a gameplay one, and it is bought for one multiply.
//
// WHY THE SPECIFIC HEAT IS NOT ALUMINIUM'S
// -----------------------------------------
// `HEAT_SKIN_C` is 9 J/(kg K), a hundredth of aluminium's ~900. That is not a mistake and it
// is not a fudge dressed up as physics: the equation above divides by the craft's WHOLE mass,
// while in a real vehicle only the thin outer skin heats up on the timescale of a reentry.
// Rather than carry a separate skin-mass field on every craft — a number the editor would
// have to invent for every part — the ~1% skin fraction is folded into the specific heat,
// where it is one documented constant instead of a hidden per-part one. The two factors are
// kept SEPARATE (`HEAT_INTO_CRAFT` and `HEAT_SKIN_C`) rather than multiplied into a single
// opaque gain, because each is separately arguable and a reader can disagree with one
// without having to re-derive the other.
//
// THERE IS NO SECOND FAILURE MODEL
// ---------------------------------
// Crossing `HEAT_FAIL_T` does not delete parts or invent a destruction path. It raises ONE
// event, and the caller acts on it through the joint-break machinery 5.3 already owns — the
// same discipline sim/landing.h follows for impacts. Two systems deciding independently when
// a craft is destroyed is how the two answers eventually disagree.

#pragma once

#include <stdbool.h>

#include "sim/vec2.h"

// The fraction of the drag work that ends up in the vehicle rather than in the wake. Real
// blunt-body reentries put single-digit percent there; 2% is inside that range and is the
// only genuinely free parameter in the file.
#define HEAT_INTO_CRAFT 0.02f

// Effective specific heat, J/(kg K), against the craft's WHOLE mass. See the header comment:
// this is aluminium's ~900 scaled by the ~1% of the mass that is actually skin.
#define HEAT_SKIN_C 9.0f

// Cooling rate, per second. 0.05 is a twenty-second time constant: a craft that has just
// finished a reentry keeps glowing for about that long, which is long enough to be seen and
// short enough that it is cold again before it lands.
#define HEAT_COOL 0.05f

// Kelvin above ambient at which the craft begins to glow. Below this nothing is drawn at all,
// which is what keeps the glow layer off the frame for every ascent and every coast.
#define HEAT_GLOW_T 300.0f

// Kelvin above ambient at which the structure fails. Aluminium melts around 933 K and steel
// around 1700 K, so 1800 is "whatever it was made of, it is gone". A typical reentry in this
// game equilibrates around 900 K, so a normal descent glows brightly and survives, and it
// takes a genuinely steep or fast entry to cross this.
#define HEAT_FAIL_T 1800.0f

typedef struct {
	float into_craft;   // fraction of drag work absorbed
	float skin_c;       // effective J/(kg K) against the whole mass
	float cool;         // per second
	float glow_t;       // K above ambient
	float fail_t;       // K above ambient
} HeatPolicy;

typedef struct {
	float temp;    // K above ambient
	float peak;    // the highest `temp` ever reached; never decays
	bool  glowing; // temp >= glow_t, latched by heatingUpdate so the caller need not re-test
	bool  failed;  // fail_t has been crossed at least once
} HeatState;

typedef enum {
	HEAT_NONE   = 0,
	HEAT_IGNITE = 1,   // crossed glow_t going up — the frame the glow appears
	HEAT_COOLED = 2,   // fell back below glow_t — the frame it disappears
	HEAT_BURNUP = 3    // crossed fail_t; the caller destroys the craft through 5.3
} HeatEvent;

// The default policy, built from the five constants above. A function rather than a global
// so the tests can pin the numbers without linking against a mutable object.
HeatPolicy heatingDefaultPolicy(void);

// One stepped frame. `drag` is the drag force magnitude in newtons (4.5's number, straight
// off craftBodyDrag), `speed` the craft's speed through the air in m/s, `mass` its current
// mass in kilograms.
//
// A non-finite or non-positive mass, or a non-finite drag or speed, contributes NO heat —
// the craft still cools. That is deliberate: a craft mid-rebuild can briefly have a garbage
// mass, and the alternative is a NaN temperature that then poisons the glow and never
// recovers, because NaN compares false against every threshold including `fail_t`.
//
// HEAT_BURNUP is returned ONCE, on the frame `fail_t` is first crossed. After that `failed`
// stays set and the event goes back to HEAT_NONE, so a caller that destroys the craft on the
// event cannot be asked to destroy it twice.
HeatEvent heatingUpdate(const HeatPolicy *p, HeatState *hs,
                        float drag, float speed, float mass, float dt);

// Cooling only, no heat input. For the frames where the craft is NOT being stepped — on
// rails (6.1) or parked on a surface (8.3) — where there is no drag force to read but a
// craft that arrived hot must still be seen to cool down. Returns HEAT_COOLED on the frame
// it drops below `glow_t`, HEAT_NONE otherwise; it can never ignite or burn up, because
// cooling cannot raise a temperature.
HeatEvent heatingCool(const HeatPolicy *p, HeatState *hs, float dt);

// 0 at `glow_t` rising to 1 at `fail_t`, clamped to that range. This is the one number the
// drawing layer needs, and it lives here rather than in gfx so that the thresholds are not
// duplicated on both sides of the boundary — a glow that appeared at a different temperature
// from the one the simulation latched would be a bug nobody could see the cause of.
float heatingGlow(const HeatPolicy *p, const HeatState *hs);

// -------------------------------------------------------------------------------
// PLASMA (P9). The reentry shock STACK, as pure arithmetic.
// -------------------------------------------------------------------------------
//
// 8.4's glow quad is one translucent blob centred just ahead of the craft. P9 adds what a
// real bow shock looks like from inside it: an arc at the nose and the plasma sheath
// trailing back over the vehicle, drawn as three stacked translucent quads that step back
// along -velocity from where 8.4's quad already sits. The stack is a property of the HEAT
// model — its brightness is the same drag-power ramp the glow answers to — so its numbers
// live here, next to heatingGlow, for the same reason that function does: thresholds the
// drawing layer re-derives are thresholds that drift.
//
// The threshold question answers itself by reuse: the stack ignites exactly where the glow
// does (`glow` > 0, i.e. temp >= HEAT_GLOW_T). A second, higher onset for the plasma would
// mean two numbers claiming to describe one flow field, and a craft could show a fireball
// without its shock or the reverse. One latch, two layers.

// Quads in the stack. Three is the smallest count that reads as a TRAIL rather than a
// second blob, and every quad past the first costs six vertices against a budget the
// caller sizes in world.c — PLASMA_MAX_VERTS there must equal QUADS * 6.
#define HEAT_PLASMA_QUADS 3

// Spacing between consecutive quads, in CRAFT RADII, measured back along the velocity.
// Half a radius per step puts quad 2 about one radius behind the nose at HEATDRAW_LEAD's
// stand-off — still overlapping the vehicle, which is where the sheath is — while keeping
// the whole stack within roughly two radii of the centre, so the caller can cull it with
// one viewport test sized off the leading quad.
#define HEAT_PLASMA_STEP 0.50f

// Peak alpha of the LEADING quad at `glow` = 1. Deliberately under heatdraw.h's
// HEATDRAW_ALPHA: the stack rides BEHIND the existing glow core in submission order, and
// if it were the brighter of the two it would read as the fireball rather than as the arc
// in front of it.
#define HEAT_PLASMA_ALPHA 0.45f

// Alpha of the LAST quad relative to the FIRST, at the same flux; intermediate quads lerp
// linearly between 1.0 and this. Linear, not exponential, because three samples of an
// exponential cannot be told apart from three samples of a line on a translucent quad,
// and the linear form is exact in float arithmetic a host test can pin.
#define HEAT_PLASMA_TAIL 0.35f

// Screen-space offset of stacked quad `k` along NEGATIVE velocity, from the point where
// 8.4's glow is centred. `fwd` is the UNIT direction of travel (the caller normalises once
// — see heatdraw.c), `radius` the body's bounding radius in metres, `k` in [0, QUADS).
// Quad 0 returns zero: the arc shares the glow's anchor, which is what makes the two read
// as one flow field instead of two decals.
vec2 heatingPlasmaOffset(vec2 fwd, float radius, int k);

// Alpha of stacked quad `k` at flux ramp `glow` (heatingGlow's 0..1). Zero at glow = 0 —
// the stack fades in with the glow rather than popping — and scaled down toward
// HEAT_PLASMA_TAIL across the stack, because plasma that has travelled further back over
// the vehicle has had longer to cool. `glow` above 1 clamps; k outside [0, QUADS) reads as
// the last quad rather than reading whatever memory follows.
float heatingPlasmaAlpha(float glow, int k);
