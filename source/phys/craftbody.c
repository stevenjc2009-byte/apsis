#include "phys/craftbody.h"

#include <math.h>
#include <string.h>

#include "sim/aero.h"
#include "sim/damage.h"
#include "sim/engine.h"
#include "sim/gravity.h"
#include "sim/mechanics.h"
#include "sim/rcs.h"
#include "sim/thrust.h"
#include "sim/weld.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Box2D's own recommended iteration counts, and the pair Phase 1's measurement was taken
// with. Changing them changes the number the GO/NO-GO gate was decided on, so they stay
// where they are until something measures a reason.
#define VEL_ITERS 8
#define POS_ITERS 3

// A rocket on concrete. Friction high enough that a leaning stack does not skate sideways,
// restitution zero because a fuel tank landing on a planet does not bounce — and any
// bounce at all makes a craft that will not settle, which is what C15's sleeping needs.
#define PART_FRICTION    0.6f
#define PART_RESTITUTION 0.0f

// The terrain window. Four craft radii either side is roughly a rocket length of ground in
// each direction, and the +8 keeps a very small craft from getting a window barely wider
// than itself. 48 points over that is about a metre a vertex.
#define WIN_POINTS 48
static inline float winHalfWidth(float radius) { return radius * 4.0f + 8.0f; }

// Rebuilt when the craft's own bounds come within this much of the window's edge, so the
// rebuild happens BEFORE a fixture is over open space rather than after.
static inline float winMargin(float radius) { return radius + 4.0f; }

static void buildGround(CraftBody *cb, double centre_angle)
{
	if (cb->ground) {
		b2cBodyDestroy(cb->world, cb->ground);
		cb->ground = NULL;
	}

	const int n = groundWinBuild(&cb->win, cb->terrain, &cb->frame,
	                             centre_angle, winHalfWidth(cb->radius), WIN_POINTS);
	if (n < 2)
		return;   // groundWinBuild refuses rather than truncates; cb->ground stays NULL

	cb->ground = b2cAddStaticChain(cb->world, cb->win.xy, n);
	cb->rebuilds++;
}

// 5.1. Push the group's current mass properties into Box2D.
//
// Called once at build and again whenever propellant has left the craft. The collision
// fixture carries no density, so this is the ONLY thing that gives the body mass — a step
// that skipped it would be flying a rocket whose weight stopped changing.
static void weldSetMass(CraftBody *cb)
{
	const Weld w = weldCached(&cb->wcache, cb->craft, &cb->fuel);
	if (w.mass <= 0.0f)
		return;   // b2Body::SetMassData(0) turns the craft into a static body

	b2cBodySetMassData(cb->body, w.mass, w.com.x, w.com.y, w.inertia);
}

// 5.2. Everything about the body that is derived from WHICH PARTS ARE IN THE GROUP: the
// single collision polygon, the weld cache, the engine list, the running mass totals, the
// bounding radius and the C18 cross-section. Any previous body is destroyed first, so this
// is both the build path and the rebuild path — one copy, because a rebuild that recomputed
// five of the six would be a rocket that flies with the sixth belonging to a craft it is no
// longer part of.
//
// The new body is placed at (x, y, a) exactly. VELOCITY IS NOT TOUCHED — a fresh b2Body
// starts at rest and the caller is the only one that knows what the right velocity is (see
// comShift and craftBodyRebuild).
//
// Returns false having destroyed the old body but NOT the world, so the caller can decide
// whether a failure here is fatal to the whole CraftBody or not.
static bool compileGroup(CraftBody *cb, float x, float y, float a)
{
	if (cb->body) {
		b2cBodyDestroy(cb->world, cb->body);
		cb->body = NULL;
	}

	// 5.1. THE WELD. The whole group becomes ONE polygon fixture and ONE set of mass
	// properties, both computed in sim/weld.c.
	//
	// It was one fixture PER PART until the 5.1 benchmark measured what that costs: an
	// 80-part stack stepped at 14.36x the 1-part craft, against a target of under 2x, with
	// 193.5 us/step inside b2World::Step and 150.2 us/step re-deriving mass from 80 polygons.
	// Both are linear in the fixture count, so the fixture count had to stop being the part
	// count. See sim/weld.h for what shape the single hull is and what fidelity that costs.
	vec2 hull[WELD_HULL_MAX];
	const int hn = weldHull(cb->craft, cb->group, hull, WELD_HULL_MAX);
	if (hn < 3)
		return false;

	float xy[WELD_HULL_MAX * 2];
	for (int k = 0; k < hn; k++) {
		xy[k * 2]     = hull[k].x;
		xy[k * 2 + 1] = hull[k].y;
	}

	cb->body = b2cAddDynamicBody(cb->world, x, y, a);
	if (!cb->body)
		return false;

	// C15, stated rather than inherited. See b2c.h.
	b2cBodySetSleepingAllowed(cb->body, true);

	// 4.4. Continuous collision. NOT what keeps the craft out of the terrain: Box2D already
	// sweeps every dynamic body against STATIC geometry whether or not this flag is set
	// (b2_world.cpp:660, `collideB = bB->IsBullet() || typeB != b2_dynamicBody`), which is
	// why the ground chain still stops a 626 m/s impact with the flag off — measured, see
	// external/box2d/APSIS-PATCHES.md. What the flag buys is dynamic-vs-dynamic sweeping,
	// which is what a separated booster falling past the craft in Phase 5 will need. Set
	// here so that case is covered the day it exists, and cheap because it only does work
	// when two dynamic bodies would actually cross.
	b2cBodySetBullet(cb->body, true);

	// Density ZERO. The fixture is collision only; every gram comes from weldSetMass below.
	// A non-zero density here would be harmless right up until something called
	// b2cBodyResetMassData and the craft silently became as heavy as its bounding shape.
	if (!b2cBodyAddPolygon(cb->body, xy, hn, 0.0f, PART_FRICTION, PART_RESTITUTION)) {
		// b2PolygonShape::Set welds nearly-coincident and collinear vertices without saying
		// so, and b2cBodyAddPolygon refuses when the count comes back changed. Reaching here
		// means weldHull produced a polygon Box2D will not take verbatim — refuse the craft
		// rather than fly one whose collision shape is not the shape that was computed.
		b2cBodyDestroy(cb->world, cb->body);
		cb->body = NULL;
		return false;
	}

	weldCacheBuild(&cb->wcache, cb->craft, cb->group);

	// 5.2. THIS GROUP's radius and cross-section, not the whole craft's. A separated
	// booster that kept its parent's figures would carry a terrain window sized for a
	// rocket it is no longer part of and fall as though under a parachute.
	cb->radius = craftGroupRadius(cb->craft, cb->group);
	aeroGroupCrossSection(cb->craft, cb->group, &cb->cross);   // C18: filled here, nowhere else

	// 5.2. The group's own tanks and the group's own engines. Before 5.2 these three read
	// the whole craft, which is the same number while there is one group and the weight of a
	// booster the rocket has already dropped once there are two.
	cb->mass_now  = craftGroupMassNow(cb->craft, &cb->fuel, cb->group);
	cb->fuel_left = craftGroupFuelRemaining(&cb->fuel, cb->craft, cb->group);
	cb->flow_max  = craftGroupMassFlow(cb->craft, cb->group, 1.0f);

	// The group's engines, found once. See craftbody.h. 5.5 walks the same loop for the
	// group's RCS blocks rather than a second pass: the two lists are found from the same
	// part record, and a craft with neither still costs one walk instead of two.
	//
	// CHUTES/LEGS (P6) rides the same walk too. A leg's foot is the part's own hull LOWEST
	// vertex minus MECH_LEG_REACH, rotated by the part's rot — cached here in craft
	// coordinates because it is static for the life of the body, like the engine list.
	cb->engines   = 0;
	cb->rcs_count = 0;
	cb->chutes    = 0;
	cb->chute_area = 0.0f;
	cb->legs      = 0;
	for (int i = 0; i < cb->craft->count; i++) {
		if (cb->craft->part[i].group != cb->group)
			continue;
		const Part *p = &cb->craft->table->part[cb->craft->part[i].part];
		if (engineIsEngine(p))
			cb->engine[cb->engines++] = i;
		if (partIsRcs(p))
			cb->rcs[cb->rcs_count++] = i;
		if (partIsChute(p)) {
			cb->chute[cb->chutes++] = i;
			cb->chute_area += p->chute_area;
		}
		if (partIsLeg(p)) {
			float bottom = 0.0f;
			for (int k = 0; k < p->hull_count; k++)
				if (k == 0 || p->hull[k].y < bottom)
					bottom = p->hull[k].y;

			cb->leg[cb->legs] = i;
			cb->leg_foot[cb->legs] = v2Add(cb->craft->part[i].offset,
			                               v2Rot(v2(0.0f, bottom - MECH_LEG_REACH),
			                                      cb->craft->part[i].rot));
			cb->legs++;
		}
	}

	weldSetMass(cb);
	return true;
}

