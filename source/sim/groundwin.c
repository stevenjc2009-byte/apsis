#include "sim/groundwin.h"

#include <math.h>

int groundWinBuild(GroundWindow *w, const Terrain *t, const PhysFrame *f,
                   double centre_angle, float half_width, int points)
{
	if (points < 2 || points > GROUNDWIN_MAX || t->radius <= 0.0 || half_width <= 0.0f) {
		w->count = 0;
		return 0;
	}

	// Metres of arc to radians. The reference radius, not the local terrain radius: this
	// only sets how WIDE the window is, and being one part in a hundred out on the width of
	// a fifty-metre window is half a metre of margin, not an error in a position.
	const double half_ang = (double)half_width / t->radius;
	const double step     = (2.0 * half_ang) / (double)(points - 1);

	for (int i = 0; i < points; i++) {
		// Longitude ASCENDING, which gives physics x DESCENDING. See the header.
		const double th = centre_angle - half_ang + step * (double)i;
		const double r  = terrainRadiusAt(t, th);
		const vec2   p  = physFrameToLocal(f, wv(r * cos(th), r * sin(th)));

		w->xy[i * 2]     = p.x;
		w->xy[i * 2 + 1] = p.y;
	}

	w->count        = points;
	w->hi_x         = w->xy[0];
	w->lo_x         = w->xy[(points - 1) * 2];
	w->centre_angle = centre_angle;
	w->half_width   = half_width;
	return points;
}

bool groundWinCovers(const GroundWindow *w, float craft_x, float margin)
{
	if (w->count < 2)
		return false;
	return (craft_x - margin) >= w->lo_x && (craft_x + margin) <= w->hi_x;
}
