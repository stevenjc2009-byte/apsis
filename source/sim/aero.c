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
	if (!c || c->count <= 0)
		return;

	Span sx[CRAFT_PART_MAX];   // spans on craft x — what an AXIAL headwind sees
	Span sy[CRAFT_PART_MAX];   // spans on craft y — what a BROADSIDE one sees
	int  n = 0;

	for (int i = 0; i < c->count; i++) {
		// 5.2. A separated booster presents ITS OWN width, not the
		// silhouette of the rocket it fell off.
		if (group != CRAFT_GROUP_ALL && c->part[i].group != group)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		const vec2  o = c->part[i].offset;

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
	}

	unionSpans(sx, n, &cs->axial,   &cs->cd_axial);
	unionSpans(sy, n, &cs->lateral, &cs->cd_lateral);
}

float aeroDensity(const Atmosphere *a, float altitude)
{
	if (!a)
		return 0.0f;
	// 8.1: the surface density belongs to the atmosphere, not to the module. See aero.h.
	return (float)(a->rho0 * atmosphereDensity(a, (double)altitude));
}

vec2 aeroDrag(const CrossSection *cs, vec2 vel_local, float rho)
{
	const float vsq = v2Len2(vel_local);
	if (rho <= 0.0f || vsq <= 0.0f)
		return v2(0.0f, 0.0f);

	const float speed = sqrtf(vsq);
	const vec2  dir   = v2Scale(vel_local, 1.0f / speed);

	// How nose-on the airflow is. The craft's up in craft coordinates is (0,1), so the dot
	// product is just dir.y — written out rather than folded away because the day this
	// becomes a real attitude model, the general form is the one that has to be there.
	const float along = fabsf(v2Dot(dir, v2(0.0f, 1.0f)));

	const float area = cs->lateral    + (cs->axial    - cs->lateral)    * along;
	const float cd   = cs->cd_lateral + (cs->cd_axial - cs->cd_lateral) * along;

	const float mag = 0.5f * rho * vsq * cd * area;
	return v2Scale(dir, -mag);   // opposes the motion, by definition
}
