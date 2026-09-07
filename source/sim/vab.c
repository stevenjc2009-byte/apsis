#include "sim/vab.h"

#include <math.h>

// The outline, in pad-frame (s, h) metres, in the order that walks it COUNTER-CLOCKWISE in
// physics (x, y) — up the pad-facing wall, over the low roof, up the step, over the high roof,
// and down the far wall. See WINDING in the header for why the order is the whole of the
// correctness here.
//
// The two ends are carried VAB_BURY below the surface so the walls meet the ground with no
// gap, exactly as the launchpad slab's skirt does. They are part of the collision outline as
// well as the picture: a craft that slid down the wall and stopped at h = 0 exactly would
// otherwise be resting on the single vertex where wall meets terrain.
static const float s_outline[VAB_POINTS][2] = {
	{ VAB_LOW_S,  -VAB_BURY  },
	{ VAB_LOW_S,   VAB_LOW_H },
	{ VAB_STEP_S,  VAB_LOW_H },
	{ VAB_STEP_S,  VAB_HIGH_H },
	{ VAB_FAR_S,   VAB_HIGH_H },
	{ VAB_FAR_S,  -VAB_BURY  },
	// The base, closed back toward the pad along the ground. Two more points rather than
	// leaving the chain open at the far wall's foot: an open end is an edge Box2D gives no
	// neighbour to, and a craft arriving along the ground catches on it.
	{ VAB_STEP_S, -VAB_BURY  },
	{ VAB_LOW_S,  -VAB_BURY  },
};

int vabBuild(float *xy, int max_points, const VabSite *site,
             const Terrain *t, const PhysFrame *f)
{
	if (!xy || !site || !t || !f || max_points < VAB_POINTS
	    || !site->present || t->radius <= 0.0)
		return 0;

	for (int i = 0; i < VAB_POINTS; i++) {
		const float s = s_outline[i][0];
		const float h = s_outline[i][1];

		// Metres of arc to longitude, screen-right being DECREASING longitude — the same
		// conversion scene/world.c's padProject makes, against the same reference radius.
		// The terrain radius is then sampled AT THAT LONGITUDE rather than at the datum, so
		// the building sits on the actual ground under it instead of on a chord across it.
		const double th = site->pad_angle - (double)s / t->radius;
		const double r  = terrainRadiusAt(t, th) + (double)h;

		const vec2 p = physFrameToLocal(f, wv(r * cos(th), r * sin(th)));
		xy[i * 2]     = p.x;
		xy[i * 2 + 1] = p.y;
	}

	return VAB_POINTS;
}

bool vabNear(const VabSite *site, const Terrain *t, const PhysFrame *f,
             float craft_x, float margin)
{
	if (!site || !t || !f || !site->present || t->radius <= 0.0)
		return false;

	// The site's centre longitude, put through the same frame conversion as the outline so
	// "near" is measured in the coordinates the craft's x is already in. Height is ignored on
	// purpose — see the header.
	const float  mid = (VAB_LOW_S + VAB_FAR_S) * 0.5f;
	const double th  = site->pad_angle - (double)mid / t->radius;
	const double r   = terrainRadiusAt(t, th);
	const vec2   c   = physFrameToLocal(f, wv(r * cos(th), r * sin(th)));

	const float m = margin > 0.0f ? margin : 0.0f;
	return fabsf(craft_x - c.x) <= (VAB_NEAR_M + m);
}

void vabBounds(float *centre_s, float *centre_h, float *radius_m)
{
	const float cs = (VAB_LOW_S + VAB_FAR_S) * 0.5f;
	const float ch = (VAB_HIGH_H - VAB_BURY) * 0.5f;

	if (centre_s) *centre_s = cs;
	if (centre_h) *centre_h = ch;

	if (radius_m) {
		// Half the diagonal of the bounding box, which contains every vertex of the outline
		// because the outline is contained in that box by construction.
		const float hw = (VAB_LOW_S - VAB_FAR_S) * 0.5f;
		const float hh = (VAB_HIGH_H + VAB_BURY) * 0.5f;
		*radius_m = sqrtf(hw * hw + hh * hh);
	}
}
