// APSIS — the first-flight tutorial (Phase 10.7).
//
// WHAT THIS IS
//
// A five-step state machine that decides which single line of guidance a first-time
// player should be looking at, and when that line is allowed to change. It is the whole
// tutorial: there is no scripted mission, no forced input, nothing is disabled, and the
// player can ignore every line and fly however they like. PLAN.md asks for a "tutorial /
// first-launch flow", and on a 400x240 screen belonging to a game whose entire subject is
// a rocket, the flow that fits is one line at a time that gets out of the way.
//
// WHY IT IS A sim/ MODULE AND NOT SIX ifs IN world.c
//
// Because the interesting behaviour is entirely about ORDERING and TIMING — which step
// may advance, when, and what must not skip — and that is exactly the kind of thing that
// is untestable once it is tangled up with a live Box2D world and a camera. Here it is
// pure data in, pure state out: no file I/O, no GPU, no libctru. tests/test_tutorial.c
// grades it on the host.
//
// FIRST-LAUNCH DETECTION IS NOT IN HERE, deliberately. Whether this is the player's first
// flight is a question about the SD card (does sdmc:/apsis/flown.txt exist), and sim/ has
// no business opening files — every other module in this directory is the same. The scene
// answers that question and calls tutorialReset() or tutorialSkip() accordingly.
//
// THE STEPS CANNOT BE SATISFIED OUT OF ORDER, and that is a decision rather than an
// oversight. A player who mashes A during the throttle step does not skip to the staging
// step: the tutorial is a sequence of things to learn, and letting a stray press consume
// a step the player never read teaches nothing. The cost is that a player who already
// knows the game has to fly the sequence to clear it — which is why tutorialSkip exists
// and why the completion marker is written the moment it finishes, once, ever.

#pragma once

#include <stdbool.h>

typedef enum {
	TUT_THROTTLE = 0,   // "D-PAD UP: THROTTLE UP"
	TUT_LIFTOFF,        // "HOLD IT: WAIT FOR LIFT-OFF"
	TUT_STEER,          // "D-PAD L/R: TILT THE ROCKET"
	TUT_STAGE,          // "A: DROP THE EMPTY STAGE"
	TUT_ZOOM,           // "R: ZOOM OUT AND LOOK"
	TUT_DONE,
	TUT_STEP_COUNT
} TutorialStep;

// Everything the tutorial is allowed to know about the flight. The scene fills this in
// from what it already has; nothing here is computed for the tutorial's benefit.
//
// The three booleans are EDGE flags — "the player did this on this frame" — not held
// states, because the thing being taught is that the control exists, and a held stick is
// one lesson, not sixty.
typedef struct {
	float throttle;     // commanded throttle, 0..1
	float altitude;     // metres above the surface, of the flown craft
	bool  steered;      // left or right was pressed this frame
	bool  staged;       // a stage fired this frame
	bool  zoomed_out;   // the zoom-out control was pressed this frame
} TutorialInput;

typedef struct {
	TutorialStep step;
	float        shown;   // seconds the current step has been on screen
} Tutorial;

// Altitude at which "wait for lift-off" is considered learned. 100 m is about two and a
// half rocket lengths and roughly three seconds off the pad at the default craft's thrust
// to weight — far enough that the player has watched it happen, close enough that they
// have not got bored.
#define TUT_LIFTOFF_ALT_M   100.0f

// Throttle that counts as "throttled up". Deliberately not >0: the D-pad ramps the
// throttle over time, so a single frame of a fingertip touch would otherwise clear the
// step before the number on the HUD had visibly moved.
#define TUT_THROTTLE_MIN    0.10f

// A step must be on screen this long before it may advance. Without it the throttle step
// and the lift-off step can both clear inside one second on a light craft and the player
// sees two lines flash past unread. This is the entire reason `shown` exists.
#define TUT_MIN_SHOW_S      0.75f

// Start the tutorial at step one.
void tutorialReset(Tutorial *t);

// Jump straight to TUT_DONE. For the player who has flown before, and for the option in
// the title menu.
void tutorialSkip(Tutorial *t);

// Advance the clock and, if this step's condition is met and it has been on screen long
// enough, move to the next one. Returns true on the frame the step CHANGED, which is what
// the scene uses to decide whether anything needs redrawing or a sound needs playing.
//
// Safe to call after TUT_DONE: it does nothing and returns false, so the scene does not
// need its own "is it finished" test around the call.
bool tutorialUpdate(Tutorial *t, const TutorialInput *in, float dt);

// The line to show, or NULL when there is nothing left to teach. Uppercase, short, and
// sized for the 8 px font at the top of the screen — 24 characters is the budget.
const char *tutorialText(const Tutorial *t);

bool tutorialDone(const Tutorial *t);
