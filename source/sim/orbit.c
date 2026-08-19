// APSIS — two-body orbital mechanics (Phase 2.3 and 2.5). See orbit.h for the element
// set and for why every anomaly here is measured in the direction of travel.

#include "orbit.h"

#include <math.h>
#include <stddef.h>   // NULL — orbitStateAt's outputs are individually optional

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI (2.0 * M_PI)

// Below this the orbit is treated as exactly circular. Eccentricity is derived from a
// vector difference, so a genuinely circular orbit produces a tiny non-zero e made
// entirely of rounding noise; its direction is meaningless and would make periapsis
// jitter around the circle from frame to frame.
#define E_CIRCULAR 1e-9

// Near-parabolic guard. At exactly e = 1 the semi-major axis is infinite and the whole
// element set degenerates. Orbits inside this band are nudged out of it, because a
// craft that happens to hit escape velocity to nine decimal places should get a very
// long ellipse or a very flat hyperbola, not a division by zero.
#define E_PARABOLIC_BAND 1e-6

// Wrap to [-PI, PI].
static double wrapPi(double x)
{
	x = fmod(x + M_PI, TWO_PI);
	if (x < 0.0)
		x += TWO_PI;
	return x - M_PI;
}

double orbitSemiLatus(const Orbit *o)
{
	return o->a * (1.0 - o->e * o->e);
}

double orbitMeanMotion(const Orbit *o)
{
	// |a|^3 rather than a^3: a is negative for a hyperbola and the mean motion is a
	// rate, which is positive either way. Direction lives in o->dir alone.
	const double aa = fabs(o->a);
	return sqrt(o->mu / (aa * aa * aa));
}

double orbitPeriod(const Orbit *o)
{
	if (!orbitIsClosed(o))
		return 0.0;
	return TWO_PI / orbitMeanMotion(o);
}

double orbitPeriapsis(const Orbit *o)
{
	return o->a * (1.0 - o->e);
}

double orbitApoapsis(const Orbit *o)
{
	if (!orbitIsClosed(o))
		return 0.0;
	return o->a * (1.0 + o->e);
}

double orbitRadiusAtTrue(const Orbit *o, double nu)
{
	return orbitSemiLatus(o) / (1.0 + o->e * cos(nu));
}

double orbitEnergy(const Orbit *o)
{
	return -o->mu / (2.0 * o->a);
}

double orbitTrueAnomalyInfinity(const Orbit *o)
{
	if (orbitIsClosed(o))
		return M_PI;
	return acos(-1.0 / o->e);
}

// ---------------------------------------------------------------------------------
// Kepler's equation
// ---------------------------------------------------------------------------------

double orbitSolveKepler(double M, double e)
{
	if (e < 1.0) {
		M = wrapPi(M);

		// Starting guess. Plain M is fine at low eccentricity but converges slowly as
		// e approaches 1, where the function is nearly flat at periapsis. The
		// sin-corrected guess costs one sin and roughly halves the iteration count
		// across the eccentricity range the game will actually produce.
		double E = M + e * sin(M);

		// Newton-Raphson on f(E) = E - e sin E - M.
		for (int i = 0; i < 24; i++) {
			const double f  = E - e * sin(E) - M;
			const double fp = 1.0 - e * cos(E);

			// fp -> 0 only at e = 1 exactly, which the parabolic band in
			// orbitFromState already excludes. Guard anyway: one NaN here becomes a
			// trajectory that silently fails to draw, which is a miserable bug to
			// find from a screenshot.
			if (fabs(fp) < 1e-15)
				break;

			const double dE = f / fp;
			E -= dE;

			if (fabs(dE) < 1e-13)
				break;
		}
		return E;
	}

	// Hyperbolic: M = e sinh H - H.
	//
	// The starting guess matters far more here than in the elliptic case, because
	// sinh grows exponentially and a poor guess overshoots into an overflow rather
	// than merely converging slowly. This one inverts the dominant term: for large M,
	// e sinh H ~ (e/2) exp(H), so H ~ log(2M/e).
	double H;
	if (fabs(M) < 6.0) {
		H = M / (e - 1.0);
		// That linearisation is only good near H = 0; clamp it before it is used as a
		// seed for something exponential.
		if (H > 3.0)  H = 3.0;
		if (H < -3.0) H = -3.0;
	} else {
		H = (M > 0.0 ? 1.0 : -1.0) * log(2.0 * fabs(M) / e + 1.8);
	}

	for (int i = 0; i < 64; i++) {
		const double f  = e * sinh(H) - H - M;
		const double fp = e * cosh(H) - 1.0;

		if (fabs(fp) < 1e-15)
			break;

		double dH = f / fp;

		// Trust region. Unclamped Newton on a hyperbolic Kepler equation can take a
		// single step of several hundred, and cosh of that overflows to infinity —
		// after which every subsequent iterate is NaN and the craft's trajectory
		// disappears. Capping the step costs a few more iterations and cannot diverge.
		if (dH > 1.0)  dH = 1.0;
		if (dH < -1.0) dH = -1.0;

		H -= dH;

		if (fabs(dH) < 1e-13)
			break;
	}
	return H;
}

