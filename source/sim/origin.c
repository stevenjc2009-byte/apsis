// APSIS — the floating origin (Phase 2.1). See origin.h for the design and for the
// float-precision arithmetic behind ORIGIN_REBASE_M.

#include "origin.h"

void originInit(Origin *o, wvec2 world_start, double threshold)
{
	o->world     = world_start;
	o->threshold = threshold;
	o->rebases   = 0;
}

vec2 originToLocal(const Origin *o, wvec2 world)
{
	// The subtraction is done in double and ONLY the (small) difference is narrowed.
	// Narrowing first and subtracting in float would quantise both operands to ~1.4 km
	// at Mars distance and produce a local position that is pure noise — which is the
	// entire bug this module exists to prevent.
	const wvec2 d = wvSub(world, o->world);
	return v2((float)d.x, (float)d.y);
}

wvec2 originToWorld(const Origin *o, vec2 local)
{
	// float -> double is exact, so this direction loses nothing.
	return wvAdd(o->world, wv((double)local.x, (double)local.y));
}

bool originNeedsRebase(const Origin *o, wvec2 craft_world)
{
	// Compared squared, in double, to avoid a sqrt on a per-frame check.
	const wvec2 d = wvSub(craft_world, o->world);
	return wvLen2(d) > o->threshold * o->threshold;
}

vec2 originRebase(Origin *o, wvec2 craft_world)
{
	// The shift every existing local position needs is (old_origin - new_origin),
	// expressed in the local frame. Computed in double before narrowing for the same
	// reason as originToLocal.
	const wvec2 d = wvSub(o->world, craft_world);

	o->world = craft_world;
	o->rebases++;

	return v2((float)d.x, (float)d.y);
}