// 5.2. How much the body's CENTRE OF MASS moved in the physics frame, given its local centre
// before a recompile and the body angle it was at.
//
// This is the whole of why a rebuild cannot just copy the velocity across. Box2D's
// `GetLinearVelocity` is the velocity of the CENTRE OF MASS, not of the body origin, and
// dropping a booster moves the surviving stage's centre of mass several metres up its own
// axis. Copying the old number would give the survivor the velocity its old centre had,
// which on a rotating craft is a different vector — a stage that gets a free flick of
// sideways speed every time it stages, largest exactly when the rocket is already tumbling.
//
// The material point that genuinely does not move is the craft origin, so the correct new
// centre-of-mass velocity is `v + omega x (com_new - com_old)`, both centres rotated into the
// frame. That is what this returns the `omega x d` part of.
static vec2 comShift(const CraftBody *cb, vec2 com_old_local, float a, float w)
{
	float m, cx, cy, in;
	b2cBodyGetMassData(cb->body, &m, &cx, &cy, &in);

	const vec2 d = v2Rot(v2(cx - com_old_local.x, cy - com_old_local.y), a);
	return v2(-w * d.y, w * d.x);   // omega x d, in 2D
}

bool craftBodyInit(CraftBody *cb, const Craft *craft, const Terrain *t,
                   const Atmosphere *atmo, double pad_angle, float drop, int group)
{
	memset(cb, 0, sizeof(*cb));

	// 5.1. Refused before anything is built. See the header for why a disconnected group is
	// a refusal rather than a warning.
	if (craftGroupCount(craft, group) < 1 || !craftGroupConnected(craft, group))
		return false;

	cb->group   = group;
	cb->craft   = craft;
	cb->terrain = t;
	cb->atmo    = atmo;
	craftFuelInit(&cb->fuel, craft);

	// 4.5. Derived once, from numbers that already existed. See sim/gravity.h.
	cb->mu = gravityMu((double)CRAFTBODY_G, t->radius);

	// The frame is planted ON the surface at the pad, so physics y = 0 is ground level
	// there and every coordinate the solver sees is a handful of metres.
	physFrameSet(&cb->frame, pad_angle, terrainRadiusAt(t, pad_angle));

	// 4.5. NO world gravity. Box2D's is a uniform field and gravity here is neither uniform
	// nor aligned with the frame; it is applied per substep in applyFields instead.
	cb->world = b2cWorldCreate(0.0f, 0.0f);
	if (!cb->world)
		return false;

	// How far the craft reaches below its own origin decides how high the origin starts.
	// Taken from the HULLS, not from a part's declared size: a part whose art and collision
	// disagree would otherwise put the rocket in the ground or in the air.
	vec2 lo, hi;
	craftGroupBounds(craft, group, &lo, &hi);

	if (!compileGroup(cb, 0.0f, -lo.y + drop, 0.0f)) {
		b2cWorldDestroy(cb->world);
		cb->world = NULL;
		cb->body  = NULL;
		return false;
	}

	buildGround(cb, pad_angle);
	return cb->ground != NULL;
}

bool craftBodyRebuild(CraftBody *cb)
{
	if (!cb->world || !cb->body)
		return false;
	if (craftGroupCount(cb->craft, cb->group) < 1
	    || !craftGroupConnected(cb->craft, cb->group))
		return false;

	// Read everything that has to survive the recompile BEFORE the old body is destroyed.
	float x, y, a, vx, vy, w, m, cx, cy, in;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	b2cBodyGetMassData(cb->body, &m, &cx, &cy, &in);
	const vec2 com_old = v2(cx, cy);

	if (!compileGroup(cb, x, y, a))
		return false;   // cb->body is NULL; the caller has a dead body and knows it

	const vec2 dv = comShift(cb, com_old, a, w);
	b2cBodySetVelocity(cb->body, vx + dv.x, vy + dv.y, w);

	// The group is a different size now, so the terrain window is the wrong width — the
	// margin that decides when it is rebuilt is a function of cb->radius, which compileGroup
	// just changed. Rebuilt here rather than left to the next step so the frame in which a
	// stage separates is not also the frame in which the ground under it is stale.
	if (cb->ground)
		buildGround(cb, physFrameLongitudeAt(&cb->frame, x, cb->terrain->radius));
	return true;
}

