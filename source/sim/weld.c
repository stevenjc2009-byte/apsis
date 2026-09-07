#include "sim/weld.h"

#include <math.h>

float weldArea(const vec2 *v, int n)
{
	if (n < 3)
		return 0.0f;

	float area2 = 0.0f;
	for (int i = 0; i < n; i++)
		area2 += v2Cross(v[i], v[(i + 1) % n]);
	return area2 * 0.5f;
}

vec2 weldCentroid(const vec2 *v, int n)
{
	if (n < 3)
		return v2(0.0f, 0.0f);

	// The standard polygon centroid: each edge contributes a triangle with the origin,
	// weighted by that triangle's signed area, and the triangle's own centroid is the mean
	// of its three vertices — the origin's contribution being zero is why only v[i] and
	// v[i+1] appear.
	float area2 = 0.0f;
	vec2  sum   = v2(0.0f, 0.0f);

	for (int i = 0; i < n; i++) {
		const vec2  a = v[i];
		const vec2  b = v[(i + 1) % n];
		const float x = v2Cross(a, b);
		area2 += x;
		sum = v2Add(sum, v2Scale(v2Add(a, b), x));
	}

	// P24, wave 7: `area2 == 0.0f` is false for a NaN area2, so a NaN vertex (which cross()
	// turns into a NaN area2) fell through to the divide below and returned a NaN centroid.
	// Unlike the other guards in this file, this one canNOT become `!(area2 > 0.0f)` — a
	// clockwise-wound polygon has a legitimately NEGATIVE area2, and weldCentroid is called on
	// hulls before their winding is known to be CCW. Only the genuine degenerate cases, zero
	// and non-finite, are rejected.
	if (area2 == 0.0f || !isfinite(area2))
		return v2(0.0f, 0.0f);
	return v2Scale(sum, 1.0f / (3.0f * area2));
}

float weldSecondMoment(const vec2 *v, int n)
{
	if (n < 3)
		return 0.0f;

	// Same triangle fan about the origin. A triangle (0, a, b) has second moment
	// |a x b| * (|a|^2 + a.b + |b|^2) / 12 about the origin, and the signed cross makes the
	// subtraction of the parts outside the polygon happen automatically for a convex CCW
	// outline. This is b2PolygonShape::ComputeMass's inner loop with the reference point
	// left at the origin.
	float sum = 0.0f;
	for (int i = 0; i < n; i++) {
		const vec2  a = v[i];
		const vec2  b = v[(i + 1) % n];
		const float x = v2Cross(a, b);
		sum += x * (v2Len2(a) + v2Dot(a, b) + v2Len2(b));
	}
	return sum / 12.0f;
}

void weldCacheBuild(WeldCache *wc, const Craft *c, int group)
{
	if (!wc)
		return;

	wc->n     = 0;
	wc->group = group;
	if (!c || !c->table)
		return;

	for (int s = 0; s < c->count && wc->n < CRAFT_PART_MAX; s++) {
		if (c->part[s].group != group)
			continue;

		const Part *p = &c->table->part[c->part[s].part];
		if (p->hull_count < 3)
			continue;

		// The hull in CRAFT space — the same rotate-then-offset order weldGroup,
		// craftBounds, gfx/partdraw.c and phys/craftbody.c all use.
		vec2 hull[PART_HULL_MAX];
		for (int k = 0; k < p->hull_count; k++)
			hull[k] = v2Add(c->part[s].offset,
			                v2Rot(partHullPoint(p, k, c->part[s].flip),
			                      c->part[s].rot));

		const float area = weldArea(hull, p->hull_count);
		// P24, wave 7: `area <= 0.0f` is false for NaN, so a NaN hull vertex (e.g. a poisoned
		// part offset) would fall through and land `1.0f / area` — NaN — in wc->inv_area.
		// That is the PERMANENT cache this file exists to speed up, so a NaN here does not
		// cost one bad frame, it costs every frame until the craft is rebuilt.
		if (!(area > 0.0f))
			continue;

		wc->slot[wc->n]     = s;
		wc->area[wc->n]     = area;
		wc->inv_area[wc->n] = 1.0f / area;
		wc->dry[wc->n]      = c->table->part[c->part[s].part].dry_mass;
		wc->cent[wc->n]   = weldCentroid(hull, p->hull_count);
		wc->second[wc->n] = weldSecondMoment(hull, p->hull_count);
		wc->n++;
	}
}

