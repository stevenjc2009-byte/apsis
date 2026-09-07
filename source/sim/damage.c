#include "sim/damage.h"

#include <math.h>

// Is `i` inside the subtree hanging off `slot` — `slot` itself included?
//
// The same walk sim/craft.c uses, and the same reason it terminates: `parent` is always a
// SMALLER index than the slot, so climbing can only go down and must stop. A part before
// `slot` in the array cannot be below it, which is what the early return says.
//
// The walk deliberately does NOT look at group ids. This is asking a question about the
// craft's DESIGN — what hangs off what — and the group filter is applied by the caller, on
// which parts it then counts. Mixing the two is the bug 5.2 recorded in craft.h.
static bool inSubtree(const Craft *c, int slot, int i)
{
	if (i < slot)
		return false;
	int at = i;
	while (at > slot)
		at = c->part[at].parent;
	return at == slot;
}

float damageJointForce(const Craft *c, const CraftFuel *f, int group, int slot,
                       vec2 accel, vec2 gravity, float group_thrust)
{
	if (!c || slot < 0 || slot >= c->count)
		return 0.0f;
	if (c->part[slot].group != group)
		return 0.0f;
	if (craftGroupRoot(c, group) == slot)
		return 0.0f;   // no join above it inside the group; see the header

	// One sweep, three sums: the root side's mass now, the root side's vacuum thrust, and the
	// whole group's vacuum thrust. Doing it in one pass rather than three calls keeps this at
	// one walk of 96 slots on the frame a rocket is being destroyed on.
	float m_root  = 0.0f;
	float tv_root = 0.0f;
	float tv_all  = 0.0f;

	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != group)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		tv_all += p->thrust_vac;

		if (inSubtree(c, slot, i))
			continue;   // the far side of the cut

		m_root  += craftPartMassNow(c, f, i);
		tv_root += p->thrust_vac;
	}

	// The root side's share of what the group actually produced. Zero denominator means the
	// group has no engines at all, in which case its share of nothing is nothing.
	const float t_root = (tv_all > 0.0f) ? group_thrust * (tv_root / tv_all) : 0.0f;

	// F = m (a - g) - T, with thrust along the craft's own +Y. See the header on the frame,
	// and on why this is a magnitude rather than a signed axial load.
	const vec2 f_vec = v2Sub(v2Scale(v2Sub(accel, gravity), m_root), v2(0.0f, t_root));
	return v2Len(f_vec);
}

int damageFailedJoints(const Craft *c, const CraftFuel *f, int group,
                       vec2 accel, vec2 gravity, float group_thrust,
                       int *out, int max_out)
{
	if (!c || !out || max_out <= 0)
		return 0;

	const int root = craftGroupRoot(c, group);
	if (root < 0)
		return 0;   // empty group, or two islands sharing an id — nothing safe to break

	int   n = 0;
	float ratio[CRAFT_PART_MAX];

	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != group || i == root)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		if (!partCanBreak(p))
			continue;   // strength 0 is indestructible; see sim/part.h

		const float load = damageJointForce(c, f, group, i, accel, gravity, group_thrust);

		// P24, wave 7: the OPPOSITE polarity from this wave's other guards. Everywhere else
		// a `<=`-shaped check lets a NaN through; here a NaN load would instead get treated
		// as an OVERLOAD, because `load <= p->joint_strength` is false for NaN just like
		// every other comparison, and "not <=" reads as "over the limit". Left unguarded, a
		// NaN acceleration would report a phantom joint failure and break a part that never
		// actually overloaded. isfinite() is checked explicitly, before the real strength
		// comparison, rather than folded into it.
		if (!isfinite(load))
			continue;
		if (load <= p->joint_strength)
			continue;

		// Insertion sort by how far over the limit it is, worst first. n is the number of
		// FAILED joins, which is at most the group's part count and in practice one or two,
		// so this is a few compares and not a sort worth naming.
		const float r = load / p->joint_strength;

		// Full, and this one is no worse than the weakest we kept: it loses. Testing this
		// BEFORE the shift is what keeps the write index inside `out`, which the caller
		// sized at max_out and not at CRAFT_PART_MAX.
		if (n == max_out && r <= ratio[max_out - 1])
			continue;

		int k = (n < max_out) ? n : max_out - 1;
		while (k > 0 && ratio[k - 1] < r) {
			ratio[k] = ratio[k - 1];
			out[k]   = out[k - 1];
			k--;
		}
		ratio[k] = r;
		out[k]   = i;
		if (n < max_out)
			n++;
	}

	return n;
}
