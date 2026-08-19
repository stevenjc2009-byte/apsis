#include "sim/frame.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void physFrameSet(PhysFrame *f, double angle, double radius)
{
	const double c = cos(angle);
	const double s = sin(angle);

	f->angle  = angle;
	f->up     = wv(c, s);
	f->right  = wv(s, -c);          // up rotated -90 degrees; see the header on handedness
	f->anchor = wv(c * radius, s * radius);
}

vec2 physFrameToLocal(const PhysFrame *f, wvec2 p)
{
	const wvec2 d = wvSub(p, f->anchor);
	return v2((float)wvDot(d, f->right), (float)wvDot(d, f->up));
}

wvec2 physFrameToWorld(const PhysFrame *f, vec2 p)
{
	return wvAdd(f->anchor,
	             wvAdd(wvScale(f->right, (double)p.x),
	                   wvScale(f->up,    (double)p.y)));
}

wvec2 physFrameDirToWorld(const PhysFrame *f, vec2 d)
{
	return wvAdd(wvScale(f->right, (double)d.x),
	             wvScale(f->up,    (double)d.y));
}

vec2 physFrameDirToLocal(const PhysFrame *f, wvec2 d)
{
	return v2((float)wvDot(d, f->right), (float)wvDot(d, f->up));
}

float physFrameDrawRot(const PhysFrame *f, float body_angle)
{
	return body_angle + (float)(f->angle - M_PI * 0.5);
}

double physFrameLongitudeAt(const PhysFrame *f, float x, double radius)
{
	if (radius <= 0.0)
		return f->angle;

	// Physics +x is the frame's `right`, which points at DECREASING longitude (right is up
	// rotated -90). So walking +x walks the longitude down, hence the minus sign. Getting
	// this backwards samples the terrain window on the wrong side of the craft, which looks
	// like the ground simply not being there.
	return f->angle - (double)x / radius;
}