double orbitTrueFromEccentric(double E, double e)
{
	if (e < 1.0) {
		// Half-angle form, not the acos form. acos loses the quadrant and has to have
		// it patched back on from the sign of E, and it also loses precision near
		// nu = 0 and nu = PI where its derivative vanishes.
		return 2.0 * atan2(sqrt(1.0 + e) * sin(E * 0.5),
		                   sqrt(1.0 - e) * cos(E * 0.5));
	}
	return 2.0 * atan2(sqrt(e + 1.0) * sinh(E * 0.5),
	                   sqrt(e - 1.0) * cosh(E * 0.5));
}

double orbitEccentricFromTrue(double nu, double e)
{
	if (e < 1.0) {
		return 2.0 * atan2(sqrt(1.0 - e) * sin(nu * 0.5),
		                   sqrt(1.0 + e) * cos(nu * 0.5));
	}
	// atanh's argument exceeds 1 outside the asymptotes, where the orbit does not
	// exist. Clamp rather than return NaN: callers sample true anomaly on a grid and
	// can land a hair past the asymptote through rounding alone.
	double t = sqrt((e - 1.0) / (e + 1.0)) * tan(nu * 0.5);
	if (t >= 1.0)  t = 1.0 - 1e-15;
	if (t <= -1.0) t = -1.0 + 1e-15;
	return 2.0 * atanh(t);
}

double orbitMeanAnomalyAt(const Orbit *o, double t)
{
	const double M = orbitMeanMotion(o) * (t - o->t0);
	return orbitIsClosed(o) ? wrapPi(M) : M;
}

double orbitTrueAnomalyAt(const Orbit *o, double t)
{
	const double M = orbitMeanAnomalyAt(o, t);
	const double E = orbitSolveKepler(M, o->e);
	return orbitTrueFromEccentric(E, o->e);
}

// ---------------------------------------------------------------------------------
// State <-> elements
// ---------------------------------------------------------------------------------

void orbitStateAtTrue(const Orbit *o, double nu, wvec2 *r_out, wvec2 *v_out)
{
	const double p = orbitSemiLatus(o);
	const double e = o->e;

	const double cnu = cos(nu), snu = sin(nu);
	const double denom = 1.0 + e * cnu;
	const double r = p / denom;

	// The physical angle. This is the single place o->dir is applied: anomalies count
	// in the direction of travel, physical angles count counter-clockwise.
	const double theta = o->argp + (double)o->dir * nu;
	const double ct = cos(theta), st = sin(theta);

	if (r_out)
		*r_out = wv(r * ct, r * st);

	if (v_out) {
		// Perifocal velocity split into radial and transverse components:
		//   v_r = sqrt(mu/p) * e * sin(nu)
		//   v_t = sqrt(mu/p) * (1 + e cos nu)
		const double k = sqrt(o->mu / p);
		const double vr = k * e * snu;
		const double vt = k * denom;

		// Radial unit vector is (ct, st). The transverse unit vector is that rotated
		// a quarter turn IN THE DIRECTION OF TRAVEL, hence the dir factor.
		const double d = (double)o->dir;
		*v_out = wv(vr * ct + vt * (-st * d),
		            vr * st + vt * ( ct * d));
	}
}

void orbitStateAt(const Orbit *o, double t, wvec2 *r_out, wvec2 *v_out)
{
	orbitStateAtTrue(o, orbitTrueAnomalyAt(o, t), r_out, v_out);
}

