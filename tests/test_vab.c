// APSIS — P17. The VAB as a SOLID: the outline craftbody.c hands to Box2D.
//
// Steve asked for "an actual VAB that has a solid object. If I fly a rocket into it, it will
// crash, break, and be destroyed." The crashing and the destroying are sim/impact.c's; this
// file is about the SOLID, and there are exactly three ways for a static chain to be wrong in
// a manner nobody can see on screen:
//
//   1. WINDING. Box2D takes a chain's normal from the edge direction. Walk the outline the
//      wrong way round and every normal points INTO the building — the collision still
//      happens, the contacts still solve, and the rocket is quietly sucked through the wall
//      instead of stopped by it. Nothing about that reads as a bug in a screenshot; it reads
//      as "the VAB isn't solid", which is the exact thing being asked for.
//   2. PLANTING. The outline is built at ONE longitude's terrain radius, or at each vertex's
//      own. The first is a chord: the building floats at one end and is buried at the other,
//      by however much the relief moves across 44 m of arc.
//   3. CLEARANCE. A building on top of the ascent line is not scenery, it is a wall the
//      player cannot launch past.
//
// All three are checked below against the same planet scene/world.c builds, so the numbers
// here are the numbers the device sees.

#include "sim/vab.h"
#include "test.h"

#include <math.h>

#define R    318550.0
#define SEED 0x5f3759dfU

static Terrain   s_t;
static PhysFrame s_f;

void test_vab(void);

