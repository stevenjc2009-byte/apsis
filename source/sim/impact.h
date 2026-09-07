// APSIS — impact severity: how hard is hard enough to destroy a vehicle. Phase 17.1.
//
// steve, 2026-08-23, in his own words: *"if I'm in a rocket and I crash or something, I
// don't want the parts just to fall apart. I want them to explode and be destroyed
// depending on the speed. If it's just a little bump, don't explode them. But if I'm
// actually crashing into it, then, yes, explode the vehicle."*
//
// That sentence is three thresholds and this file is those three thresholds.
//
// WHY THIS IS NOT sim/damage.h
// -----------------------------
// damage.h answers a DIFFERENT question and answers it well: given the acceleration a body
// is under, which JOIN is overloaded? Its answer is a cut — one weld gives way, the subtree
// below it becomes its own body, and the rocket sheds a piece. Its own header says outright
// that a collision needs no special case because "a collision is already in `a`".
//
// That is true of the FORCES and false of the OUTCOME. Shedding one join per frame is
// exactly right for a stack pulling itself apart under thrust or aero load, and it is the
// wrong picture of a rocket meeting a building at 60 m/s: on screen the stack comes apart
// tidily, piece by piece, over about six frames, and drifts away in formation. That is the
// "parts just fall apart" steve is objecting to, and no amount of tuning joint_strength
// fixes it, because the failure is not in WHICH join breaks — it is that a crash produces a
// disassembly instead of a destruction.
//
// So this module sits ALONGSIDE damage.h rather than replacing it, and reads the one number
// damage.h throws away: the SPEED that the contact arrested. Below the threshold nothing
// here happens at all and 5.3 behaves exactly as it always has. At or above it, the body is
// destroyed outright and 5.3 never gets asked.
//
// THE NUMBER THIS TAKES, AND WHY IT IS NOT |v|
// --------------------------------------------
// `dv` is the speed a contact TOOK OUT OF the body in one physics substep, in metres per
// second — the measured velocity delta with gravity, thrust and drag subtracted back off,
// which is precisely the residual damage.h already computes as F/m. phys/craftbody.c hands
// it over from the same arithmetic, so the two cannot disagree about what happened.
//
// It is NOT the body's speed. A craft doing 2000 m/s in vacuum has no contact and no `dv`;
// a craft doing 12 m/s that stops dead against concrete has a `dv` of 12. Using |v| would
// blow up every orbital craft the instant a leg touched anything, which is the bug this
// paragraph exists to stop someone re-introducing.
//
// UNITS ARE REAL METRES PER SECOND, NOT SCALED
// ---------------------------------------------
// APSIS_SCALE = 20 divides orbital velocities, because the solar system is 1:20. It does NOT
// divide local physics: a craft still falls at 9.81 m/s^2 and a landing leg still touches
// down at the speed it looks like it is touching down at. Every constant below is therefore
// a real-world impact speed and should be read as one.
//
// WHERE THE THREE NUMBERS COME FROM
// ----------------------------------
//   * IMPACT_BUMP_MPS (4 m/s) — a firm but survivable arrival. A stock stack dropped from
//     CRAFT_DROP onto the pad lands under this; so does a leg settling, a stage nudging its
//     booster on separation, and a craft rolling over on its side. Below it there is no
//     event at all: this is the "just a little bump" line, named so the code says which
//     sentence of his it is implementing.
//   * IMPACT_DESTROY_MPS (12 m/s) — the crash line. Three times the bump, roughly 43 km/h,
//     and in the same place KSP and SFS put it: a landing you walk away from is single
//     digits, a landing you do not is low double digits. At or above this the vehicle is
//     destroyed.
//   * IMPACT_FULL_MPS (45 m/s) — not a threshold, a SCALE. Severity saturates here, so the
//     fireball from a 45 m/s arrival and the fireball from a 600 m/s arrival are the same
//     size. Without a ceiling a re-entry impact would ask for an explosion several screens
//     wide, and a fireball that fills the screen reads as a bug rather than as a crash.
//
// The band between BUMP and DESTROY is where 5.3 keeps doing its job unchanged. It is named
// in the enum rather than left implicit because a verdict with a hole in it is a verdict
// somebody will one day fill in wrongly.
//
// PURE, AND ON PURPOSE
// ---------------------
// No Box2D, no libctru, no state. It is arithmetic over one float, which means the PC suite
// can walk the whole domain including both threshold edges — and a rule the PC suite can
// red-arm is a rule that goes red on a PC instead of on a handheld.

#pragma once

#include <stdbool.h>

// Metres per second of contact-arrested speed. See WHERE THE THREE NUMBERS COME FROM.
#define IMPACT_BUMP_MPS      4.0f
#define IMPACT_DESTROY_MPS  12.0f
#define IMPACT_FULL_MPS     45.0f

typedef enum {
	// Nothing happened worth calling an event. Legs settling, a stage kissing its booster,
	// a craft tipping over: steve's "little bump", and the answer is to do nothing.
	IMPACT_NONE = 0,

	// Hard, but not a crash. sim/damage.h's structural failure is the whole of the response
	// here and this module deliberately adds nothing to it — the rocket may shed a join, as
	// it always has, or may hold, as it always has.
	IMPACT_BREAK,

	// A crash. The vehicle is destroyed: every part in the group goes at once, and an
	// explosion is spawned where it was. 5.3 is not consulted, because there is no longer a
	// join for it to have an opinion about.
	IMPACT_DESTROY,
} ImpactVerdict;

// Which of the three bands `dv` falls in. Monotonic and total: every finite dv >= 0 gets an
// answer, and a larger dv never gets a gentler one.
//
// A NEGATIVE OR NaN dv answers IMPACT_NONE rather than asserting. It cannot arise from the
// magnitude phys/craftbody.c passes, but "cannot arise" is exactly the class of assumption
// that turns into a rocket exploding on the pad three phases later, and NONE is the answer
// that fails safe.
ImpactVerdict impactVerdict(float dv);

// Convenience for the one caller that only wants the top band. Exactly
// `impactVerdict(dv) == IMPACT_DESTROY`, named because that is the question scene/world.c is
// actually asking and it should not have to know how the enum is spelled.
bool impactDestroys(float dv);

// How big the fireball is: 0 at the destroy threshold, 1 at IMPACT_FULL_MPS and above,
// linear between. Below the destroy threshold it is 0 — there is no explosion to size.
//
// Linear rather than a curve because the thing it drives is a RADIUS, and a radius that grew
// as the square of speed would put a 45 m/s crash thirteen times the size of a 12 m/s one on
// screen. Judged by eye against the band, not derived from energy: this number decides how
// big something looks, not how much it hurt.
float impactSeverity(float dv);
