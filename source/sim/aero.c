#include "sim/aero.h"

#include <math.h>

// One part's span on one axis, and the coefficient that goes with it.
typedef struct {
	float lo, hi, cd;
} Span;

// Insertion sort by `lo`. n is at most CRAFT_PART_MAX (160 since 7.6 raised it from 96) and
// this runs once per craft build, so the simplest correct sort is the right one — a qsort()
// here would cost a libc call and a comparator for no measurable gain. Insertion sort is
// O(n^2) in the worst case, so the raise made the worst case 2.8x what it was; at 160 that is
// 12,720 compares once per build and not per frame, which is why the sort did not have to
// change with the cap.
static void sortSpans(Span *s, int n)
{
	for (int i = 1; i < n; i++) {
		const Span key = s[i];
		int j = i - 1;
		while (j >= 0 && s[j].lo > key.lo) {
			s[j + 1] = s[j];
			j--;
		}
		s[j + 1] = key;
	}
}

// Total length of the union of the spans, and the mean Cd weighted by each span's OWN
// length. Overlapping parts merge, so a two-tank stack presents one tank's width.
//
// The Cd weight deliberately uses the part's own span rather than its contribution to the
// union: a part hidden directly behind another still has its shape, and apportioning the
// coefficient by who-shadows-whom is a wake model, which this is explicitly not.
static void unionSpans(Span *s, int n, float *out_width, float *out_cd)
{
	*out_width = 0.0f;
	*out_cd    = 0.0f;
	if (n <= 0)
		return;

	sortSpans(s, n);

	float total = 0.0f;
	float lo = s[0].lo, hi = s[0].hi;
	for (int i = 1; i < n; i++) {
		if (s[i].lo > hi) {          // a gap — close the run and start a new one
			total += hi - lo;
			lo = s[i].lo;
			hi = s[i].hi;
		} else if (s[i].hi > hi) {
			hi = s[i].hi;
		}
	}
	total += hi - lo;

	float wsum = 0.0f, cdsum = 0.0f;
	for (int i = 0; i < n; i++) {
		const float w = s[i].hi - s[i].lo;
		wsum  += w;
		cdsum += w * s[i].cd;
	}

	*out_width = total;
	*out_cd    = (wsum > 0.0f) ? cdsum / wsum : 0.0f;
}

void aeroCrossSection(const Craft *c, CrossSection *cs)
{
	aeroGroupCrossSection(c, CRAFT_GROUP_ALL, cs);
}