Weld weldCached(const WeldCache *wc, const Craft *c, const CraftFuel *fuel)
{
	Weld w = { 0.0f, v2(0.0f, 0.0f), 0.0f, 0 };
	if (!wc || !c || !fuel)
		return w;

	vec2  m_sum = v2(0.0f, 0.0f);
	float i_org = 0.0f;

	for (int i = 0; i < wc->n; i++) {
		// Mass first, density second. weldGroup goes the other way round — density from the
		// part, mass from density times area — and the two orders differ by one float
		// rounding, which is why the test compares them with a tolerance rather than for
		// equality.
		//
		// Written out rather than calling craftPartMassNow so the inner loop is eight float
		// operations and no function call: this runs once per frame per craft, over every
		// part, and the version that went through the accessor measured 19.8 us/step for 80
		// parts against the solver's own 32.7.
		const float m = wc->dry[i] + fuel->remaining[wc->slot[i]];
		w.parts++;
		// P24, wave 7: `m <= 0.0f` is false for a NaN mass. fuel->remaining is written every
		// physics step (craftFuelBurn and friends), so unlike this file's other guards this
		// one sits behind a value that changes 60 times a second rather than static part
		// data — and a NaN here used to reach w.mass, w.com AND w.inertia below, not just
		// the one field the comparison names.
		if (!(m > 0.0f))
			continue;

		w.mass += m;
		m_sum   = v2Add(m_sum, v2Scale(wc->cent[i], m));
		i_org  += m * wc->inv_area[i] * wc->second[i];
	}

	// `w.mass <= 0.0f` had the same NaN blind spot as the per-part guard above. With that
	// guard fixed, every `m` folded into w.mass is already positive and finite, so this
	// specific comparison cannot currently be driven to NaN by any input this file's tests
	// found — it is widened anyway, to `!(w.mass > 0.0f)`, for the same reason the per-part
	// guard was: w.com is computed from w.mass on the very next line, before the inertia
	// clamp below runs, so a future change upstream of this loop only has ONE place left
	// that would need to stay correct instead of two.
	if (!(w.mass > 0.0f))
		return w;

	w.com     = v2Scale(m_sum, 1.0f / w.mass);
	w.inertia = i_org - w.mass * v2Len2(w.com);
	// P24, wave 7: `w.inertia < 0.0f` is false for NaN, and gravity.h's own comment about
	// this exact shape of bug (a bad value "propagating silently through Box2D") is what a
	// clamp is FOR — a clamp that lets NaN through is not a clamp.
	if (!(w.inertia >= 0.0f))
		w.inertia = 0.0f;

	return w;
}

// The eight half-plane normals, at 45 degrees, CCW from +x. Written out rather than built
// with cosf/sinf so the shape a craft collides with is bit-identical on every build.
#define R2 0.70710678f
static const vec2 s_dir[WELD_HULL_MAX] = {
	{  1.0f,  0.0f }, {  R2,  R2 }, {  0.0f,  1.0f }, { -R2,  R2 },
	{ -1.0f,  0.0f }, { -R2, -R2 }, {  0.0f, -1.0f }, {  R2, -R2 },
};

// How far apart two hull vertices have to be to be two vertices. Box2D welds points closer
// than b2_linearSlop (0.005 m) together WITHOUT saying so, and phys/craftbody.c refuses a
// fixture whose vertex count came back changed — so anything this leaves closer than that
// turns into a craft that will not build. 20 mm is four slops: comfortably outside Box2D's
// tolerance and far below anything a part is shaped to.
#define HULL_MERGE_DIST 0.02f

