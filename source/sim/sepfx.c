#include "sim/sepfx.h"

#include <math.h>
#include <string.h>

// The cooling ramp, in the order a puff of decoupler gas goes through it. Three stops rather
// than four, because this is over in half a second and never reaches the sooty stage a
// fireball ends at — a separation leaves a pale smudge, not a smoke cloud. Walked
// piecewise-linearly for the reason sim/explosion.c gives.
#define RAMP_STOPS 3

static const float s_ramp[RAMP_STOPS][3] = {
	{ 1.000f, 0.980f, 0.920f },   // white-hot, the instant the charge fires
	{ 0.860f, 0.840f, 0.820f },   // cooling, still lit by its own flash
	{ 0.560f, 0.560f, 0.575f },   // pale grey, faintly blue from the sky it is fading into
};

// The decoupler width the tuning constants are written for, in metres. A separator this wide
// gets exactly SEPFX_SPEED and SEPFX_R0/R1; anything else scales linearly off it, clamped at
// both ends so a 0.4 m probe decoupler still makes a visible puff and a 5 m one does not
// throw gas half a screen.
#define SEPFX_REF_WIDTH 1.6f
#define SEPFX_SCALE_MIN 0.45f
#define SEPFX_SCALE_MAX 2.20f

static float clampf(float v, float lo, float hi)
{
	// Written as a pair of one-sided tests rather than fminf/fmaxf so a NaN comes out as `lo`
	// instead of propagating — the same NaN-safe spelling sim/impact.c uses, and for the same
	// reason: one NaN here would put a quad at an undefined screen position rather than
	// nowhere, and a garbage triangle across the top screen is a much worse bug to chase than
	// a puff that came out slightly small.
	if (!(v > lo))
		return lo;
	if (v > hi)
		return hi;
	return v;
}

// Which way blob `k` leaves the seam, as an angle offset from the seam's own rotation.
//
// SEPFX_PUFFS blobs, alternating sides so that an event truncated by a low particle budget
// would still be symmetric, and fanned within SEPFX_SPREAD of the perpendicular. Deterministic
// on purpose — see NO CLOCK, NO ALLOCATION, NO RANDOMNESS in the header.
static float puffAngle(int k)
{
	const int   side = (k & 1) ? 1 : -1;              // starboard, port, starboard, ...
	const int   j    = k >> 1;                        // 0..SEPFX_PUFFS/2-1 within that side
	const int   n    = SEPFX_PUFFS / 2;
	// Centre the fan on the perpendicular: with four a side this gives -1.5, -0.5, +0.5, +1.5
	// of a step, so no blob leaves along the perpendicular exactly and the pair reads as a
	// spray rather than as a cross.
	const float mid  = ((float)n - 1.0f) * 0.5f;
	const float off  = (n > 1) ? (((float)j - mid) / mid) * SEPFX_SPREAD : 0.0f;

	// ACROSS the stack: +x on one side, -x on the other. Craft space has +y along the
	// rocket's own up (sim/craft.h), and a decoupler at rot 0 is an inline part whose axis is
	// that same +y — so the two stages are in the way at +y and -y, and the only way out for
	// the gas is +-x.
	//
	// MEASURED, NOT ASSUMED. This was written as `side * 90 degrees` first, which is what
	// "sideways" reads like right up until you ask sideways FROM WHAT, and the first emulator
	// run photographed the answer: scratchpad/p20sep/t090_A shows two clusters of gas, one
	// directly above the seam and one directly below it, both INSIDE the rocket. The fan was
	// leaving along the stack. Nothing in a test that only asks whether the blobs went
	// opposite ways can see that — which is why the test covering this now names the axis.
	const float base = (side > 0) ? 0.0f : 3.14159265f;
	return base + off * (float)side;
}

void sepfxInit(SepFxPool *p)
{
	if (!p)
		return;
	memset(p, 0, sizeof(*p));
}