bool craftBodySplit(CraftBody *dst, const CraftBody *src, int group)
{
	if (!src->world || !src->body)
		return false;
	if (craftGroupCount(src->craft, group) < 1 || !craftGroupConnected(src->craft, group))
		return false;

	// src's body is still the PRE-separation one, which is the whole reason this must be
	// called before craftBodyRebuild(src): the velocity below is taken from the rigid body
	// the two stages still were a moment ago.
	float x, y, a, vx, vy, w, m, cx, cy, in;
	b2cBodyGetTransform(src->body, &x, &y, &a);
	b2cBodyGetVelocity(src->body, &vx, &vy, &w);
	b2cBodyGetMassData(src->body, &m, &cx, &cy, &in);
	const vec2 com_old = v2(cx, cy);

	memset(dst, 0, sizeof(*dst));
	dst->group   = group;
	dst->craft   = src->craft;
	dst->terrain = src->terrain;
	dst->atmo    = src->atmo;
	dst->mu      = src->mu;

	// The SAME physics frame, so both halves are in the same coordinates on the frame they
	// separate in and the impulse below can be applied to both without a conversion. They
	// re-anchor independently after that, which is correct: two objects hundreds of metres
	// apart should not share one linearisation of the planet's curvature.
	dst->frame = src->frame;

	// The whole fuel array, copied. Each body is authoritative only for its own group's
	// slots (see sim/fuel.h), so the copy carries the discarded stage's real tank levels
	// rather than a fresh full set — a dropped booster is not refuelled by being dropped.
	dst->fuel = src->fuel;

	// The player's throttle carries over, because the booster's engine does not stop when
	// the ring blows. If it did, a stage separation would look like the rocket switching off.
	dst->throttle = src->throttle;

	// 5.5. The attitude command carries over for exactly the same reason — a booster that
	// was gimballing hard right at the instant it was cut loose keeps gimballing, and
	// tumbles away under its own deflection. That is the behaviour the player is watching
	// for. Whether the discarded half has anything to steer WITH is decided by its own part
	// list: compileGroup has just rebuilt `engine` and `rcs` for this group alone, so a
	// booster with no RCS block quietly ignores the command it inherited.
	dst->steer     = src->steer;
	dst->translate = src->translate;
	dst->rcs_on    = src->rcs_on;

	dst->world = b2cWorldCreate(0.0f, 0.0f);
	if (!dst->world)
		return false;

	if (!compileGroup(dst, x, y, a)) {
		b2cWorldDestroy(dst->world);
		dst->world = NULL;
		dst->body  = NULL;
		return false;
	}

	// Both halves share the craft origin (a group keeps craft space — see sim/craft.h), so
	// the origin's velocity is common to them and each half's own centre of mass gets the
	// term that follows from where that centre sits. Same arithmetic as the rebuild, same
	// reason.
	const vec2 dv = comShift(dst, com_old, a, w);
	b2cBodySetVelocity(dst->body, vx + dv.x, vy + dv.y, w);

	// No terrain window above the suspension height — craftBodyStep builds one on the way
	// down. Building it here would be a static chain created at 100 km and destroyed on the
	// next step, which is the exact waste the guard in reanchor() was added to stop.
	if (y <= CRAFTBODY_GROUND_SUSPEND_Y)
		buildGround(dst, physFrameLongitudeAt(&dst->frame, x, dst->terrain->radius));
	return true;
}

void craftBodySeparate(CraftBody *above, CraftBody *below, float impulse, float axis_rot)
{
	if (impulse <= 0.0f || !above->body || !below->body)
		return;

	// The push is along the craft's own +Y — the axis the stack is built on — taken through
	// the body's current angle so it is the rocket's up and not the frame's. `axis_rot` is
	// the decoupler part's own rotation, which is zero for every part in Phase 5 and is
	// threaded through anyway so a radially-mounted separator later is not a special case.
	float x, y, a;
	b2cBodyGetTransform(above->body, &x, &y, &a);
	const vec2 up = v2Rot(v2Rot(v2(0.0f, 1.0f), axis_rot), a);

	// Applied at each body's CENTRE OF MASS, so it is pure separation with no spin. A real
	// separation does impart some tumble; giving it one here would need the impulse's line of
	// action, which is a number nothing in data/parts.txt describes, so the honest version is
	// none at all rather than an invented one.
	//
	// Written as a velocity change rather than through an impulse call because dv = J/m is
	// the entire content of one, and b2c does not need a wrapper to say so.
	float vx, vy, w;
	if (above->mass_now > 0.0f) {
		const float dv = impulse / above->mass_now;
		b2cBodyGetVelocity(above->body, &vx, &vy, &w);
		b2cBodySetVelocity(above->body, vx + up.x * dv, vy + up.y * dv, w);
	}
	if (below->mass_now > 0.0f) {
		const float dv = impulse / below->mass_now;
		b2cBodyGetVelocity(below->body, &vx, &vy, &w);
		b2cBodySetVelocity(below->body, vx - up.x * dv, vy - up.y * dv, w);
	}
}

void craftBodyExit(CraftBody *cb)
{
	// One destroy takes the bodies with it — Box2D owns them. Destroying them first would
	// be correct and pointless; NULLing the handles is what stops a use-after-free.
	if (cb->world)
		b2cWorldDestroy(cb->world);
	cb->world  = NULL;
	cb->body   = NULL;
	cb->ground = NULL;
}

// 4.4. Replant the frame directly under the craft, preserving its state exactly.
//
// Everything the body owns is expressed IN the frame, so moving the frame means rewriting
// all of it: position and velocity are lifted to the planet frame and brought back down,
// and the body's own angle is offset by the frame's rotation so the rocket does not appear
// to snap round. tests/test_frame.c asserts this whole round trip on the host — position to
// the millimetre, speed unchanged, drawn rotation unchanged — because a re-anchor that is
// wrong teleports a rocket mid-ascent, where nothing is watching.
static void reanchor(CraftBody *cb)
{
	float x, y, a, vx, vy, w;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);

	const wvec2 wp = physFrameToWorld(&cb->frame, v2(x, y));
	const wvec2 wu = physFrameDirToWorld(&cb->frame, v2(vx, vy));

	const double old_angle = cb->frame.angle;
	const double th        = atan2(wp.y, wp.x);
	physFrameSet(&cb->frame, th, terrainRadiusAt(cb->terrain, th));

	const vec2 np = physFrameToLocal(&cb->frame, wp);
	const vec2 nv = physFrameDirToLocal(&cb->frame, wu);

	b2cBodySetTransform(cb->body, np.x, np.y, a + (float)(old_angle - cb->frame.angle));
	b2cBodySetVelocity(cb->body, nv.x, nv.y, w);
	cb->reanchors++;

	// The old window described terrain in the OLD frame's coordinates. Leaving it in place
	// would put a wall of ground at an angle under the craft — worse than no ground at all.
	//
	// Only when there is a window to replace, though. Above CRAFTBODY_GROUND_SUSPEND_Y there
	// deliberately is none, and building one here would create a static chain at 100 km and
	// have the suspension check destroy it again in the same frame. Measured before this
	// guard: an ascent to 116 km reported 4 window rebuilds for 3 re-anchors, when 1 is
	// correct. craftBodyStep rebuilds it on the way back down.
	if (cb->ground)
		buildGround(cb, th);
}

