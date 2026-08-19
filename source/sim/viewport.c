#include "sim/viewport.h"

bool viewportAccepts(vec2 centre, float radius, int screen_w, int screen_h)
{
	if (radius < 0.0f)
		radius = 0.0f;

	// Camera pixels put the origin at the screen CENTRE, so the visible band on each axis
	// is +/- half the screen. Written as half-extents rather than as four edge compares
	// because the origin convention is the thing that is easy to get wrong here, and this
	// way it appears once.
	const float hw = 0.5f * (float)screen_w + radius;
	const float hh = 0.5f * (float)screen_h + radius;

	return centre.x >= -hw && centre.x <= hw && centre.y >= -hh && centre.y <= hh;
}

float viewportRadius(vec2 ax, vec2 ay)
{
	return v2Len(ax) + v2Len(ay);
}