// Slack on the "is this corner redundant" test, in metres of half-plane offset. Corners of an
// axis-aligned rectangle sit exactly ON the two diagonal half-planes, and exactly is a word
// that does not survive float arithmetic — without the slack a 2 x 4 tank comes back as an
// octagon with four 0.0000001 m edges, which HULL_MERGE_DIST would then have to clean up.
#define HULL_PLANE_EPS 1.0e-3f

int weldHull(const Craft *c, int group, vec2 *out, int max_out)
{
	if (!c || !c->table || !out || max_out < 3)
		return 0;

	// Pass one: push each of the eight planes out to the outermost vertex in its direction.
	float sup[WELD_HULL_MAX];
	bool  any = false;

	for (int s = 0; s < c->count; s++) {
		if (c->part[s].group != group)
			continue;

		const Part *p = &c->table->part[c->part[s].part];
		for (int k = 0; k < p->hull_count; k++) {
			const vec2 w = v2Add(c->part[s].offset,
			                     v2Rot(partHullPoint(p, k, c->part[s].flip),
			                           c->part[s].rot));
			for (int j = 0; j < WELD_HULL_MAX; j++) {
				const float d = v2Dot(w, s_dir[j]);
				if (!any || d > sup[j])
					sup[j] = d;
			}
			any = true;
		}
	}

	if (!any)
		return 0;

	// Pass two: every adjacent pair of planes meets at one candidate corner. Adjacent planes
	// are 45 degrees apart so they always meet — no parallel case to guard.
	vec2 cand[WELD_HULL_MAX];
	int  n = 0;

	for (int j = 0; j < WELD_HULL_MAX; j++) {
		const int   j2 = (j + 1) % WELD_HULL_MAX;
		const vec2  a = s_dir[j],  b = s_dir[j2];
		const float det = v2Cross(a, b);
		if (det == 0.0f)
			continue;

		// Solve a.v = sup[j], b.v = sup[j2] by Cramer's rule.
		const vec2 v = v2((sup[j] * b.y - sup[j2] * a.y) / det,
		                  (sup[j2] * a.x - sup[j] * b.x) / det);

		// A corner that breaks any OTHER plane is a corner of the box the planes would make
		// if that plane were not there — it is outside the real intersection, so it is not a
		// vertex of it. This is what turns the octagon back into a rectangle.
		bool inside = true;
		for (int m = 0; m < WELD_HULL_MAX && inside; m++)
			if (v2Dot(v, s_dir[m]) > sup[m] + HULL_PLANE_EPS)
				inside = false;
		if (!inside)
			continue;

		// Corners shared by three planes arrive two or three times over. Keep the first.
		bool dup = false;
		for (int m = 0; m < n && !dup; m++)
			if (v2Len2(v2Sub(v, cand[m])) < HULL_MERGE_DIST * HULL_MERGE_DIST)
				dup = true;
		if (!dup)
			cand[n++] = v;
	}

	if (n < 3)
		return 0;

	// The candidates come out in plane order, which is CCW, so no sort is needed. Collinear
	// runs are dropped for the same reason near-duplicates are: Box2D removes them silently
	// and craftbody.c treats a changed vertex count as a refusal.
	int m = 0;
	for (int i = 0; i < n && m < max_out; i++) {
		const vec2 prev = cand[(i + n - 1) % n];
		const vec2 here = cand[i];
		const vec2 next = cand[(i + 1) % n];
		const vec2 e1 = v2Sub(here, prev), e2 = v2Sub(next, here);

		// Cross of the two edges, compared against a fraction of their lengths so the test
		// means "this corner turns" rather than "this corner turns by more than 1e-6 of a
		// metre-squared", which is a different question on a 300 m craft than on a 2 m one.
		const float turn = v2Cross(e1, e2);
		const float span = v2Len(e1) * v2Len(e2);
		if (span > 0.0f && turn <= span * 1.0e-4f)
			continue;

		out[m++] = here;
	}

	return (m >= 3) ? m : 0;
}