// 4.4. One fixed substep of propellant and thrust, before the solver runs.
static void burnAndPush(CraftBody *cb, float density)
{
	cb->thrust       = 0.0f;
	cb->thrust_axial = 0.0f;
	cb->gimbal_rad   = 0.0f;
	if (cb->throttle <= 0.0f || cb->fuel_left <= 0.0f)
		return;

	// Thrust is read BEFORE the burn, because craftThrust reports zero on dry tanks and the
	// tanks may be about to become dry inside this very step.
	const float want = cb->flow_max * cb->throttle * CRAFTBODY_STEP;
	if (want <= 0.0f)
		return;

	// 5.2. This group's tanks only. A stage that could reach into the booster it dropped
	// would keep burning after separation and the discarded half would arrive dry.
	const float got   = craftGroupFuelBurn(&cb->fuel, cb->craft, cb->group, want);
	const float scale = got / want;   // 1.0 normally; less on the step the tanks run out
	if (scale <= 0.0f)
		return;

	// The running totals follow the propellant that actually left, not a fresh sum over the
	// tanks. Same number, no loop.
	cb->fuel_left -= got;
	cb->mass_now  -= got;
	if (cb->fuel_left < 0.0f)
		cb->fuel_left = 0.0f;

	// Per engine, not one lumped force at the centre of mass. An engine pushes along ITS
	// OWN axis from ITS OWN position, so a craft with an engine off the centreline yaws —
	// which is a real behaviour of a real rocket and the thing a single central force would
	// quietly throw away.
	// 5.1. The group's engines only — another group's engine pushes another group's body,
	// and the list was filtered for that once at init rather than every substep.
	//
	// 5.5. The same loop now also collects the thrust points, so the resultant can be
	// summed once at the end. The FORCES are still applied one at a time at their own
	// offsets — Box2D produces the torque from that for free and does it about the centre
	// of mass it is holding at that instant, which is a number this file would otherwise
	// have to fetch and keep in step. The resultant is computed for what it can say that
	// the individual pushes cannot: how much of all that thrust is actually going up the
	// craft's axis (see `thrust_axial` in craftbody.h).
	ThrustPoint tp[CRAFT_PART_MAX];
	int         n = 0;

	for (int e = 0; e < cb->engines; e++) {
		const int   i = cb->engine[e];
		const Part *p = &cb->craft->table->part[cb->craft->part[i].part];

		const float f = engineThrust(p, cb->throttle, density) * scale;

		// 5.5. THE ONE SIGN FLIP IN THE WHOLE CHAIN, written out because it is the kind of
		// thing that is corrected in the wrong place six months later. `steer` is positive
		// COUNTER-CLOCKWISE. Swinging a nozzle counter-clockwise pushes the TAIL that way
		// and the nose the other, so an engine below the centre of mass answers a positive
		// steer with a negative gimbal — hence the minus. tests/test_thrust.c pins the
		// underlying sign ("a +gimbal below the CoM gives NEGATIVE torque").
		const float gim = thrustGimbalAngle(-cb->steer, p->gimbal_range);
		if (fabsf(gim) > fabsf(cb->gimbal_rad))
			cb->gimbal_rad = gim;

		// part.h's "thrust points along local -Y" describes where the EXHAUST goes. The
		// reaction on the vehicle is the opposite, hence +Y — which is the direction
		// thrustDirection returns, deflected by the gimbal.
		const vec2 d = thrustDirection(cb->craft->part[i].rot, gim);
		const vec2 o = cb->craft->part[i].offset;

		b2cBodyApplyForceLocal(cb->body, d.x * f, d.y * f, o.x, o.y, true);

		if (n < CRAFT_PART_MAX) {
			tp[n].at    = o;
			tp[n].dir   = d;
			tp[n].force = f;
			n++;
		}
	}

	// About the body's own centre of mass, which Box2D recomputes as the tanks drain, so
	// asking it beats re-deriving it here from the weld cache a second time.
	float cx = 0.0f, cy = 0.0f;
	b2cBodyGetMassData(cb->body, NULL, &cx, &cy, NULL);
	const Wrench w = thrustResultant(tp, n, v2(cx, cy));

	cb->thrust       = v2Len(w.force);
	cb->thrust_axial = thrustAxial(w);
}