int sepfxSpawn(SepFxPool *p, wvec2 pos, float rot, float scale_m)
{
	if (!p)
		return -1;

	// A free slot first. Scanning rather than keeping a free-list head, for the reason
	// sim/explosion.c gives: four slots is shorter to scan than a pointer chase and cannot
	// get out of step with `live`.
	int slot = -1;
	for (int i = 0; i < SEPFX_MAX; i++) {
		if (!p->e[i].live) {
			slot = i;
			break;
		}
	}

	// Full: the OLDEST goes. It is the faintest, so its disappearance is the one nobody can
	// see, and evicting rather than refusing means a separation that happened is always a
	// separation that was seen — which matters more here than it does for a fireball, because
	// this puff IS the feedback that the stage let go.
	if (slot < 0) {
		float oldest = -1.0f;
		slot = 0;
		for (int i = 0; i < SEPFX_MAX; i++) {
			if (p->e[i].age > oldest) {
				oldest = p->e[i].age;
				slot   = i;
			}
		}
	}

	p->e[slot].pos   = pos;
	p->e[slot].rot   = rot;
	p->e[slot].scale = clampf(scale_m / SEPFX_REF_WIDTH, SEPFX_SCALE_MIN, SEPFX_SCALE_MAX);
	p->e[slot].age   = 0.0f;
	p->e[slot].live  = true;
	return slot;
}

void sepfxStep(SepFxPool *p, float dt)
{
	if (!p || !(dt > 0.0f))
		return;

	for (int i = 0; i < SEPFX_MAX; i++) {
		if (!p->e[i].live)
			continue;

		p->e[i].age += dt;
		if (p->e[i].age >= SEPFX_LIFE) {
			// Retired, not merely aged out — `live` is the single thing every other function
			// here tests, so a puff that has run its life cannot be sampled at an age past
			// its own life.
			p->e[i].live = false;
			p->e[i].age  = SEPFX_LIFE;
		}
	}
}

int sepfxLive(const SepFxPool *p)
{
	if (!p)
		return 0;

	int n = 0;
	for (int i = 0; i < SEPFX_MAX; i++)
		if (p->e[i].live)
			n++;
	return n;
}

bool sepfxSample(const SepFxPool *p, int i, int k,
                 wvec2 *pos, float *radius_m,
                 float *r, float *g, float *b, float *a)
{
	if (!p || i < 0 || i >= SEPFX_MAX || k < 0 || k >= SEPFX_PUFFS || !p->e[i].live)
		return false;

	const SepFx *e = &p->e[i];
	const float  t = e->age / SEPFX_LIFE;   // 0..1, and live means age < LIFE

	if (pos) {
		// Exponential drag, integrated exactly rather than stepped: distance is
		// (v0/c) * (1 - e^-ct). Doing it closed-form means a blob's position depends only on
		// its age, so a frame drop cannot make one puff overtake another, and the whole life
		// of an event can be walked in a test loop at any dt.
		const float ang  = e->rot + puffAngle(k);
		const float dist = (SEPFX_SPEED / SEPFX_DRAG)
		                 * (1.0f - expf(-SEPFX_DRAG * e->age)) * e->scale;

		// Narrowed to double exactly once, at the one point the float layer meets the world
		// layer — the rule sim/wvec2.h sets out.
		*pos = wvAdd(e->pos, wv((double)(cosf(ang) * dist),
		                        (double)(sinf(ang) * dist)));
	}

	if (radius_m) {
		// sqrt(t), so a blob is most of its final size within the first few frames and then
		// coasts. Gas expands fastest the instant it stops being contained, and the curve
		// that says so is the same one a fireball uses.
		*radius_m = (SEPFX_R0 + (SEPFX_R1 - SEPFX_R0) * sqrtf(t)) * e->scale;
	}

	if (r || g || b) {
		// Walk the ramp: t maps onto RAMP_STOPS-1 segments, and the last stop is reached
		// exactly at t = 1 rather than one segment early.
		const float u   = t * (float)(RAMP_STOPS - 1);
		int         seg = (int)u;
		if (seg >= RAMP_STOPS - 1)
			seg = RAMP_STOPS - 2;
		const float f = u - (float)seg;

		if (r) *r = s_ramp[seg][0] + (s_ramp[seg + 1][0] - s_ramp[seg][0]) * f;
		if (g) *g = s_ramp[seg][1] + (s_ramp[seg + 1][1] - s_ramp[seg][1]) * f;
		if (b) *b = s_ramp[seg][2] + (s_ramp[seg + 1][2] - s_ramp[seg][2]) * f;
	}

	if (a) {
		// Solid while it grows, then squared to zero — the same two-part alpha a fireball
		// has. The square rather than a straight line is what stops the puff snapping out of
		// existence: a linear fade is still 20% opaque one frame before it is gone.
		if (t <= SEPFX_SOLID_FRAC) {
			*a = 1.0f;
		} else {
			const float m = 1.0f - (t - SEPFX_SOLID_FRAC) / (1.0f - SEPFX_SOLID_FRAC);
			*a = m * m;
		}
	}

	return true;
}
