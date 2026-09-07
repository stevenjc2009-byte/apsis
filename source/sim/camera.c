#include "sim/camera.h"

#include <math.h>
#include <stddef.h>

void cameraInit(Camera *c, wvec2 pos, double mpp, int screen_w, int screen_h)
{
	c->pos      = pos;
	c->mpp      = mpp;
	c->mpp_min  = mpp;
	c->mpp_max  = mpp;
	c->r_min    = 0.0;
	c->r_max    = HUGE_VAL;

	c->floor_fn        = NULL;
	c->floor_ctx       = NULL;
	c->floor_clearance = 0.0;

	c->screen_w = screen_w;
	c->screen_h = screen_h;
}

void cameraSetZoomRange(Camera *c, double mpp_min, double mpp_max)
{
	c->mpp_min = mpp_min;
	c->mpp_max = mpp_max;
	if (c->mpp < mpp_min) c->mpp = mpp_min;
	if (c->mpp > mpp_max) c->mpp = mpp_max;
}

void cameraSetRadiusRange(Camera *c, double r_min, double r_max)
{
	c->r_min = r_min;
	c->r_max = r_max;
}

void cameraSetFloor(Camera *c, CameraFloorFn fn, const void *ctx, double clearance)
{
	c->floor_fn        = fn;
	c->floor_ctx       = ctx;
	c->floor_clearance = clearance;
}

double cameraFloorRadius(const Camera *c, double angle)
{
	double lo = c->r_min;
	if (c->floor_fn) {
		const double f = c->floor_fn(c->floor_ctx, angle) + c->floor_clearance;
		if (f > lo)
			lo = f;
	}
	return lo;
}

double cameraRadius(const Camera *c) { return wvLen(c->pos); }
double cameraAngle(const Camera *c)  { return wvAngle(c->pos); }

// At the planet centre there is no radial direction. Returning +y rather than NaN keeps
// a degenerate camera merely wrong instead of poisoning every vertex it touches — a
// screen full of NaN draws nothing at all and looks identical to a dead renderer.
//
// P24, wave 7 — AND THE SPELLING BELOW USED TO BE `r <= 0.0`, WHICH IS FALSE FOR NaN.
// The comment directly above names NaN as the thing this exists to stop, and NaN was the
// one value that got past it: a NaN position gives a NaN r, the comparison is false, and
// the function divides by it and returns the NaN it promised not to. Zero was handled
// correctly the whole time, which is why the guard looked right and tested green.
//
// Three copies of this misspelling existed in this file — here, in cameraPan's centre
// lift, and in cameraFollow's final clamp — and all three are fixed together. The last
// was the worst: with a NaN r both `r < lo` and `r > r_max` are false, so the clamp
// examines the position, finds nothing to object to, and writes the NaN back into
// c->pos. A guard that runs, agrees, and is wrong.
wvec2 cameraUp(const Camera *c)
{
	const double r = wvLen(c->pos);
	if (!(r > 0.0))
		return wv(0.0, 1.0);
	return wv(c->pos.x / r, c->pos.y / r);
}

// Up rotated by -90 degrees: with up = (cos t, sin t), right = (sin t, -cos t). That is
// the handedness that puts INCREASING theta to the LEFT of the screen — the planet turns
// under a camera moving right the same way it does in Spaceflight Simulator.
wvec2 cameraRight(const Camera *c)
{
	const wvec2 u = cameraUp(c);
	return wv(u.y, -u.x);
}

vec2 cameraProject(const Camera *c, vec2 local)
{
	const wvec2 u = cameraUp(c);
	const wvec2 r = cameraRight(c);

	// Explicit casts, not implicit promotion: both Makefiles build with
	// -Wdouble-promotion so that a float sneaking into a double expression is a compile
	// error rather than a precision bug nobody can see. See wvec2.h.
	const double lx = (double)local.x;
	const double ly = (double)local.y;

	return v2((float)((lx * r.x + ly * r.y) / c->mpp),
	          (float)((lx * u.x + ly * u.y) / c->mpp));
}

vec2 cameraProjectAligned(const Camera *c, vec2 aligned)
{
	return v2((float)((double)aligned.x / c->mpp),
	          (float)((double)aligned.y / c->mpp));
}

wvec2 cameraUnproject(const Camera *c, double px, double py)
{
	const wvec2 u = cameraUp(c);
	const wvec2 r = cameraRight(c);
	const double mx = px * c->mpp;
	const double my = py * c->mpp;

	return wv(c->pos.x + mx * r.x + my * u.x,
	          c->pos.y + mx * r.y + my * u.y);
}

double cameraScreenRadius(const Camera *c)
{
	const double hw = 0.5 * (double)c->screen_w * c->mpp;
	const double hh = 0.5 * (double)c->screen_h * c->mpp;
	return sqrt(hw * hw + hh * hh);
}

double cameraDeadzone(double axis)
{
	if (axis >  1.0) axis =  1.0;
	if (axis < -1.0) axis = -1.0;

	const double m = fabs(axis);
	if (m <= CAM_DEADZONE)
		return 0.0;

	// Re-scaled rather than passed straight through. Without this the stick jumps from
	// 0 to 0.15 of full speed the instant it leaves the dead zone, which reads as a
	// twitch at the start of every pan.
	const double s = (m - CAM_DEADZONE) / (1.0 - CAM_DEADZONE);
	return (axis < 0.0) ? -s : s;
}