// 5.5. The reaction control system, for one substep.
//
// Separate from burnAndPush and called separately, because RCS is the thing that works when
// the engines do NOT: an unpowered stage coasting to apoapsis still has to be pointed, and a
// player who has cut the throttle has not given up attitude control.
//
// The nozzle layout is a convention rather than data (part.h): four per block, at the block's
// own centre, along its local +X, -X, +Y and -Y. Built fresh each substep rather than cached,
// because the centre of mass they are solved about moves as the tanks drain and after every
// stage separation — a cached layout would be right until the first thing that mattered.
static void pushRcs(CraftBody *cb)
{
	cb->rcs_open = 0;
	if (!cb->rcs_on || cb->rcs_count <= 0)
		return;

	// Nothing asked for: skip the whole build. A craft holding attitude with the stick
	// centred is the common case and it should cost nothing.
	const bool want_r = (cb->steer < -RCS_HELP_EPS) || (cb->steer > RCS_HELP_EPS);
	const bool want_t = v2Len2(cb->translate) > 1e-6f;
	if (!want_r && !want_t)
		return;

	// Local +X, -X, +Y, -Y — PART_RCS_NOZZLES of them, in that order, as part.h states.
	static const vec2 NOZZLE[PART_RCS_NOZZLES] = {
		{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
	};

	RcsThruster t[RCS_MAX];
	int         n = 0;

	for (int b = 0; b < cb->rcs_count && n + PART_RCS_NOZZLES <= RCS_MAX; b++) {
		const int   i   = cb->rcs[b];
		const Part *p   = &cb->craft->table->part[cb->craft->part[i].part];
		const vec2  at  = cb->craft->part[i].offset;
		const float rot = cb->craft->part[i].rot;

		for (int k = 0; k < PART_RCS_NOZZLES; k++) {
			t[n].at    = at;
			t[n].dir   = v2Rot(NOZZLE[k], rot);
			t[n].force = p->rcs_force;
			n++;
		}
	}

	float cx = 0.0f, cy = 0.0f;
	b2cBodyGetMassData(cb->body, NULL, &cx, &cy, NULL);

	float level[RCS_MAX];
	cb->rcs_open = rcsSolve(t, n, v2(cx, cy), cb->steer, cb->translate, level);

	// Applied one at a time at their own points, for the same reason the engines are: the
	// torque is what the thrusters are FOR, and applying a summed force at the centre of
	// mass would throw away the only part that matters.
	for (int i = 0; i < n; i++) {
		if (level[i] <= 0.0f)
			continue;
		const vec2 f = v2Scale(t[i].dir, t[i].force * level[i]);
		b2cBodyApplyForceLocal(cb->body, f.x, f.y, t[i].at.x, t[i].at.y, true);
	}
}

// 4.5. The two body forces — gravity and drag — for one fixed substep.
//
// Both act on the whole craft at once and both are applied at the CENTRE OF MASS, so
// neither produces torque. For gravity that is exact at this scale (the field varies by
// 3e-5 of itself over a 10 m rocket). For drag it is a stated simplification with no centre
// of pressure; see sim/aero.h.
//
// Applied per substep rather than once per frame because the craft moves 10-70 m in a
// substep during an ascent, and gravity at 1/r^2 is a different number at each end of that.
static void applyFields(CraftBody *cb)
{
	float x, y, a, vx, vy, w;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);

	const wvec2 wp = physFrameToWorld(&cb->frame, v2(x, y));
	const double r = wvLen(wp);

	// 5.3. Cleared before the early-out below, not after the gravity block, so a body that
	// somehow reports no mass hands sim/damage.h a zero field rather than the last one it
	// happened to see at a different altitude.
	cb->gvec = v2(0.0f, 0.0f);

	const float mass = cb->mass_now;
	if (mass <= 0.0f)
		return;

	// --- gravity ---------------------------------------------------------------------
	// Down is towards the planet's centre, which is NOT the frame's -y once the craft is
	// downrange or high. Computed from the real position vector every substep; that is the
	// whole difference between 4.3's uniform field and this one.
	cb->gee = (float)gravityAccel(cb->mu, r);
	if (r > 0.0) {
		const vec2 down = physFrameDirToLocal(&cb->frame,
		                                      wv(-wp.x / r, -wp.y / r));
		const float fg = mass * cb->gee;
		b2cBodyApplyForceToCentre(cb->body, down.x * fg, down.y * fg, false);
		cb->gvec = v2Scale(down, cb->gee);   // 5.3, the same field sim/damage.h subtracts
	}

	// --- drag ------------------------------------------------------------------------
	// The craft's velocity, rotated out of the physics frame into the craft's own frame,
	// because that is the frame the cached cross-section is expressed in.
	const float alt  = (float)(r - cb->terrain->radius);
	const float rho  = aeroDensity(cb->atmo, alt);
	const vec2  vloc = v2Rot(v2(vx, vy), -a);
	vec2 fd = aeroDrag(&cb->cross, vloc, rho);

	// EXPLICIT INTEGRATION GUARD. Drag is quadratic in speed, so at 1 km/s in dense air the
	// force can be large enough that `F/m * dt` exceeds the speed itself — an explicit step
	// then REVERSES the velocity and the next step reverses it back, harder, and the craft
	// oscillates itself to a NaN. The impulse is capped at exactly the momentum the craft
	// has, which is the physical limit (drag can bring a body to rest; it cannot push it
	// backwards). Clamping is a lie about the physics only in the regime where the explicit
	// integrator was already lying.
	const float fmag = v2Len(fd);
	if (fmag > 0.0f) {
		const float fmax = mass * v2Len(vloc) / CRAFTBODY_STEP;
		if (fmag > fmax)
			fd = v2Scale(fd, fmax / fmag);

		const vec2 fdf = v2Rot(fd, a);   // back into the physics frame
		b2cBodyApplyForceToCentre(cb->body, fdf.x, fdf.y, false);
	}
	cb->drag = v2Len(fd);
	cb->rho  = rho;

	// --- CHUTES/LEGS (P6) ------------------------------------------------------------
	// The arrival gear, inside the same pass that just paid for rho, alt and vloc because
	// both actuators eat exactly those numbers.
	//
	// THE CHUTE pulls opposite the velocity THROUGH ITS OWN MOUNT POINT, not through the
	// centre of mass: a canopy above the stack is what makes a suspended craft hang
	// nose-up instead of spinning under a central brake. Each canopy makes its own drag
	// from its own declared area; the phase scaling (drogue quarter, full) comes from the
	// one state machine on the body. The explicit-integration clamp below is the hull
	// drag's own guard applied to the COMBINED figure — a canopy opening at speed is
	// quadratic in v exactly like the hull is, and the NaN it could produce is identical.
	//
	// THE LEGS are one spring-damper foot per extended leg (LEG DEPLOY (P14): extended
	// means the animated fraction is non-zero, so a leg mid-fold still pushes), pushed
	// straight up the local
	// radial wherever a foot sits below the terrain — the same terrainRadiusAt sample at
	// the point's own bearing that craftBodyGroundClearance uses, taken per FOOT rather
	// than once for the lowest vertex. Applied at the foot, so a splayed gear rights the
	// craft instead of merely arresting it. wake is FALSE for both forces, like gravity
	// and hull drag above them: a craft asleep on its gear must stay asleep, and anything
	// arriving fast enough to need these forces was never asleep to begin with.
	vec2 chute_drag[CRAFT_PART_MAX];
	float chute_mag = 0.0f;
	for (int cIdx = 0; cIdx < cb->chutes; cIdx++) {
		const int   i = cb->chute[cIdx];
		const Part *p = &cb->craft->table->part[cb->craft->part[i].part];
		chute_drag[cIdx] = mechChuteDrag(&cb->chute_state, p->chute_area, vloc, rho);
		chute_mag += v2Len(chute_drag[cIdx]);
	}
	float chute_scale = 1.0f;
	if (chute_mag > 0.0f) {
		const float cmax = mass * v2Len(vloc) / CRAFTBODY_STEP;
		if (chute_mag > cmax)
			chute_scale = cmax / chute_mag;

		for (int cIdx = 0; cIdx < cb->chutes; cIdx++) {
			const vec2 f = v2Scale(chute_drag[cIdx], chute_scale);
			const vec2 o = cb->craft->part[cb->chute[cIdx]].offset;
			b2cBodyApplyForceLocal(cb->body, f.x, f.y, o.x, o.y, false);
		}
	}

	// LEG DEPLOY (P14). The gate is the ANIMATED fraction, not the switch: a leg that
	// is half-way through folding is still half-way out and still pushes. Only the
	// fully-packed pose skips this block, which keeps the parked-craft path cheap.
	if (cb->leg_frac > 0.0f) {
		for (int l = 0; l < cb->legs; l++) {
			// The contact point RIDES THE ANIMATION. `leg_foot` caches the FULLY
			// deployed foot, static for the life of the body; the live foot is the
			// hinge — the same point at frac 0 — slid back out along the part's own
			// axis by frac of the reach. The hinge is recovered here instead of a
			// third cached array because it is one subtract off numbers already in
			// hand, for the one leg that is actually touching ground.
			const CraftPart *cp = &cb->craft->part[cb->leg[l]];
			const vec2 axis  = v2Rot(v2(0.0f, -1.0f), cp->rot);
			const vec2 mount = v2Sub(cb->leg_foot[l],
			                         v2Scale(axis, MECH_LEG_REACH));
			const vec2 foot  = v2Add(mount,
			                         v2Scale(axis, MECH_LEG_REACH * cb->leg_frac));

			const vec2 rw = v2Rot(foot, a);   // origin -> foot, physics frame
			const wvec2 fp = physFrameToWorld(&cb->frame, v2Add(v2(x, y), rw));

			const double fr = wvLen(fp);
			if (!(fr > 0.0))
				continue;
			const double th = atan2(fp.y, fp.x);
			const float pen = (float)(terrainRadiusAt(cb->terrain, th) - fr);
			if (pen <= 0.0f)
				continue;

			// The foot's own velocity — body v plus omega x r — dotted against local up,
			// negated, is how fast the strut is being closed. The damper needs THAT, not
			// the craft's speed, or a spinning craft damps phantom motion.
			const vec2 vf = v2(vx - w * rw.y, vy + w * rw.x);
			const vec2 up = physFrameDirToLocal(&cb->frame,
			                                    wv(fp.x / fr, fp.y / fr));
			const float closing = -v2Dot(vf, up);
			const float fleg = mechLegGroundForce(pen, closing);
			if (fleg > 0.0f) {
				// `up` is a PHYSICS-frame direction; ApplyForceLocal wants the craft's
				// own frame and will rotate it back itself — the same round trip the
				// drag force above makes, run the other way.
				const vec2 fup = v2Rot(up, -a);
				b2cBodyApplyForceLocal(cb->body, fup.x * fleg, fup.y * fleg,
				                       foot.x, foot.y, false);
			}
		}
	}

	// The HUD number — and sim/heating.h's heat input, which reads craftBodyDrag — sees
	// the chute's drag folded in with the hull's. That is not bookkeeping convenience:
	// opening a canopy really does dump kinetic energy into the air as fast as the hull
	// does, and the safe-speed gate in mechanics.h exists precisely so deployment never
	// happens where that extra power would glow.
	cb->drag += chute_mag * chute_scale;
}

