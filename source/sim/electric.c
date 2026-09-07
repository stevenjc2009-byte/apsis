// APSIS — electrical charge. See electric.h for the model and for what it deliberately
// does not do.

#include "sim/electric.h"

#include <math.h>

// The same one-line filter sim/fuel.c uses, for the same reason: a group-aware function that
// spells its own membership test cannot be right in one place and wrong in another.
static inline bool inGroup(const Craft *c, int slot, int group)
{
	return group == CRAFT_GROUP_ALL || c->part[slot].group == group;
}

static inline const Part *slotPart(const Craft *c, int slot)
{
	return &c->table->part[c->part[slot].part];
}

void craftPowerInit(CraftPower *e, const Craft *c)
{
	e->count = c->count;
	for (int i = 0; i < c->count; i++)
		e->charge[i] = slotPart(c, i)->charge_max;
}

float craftGroupChargeStored(const CraftPower *e, const Craft *c, int group)
{
	float t = 0.0f;
	for (int i = 0; i < e->count && i < c->count; i++)
		if (inGroup(c, i, group))
			t += e->charge[i];
	return t;
}

float craftChargeStored(const CraftPower *e)
{
	float t = 0.0f;
	for (int i = 0; i < e->count; i++)
		t += e->charge[i];
	return t;
}

float craftGroupChargeCapacity(const Craft *c, int group)
{
	float t = 0.0f;
	for (int i = 0; i < c->count; i++)
		if (inGroup(c, i, group))
			t += slotPart(c, i)->charge_max;
	return t;
}

float craftChargeCapacity(const Craft *c)
{
	return craftGroupChargeCapacity(c, CRAFT_GROUP_ALL);
}

float craftGroupChargeFraction(const CraftPower *e, const Craft *c, int group)
{
	const float cap = craftGroupChargeCapacity(c, group);
	return (cap > 0.0f) ? craftGroupChargeStored(e, c, group) / cap : 0.0f;
}

float craftChargeFraction(const CraftPower *e, const Craft *c)
{
	return craftGroupChargeFraction(e, c, CRAFT_GROUP_ALL);
}

float electricSolarExposure(float light, float ambient, double sun_dist)
{
	if (!(sun_dist > 0.0) || !isfinite(sun_dist))
		return 0.0f;

	// Undo the night-side floor: [ambient, 1] becomes [0, 1], so a panel on the dark side
	// makes nothing while the ground there is still visible. See the header note.
	float lit = light;
	if (ambient < 1.0f)
		lit = (light - ambient) / (1.0f - ambient);
	if (lit < 0.0f) lit = 0.0f;
	if (lit > 1.0f) lit = 1.0f;

	// Inverse square, capped at the rated output. A craft between the sun and the home orbit
	// gets no bonus: the cap keeps the whole system's arithmetic inside numbers the battery
	// clamp already handles, and a panel that overperforms nearer the sun is a reward for
	// going somewhere hot enough to destroy the craft anyway.
	const double ratio = ELECTRIC_SOLAR_REF_DIST / sun_dist;
	double falloff = ratio * ratio;
	if (falloff > 1.0)
		falloff = 1.0;

	return lit * (float)falloff;
}

float craftGroupPowerOutput(const Craft *c, int group, float exposure)
{
	if (exposure < 0.0f) exposure = 0.0f;
	if (exposure > 1.0f) exposure = 1.0f;

	float w = 0.0f;
	for (int i = 0; i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const Part *p = slotPart(c, i);
		w += p->solar_output * exposure;   // the sun's half
		w += p->rtg_output;                // the half that does not care
	}
	return w;
}

float craftPowerOutput(const Craft *c, float exposure)
{
	return craftGroupPowerOutput(c, CRAFT_GROUP_ALL, exposure);
}

float craftGroupPowerDraw(const Craft *c, int group, bool rcs_firing)
{
	float w = 0.0f;
	for (int i = 0; i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const Part *p = slotPart(c, i);
		if (!partDrawsPower(p))
			continue;
		// The one duty-cycle rule in the system, and it is derived from what the part is
		// rather than stored beside its draw. See the header.
		if (partIsRcs(p) && !rcs_firing)
			continue;
		w += p->power_draw;
	}
	return w;
}

