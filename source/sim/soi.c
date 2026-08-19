// APSIS — body tree, spheres of influence, patched conics (Phase 2.4).
// See soi.h for why the patch is exact in position and velocity and discontinuous only
// in acceleration.

#include "soi.h"

#include <math.h>
#include <stddef.h>

void systemInit(System *s)
{
	s->count = 0;
	s->root  = -1;
}

double soiRadius(double a, double mu_body, double mu_parent)
{
	// r_soi = a * (m / M)^(2/5). G cancels, so the gravitational parameters can be
	// used directly in place of the masses.
	return a * pow(mu_body / mu_parent, 0.4);
}

int systemAddRoot(System *s, const char *name, double mu, double radius)
{
	const int i = s->count++;
	Body *b = &s->bodies[i];

	b->name   = name;
	b->parent = -1;
	b->mu     = mu;
	b->radius = radius;

	// The root's influence has no outer boundary — there is nothing to be handed off
	// to. HUGE_VAL rather than a large finite number so no arithmetic can accidentally
	// exceed it.
	b->soi = HUGE_VAL;

	s->root = i;
	return i;
}

int systemAddBody(System *s, const char *name, int parent,
                  double mu, double radius, wvec2 r, wvec2 v, double t)
{
	const int i = s->count++;
	Body *b = &s->bodies[i];

	b->name   = name;
	b->parent = parent;
	b->mu     = mu;
	b->radius = radius;
	b->orbit  = orbitFromState(r, v, s->bodies[parent].mu, t);
	b->soi    = soiRadius(b->orbit.a, mu, s->bodies[parent].mu);

	return i;
}

void systemBodyState(const System *s, int body, double t, wvec2 *r_out, wvec2 *v_out)
{
	wvec2 r = wv(0.0, 0.0);
	wvec2 v = wv(0.0, 0.0);

	// Walk up to the root, accumulating each link's contribution. A moon's absolute
	// position is its offset from its planet plus its planet's offset from the Sun.
	for (int i = body; i >= 0 && s->bodies[i].parent >= 0; i = s->bodies[i].parent) {
		wvec2 rr, vv;
		orbitStateAt(&s->bodies[i].orbit, t, &rr, &vv);
		r = wvAdd(r, rr);
		v = wvAdd(v, vv);
	}

	if (r_out) *r_out = r;
	if (v_out) *v_out = v;
}

void systemRelativeState(const System *s, int body, int frame, double t,
                         wvec2 *r_out, wvec2 *v_out)
{
	// Both expressed against the root, then differenced. Not the cheapest possible
	// route when one is the other's direct parent, but it is the one that is correct
	// for every arrangement, and this runs a handful of times per frame at most.
	wvec2 rb, vb, rf, vf;
	systemBodyState(s, body, t, &rb, &vb);
	systemBodyState(s, frame, t, &rf, &vf);

	if (r_out) *r_out = wvSub(rb, rf);
	if (v_out) *v_out = wvSub(vb, vf);
}

void craftStateAbs(const System *s, const SoiCraft *c, double t, wvec2 *r_out, wvec2 *v_out)
{
	wvec2 rc, vc, rp, vp;
	orbitStateAt(&c->orbit, t, &rc, &vc);
	systemBodyState(s, c->primary, t, &rp, &vp);

	if (r_out) *r_out = wvAdd(rp, rc);
	if (v_out) *v_out = wvAdd(vp, vc);
}

void craftReparent(const System *s, SoiCraft *c, int new_primary, double t)
{
	// Take the craft's state to the inertial (root) frame, take the new primary's
	// state to the same frame, and difference. Nothing about the craft's actual motion
	// changes here — only the frame it is described in.
	wvec2 rc, vc;
	craftStateAbs(s, c, t, &rc, &vc);

	wvec2 rp, vp;
	systemBodyState(s, new_primary, t, &rp, &vp);

	c->primary = new_primary;
	c->orbit   = orbitFromState(wvSub(rc, rp), wvSub(vc, vp),
	                            s->bodies[new_primary].mu, t);
}

SoiEvent soiTransition(const System *s, int primary, wvec2 r, double t, int *new_primary)
{
	const Body *prim = &s->bodies[primary];

	// --- Exit first. -----------------------------------------------------------
	// A craft that has left the Moon's SOI is, by definition, not inside it; asking
	// about the Moon's children before promoting it would be answering about a frame
	// it no longer belongs to.
	if (prim->parent >= 0 && wvLen(r) > prim->soi) {
		if (new_primary)
			*new_primary = prim->parent;
		return SOI_EXIT;
	}

	// --- Then entry into any child of the current primary. ----------------------
	//
	// The child's position is evaluated here rather than handed in, because the caller
	// holds the craft's state and not the moons'. That is one orbitStateAt per child of
	// the CURRENT primary — one at Earth, two at Mars, zero anywhere else — and it is
	// the entire per-frame cost of this test. The 2.4 version evaluated the craft's own
	// conic once per child as well, inside the same loop; taking `r` as an argument
	// removes that, which is why the loop below has one orbitStateAt in it and not two.
	for (int i = 0; i < s->count; i++) {
		if (s->bodies[i].parent != primary)
			continue;

		wvec2 rb;
		orbitStateAt(&s->bodies[i].orbit, t, &rb, NULL);

		if (wvDist(r, rb) < s->bodies[i].soi) {
			if (new_primary)
				*new_primary = i;
			return SOI_ENTER;
		}
	}

	return SOI_NONE;
}

SoiEvent craftUpdateSOI(const System *s, SoiCraft *c, double t)
{
	wvec2 r;
	orbitStateAt(&c->orbit, t, &r, NULL);

	int next = c->primary;
	const SoiEvent ev = soiTransition(s, c->primary, r, t, &next);

	if (ev != SOI_NONE)
		craftReparent(s, c, next, t);

	return ev;
}
