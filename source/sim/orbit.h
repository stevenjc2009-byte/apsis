// APSIS — two-body orbital mechanics (Phase 2.3 and 2.5).
//
// Planar, patched-conic, on rails. This file is the reason time warp is free: a craft
// that is not under thrust is not integrated, it is EVALUATED. Its position at any
// time — one second from now or four years from now — costs the same handful of
// transcendentals, so 1x and 100000x time warp have identical CPU cost. PLAN.md calls
// this out as one of the five shaping facts of the project.
//
// Everything here is double (see wvec2.h). It runs at most a few times per frame, not
// per body per step, so VFPv2's reduced double throughput does not matter — and the
// alternative, accumulating a float integrator over hours of warped time, drifts
// visibly.
//
// 2D SIMPLIFICATION
// -----------------
// A planar orbit needs four elements plus a direction, not the usual six. There is no
// inclination and no longitude of the ascending node, because there is no third
// dimension to be inclined into. What is left is:
//
//     a      semi-major axis        (NEGATIVE for a hyperbola — this is not a bug)
//     e      eccentricity           (< 1 ellipse, > 1 hyperbola)
//     argp   argument of periapsis  (which way periapsis points, from +x)
//     t0     time of periapsis passage
//     dir    +1 counter-clockwise, -1 clockwise
//
// `dir` replaces the 3D convention of letting inclination past 90 degrees encode a
// retrograde orbit. In 2D that trick is unavailable, so direction is explicit. Every
// anomaly in this file (mean, eccentric, true) is measured in the DIRECTION OF TRAVEL
// and therefore always increases with time; `dir` is applied once, at the end, when an
// anomaly becomes a physical angle. Keeping the sign in exactly one place is what stops
// retrograde orbits from becoming a second set of sign bugs throughout.

#pragma once

#include <stdbool.h>

#include "wvec2.h"

// Below this eccentricity the orbit is treated as exactly circular. Eccentricity is
// derived from a vector difference, so a genuinely circular orbit produces a tiny
// non-zero e made entirely of rounding noise; its direction is meaningless and would make
// periapsis jitter around the circle from frame to frame.
//
// It lives in the HEADER since P18. It was private to orbit.c, and sim/trajectory.c had
// independently grown the same 1e-9 as a bare literal in its SOI-crossing test — one
// decision with two thresholds, either of which could be retuned without the other and
// leave the two files disagreeing about which orbits are round. There is one now.
#define E_CIRCULAR 1e-9

typedef struct {
	double mu;    // gravitational parameter of the primary, m^3 s^-2
	double a;     // semi-major axis, m. Negative for hyperbolic orbits.
	double e;     // eccentricity
	double argp;  // argument of periapsis, radians, from +x
	double t0;    // time of periapsis passage, seconds
	int    dir;   // +1 counter-clockwise, -1 clockwise
} Orbit;

// ---------------------------------------------------------------------------------
// Conversions
// ---------------------------------------------------------------------------------

// State vector -> elements. `r` and `v` are relative to the primary; `t` is the time
// at which they were sampled, and becomes the anchor for t0.
Orbit orbitFromState(wvec2 r, wvec2 v, double mu, double t);

// Elements -> state vector at time `t`. Either output pointer may be NULL when only
// one is wanted — the position-only path skips the velocity work, which matters
// because trajectory drawing calls it and never needs velocity.
void orbitStateAt(const Orbit *o, double t, wvec2 *r, wvec2 *v);

// Elements -> state at a given TRUE ANOMALY, skipping Kepler's equation entirely.
// This is the cheap path, and it is the one trajectory rendering must use (see 2.5).
void orbitStateAtTrue(const Orbit *o, double nu, wvec2 *r, wvec2 *v);

// ---------------------------------------------------------------------------------
// Derived quantities
// ---------------------------------------------------------------------------------

static inline bool orbitIsClosed(const Orbit *o) { return o->e < 1.0; }

// Semi-latus rectum, p = a(1 - e^2). Finite and positive for both conic types, which
// is why the shape equation below is written in terms of it rather than in terms of a.
double orbitSemiLatus(const Orbit *o);

// Orbital period in seconds. Returns 0 for an open orbit, which has none.
double orbitPeriod(const Orbit *o);

// Mean motion, radians per second, always positive.
double orbitMeanMotion(const Orbit *o);

double orbitPeriapsis(const Orbit *o);            // radius at closest approach, m
double orbitApoapsis(const Orbit *o);             // radius at furthest, m; 0 if open

// Radius at a given true anomaly: the conic equation r = p / (1 + e cos nu).
double orbitRadiusAtTrue(const Orbit *o, double nu);

// Specific orbital energy, J/kg. Conserved along the orbit — the Phase 2.3 test
// leans on that, because an energy drift is the signature of a broken solver.
double orbitEnergy(const Orbit *o);

// True anomaly of the asymptote for a hyperbolic orbit: the limit nu approaches as
// r goes to infinity, where cos(nu_inf) = -1/e. Returns PI for a closed orbit, since
// a closed orbit has no asymptote and PI is its furthest point. Trajectory sampling
// needs this to know how much of an open conic is worth drawing.
double orbitTrueAnomalyInfinity(const Orbit *o);

// ---------------------------------------------------------------------------------
// Anomalies
// ---------------------------------------------------------------------------------

// Mean anomaly at time t, in the direction of travel. Wrapped to [-PI, PI] for closed
// orbits; unwrapped for open ones, which never repeat.
double orbitMeanAnomalyAt(const Orbit *o, double t);

// Solve Kepler's equation. Elliptic: M = E - e sin E. Hyperbolic: M = e sinh H - H.
// Returns the eccentric anomaly E (or H). Newton-Raphson; see the .c for the starting
// guesses, which are what actually decide whether this converges near e = 1.
double orbitSolveKepler(double M, double e);

// Eccentric anomaly -> true anomaly, and back.
double orbitTrueFromEccentric(double E, double e);
double orbitEccentricFromTrue(double nu, double e);

// True anomaly at time t. Convenience over solve-then-convert.
double orbitTrueAnomalyAt(const Orbit *o, double t);

// ---------------------------------------------------------------------------------
// Trajectory sampling (2.5)
// ---------------------------------------------------------------------------------

// Fills `out` with `count` points along the orbit, stepping by TRUE ANOMALY.
//
// This is the whole point of 2.5, and the reason it is a named requirement rather than
// an implementation detail: the obvious version of this function steps uniformly in
// TIME and calls orbitStateAt per point, which runs Newton's method 200 times per
// frame. Stepping by true anomaly instead makes each point a conic evaluation — one
// cos, one sincos, one divide — with no iteration anywhere. PLAN.md budgets the whole
// 200-point call at under 0.2 ms.
//
// Uniform true-anomaly steps also happen to look better: points bunch up near
// periapsis where the curve actually bends, instead of near apoapsis where it does not.
//
// For a closed orbit the samples span a full revolution and the last point repeats the
// first, so the strip closes. For an open one they span the asymptotes, trimmed by
// `open_frac` (0..1) of the way to infinity so the line does not shoot off-screen.
void orbitSampleTrajectory(const Orbit *o, wvec2 *out, int count, double open_frac);