float craftPowerDraw(const Craft *c, bool rcs_firing)
{
	return craftGroupPowerDraw(c, CRAFT_GROUP_ALL, rcs_firing);
}

float craftGroupChargeMove(CraftPower *e, const Craft *c, int group, float joules)
{
	if (joules == 0.0f || !isfinite(joules))
		return 0.0f;

	if (joules < 0.0f) {
		// DRAINING. Proportional across every battery that still has something in it, the
		// same rule sim/fuel.c drains tanks by, so no cell empties before another and a
		// craft's stored charge is one number however many batteries it is spread over.
		const float want  = -joules;
		const float total = craftGroupChargeStored(e, c, group);
		if (total <= 0.0f)
			return 0.0f;
		if (want >= total) {
			for (int i = 0; i < e->count && i < c->count; i++)
				if (inGroup(c, i, group))
					e->charge[i] = 0.0f;
			return -total;
		}
		const float frac = want / total;
		float moved = 0.0f;
		for (int i = 0; i < e->count && i < c->count; i++) {
			if (!inGroup(c, i, group))
				continue;
			const float take = e->charge[i] * frac;
			e->charge[i] -= take;
			moved        += take;
		}
		return -moved;
	}

	// CHARGING. Proportional across the HEADROOM rather than across the stored charge: the
	// emptiest cell takes the most, which is what fills a bank evenly and what stops a
	// battery that is already full from being handed joules it has to throw away.
	float room = 0.0f;
	for (int i = 0; i < e->count && i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const float r = slotPart(c, i)->charge_max - e->charge[i];
		if (r > 0.0f)
			room += r;
	}
	if (room <= 0.0f)
		return 0.0f;

	if (joules >= room) {
		for (int i = 0; i < e->count && i < c->count; i++)
			if (inGroup(c, i, group))
				e->charge[i] = slotPart(c, i)->charge_max;
		return room;
	}

	const float frac = joules / room;
	float moved = 0.0f;
	for (int i = 0; i < e->count && i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const float r = slotPart(c, i)->charge_max - e->charge[i];
		if (r <= 0.0f)
			continue;
		const float give = r * frac;
		e->charge[i] += give;
		moved        += give;
	}
	return moved;
}

float craftPowerStep(CraftPower *e, const Craft *c, int group,
                     float exposure, bool rcs_firing, float dt)
{
	if (!(dt > 0.0f) || !isfinite(dt))
		return 0.0f;

	const float net_w = craftGroupPowerOutput(c, group, exposure)
	                  - craftGroupPowerDraw(c, group, rcs_firing);
	if (net_w == 0.0f)
		return 0.0f;

	// The batteries absorb the difference and nothing else does. A surplus with no battery
	// to hold it is thrown away, which is what a panel with nowhere to send its current
	// really does; a deficit with no battery to cover it is simply unmet.
	craftGroupChargeMove(e, c, group, net_w * dt);
	return net_w;
}

bool craftGroupIsPowered(const CraftPower *e, const Craft *c, int group, float exposure)
{
	bool has_probe = false;
	for (int i = 0; i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const Part *p = slotPart(c, i);
		// A crewed pod is never lost to a flat battery. See the header on why this is an
		// asymmetry and not an oversight.
		if (partIsCrewed(p))
			return true;
		if (partIsProbe(p))
			has_probe = true;
	}
	if (!has_probe)
		return false;

	const float cap = craftGroupChargeCapacity(c, group);
	if (cap > 0.0f)
		return craftGroupChargeStored(e, c, group) > cap * ELECTRIC_DARK_FRACTION;

	// No battery at all: the craft is alive exactly while its generators cover it. This is
	// the RTG-and-nothing-else build, and it is a legitimate one — refusing to power it
	// because there is no cell to measure a fraction of would be an arbitrary rule.
	return craftGroupPowerOutput(c, group, exposure)
	    >= craftGroupPowerDraw(c, group, false);
}
