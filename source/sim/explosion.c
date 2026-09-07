#include "sim/explosion.h"

#include <math.h>
#include <string.h>

// The cooling ramp, in the order a fireball goes through it. Four stops rather than a formula
// — see COLOUR in the header. The middle two are BRANDING.md's Burn (#FF9A3C) and Hazard
// (#F0B429); the first is white-hot and the last is the smoke that is left.
#define RAMP_STOPS 4

static const float s_ramp[RAMP_STOPS][3] = {
	{ 1.000f, 0.980f, 0.900f },   // white-hot
	{ 1.000f, 0.604f, 0.235f },   // Burn, BRANDING.md
	{ 0.941f, 0.706f, 0.161f },   // Hazard, BRANDING.md
	{ 0.180f, 0.165f, 0.160f },   // smoke
};

void explosionInit(ExplosionPool *p)
{
	if (!p)
		return;
	memset(p, 0, sizeof(*p));
}

int explosionSpawn(ExplosionPool *p, wvec2 pos, float sev)
{
	if (!p)
		return -1;

	if (!(sev >= 0.0f))
		sev = 0.0f;      // NaN-safe, same spelling as sim/impact.c and for the same reason
	else if (sev > 1.0f)
		sev = 1.0f;

	// A free slot first. Scanning rather than keeping a free-list head: the pool is six long,
	// so the scan is shorter than the pointer chase would be and cannot get out of step.
	int slot = -1;
	for (int i = 0; i < EXPLOSION_MAX; i++) {
		if (!p->e[i].live) {
			slot = i;
			break;
		}
	}

	// Full: the OLDEST goes, because it is the faintest and its disappearance is the one
	// nobody can see. See EVICTION in the header.
	if (slot < 0) {
		float oldest = -1.0f;
		slot = 0;
		for (int i = 0; i < EXPLOSION_MAX; i++) {
			if (p->e[i].age > oldest) {
				oldest = p->e[i].age;
				slot   = i;
			}
		}
	}

	p->e[slot].pos  = pos;
	p->e[slot].sev  = sev;
	p->e[slot].age  = 0.0f;
	p->e[slot].live = true;
	return slot;
}

void explosionStep(ExplosionPool *p, float dt)
{
	if (!p || !(dt > 0.0f))
		return;

	for (int i = 0; i < EXPLOSION_MAX; i++) {
		if (!p->e[i].live)
			continue;

		p->e[i].age += dt;
		if (p->e[i].age >= EXPLOSION_LIFE) {
			// Retired, not merely aged out: `live` is the single thing every other function
			// here tests, so a fireball that has run its life leaves no readable state behind
			// and cannot be sampled at an age past its own life.
			p->e[i].live = false;
			p->e[i].age  = EXPLOSION_LIFE;
		}
	}
}

int explosionLive(const ExplosionPool *p)
{
	if (!p)
		return 0;

	int n = 0;
	for (int i = 0; i < EXPLOSION_MAX; i++)
		if (p->e[i].live)
			n++;
	return n;
}

bool explosionSample(const ExplosionPool *p, int i,
                     wvec2 *pos, float *radius_m,
                     float *r, float *g, float *b, float *a)
{
	if (!p || i < 0 || i >= EXPLOSION_MAX || !p->e[i].live)
		return false;

	const Explosion *e = &p->e[i];
	const float      t = e->age / EXPLOSION_LIFE;   // 0..1, and live means age < LIFE

	if (pos)
		*pos = e->pos;

	if (radius_m) {
		// Severity picks the fireball this crash gets; sqrt(t) is the growth curve. See
		// THE SHAPE OF AN EXPLOSION.
		const float peak = EXPLOSION_R_MIN_PEAK
		                 + (EXPLOSION_R_MAX_PEAK - EXPLOSION_R_MIN_PEAK) * e->sev;
		*radius_m = EXPLOSION_R0 + (peak - EXPLOSION_R0) * sqrtf(t);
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
		// Solid while it grows, then squared to zero. See ALPHA in the header.
		if (t <= EXPLOSION_SOLID_FRAC) {
			*a = 1.0f;
		} else {
			const float k = (t - EXPLOSION_SOLID_FRAC) / (1.0f - EXPLOSION_SOLID_FRAC);
			const float m = 1.0f - k;
			*a = m * m;
		}
	}

	return true;
}