void cameraPan(Camera *c, double pad_x, double pad_y, double dt)
{
	// Pixels first, metres second — the whole point of the pan law. See camera.h.
	const double along  = pad_x * CAM_PAN_PX_PER_S * dt * c->mpp;
	const double radial = pad_y * CAM_PAN_PX_PER_S * dt * c->mpp;

	double r  = wvLen(c->pos);
	double th = wvAngle(c->pos);

	// A camera at the exact centre has no angle to add to. Lift it to the inner limit
	// on the first pan rather than dividing by zero.
	// P24, wave 7 — was `r <= 0.0`, false for NaN. See cameraUp for the family.
	if (!(r > 0.0)) {
		r  = (c->r_min > 0.0) ? c->r_min : 1.0;
		th = 0.0;
	}
	// th comes from wvAngle, which is NaN whenever the position was, and the branch above
	// only repairs th when it repairs r. Both are replaced together here because a finite
	// radius at a NaN angle still multiplies out to a NaN position two lines below.
	if (!isfinite(th))
		th = 0.0;

	// Sideways is an ARC at constant radius, not a straight line. The angle step is the
	// arc length over the radius, so the same stick deflection sweeps a large angle when
	// you are low and a small one from orbit — which is what "moving along the ground at
	// a constant screen speed" means on a curved world.
	//
	// `pad_x` moves the CAMERA right, so the world slides left under it — the usual
	// stick convention. Differentiating pos = r(cos t, sin t) gives d(pos)/dt =
	// -r * right, so travelling in the +right direction is DECREASING theta. The minus
	// sign is that, not a flip to taste.
	th -= along / r;
	r  += radial;

	// The floor is read at the NEW angle, after the sideways step. Reading it before
	// would let a sideways pan walk the eye straight into the side of a hill: the radius
	// never changed, so a clamp evaluated at the old angle has nothing to complain about.
	const double lo = cameraFloorRadius(c, th);
	if (r < lo) r = lo;
	if (r > c->r_max) r = c->r_max;

	c->pos = wv(r * cos(th), r * sin(th));
}

void cameraZoom(Camera *c, int dir, double dt)
{
	if (dir == 0)
		return;

	// Multiplicative. exp() of a rate, so the step is a constant RATIO per second and
	// compounding it frame by frame is exactly equivalent to one call over the whole
	// interval — a linear rate is neither.
	c->mpp *= exp(CAM_ZOOM_RATE * (double)dir * dt);

	if (c->mpp < c->mpp_min) c->mpp = c->mpp_min;
	if (c->mpp > c->mpp_max) c->mpp = c->mpp_max;
}

void cameraFollow(Camera *c, wvec2 prev, wvec2 now)
{
	// Ride the target's motion. See camera.h for why this is a delta and not an assignment.
	c->pos = wv(c->pos.x + (now.x - prev.x), c->pos.y + (now.y - prev.y));

	// Then reel in whatever offset is left — the player's pan, plus any drift a clamp on
	// an earlier frame introduced.
	const int    shorter = (c->screen_w < c->screen_h) ? c->screen_w : c->screen_h;
	const double slack   = CAM_FOLLOW_SLACK * (double)shorter * c->mpp;

	double ox = c->pos.x - now.x;
	double oy = c->pos.y - now.y;
	const double off = sqrt(ox * ox + oy * oy);
	if (slack > 0.0 && off > slack) {
		const double k = slack / off;
		ox *= k;
		oy *= k;
		c->pos = wv(now.x + ox, now.y + oy);
	}

	// The translation above is a straight line in the planet frame, so it can put the eye
	// under a hill or outside the far limit even though the pan law never would. Same
	// clamp cameraPan applies, read at the angle the camera ENDED at.
	double r  = wvLen(c->pos);
	double th = wvAngle(c->pos);
	// P24, wave 7 — was `r <= 0.0`, false for NaN, and this site was the worst of the
	// three. Returning early on a NaN r is not enough either: the position is ALREADY
	// NaN by the time we get here, so leaving it alone leaves it broken forever. Dead
	// centre genuinely has no angle to clamp along and is left as it was; a non-finite
	// position is pushed back onto the inner limit, because unlike the centre it is not
	// a place the camera can legitimately be.
	if (!isfinite(r) || !isfinite(th)) {
		const double lift = (c->r_min > 0.0) ? c->r_min : 1.0;
		c->pos = wv(lift, 0.0);
		return;
	}
	if (r <= 0.0)
		return;                     // degenerate: dead centre, no angle to clamp along

	const double lo = cameraFloorRadius(c, th);
	if (r < lo)        r = lo;
	if (r > c->r_max)  r = c->r_max;

	c->pos = wv(r * cos(th), r * sin(th));
}

double cameraFitRadius(const Camera *c, double r, double margin)
{
	// The SHORTER screen axis is what a disc has to fit inside; fitting the longer one
	// leaves the planet clipped top and bottom.
	const int shorter = (c->screen_w < c->screen_h) ? c->screen_w : c->screen_h;
	if (shorter <= 0)
		return c->mpp;

	return 2.0 * r * (1.0 + margin) / (double)shorter;
}