void aeroGroupCrossSection(const Craft *c, int group, CrossSection *cs)
{
	cs->axial = cs->lateral = cs->cd_axial = cs->cd_lateral = 0.0f;
	cs->cop_axial = cs->cop_lateral = v2(0.0f, 0.0f);
	cs->wsum_axial = cs->wsum_lateral = 0.0f;
	if (!c || c->count <= 0)
		return;

	Span sx[CRAFT_PART_MAX];   // spans on craft x — what an AXIAL headwind sees
	Span sy[CRAFT_PART_MAX];   // spans on craft y — what a BROADSIDE one sees
	int  n = 0;

	// P3. The two centre-of-pressure sums, accumulated in this same walk rather than in a
	// second one: the numerator needs the part's OFFSET, which unionSpans has projected away
	// by the time it sees anything. Each part is placed at its centre, the same point its
	// spans are built around, so the centroid and the widths cannot disagree about where a
	// part is.
	vec2  nax = v2(0.0f, 0.0f), nlat = v2(0.0f, 0.0f);
	float wax = 0.0f,           wlat = 0.0f;

	for (int i = 0; i < c->count; i++) {
		// 5.2. A separated booster presents ITS OWN width, not the
		// silhouette of the rocket it fell off.
		if (group != CRAFT_GROUP_ALL && c->part[i].group != group)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		const vec2  o = c->part[i].offset;

		// Verification pass (this session). A NaN offset or rotation cannot come from a
		// live placement today — craftfile.c's asFloat rejects a non-finite x/y/rot at
		// load, and craftAttach only ever derives an offset from two already-finite node
		// positions — but this loop is a public entry point (aeroCrossSection /
		// aeroGroupCrossSection in aero.h) and unionSpans has no defence of its own: a
		// NaN lo/hi sorts and merges as a no-op (every comparison against NaN is false,
		// same house rule as everywhere else in this file), so it survives all the way
		// to `total += hi - lo`, which is NaN - NaN = NaN. That NaN then sits in the
		// CACHE — axial or lateral — for the whole flight, and every aeroDrag call C18
		// makes against it comes back NaN too. NOT REACHABLE TODAY; guarded anyway, the
		// same call this file already made for atmosphereDensity's height/scale_height
		// (P24, wave 7) — a corrupted craft file is exactly the kind of input a loader
		// bug could one day let through, and the alternative to guarding here is a NaN
		// that is otherwise invisible until a rocket built from it silently won't fly.
		// Skipped like a part that isn't there, matching heating.c's "a non-finite mass
		// contributes NO heat" rule: a part this file cannot place anywhere has to
		// contribute nothing rather than something wrong.
		if (!isfinite(o.x) || !isfinite(o.y) || !isfinite(c->part[i].rot))
			continue;

		// A part rotated in its slot presents a wider box on both axes. Zero for
		// everything at Phase 4 (see craft.h), written out because Phase 5's radial
		// boosters are the first thing that will not be.
		const float ca = fabsf(cosf(c->part[i].rot));
		const float sa = fabsf(sinf(c->part[i].rot));
		const float hw = 0.5f * (p->width * ca + p->height * sa);
		const float hh = 0.5f * (p->width * sa + p->height * ca);

		sx[n].lo = o.x - hw; sx[n].hi = o.x + hw; sx[n].cd = p->cd;
		sy[n].lo = o.y - hh; sy[n].hi = o.y + hh; sy[n].cd = p->cd;
		n++;

		// This part's own drag area on each axis — the span it presents, times its own
		// coefficient. A part with cd 0 is invisible to the air and correctly pulls the
		// centre of pressure nowhere.
		const float dax  = 2.0f * hw * p->cd;
		const float dlat = 2.0f * hh * p->cd;
		nax  = v2Add(nax,  v2Scale(o, dax));
		nlat = v2Add(nlat, v2Scale(o, dlat));
		wax  += dax;
		wlat += dlat;
	}

	unionSpans(sx, n, &cs->axial,   &cs->cd_axial);
	unionSpans(sy, n, &cs->lateral, &cs->cd_lateral);

	cs->wsum_axial   = wax;
	cs->wsum_lateral = wlat;
	if (wax > 0.0f)
		cs->cop_axial = v2Scale(nax, 1.0f / wax);
	if (wlat > 0.0f)
		cs->cop_lateral = v2Scale(nlat, 1.0f / wlat);
}

float aeroDensity(const Atmosphere *a, float altitude)
{
	if (!a)
		return 0.0f;
	// P24, wave 7 — the one Atmosphere field the hardening pass missed.
	//
	// Its three siblings all got a finiteness guard this wave (atmosphere.c:36 for
	// height/scale_height, :123 and :176 for camera_radius/ground_radius/radius). rho0 got
	// none, and it is multiplied in HERE rather than inside atmosphereDensity, so it slips
	// past every guard that file added: a NaN rho0 makes this function return NaN, in
	// breach of the contract aero.h states for it.
	//
	// Contained today only by accident. The single caller, phys/craftbody.c:816, hands the
	// result to aeroDrag, whose own `!(rho > 0.0f)` at aero.c:202 happens to catch it —
	// downstream luck, not design. Any other caller gets the raw NaN back. Not reachable
	// through today's data either, since rho0 is set once from a compile-time literal per
	// body, so this is the same "guarded anyway" reasoning its siblings were fixed on.
	if (!isfinite(a->rho0))
		return 0.0f;
	// 8.1: the surface density belongs to the atmosphere, not to the module. See aero.h.
	return (float)(a->rho0 * atmosphereDensity(a, (double)altitude));
}

// How nose-on the airflow is, given an already-normalised flow direction. The craft's up in
// craft coordinates is (0,1), so the dot product is just dir.y — written out rather than
// folded away because the day this becomes a real attitude model, the general form is the one
// that has to be there.
//
// P3 gave it a name because the force and the point it is applied at must blend on the SAME
// number: a centre of pressure computed at one attitude and a force computed at another would
// produce a torque out of nothing but the disagreement.
static float flowAlong(vec2 dir)
{
	return fabsf(v2Dot(dir, v2(0.0f, 1.0f)));
}