// 5.3. Did anything let go during the substep that just ran?
//
// `accel_frame` is the body's MEASURED linear acceleration in physics-frame coordinates —
// the velocity delta over the fixed step, and therefore inclusive of every contact impulse
// the solver applied, which is the whole reason it is measured rather than summed from the
// forces this file applied a few lines earlier.
//
// Both it and the gravity field are rotated into the craft's own frame before they are
// handed over, because sim/damage.h resolves thrust along the craft's +Y. On the pad the two
// frames differ by nothing; at 40 degrees of pitch, mixing them would put the entire thrust
// term on the wrong axis.
//
// Returns true if something broke, which stops the substep loop.
static bool checkBreaks(CraftBody *cb, vec2 accel_frame)
{
	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);

	const vec2 al = v2Rot(accel_frame, -a);
	const vec2 gl = v2Rot(cb->gvec, -a);

	// 5.5. The AXIAL thrust, not the magnitude: damage.h resolves the engine load along the
	// craft's +Y, and a gimballed engine puts only cos(deflection) of itself there.
	cb->breaks = damageFailedJoints(cb->craft, &cb->fuel, cb->group, al, gl, cb->thrust_axial,
	                                cb->broke, CRAFTBODY_BREAK_MAX);
	cb->break_total += cb->breaks;
	return cb->breaks > 0;
}

void craftBodyStep(CraftBody *cb, float dt)
{
	if (!cb->world || !cb->body)
		return;

	// 5.3. Cleared here so a caller polling once a frame cannot act on the same break twice —
	// the cut it makes in response would then be applied to a craft that had already been cut.
	cb->breaks = 0;

	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);

	// 1. Re-anchor first — every step below works in frame coordinates.
	if (fabsf(x) > CRAFTBODY_REANCHOR_X) {
		reanchor(cb);
		b2cBodyGetTransform(cb->body, &x, &y, &a);
	}

	// 2. C17, plus 4.4's suspension. Checked before the step, so the ground the craft is
	// about to move onto is already there. `craftBodyGroundClearance` reads the same x, so a
	// rebuild that failed shows up on the overlay as a clearance that runs away rather than
	// as silence.
	if (y > CRAFTBODY_GROUND_SUSPEND_Y) {
		if (cb->ground) {
			b2cBodyDestroy(cb->world, cb->ground);
			cb->ground = NULL;
		}
	} else if (!cb->ground || !groundWinCovers(&cb->win, x, winMargin(cb->radius))) {
		buildGround(cb, physFrameLongitudeAt(&cb->frame, x, cb->terrain->radius));
	}

	// Ambient density for Isp. Held on the struct so the HUD shows the number the engine
	// actually ran at rather than one recomputed a frame later at a different altitude.
	const float alt = (float)(wvLen(physFrameToWorld(&cb->frame, v2(x, y)))
	                          - cb->terrain->radius);
	cb->density = cb->atmo ? (float)atmosphereDensity(cb->atmo, (double)alt) : 0.0f;

	// CHUTES/LEGS (P6). One state-machine tick per frame with this frame's dt — not per
	// substep, because the 2.5 s drogue timer is about the AIR the canopy flies in and
	// not about how many solver iterations the frame could afford. A body on rails never
	// reaches this line, which is right: nothing moves up there for a canopy to act on,
	// and sim/rails.h's rule is that rails bodies hold their state until handed back.
	mechChuteUpdate(&cb->chute_state, dt);

	// LEG DEPLOY (P14). The gear fraction rides the SAME tick, for the same reasons:
	// it is a clock about the airframe rather than about solver iterations, and a rails
	// body holds its pose until handed back — a craft that folded its legs and warped
	// away must not finish folding invisibly. The ease constants live in mechanics.h;
	// this line is only the advance.
	cb->leg_frac = mechLegStep(cb->leg_frac, cb->legs_out, dt);

	// 3. Fixed timestep with a leftover accumulator. See craftbody.h.
	const float fuel_before = cb->fuel_left;
	cb->accum += dt;
	int steps = 0;
	while (cb->accum >= CRAFTBODY_STEP && steps < CRAFTBODY_MAX_SUBSTEPS) {
		// 5.3. The velocity the substep starts with. Read before the forces are applied, so
		// the difference at the other end is everything that happened inside the solver.
		float vx0, vy0, w0;
		b2cBodyGetVelocity(cb->body, &vx0, &vy0, &w0);

		burnAndPush(cb, cb->density);
		pushRcs(cb);
		applyFields(cb);
		b2cWorldStep(cb->world, CRAFTBODY_STEP, VEL_ITERS, POS_ITERS);
		cb->accum -= CRAFTBODY_STEP;
		steps++;

		float vx1, vy1, w1;
		b2cBodyGetVelocity(cb->body, &vx1, &vy1, &w1);
		const vec2 accel = v2((vx1 - vx0) / CRAFTBODY_STEP,
		                      (vy1 - vy0) / CRAFTBODY_STEP);
		if (checkBreaks(cb, accel))
			break;   // the craft is about to change shape; see craftbody.h
	}
	// Falling behind is recoverable; a growing debt is not. Anything still owed after the
	// substep cap is dropped, which trades a slow-motion moment for a stable frame rate.
	if (cb->accum > CRAFTBODY_STEP)
		cb->accum = CRAFTBODY_STEP;

	// 4. The craft is lighter now, and Box2D does not know until it is told. Skipped
	// entirely when nothing burned, which is every frame of a craft sitting on the pad.
	//
	// 5.1. One call, not a density per fixture: there is one fixture and it has no
	// density. sim/weld.c re-integrates the group and the answer is handed straight to
	// Box2D, which is float arithmetic over the part table rather than a walk of the
	// fixture list and a polygon re-integration inside the solver.
	if (cb->fuel_left != fuel_before)
		weldSetMass(cb);
}