void test_vab(void)
{
	printf("\n-- VAB solid outline, P17 --\n");

	terrainInit(&s_t, R, SEED);

	const double pad = 0.0;
	physFrameSet(&s_f, pad, terrainRadiusAt(&s_t, pad));

	VabSite site = { pad, true };
	float   xy[VAB_POINTS * 2];

	// ---- refusals are refusals ---------------------------------------------------------
	CHECK_EQ_INT("a null buffer is refused",
	             vabBuild(NULL, VAB_POINTS, &site, &s_t, &s_f), 0);
	CHECK_EQ_INT("a null site is refused",
	             vabBuild(xy, VAB_POINTS, NULL, &s_t, &s_f), 0);
	CHECK_EQ_INT("a buffer too small for the outline is refused",
	             vabBuild(xy, VAB_POINTS - 1, &site, &s_t, &s_f), 0);

	// The one that matters at runtime: adoptPrimary switches `present` off the moment the
	// craft's primary stops being the home planet, and a build that ignored it would put a
	// second assembly building on the Moon.
	{
		VabSite away = { pad, false };
		CHECK_EQ_INT("an absent site builds nothing",
		             vabBuild(xy, VAB_POINTS, &away, &s_t, &s_f), 0);
		CHECK_TRUE("and nothing is ever near it",
		           !vabNear(&away, &s_t, &s_f, 0.0f, 0.0f));
	}

	// ---- the real one --------------------------------------------------------------------
	const int n = vabBuild(xy, VAB_POINTS, &site, &s_t, &s_f);
	CHECK_EQ_INT("the full outline is written", n, VAB_POINTS);

	// ---- 1. WINDING ------------------------------------------------------------------------
	//
	// Counter-clockwise in physics (x, y) is what puts every chain normal OUTSIDE, because
	// Box2D's edge normal is the edge rotated clockwise. Shoelace: the signed area of a
	// counter-clockwise polygon is POSITIVE. The magnitude is checked too — a degenerate
	// outline whose points all collapsed onto a line would have a signed area of zero, which
	// is not negative and would sail past a sign-only test.
	{
		double area2 = 0.0;
		for (int i = 0; i < n; i++) {
			const int j = (i + 1) % n;
			area2 += (double)xy[i * 2] * (double)xy[j * 2 + 1]
			       - (double)xy[j * 2] * (double)xy[i * 2 + 1];
		}
		CHECK_TRUE("the outline winds counter-clockwise (normals face OUT)", area2 > 0.0);

		// The building is 44 m wide and 45.6 m tall counting the buried skirt; the stepped
		// silhouette makes it smaller than that box, but not by an order of magnitude. This
		// is the check that the outline is a BUILDING and not a sliver.
		CHECK_TRUE("and encloses a real area", 0.5 * area2 > 800.0);
	}

	// ---- 2. PLANTING -------------------------------------------------------------------------
	//
	// Every vertex is put back through the frame into world coordinates, and its height above
	// the surface is measured at ITS OWN longitude. A chord bug — sampling the terrain once at
	// the datum and using that radius for all eight points — shows up here as the far wall
	// sitting metres off the ground, and shows up nowhere else until a rocket lands on the
	// gap.
	{
		const float want_h[VAB_POINTS] = {
			-VAB_BURY, VAB_LOW_H, VAB_LOW_H, VAB_HIGH_H,
			VAB_HIGH_H, -VAB_BURY, -VAB_BURY, -VAB_BURY,
		};

		double worst = 0.0;
		for (int i = 0; i < n; i++) {
			const wvec2  w  = physFrameToWorld(&s_f, v2(xy[i * 2], xy[i * 2 + 1]));
			const double th = atan2(w.y, w.x);
			const double r  = sqrt(w.x * w.x + w.y * w.y);
			const double h  = r - terrainRadiusAt(&s_t, th);
			const double e  = fabs(h - (double)want_h[i]);
			if (e > worst)
				worst = e;
		}
		// A centimetre. The conversion is double throughout and the only lossy step is the
		// float the chain is stored in, so anything larger than this is a real mistake and
		// not arithmetic.
		CHECK_TRUE("every vertex sits at its own longitude's terrain height", worst < 0.01);
	}

	// ---- 3. CLEARANCE ---------------------------------------------------------------------------
	//
	// The launch datum is s = 0 and the rocket goes straight up from it. The building's
	// nearest wall is at VAB_LOW_S, and it must clear the pad slab (14 m of deck either side
	// of the datum) with room for the stack itself. Pinned as a literal so retuning the
	// geometry has to come back through here.
	CHECK_TRUE("the near wall clears the pad and the ascent line", VAB_LOW_S <= -25.0f);
	CHECK_TRUE("the building is on the opposite side from the tower", VAB_FAR_S < VAB_LOW_S);
	CHECK_TRUE("the assembly bay is taller than the transfer aisle", VAB_HIGH_H > VAB_LOW_H);

	// The same clearance, measured on the BUILT geometry rather than on the constants: the
	// nearest vertex to the launch datum, in the frame the craft's x actually lives in.
	{
		float nearest = 1e9f;
		for (int i = 0; i < n; i++) {
			const float d = fabsf(xy[i * 2]);
			if (d < nearest)
				nearest = d;
		}
		CHECK_TRUE("no built vertex comes within 25 m of the launch datum", nearest >= 25.0f);
	}

	// ---- the range gate ---------------------------------------------------------------------------
	//
	// craftbody.c puts the chain into a body's collision world only while `vabNear` says so.
	// Too tight and a fast craft tunnels past the building before it exists; too loose and
	// every craft on the planet pays for a static chain. Both ends are checked.
	CHECK_TRUE("a craft on the pad is near the building",
	           vabNear(&site, &s_t, &s_f, 0.0f, 0.0f));
	CHECK_TRUE("a craft at the building itself is near it",
	           vabNear(&site, &s_t, &s_f, (VAB_LOW_S + VAB_FAR_S) * 0.5f, 0.0f));
	CHECK_TRUE("a craft a kilometre downrange is not",
	           !vabNear(&site, &s_t, &s_f, 1000.0f, 0.0f));
	CHECK_TRUE("nor is one a kilometre the other way",
	           !vabNear(&site, &s_t, &s_f, -1000.0f, 0.0f));

	// The craft's own radius widens the window, because the gate is asked about the craft's
	// CENTRE and a long stack's nose reaches further than its centre does.
	{
		const float edge = (VAB_LOW_S + VAB_FAR_S) * 0.5f - VAB_NEAR_M - 20.0f;
		CHECK_TRUE("just outside the window with no margin",
		           !vabNear(&site, &s_t, &s_f, edge, 0.0f));
		CHECK_TRUE("but inside it once the craft's radius is allowed for",
		           vabNear(&site, &s_t, &s_f, edge, 40.0f));
	}

	// ---- the bounding circle the renderer culls against ---------------------------------------------
	//
	// It has to CONTAIN the outline. A cull circle that is too small culls the building away
	// exactly when the player has flown close enough to hit it, which is the one frame it
	// most needs to be on screen.
	{
		float cs, ch, rm;
		vabBounds(&cs, &ch, &rm);

		CHECK_TRUE("the bounding radius is positive", rm > 0.0f);
		CHECK_TRUE("the centre is between the two walls", cs < VAB_LOW_S && cs > VAB_FAR_S);

		int contains = 1;
		for (int i = 0; i < VAB_POINTS; i++) {
			// Re-derive each outline point in the (s, h) frame vabBounds speaks, from the
			// same constants the outline is made of.
			const float s_pt[VAB_POINTS] = {
				VAB_LOW_S, VAB_LOW_S, VAB_STEP_S, VAB_STEP_S,
				VAB_FAR_S, VAB_FAR_S, VAB_STEP_S, VAB_LOW_S,
			};
			const float h_pt[VAB_POINTS] = {
				-VAB_BURY, VAB_LOW_H, VAB_LOW_H, VAB_HIGH_H,
				VAB_HIGH_H, -VAB_BURY, -VAB_BURY, -VAB_BURY,
			};
			const float dx = s_pt[i] - cs;
			const float dy = h_pt[i] - ch;
			if (sqrtf(dx * dx + dy * dy) > rm + 0.001f)
				contains = 0;
		}
		CHECK_TRUE("the bounding circle contains every outline vertex", contains);
	}
}
