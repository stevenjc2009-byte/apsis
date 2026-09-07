#include "sim/fuel.h"

#include "sim/engine.h"

// 5.2. One filter, used by every loop below, so a group-aware function cannot be right in
// one place and wrong in another. CRAFT_GROUP_ALL matches everything — see sim/craft.h.
static inline bool inGroup(const Craft *c, int slot, int group)
{
	return group == CRAFT_GROUP_ALL || c->part[slot].group == group;
}

void craftFuelInit(CraftFuel *f, const Craft *c)
{
	f->count = c->count;
	for (int i = 0; i < c->count; i++)
		f->remaining[i] = c->table->part[c->part[i].part].fuel_mass;
}

float craftFuelRemaining(const CraftFuel *f)
{
	float t = 0.0f;
	for (int i = 0; i < f->count; i++)
		t += f->remaining[i];
	return t;
}

float craftGroupFuelRemaining(const CraftFuel *f, const Craft *c, int group)
{
	float t = 0.0f;
	for (int i = 0; i < f->count && i < c->count; i++)
		if (inGroup(c, i, group))
			t += f->remaining[i];
	return t;
}

float craftFuelCapacity(const Craft *c)
{
	return craftGroupFuelCapacity(c, CRAFT_GROUP_ALL);
}

float craftGroupFuelCapacity(const Craft *c, int group)
{
	float t = 0.0f;
	for (int i = 0; i < c->count; i++)
		if (inGroup(c, i, group))
			t += c->table->part[c->part[i].part].fuel_mass;
	return t;
}

float craftFuelFraction(const CraftFuel *f, const Craft *c)
{
	const float cap = craftFuelCapacity(c);
	return (cap > 0.0f) ? craftFuelRemaining(f) / cap : 0.0f;
}

float craftGroupFuelFraction(const CraftFuel *f, const Craft *c, int group)
{
	const float cap = craftGroupFuelCapacity(c, group);
	return (cap > 0.0f) ? craftGroupFuelRemaining(f, c, group) / cap : 0.0f;
}

bool craftHasFuel(const CraftFuel *f)
{
	return craftFuelRemaining(f) > 0.0f;
}

bool craftGroupHasFuel(const CraftFuel *f, const Craft *c, int group)
{
	return craftGroupFuelRemaining(f, c, group) > 0.0f;
}

float craftPartMassNow(const Craft *c, const CraftFuel *f, int slot)
{
	if (slot < 0 || slot >= c->count)
		return 0.0f;
	return c->table->part[c->part[slot].part].dry_mass + f->remaining[slot];
}

float craftMassNow(const Craft *c, const CraftFuel *f)
{
	return craftGroupMassNow(c, f, CRAFT_GROUP_ALL);
}

float craftGroupMassNow(const Craft *c, const CraftFuel *f, int group)
{
	float m = 0.0f;
	for (int i = 0; i < c->count; i++)
		if (inGroup(c, i, group))
			m += craftPartMassNow(c, f, i);
	return m;
}

float craftFuelDensity(const Craft *c, const CraftFuel *f, int slot)
{
	if (slot < 0 || slot >= c->count)
		return 0.0f;

	const Part *p    = &c->table->part[c->part[slot].part];
	const float area = craftHullArea(p->hull, p->hull_count);
	// P24, wave 7. Consistency with the guard above: `area <= 0.0f` is false for a NaN area.
	// Reachability is low — hull geometry comes from the static data/parts.txt, not runtime
	// input — so this is a consistency fix rather than a proven bug.
	if (!(area > 0.0f))
		return 0.0f;

	return craftPartMassNow(c, f, slot) / area;
}

float craftFuelBurn(CraftFuel *f, const Craft *c, float kg)
{
	return craftGroupFuelBurn(f, c, CRAFT_GROUP_ALL, kg);
}

float craftGroupFuelBurn(CraftFuel *f, const Craft *c, int group, float kg)
{
	// P24, wave 7. `kg <= 0.0f` is false for a NaN kg — every comparison against NaN is
	// false — so a NaN burn request used to pass straight through to `frac = kg / total`
	// below, which comes out NaN, and the per-tank loop then wrote NaN into EVERY tank in
	// the group. Unlike heat, a poisoned tank never recovers: CraftFuel is per-flight state
	// that lives on the CraftBody for the whole flight, so craftFuelRemaining, craftMassNow
	// and craftFuelFraction would return NaN for the rest of that flight. `!(kg > 0.0f)`
	// catches NaN the same way it rejects zero and negative, in one comparison — see
	// sim/electric.c's craftGroupChargeMove, "SHAPED EXACTLY LIKE sim/fuel.h ON PURPOSE",
	// which guards its own untrusted request the same way.
	if (!(kg > 0.0f))
		return 0.0f;

	const float total = craftGroupFuelRemaining(f, c, group);
	if (total <= 0.0f)
		return 0.0f;

	// Everything in the GROUP drains by the same FRACTION, so no tank empties before another
	// and the centre of mass slides smoothly. Across groups nothing is shared at all: see the
	// header on what 5.2 did and did not do here.
	//
	// Capped at 1.0 rather than allowed to overshoot: asking for more than is left empties
	// the tanks and returns what was really there, and the caller scales its thrust by the
	// returned figure. Without that a rocket gets a whole step of thrust out of propellant
	// that did not exist.
	float frac = kg / total;
	if (frac >= 1.0f) {
		for (int i = 0; i < f->count && i < c->count; i++)
			if (inGroup(c, i, group))
				f->remaining[i] = 0.0f;
		return total;
	}

	float burned = 0.0f;
	for (int i = 0; i < f->count && i < c->count; i++) {
		if (!inGroup(c, i, group))
			continue;
		const float take = f->remaining[i] * frac;
		f->remaining[i] -= take;
		burned          += take;
	}
	return burned;
}

float craftThrust(const Craft *c, const CraftFuel *f, float throttle, float density_norm)
{
	return craftGroupThrust(c, f, CRAFT_GROUP_ALL, throttle, density_norm);
}

float craftGroupThrust(const Craft *c, const CraftFuel *f, int group,
                       float throttle, float density_norm)
{
	if (!craftGroupHasFuel(f, c, group))
		return 0.0f;

	float t = 0.0f;
	for (int i = 0; i < c->count; i++)
		if (inGroup(c, i, group))
			t += engineThrust(&c->table->part[c->part[i].part], throttle, density_norm);
	return t;
}

float craftMassFlow(const Craft *c, float throttle)
{
	return craftGroupMassFlow(c, CRAFT_GROUP_ALL, throttle);
}

float craftGroupMassFlow(const Craft *c, int group, float throttle)
{
	// P24, wave 7. Same NaN gap as engine.c's clamp01, and independently reachable: this
	// function keeps its own copy of the clamp rather than sharing engine.c's, so fixing one
	// does not fix the other. `throttle < 0.0f` / `> 1.0f` are both false for a NaN
	// throttle, which would otherwise multiply straight into `m` below. Flipped the same
	// way, landing a NaN on 0; every finite in-range throttle clamps exactly as before.
	if (!(throttle > 0.0f)) throttle = 0.0f;
	if (!(throttle < 1.0f)) throttle = 1.0f;

	float m = 0.0f;
	for (int i = 0; i < c->count; i++)
		if (inGroup(c, i, group))
			m += engineMassFlowMax(&c->table->part[c->part[i].part]) * throttle;
	return m;
}