void craftBodySetThrottle(CraftBody *cb, float t)
{
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	cb->throttle = t;
}

// 5.5. Clamped like the throttle, and for the same reason: the caller is an input handler,
// and a circle-pad reading that overshoots by a percent must not become a gimbal deflection
// past the range the part file states.
void craftBodySetSteer(CraftBody *cb, float s)
{
	if (s < -1.0f) s = -1.0f;
	if (s >  1.0f) s =  1.0f;
	cb->steer = s;
}

void craftBodySetTranslate(CraftBody *cb, float x, float y)
{
	cb->translate = v2(x, y);
}

void craftBodySetRcs(CraftBody *cb, bool on) { cb->rcs_on = on; }

// CHUTES/LEGS (P6). Deployment runs the mechanics.h gates against THIS body's live
// altitude and airspeed — the same numbers the HUD would show the player — and refuses
// rather than queues, so an ascent stage press can never arm a canopy it would shred.
// A body with no chute part has nothing to deploy and says so through the return value.
bool craftBodyDeployChute(CraftBody *cb)
{
	if (!cb || cb->chutes <= 0)
		return false;

	float vx, vy, w;
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	const float speed = sqrtf(vx * vx + vy * vy);
	return mechChuteTryDeploy(&cb->chute_state, craftBodyAltitude(cb), speed);
}

int  craftBodyChutes(const CraftBody *cb)     { return cb->chutes; }
int  craftBodyChutePhase(const CraftBody *cb) { return (int)cb->chute_state.phase; }
void craftBodySetLegs(CraftBody *cb, bool out){ cb->legs_out = out; }
bool craftBodyLegsOn(const CraftBody *cb)     { return cb->legs_out; }
// LEG DEPLOY (P14). The animated fraction the flight draw scales its geometry by.
float craftBodyLegFraction(const CraftBody *cb) { return cb->leg_frac; }

float craftBodySteer(const CraftBody *cb)        { return cb->steer; }
bool  craftBodyRcsOn(const CraftBody *cb)        { return cb->rcs_on; }
float craftBodyGimbal(const CraftBody *cb)       { return cb->gimbal_rad; }
int   craftBodyRcsOpen(const CraftBody *cb)      { return cb->rcs_open; }
int   craftBodyRcsBlocks(const CraftBody *cb)    { return cb->rcs_count; }

float craftBodyAngularRate(const CraftBody *cb)
{
	float vx, vy, w;
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	return w;
}

// 12.2. Angular velocity ONLY. Linear velocity is read back and written unchanged rather
// than zeroed with it: a rocket standing on the pad still has a real linear residual from
// the contact solver, and killing that too would be a second, unasked-for change hiding
// inside this one.
void craftBodyZeroSpin(CraftBody *cb)
{
	float vx, vy, w;
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	if (w != 0.0f)
		b2cBodySetVelocity(cb->body, vx, vy, 0.0f);
}

float craftBodyThrottle(const CraftBody *cb)     { return cb->throttle; }
float craftBodyThrust(const CraftBody *cb)       { return cb->thrust; }
float craftBodyDensity(const CraftBody *cb)      { return cb->density; }
float craftBodyDrag(const CraftBody *cb)         { return cb->drag; }
float craftBodyGee(const CraftBody *cb)          { return cb->gee; }
float craftBodyRho(const CraftBody *cb)          { return cb->rho; }
int   craftBodyReanchors(const CraftBody *cb)    { return cb->reanchors; }
int   craftBodyBreaks(const CraftBody *cb)       { return cb->breaks; }
int   craftBodyBreakTotal(const CraftBody *cb)   { return cb->break_total; }

int craftBodyBrokenJoint(const CraftBody *cb, int i)
{
	if (i < 0 || i >= cb->breaks)
		return -1;
	return cb->broke[i];
}

float craftBodyFuelFraction(const CraftBody *cb)
{
	return craftGroupFuelFraction(&cb->fuel, cb->craft, cb->group);
}

float craftBodyMassNow(const CraftBody *cb)
{
	return craftGroupMassNow(cb->craft, &cb->fuel, cb->group);
}

float craftBodyAltitude(const CraftBody *cb)
{
	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	return (float)(wvLen(physFrameToWorld(&cb->frame, v2(x, y))) - cb->terrain->radius);
}

float craftBodyVerticalSpeed(const CraftBody *cb)
{
	float vx, vy, w;
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	// The frame's +y IS up at the anchor, and the craft is never more than
	// CRAFTBODY_REANCHOR_X from it, so the frame's y velocity is the vertical speed to
	// within the 0.18 degrees that threshold allows.
	return vy;
}

wvec2 craftBodyOrigin(const CraftBody *cb)
{
	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	return physFrameToWorld(&cb->frame, v2(x, y));
}

