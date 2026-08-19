// APSIS — the first-flight tutorial (Phase 10.7). See tutorial.h.

#include "sim/tutorial.h"

#include <stddef.h>

// One line per step, in step order, and TUT_DONE's entry is NULL so that tutorialText
// needs no special case. Kept as a table rather than a switch because the strings ARE the
// tutorial — a reader should be able to see the whole thing at once and judge the wording
// without following control flow.
//
// 24 characters is the budget: the 8 px font at scale 1 puts 24 glyphs into 144 px, which
// leaves the left half of a 400 px screen clear of the rocket at launch.
static const char *const s_text[TUT_STEP_COUNT] = {
	"D-PAD UP: THROTTLE UP",     // TUT_THROTTLE
	"HOLD IT: WAIT FOR LIFT",    // TUT_LIFTOFF
	"D-PAD L/R: TILT OVER",      // TUT_STEER
	"A: DROP THE EMPTY STAGE",   // TUT_STAGE
	"R: ZOOM OUT AND LOOK",      // TUT_ZOOM
	NULL,                        // TUT_DONE
};

// Whether the CURRENT step's lesson has been demonstrated. Split out from tutorialUpdate
// so that the ordering rule — a condition only ever asked about the step the player is on
// — is structural rather than something the caller has to be careful about.
static bool stepSatisfied(TutorialStep step, const TutorialInput *in)
{
	switch (step) {
	case TUT_THROTTLE: return in->throttle >= TUT_THROTTLE_MIN;
	case TUT_LIFTOFF:  return in->altitude >= TUT_LIFTOFF_ALT_M;
	case TUT_STEER:    return in->steered;
	case TUT_STAGE:    return in->staged;
	case TUT_ZOOM:     return in->zoomed_out;
	default:           return false;
	}
}

void tutorialReset(Tutorial *t)
{
	t->step  = TUT_THROTTLE;
	t->shown = 0.0f;
}

void tutorialSkip(Tutorial *t)
{
	t->step  = TUT_DONE;
	t->shown = 0.0f;
}

bool tutorialUpdate(Tutorial *t, const TutorialInput *in, float dt)
{
	if (t->step >= TUT_DONE)
		return false;

	t->shown += dt;

	// The dwell is checked BEFORE the condition, not after, so that a condition met
	// during the dwell is not remembered and cashed in the instant the dwell expires.
	// The player has to still be doing the thing when the tutorial is ready to look —
	// which for every one of these five is either trivially true (throttle, altitude) or
	// a control they are actively holding.
	if (t->shown < TUT_MIN_SHOW_S)
		return false;

	if (!stepSatisfied(t->step, in))
		return false;

	t->step  = (TutorialStep)(t->step + 1);
	t->shown = 0.0f;
	return true;
}

const char *tutorialText(const Tutorial *t)
{
	// No `< 0` guard: TutorialStep has no negative enumerator, so devkitARM gives the
	// enum an unsigned underlying type and warns that the comparison is always false
	// (-Wtype-limits, seen on the first device build of this file). The host build's
	// gcc chose a signed type and said nothing, which is exactly the kind of thing
	// that only shows up on the target.
	if (t->step >= TUT_STEP_COUNT)
		return NULL;
	return s_text[t->step];
}

bool tutorialDone(const Tutorial *t)
{
	return t->step >= TUT_DONE;
}