vec2 aeroDrag(const CrossSection *cs, vec2 vel_local, float rho)
{
	const float vsq = v2Len2(vel_local);
	// P24, wave 7. `rho <= 0.0f || vsq <= 0.0f` is false for a NaN on either side — every
	// comparison against NaN is false — so a NaN rho or a NaN component in vel_local used to
	// fall through and come out as a NaN force. The caller's own safety clamp cannot catch
	// it either: phys/craftbody.c sums this into a total and compares it against a maximum
	// the same loose way, so the full NaN force reaches Box2D, which never recovers. Flipped
	// to `!(rho > 0.0f) || !(vsq > 0.0f)`, which still catches zero and negative exactly as
	// before, plus NaN. A genuine INFINITY is NOT caught here — ordering comparisons against
	// infinity work fine in IEEE-754 — and that is deliberate: this is specifically a NaN
	// gap, not a general finiteness guard.
	//
	// Verification pass (this session). `isinf(vsq)` is a SEPARATE guard from the one
	// above, and deliberately does not touch rho: an infinite RHO still falls through
	// exactly as the paragraph above says it must, because `dir` is finite and scaling a
	// finite direction by an infinite magnitude is a real (if absurd) force, in the real
	// direction. An infinite SPEED is a different failure: `dir` is computed by dividing
	// vel_local BY the speed, so at vsq = INFINITY, `speed` is INFINITY and
	// `vel_local * (1/speed)` is `INFINITY * 0`, which is NaN component-wise — the
	// direction itself is destroyed, not just scaled. Measured with a host test feeding
	// v2(INFINITY, INFINITY): the force came back (-nan(ind), -nan(ind)) before this
	// guard existed. Falling back to zero here matches the file's own convention for
	// "no direction to oppose" (see the zero-velocity case just below) rather than
	// inventing a magnitude for a direction that cannot be recovered.
	if (!(rho > 0.0f) || !(vsq > 0.0f) || isinf(vsq))
		return v2(0.0f, 0.0f);

	const float speed = sqrtf(vsq);
	const vec2  dir   = v2Scale(vel_local, 1.0f / speed);

	const float along = flowAlong(dir);

	const float area = cs->lateral    + (cs->axial    - cs->lateral)    * along;
	const float cd   = cs->cd_lateral + (cs->cd_axial - cs->cd_lateral) * along;

	const float mag = 0.5f * rho * vsq * cd * area;
	return v2Scale(dir, -mag);   // opposes the motion, by definition
}

vec2 aeroCentreOfPressure(const CrossSection *cs, vec2 vel_local)
{
	// No airflow, no attitude to read: fall through on `along` = 0, which is the broadside
	// centre. See the note in aero.h — it is the one answer that still means something for a
	// rocket that is not moving, and the force it would be applied to is zero anyway.
	//
	// Verification pass (this session). `vsq > 0.0f && !isinf(vsq)` — the same infinite-
	// speed gap aeroDrag has, and for the identical reason: at vsq = INFINITY,
	// `vel_local * (1.0f / sqrtf(vsq))` is `vel_local * 0`, which is NaN component-wise
	// for an infinite vel_local. flowAlong of that is NaN, and the NaN then survives
	// `w <= 0.0f` (false for NaN, the same house rule as everywhere else) all the way to
	// the returned point. Treated the same as "not moving" — no direction survives either
	// way, so this reuses the existing broadside fallback rather than inventing a second
	// one.
	const float vsq   = v2Len2(vel_local);
	const float along = (vsq > 0.0f && !isinf(vsq))
	                    ? flowAlong(v2Scale(vel_local, 1.0f / sqrtf(vsq)))
	                    : 0.0f;

	// Each part's weight at THIS attitude is the lerp of its two drag areas, so the sum of
	// those weights is the lerp of the two sums and the sum of weight-times-offset is the
	// lerp of the two numerators. That is why the divisors are cached rather than divided
	// out at build time: recovering the numerators makes the blend exact instead of a lerp
	// between two already-divided answers, which is a different (and wrong) point.
	const float wa = cs->wsum_axial   * along;
	const float wl = cs->wsum_lateral * (1.0f - along);
	const float w  = wa + wl;
	if (w <= 0.0f)
		return v2(0.0f, 0.0f);

	const vec2 num = v2Add(v2Scale(cs->cop_axial, wa), v2Scale(cs->cop_lateral, wl));
	return v2Scale(num, 1.0f / w);
}