Orbit orbitFromState(wvec2 r, wvec2 v, double mu, double t)
{
	Orbit o;
	o.mu = mu;

	const double rmag = wvLen(r);
	const double v2   = wvLen2(v);

	// Specific angular momentum. In 2D this is a scalar, and its SIGN is the direction
	// of travel — the only place that information exists in a state vector.
	const double h = wvCross(r, v);
	o.dir = (h < 0.0) ? -1 : 1;

	// Vis-viva rearranged: energy = v^2/2 - mu/r, and a = -mu/(2 energy).
	const double energy = v2 * 0.5 - mu / rmag;
	o.a = -mu / (2.0 * energy);

	// Eccentricity vector: e_vec = ((v^2 - mu/r) r - (r.v) v) / mu. It points at
	// periapsis, and its magnitude is the eccentricity — both wanted here.
	const double rv = wvDot(r, v);
	const wvec2 evec = wvScale(wvSub(wvScale(r, v2 - mu / rmag), wvScale(v, rv)),
	                           1.0 / mu);
	o.e = wvLen(evec);

	// Push out of the parabolic band. At e = 1 exactly, a is infinite and every
	// element below is meaningless; this keeps a craft that hits escape velocity to
	// nine decimals on a very long ellipse or a very flat hyperbola instead.
	if (fabs(o.e - 1.0) < E_PARABOLIC_BAND) {
		o.e = (o.e < 1.0) ? 1.0 - E_PARABOLIC_BAND : 1.0 + E_PARABOLIC_BAND;
		// a must be recomputed to stay consistent with the nudged e, or periapsis
		// moves. p is the invariant here: p = h^2/mu regardless of conic type.
		const double p = h * h / mu;
		o.a = p / (1.0 - o.e * o.e);
	}

	double nu;
	if (o.e < E_CIRCULAR) {
		// Circular: periapsis is undefined, so pin it at the craft's current position
		// and call that true anomaly zero. Any other choice is equally arbitrary and
		// this one keeps nu continuous as e grows away from zero.
		o.e   = 0.0;
		o.argp = wvAngle(r);
		nu     = 0.0;
	} else {
		o.argp = wvAngle(evec);
		// True anomaly measured from periapsis, in the direction of travel.
		nu = atan2((double)o.dir * wvCross(evec, r), wvDot(evec, r));
	}

	// Anchor the epoch: work back from the current anomaly to the last periapsis.
	const double E = orbitEccentricFromTrue(nu, o.e);
	const double M = (o.e < 1.0) ? (E - o.e * sin(E))
	                             : (o.e * sinh(E) - E);
	o.t0 = t - M / orbitMeanMotion(&o);

	return o;
}

// ---------------------------------------------------------------------------------
// Trajectory sampling (2.5)
// ---------------------------------------------------------------------------------

void orbitSampleTrajectory(const Orbit *o, wvec2 *out, int count, double open_frac)
{
	if (count <= 0)
		return;
	if (count == 1) {
		orbitStateAtTrue(o, 0.0, &out[0], NULL);
		return;
	}

	// Everything invariant is hoisted out of the loop. What remains per point is one
	// cos, one sin, one divide and four multiplies — and crucially NO call to
	// orbitSolveKepler, which is the entire point of sampling by true anomaly.
	const double p    = orbitSemiLatus(o);
	const double e    = o->e;
	const double argp = o->argp;
	const double d    = (double)o->dir;

	double nu0, nu1;
	if (orbitIsClosed(o)) {
		// A full revolution, last point on top of the first so the strip closes.
		nu0 = -M_PI;
		nu1 =  M_PI;
	} else {
		// Trim short of the asymptotes: r goes to infinity there, and a vertex at
		// infinity is a vertex the projection turns into NaN.
		const double lim = orbitTrueAnomalyInfinity(o) * open_frac;
		nu0 = -lim;
		nu1 =  lim;
	}

	const double step = (nu1 - nu0) / (double)(count - 1);

	for (int i = 0; i < count; i++) {
		const double nu = nu0 + step * (double)i;
		const double r  = p / (1.0 + e * cos(nu));
		const double th = argp + d * nu;
		out[i] = wv(r * cos(th), r * sin(th));
	}
}