float craftBodyDrawRot(const CraftBody *cb)
{
	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	return physFrameDrawRot(&cb->frame, a);
}

// -------------------------------------------------------------------------------
// 6.1. The rails hand-off. See craftbody.h and sim/rails.h.
// -------------------------------------------------------------------------------

bool craftBodyCommanded(const CraftBody *cb)
{
	// The DEMAND, not the result. `cb->thrust` and `cb->rcs_open` are what the last substep
	// actually produced, and a craft on rails has not had a substep — reading those would
	// leave it stuck on rails no matter what the player pressed, because the numbers cannot
	// change until it comes off. Reading the demand instead means the frame the throttle
	// leaves zero is the frame the body goes back into Box2D.
	if (cb->throttle > 0.0f && cb->fuel_left > 0.0f)
		return true;
	if (cb->rcs_on && (cb->steer != 0.0f || cb->translate.x != 0.0f || cb->translate.y != 0.0f))
		return true;
	return false;
}

void craftBodyComState(const CraftBody *cb, wvec2 *r, wvec2 *v)
{
	float x, y, a, vx, vy, w, cx, cy;
	b2cBodyGetTransform(cb->body, &x, &y, &a);
	b2cBodyGetVelocity(cb->body, &vx, &vy, &w);
	b2cBodyGetMassData(cb->body, NULL, &cx, &cy, NULL);

	// The centre of mass is where Box2D's linear velocity is measured, so it is the only
	// point whose position and velocity form a consistent pair. Handing the ORIGIN's
	// position with the CENTRE's velocity would put a spinning craft on an orbit whose
	// periapsis is wrong by the lever arm — small, but it would drift for the whole orbit
	// and it is free to get right.
	const vec2 c = v2Rot(v2(cx, cy), a);
	if (r)
		*r = physFrameToWorld(&cb->frame, v2(x + c.x, y + c.y));
	if (v)
		*v = physFrameDirToWorld(&cb->frame, v2(vx, vy));
}

wvec2 craftBodyOriginFromCom(const CraftBody *cb, wvec2 com, float draw_rot)
{
	float cx, cy;
	b2cBodyGetMassData(cb->body, NULL, &cx, &cy, NULL);

	// `draw_rot` maps craft-local directions into the planet frame — physFrameDrawRot is
	// defined by v2Rot(v2(0,1), rot) being the craft's up, and one rotation that takes the
	// local up to the world up takes every other local direction with it.
	const vec2 c = v2Rot(v2(cx, cy), draw_rot);
	return wvSub(com, wv((double)c.x, (double)c.y));
}

void craftBodySetState(CraftBody *cb, wvec2 com, wvec2 v, float draw_rot, float spin)
{
	// Replant the frame under wherever the craft has arrived. The orbit may have carried it
	// half way round the planet while it was on rails, and the old anchor's "up" would then
	// be pointing sideways — everything below is expressed in the NEW frame.
	const double th = atan2(com.y, com.x);
	physFrameSet(&cb->frame, th, terrainRadiusAt(cb->terrain, th));

	// physFrameDrawRot is rot = body + f->angle - PI/2, inverted.
	const float a = draw_rot - (float)cb->frame.angle + (float)(M_PI * 0.5);

	float cx, cy;
	b2cBodyGetMassData(cb->body, NULL, &cx, &cy, NULL);
	const vec2 c  = v2Rot(v2(cx, cy), a);
	const vec2 p  = physFrameToLocal(&cb->frame, com);
	const vec2 nv = physFrameDirToLocal(&cb->frame, v);

	b2cBodySetTransform(cb->body, p.x - c.x, p.y - c.y, a);
	b2cBodySetVelocity(cb->body, nv.x, nv.y, spin);

	// Same reasoning as reanchor(): a window built in the old frame is a wall of ground at
	// an angle. Coming off rails happens at the atmosphere top, far above
	// CRAFTBODY_GROUND_SUSPEND_Y, so there is normally no window to replace — the guard is
	// here so that a policy with a low atmo_top (which is exactly how 6.1 was measured)
	// does not leave one behind.
	if (cb->ground)
		buildGround(cb, th);
}

void craftBodySetPrimary(CraftBody *cb, const Terrain *t, const Atmosphere *atmo,
                         double mu, wvec2 com, wvec2 v, float draw_rot, float spin)
{
	// The borrowed world FIRST, and the state second. craftBodySetState replants the frame
	// on `cb->terrain` and rebuilds the ground window from it, so swapping afterwards would
	// leave the craft standing on the planet it just left — at the old planet's radius, in
	// the old planet's relief, with the new planet's coordinates. The order is the whole
	// correctness of this function.
	cb->terrain = t;
	cb->atmo    = atmo;
	cb->mu      = mu;

	craftBodySetState(cb, com, v, draw_rot, spin);
}

double craftBodyMu(const CraftBody *cb)
{
	return cb->mu;
}

bool craftBodyAwake(const CraftBody *cb)
{
	return cb->body ? b2cBodyAwake(cb->body) : false;
}

float craftBodyGroundClearance(const CraftBody *cb)
{
	float x, y, a;
	b2cBodyGetTransform(cb->body, &x, &y, &a);

	// The lowest point of the craft AS IT IS NOW — every hull vertex through the body's
	// current rotation, not the upright bounds. A rocket that has tipped over is lower than
	// its own bounding box says, and the tipped case is the one worth watching.
	float lowest = 0.0f;
	bool  any    = false;
	for (int i = 0; i < cb->craft->count; i++) {
		if (cb->craft->part[i].group != cb->group)
			continue;   // 5.1. This body's own hulls only.

		const Part *p = &cb->craft->table->part[cb->craft->part[i].part];
		for (int k = 0; k < p->hull_count; k++) {
			const vec2 w = v2Add(cb->craft->part[i].offset,
			                     v2Rot(p->hull[k], cb->craft->part[i].rot));
			const vec2 r = v2Rot(w, a);
			const float wy = y + r.y;
			if (!any || wy < lowest) {
				lowest = wy;
				any    = true;
			}
		}
	}
	if (!any)
		return 0.0f;

	// Ground level directly under that point, from the terrain rather than from the window,
	// so this stays honest even if the window is stale.
	const wvec2  p  = physFrameToWorld(&cb->frame, v2(x, lowest));
	const double th = atan2(p.y, p.x);
	const double gr = terrainRadiusAt(cb->terrain, th);
	return (float)(wvLen(p) - gr);
}

void craftBodyMass(const CraftBody *cb, float *mass, float *comX, float *comY,
                   float *inertia)
{
	b2cBodyGetMassData(cb->body, mass, comX, comY, inertia);
}
