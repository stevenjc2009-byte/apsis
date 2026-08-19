// APSIS — manoeuvre nodes (Phase 6.5a).
//
// A manoeuvre node is a PLANNED impulsive burn: a delta-v, expressed in a basis tied
// to the orbit at a future time, that a player can drag around before ever lighting
// an engine. Nothing here touches the flown craft, staging, or the engine model —
// this file only answers "if this burn happened, what orbit would result", which is
// what makes it host-testable the same way orbit.h and warp.h are.
//
// THE BASIS CHOICE — read this before touching nodeBurnBasis
// ------------------------------------------------------------
// The obvious basis for a burn handle is position-and-velocity: push "outward" along
// r-hat, push "forward" along v-hat. That is wrong on anything but a circular orbit.
// On an eccentric orbit r-hat and v-hat are NOT perpendicular — the velocity vector
// leans ahead of or behind the radius vector everywhere except at periapsis and
// apoapsis — so a player dragging the "outward" handle would also change their speed,
// and the "prograde" handle would also nudge them radially. The two handles would
// fight each other and neither would do what its label says.
//
// The fix is to keep the first axis as v-hat (that part is fine; "prograde" only ever
// meant "along velocity") and make the SECOND axis the perpendicular of the FIRST,
// not a second independent direction pulled from the geometry. That guarantees the
// two handles are orthogonal by construction, on every orbit, at every point on it —
// pushing one never leaks into the other.
//
// The sign of that perpendicular is picked so it points away from the primary
// (outward), which only fixes which of the two perpendiculars is "positive"; it does
// not change the independence argument above.
//
// 2D NAMING
// ---------
// PLAN.md talks about "prograde / retrograde / normal", which is 3D vocabulary. In a
// planar simulator "normal" cannot mean normal-to-the-orbital-plane — there is no
// third dimension for the plane to have a normal into (see orbit.h's 2D
// simplification note). The only meaning left for "normal" in 2D is normal TO THE
// VELOCITY, in-plane, which is exactly the second basis axis above. KSP players will
// recognise that axis by a different name: it is what KSP calls radial-in/radial-out.
// APSIS keeps the field named dv_norm because that is what PLAN.md calls it, but it
// is worth knowing the two names point at the same axis for the same reason.
//
// IMPULSIVE MODEL
// ----------------
// The burn is modelled as instantaneous: velocity changes, position does not. That is
// the standard manoeuvre-planning approximation (real burns take finite time; the
// planning tool pretends they don't), and it is what keeps nodeResultOrbit a single
// closed-form conic conversion instead of an integration — consistent with orbit.h's
// whole reason for being on-rails.

#pragma once

#include <stdbool.h>
#include <math.h>

#include "orbit.h"

typedef struct {
	bool   active;    // false = no node placed
	double t;         // absolute sim time of the burn, seconds
	double dv_pro;    // along velocity, m/s. Negative is retrograde.
	double dv_norm;   // normal to velocity, in-plane, m/s. Positive points AWAY from
	                  // the primary.
} ManoeuvreNode;

// Zero a node and mark it inactive.
void nodeClear(ManoeuvreNode *n);

// Place a node at absolute time `t` with zero delta-v, and mark it active. This is
// the "player clicked a point on the trajectory" entry point; nodeAdjust is how the
// delta-v then gets built up.
void nodePlace(ManoeuvreNode *n, double t);

// The unit basis a burn's delta-v is expressed in, at time `t` on orbit `o`. `pro` is
// the unit velocity direction; `norm` is `pro` rotated 90 degrees with the sign
// chosen so wvDot(*norm, r_hat) > 0 — see the file-level comment above for why the
// second axis is built from the first instead of from the radius vector directly.
// Either output pointer may be NULL. Returns false and touches neither output if the
// orbit is degenerate: non-finite elements, a non-finite or zero-length velocity, a
// zero-length position, or position and velocity numerically parallel (a purely
// radial trajectory, zero angular momentum) — that state has no meaningful "away
// from primary" direction for norm to point in, so this refuses to guess one rather
// than handing back an arbitrary sign.
bool nodeBurnBasis(const Orbit *o, double t, wvec2 *pro, wvec2 *norm);

// The predicted orbit after the node's burn: sample `o` at `n->t`, add
// dv_pro*pro + dv_norm*norm to the velocity in the basis above, and rebuild elements
// from the new state via orbitFromState. The burn is impulsive (see file comment) so
// this is a closed-form conic, not an integration. Returns false, leaving `*out`
// untouched, if the node is inactive, the basis is degenerate, or the resulting
// elements are not finite.
bool nodeResultOrbit(const Orbit *o, const ManoeuvreNode *n, Orbit *out);

// Magnitude of the node's delta-v, hypot(dv_pro, dv_norm). 0 if the node is inactive
// or either component is non-finite.
double nodeDeltaV(const ManoeuvreNode *n);

// Seconds from `now` until the node's burn, n->t - now. 0 if the node is inactive.
// This is allowed to come back negative — that just means the node's burn time has
// already passed, which is meaningful to a UI countdown (T- flips to T+). Whether a
// negative result is an error is the CALLER's problem; this function only reports the
// number.
double nodeTimeUntil(const ManoeuvreNode *n, double now);

// Absolute time at which orbit `o` is next at true anomaly `nu`, at or after time
// `after`. On a CLOSED orbit this advances by whole periods until the answer clears
// `after` — the mechanism a player dragging a node around the conic relies on. On an
// OPEN orbit there is exactly one time at any given true anomaly ever, so the result
// is returned only if it is already >= `after`; otherwise this returns false, because
// there is no later occurrence to advance to. Also returns false on non-finite input
// or a degenerate orbit (e.g. zero mean motion).
bool nodeTimeAtTrue(const Orbit *o, double nu, double after, double *out_t);

// Add (d_pro, d_norm) to the node's delta-v, then clamp the RESULTING MAGNITUDE to
// max_dv by scaling both components down together. Scaling together — rather than
// clamping each axis separately — preserves the burn's DIRECTION; clamping the axes
// independently would rotate the burn, which is a subtle and infuriating bug for a
// player who dialled in a direction and then held a button past the limit. No-op if
// the node is inactive. max_dv <= 0 or non-finite means "no clamp".
void nodeAdjust(ManoeuvreNode *n, double d_pro, double d_norm, double max_dv);