Weld weldGroup(const Craft *c, const CraftFuel *fuel, int group)
{
	Weld w = { 0.0f, v2(0.0f, 0.0f), 0.0f, 0 };
	if (!c || !c->table)
		return w;

	// Accumulated about the CRAFT's origin, not about a running centre of mass. Summing in
	// one fixed frame and shifting once at the end is both exact and the only order that
	// does not depend on which part happens to be first.
	vec2  m_sum = v2(0.0f, 0.0f);   // sum of m_i * centroid_i
	float i_org = 0.0f;             // sum of second moments about the craft origin

	for (int s = 0; s < c->count; s++) {
		if (c->part[s].group != group)
			continue;

		const Part *p = &c->table->part[c->part[s].part];
		if (p->hull_count < 3)
			continue;

		// The hull in CRAFT space: the part's own rotation, then its offset. The same
		// order craftBounds, craftRadius, gfx/partdraw.c and phys/craftbody.c all use —
		// five places that have to agree about what "where a part is" means.
		vec2 hull[PART_HULL_MAX];
		for (int k = 0; k < p->hull_count; k++)
			hull[k] = v2Add(c->part[s].offset,
			                v2Rot(partHullPoint(p, k, c->part[s].flip),
			                      c->part[s].rot));

		// Areal density, kg/m^2 — mass over hull area, exactly what Box2D is handed. Going
		// through the density rather than using the part's mass directly is what makes this
		// the same integral Box2D performs, rather than a second opinion that happens to
		// agree at the total.
		const float rho = fuel ? craftFuelDensity(c, fuel, s)
		                       : craftPartDensity(c, s);
		// P24, wave 7: `rho <= 0.0f` is false for NaN. craftFuelDensity divides
		// craftPartMassNow(c, f, s) — dry_mass + fuel->remaining[s], with no finiteness
		// guard of its own in fuel.c — by the hull area, so a NaN fuel level (fuel.c is not
		// this wave's to fix) reaches rho as NaN. Filtering it HERE, at the one place every
		// caller's rho passes through on its way into w.mass, is what stops it rather than
		// chasing every producer of a bad density.
		if (!(rho > 0.0f)) {
			w.parts++;    // a massless part is still part of the group's shape
			continue;
		}

		const float area = weldArea(hull, p->hull_count);
		// P24, wave 7: same NaN blind spot as weldCacheBuild's identical check above.
		if (!(area > 0.0f))
			continue;

		const float m = rho * area;
		w.mass += m;
		m_sum   = v2Add(m_sum, v2Scale(weldCentroid(hull, p->hull_count), m));
		i_org  += rho * weldSecondMoment(hull, p->hull_count);
		w.parts++;
	}

	// Same widening as weldCached's identical check: with the rho and area guards above
	// fixed, w.mass is a sum of already-finite-positive terms and this cannot currently be
	// driven to NaN — it is widened to `!(w.mass > 0.0f)` anyway, for consistency with the
	// rest of this file and because w.com below is computed from it before the inertia
	// clamp runs.
	if (!(w.mass > 0.0f))
		return w;

	w.com = v2Scale(m_sum, 1.0f / w.mass);

	// Parallel axis, once. I_com = I_origin - M d^2, with d the distance the axis moves.
	// Clamped at zero because the subtraction of two large nearly-equal floats can land a
	// hair below it for a group whose centre of mass is far from the craft origin, and a
	// negative moment of inertia handed to a solver is worse than a slightly wrong one.
	//
	// P24, wave 7: `w.inertia < 0.0f` is false for NaN — see weldCached's identical clamp.
	w.inertia = i_org - w.mass * v2Len2(w.com);
	if (!(w.inertia >= 0.0f))
		w.inertia = 0.0f;

	return w;
}
