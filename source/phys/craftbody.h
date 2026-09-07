// APSIS — a Craft as a rigid body. Phase 4.3.
//
// This is the device-only half of the craft: sim/craft.h says what the rocket IS, and this
// says how it moves. It is the only module that holds a Box2D handle for a craft, and the
// only one that knows the physics runs in a local frame rather than in planet coordinates.
//
// ONE BODY, MANY FIXTURES. Every part of the craft becomes a polygon FIXTURE on a single
// b2Body, never a body of its own with a joint to its neighbour. That is the load-bearing
// decision of the whole project — Spaceflight Simulator's own rockets are rigid, a jointed
// 80-part stack on a 268 MHz core would spend the frame in the constraint solver, and the
// solver cost of one body is independent of how many parts are welded into it. Phase 5.1 is
// where this becomes general (a part group compiles to one body); at Phase 4.3 it is two
// parts, and the shape of the code is already the shape 5.1 needs.
//
// Box2D is handed a DENSITY per fixture, not a mass, so it computes the combined mass,
// centre of mass and rotational inertia from the real polygons. See sim/craft.h on why.
//
// WHAT IS A PLACEHOLDER HERE, AND WILL NOT BE
//
// **No staging, and one fuel pool.** 5.2.
//
// PHASE 4.4 ADDED: throttle, thrust, fuel burn, frame re-anchoring and ground-window
// suspension. See the block above craftBodyStep for the order those happen in and why.
//
// PHASE 4.5 ADDED: real gravity and atmospheric drag, both as body forces at the centre of
// mass. Box2D's own world gravity is now **(0, 0)** — 4.3's uniform `(0, -9.81)` is gone.
// Gravity points at the planet's centre rather than at the frame's -y, which are the same
// direction only directly over the anchor, and falls off as 1/r^2. `CRAFTBODY_G` survives
// as the SURFACE gravity that mu is derived from, not as the field itself.
//
// PHASE 5.1 ADDED: a CraftBody is now one GROUP of the craft, not the whole of it. Every
// loop that walks parts — fixtures, engines, fuel densities, the ground clearance — skips
// parts belonging to another group, so two CraftBodies over one Craft are two independent
// rigid objects that cannot push each other's engines or rewrite each other's tanks. At
// 5.1 there is exactly one group and every one of those filters is a no-op; they are here
// because 5.2's decoupler creates the second group, and a filter added at the same time as
// the thing that needs it is a filter nobody can prove was ever missing.
//
// PHASE 5.2 CLOSED THE LAST THREE WHOLE-CRAFT LOOPS that 5.1 left named here: `radius`,
// the spawn bounds and the C18 cross-section now come from `craftGroupRadius`,
// `craftGroupBounds` and `aeroGroupCrossSection`. With one group they read exactly what
// they did before; with two, a separated booster no longer claims its parent's silhouette
// (which would have been a terrain window sized for a rocket it is not part of, and
// enough frontal area to fall as though under a parachute).
//
// PHASE 5.2 ALSO ADDED: `craftBodyRebuild`, which recompiles a body's hull, weld cache,
// engine list and mass IN PLACE after the craft's groups have changed, and
// `craftBodySplit`, which builds a second body for a freed group continuing the first
// one's motion. See the comments on both.
//
// ONE BOX2D WORLD PER BODY, AND WHAT THAT COSTS. A CraftBody owns its own `b2cWorld`,
// its own PhysFrame and its own terrain window, so two bodies after a separation are two
// independent simulations. They therefore CANNOT COLLIDE WITH EACH OTHER — a spent booster
// falls through the stage it just released rather than clipping it. That is the price of
// 5.2 being a change to group ids rather than a rewrite of world ownership, and it is
// invisible in a stack separation, where the impulse pushes the two apart along the same
// axis anyway. If it ever needs fixing, the change is a shared world with per-body frames,
// and 5.3 (structural failure and collision damage) is where it would be felt first.

#pragma once

#include <stdbool.h>

#include "phys/b2c.h"
#include "sim/aero.h"
#include "sim/atmosphere.h"
#include "sim/craft.h"
#include "sim/electric.h"
#include "sim/frame.h"
#include "sim/fuel.h"
#include "sim/groundwin.h"
#include "sim/mechanics.h"
#include "sim/terrain.h"
#include "sim/vab.h"
#include "sim/weld.h"
#include "sim/wvec2.h"

// Surface gravity at the reference radius, m/s^2. Since 4.5 this is no longer the field —
// it is the one number the field is derived from, `mu = CRAFTBODY_G * R^2`. Keeping the
// same 9.81 the craft flew on at 4.3 and 4.4 is what makes every measurement taken then
// still valid at the pad. See sim/gravity.h.
#define CRAFTBODY_G 9.81f

// Box2D is stepped at a FIXED 1/60 s regardless of the frame's own dt, with the leftover
// carried in an accumulator. A variable timestep makes a rocket that behaves differently
// on a dropped frame, and the one thing a launch must be is repeatable. The cap on
// substeps stops a long hitch from turning into a spiral of physics work that causes the
// next hitch — the simulation falls behind instead, which is recoverable.
#define CRAFTBODY_STEP         (1.0f / 60.0f)
#define CRAFTBODY_MAX_SUBSTEPS 3

// 4.4. Downrange distance from the frame's anchor at which the frame is replanted under the
// craft. Chosen so it is comfortably outside the terrain window (which is tens of metres
// wide) and comfortably inside the range where a single-precision physics coordinate starts
// to lose millimetres — a float holds ~0.06 mm of resolution at 1 km and ~1 mm at 16 km. It
// is also the distance over which the frame's "up" and the planet's real up diverge by
// 1000/318550 radians, which is 0.18 degrees: small enough that the placeholder uniform
// gravity is still pointing very nearly the right way.
#define CRAFTBODY_REANCHOR_X 1000.0f

// 4.4. Above this height in the physics frame the terrain window is removed from the world
// entirely and stops being rebuilt. A rocket at 20 km cannot touch the ground, so keeping a
// static chain under it is a rebuild and a broadphase entry bought for nothing. 500 m is
// well above anything the craft can be at while still descending onto terrain within one
// frame at any speed the ascent reaches.
#define CRAFTBODY_GROUND_SUSPEND_Y 500.0f

// 5.3. How many broken joins one body will report from a single frame.
//
// ONE, and not "as many as failed". A crash overloads every join in the stack at once — see
// tests/test_damage.c, where a 30 m/s arrival is 4.8x to 9.8x over the limit on all three at
// the same instant — so an uncapped report would ask scene/world.c to compile three new hulls
// and spawn three bodies on the exact frame that can least afford it, which is the hitch
// PLAN.md refuses to ship. The WORST join goes, and the ones still overloaded fail again on
// the next step: the same rocket comes apart over a handful of frames instead of one, and it
// looks the same on screen — a stack shedding pieces from the bottom.
//
// It is a #define rather than a bare 1 because the array and the cap must agree, and because
// 5.4's debris budget is where this stops being the constraint.
#define CRAFTBODY_BREAK_MAX 1

typedef struct {
	b2cWorld *world;
	b2cBody  *body;      // the craft — one body, one per craft
	b2cBody  *ground;    // the C17 terrain window, a static chain; rebuilt, not moved

	PhysFrame         frame;
	const Terrain    *terrain;   // borrowed
	const Craft      *craft;     // borrowed
	const Atmosphere *atmo;      // borrowed, may be NULL — then Isp is always vacuum
	GroundWindow      win;

	int group;           // 5.1. Which welded group of `craft` this body is. See the header.

	// 5.1. The group's per-part hull integrals, built once at init. The mass, centre of
	// mass and inertia are recomputed from this every step the tanks drain, and doing it
	// from the raw hulls instead measured 280.4 us/step on an 80-part craft against the
	// solver's own 32.8. See sim/weld.h.
	WeldCache wcache;

	// The group's engines, found once. burnAndPush ran over every part of the craft looking
	// for them, once per substep — 80 parts to find one engine, four times a frame.
	int engine[CRAFT_PART_MAX];
	int engines;

	// 5.5. The group's RCS blocks, found in the same pass and for the same reason as the
	// engines above. A block that belongs to a stage this body has already dropped must not
	// still be steering it, which is the same rule the engine list follows.
	int rcs[CRAFT_PART_MAX];
	int rcs_count;

	// CHUTES/LEGS (P6). The group's arrival gear, found in that same walk — chute slots
	// with their summed FULL canopy area, leg slots with each foot's position in CRAFT
	// coordinates (the part's offset, plus its hull bottom minus MECH_LEG_REACH, rotated
	// by the part's own rot). The feet are cached like the engine list rather than walked
	// per substep, for the reason that list exists: applyFields has no business re-deriving
	// static geometry sixty times a second.
	//
	// ONE STATE MACHINE PER BODY (`chute_state`), not one per part: every chute on the
	// craft is commanded together, they all open into the same air, and per-part phases
	// would buy a distinction nothing downstream can see. `legs_out` is likewise one switch
	// for every leg on this body. A body built by craftBodySplit starts packed again — the
	// separated half has not earned a canopy it never asked for.
	int chute[CRAFT_PART_MAX];
	int chutes;
	float chute_area;    // m^2, summed over this body's chutes at FULL deployment
	MechChuteState chute_state;
	int   leg[CRAFT_PART_MAX];
	int   legs;
	vec2  leg_foot[CRAFT_PART_MAX];   // craft-local metres, one contact point per leg
	bool  legs_out;

	// LEG DEPLOY (P14). The animated twin of `legs_out`: this body's gear extension as
	// ONE continuous fraction 0..1, advanced every frame by mechLegStep toward whatever
	// `legs_out` commands. One fraction for the body rather than one per leg part for
	// the reason `legs_out` is one switch — every leg is commanded together, so
	// per-part fractions could never disagree unless a bug made them. Zero is packed,
	// which is also what memset hands a fresh or split body, matching the chute rule:
	// neither half of a separation inherits a canopy OR extended feet.
	float leg_frac;

	// Running totals, so a step does not re-add eighty numbers to learn what it already
	// knew. `mass_now` and `fuel_left` are decremented by exactly the propellant the burn
	// reported, which is the same arithmetic craftMassNow would redo from scratch;
	// `flow_max` is the full-throttle mass flow, which is fixed for a given set of engines
	// and linear in throttle. The three of them together were 3 of the 5 whole-craft loops
	// a substep used to run.
	float mass_now;      // kg, dry + propellant
	float fuel_left;     // kg of propellant
	float flow_max;      // kg/s at full throttle

	CraftFuel fuel;      // how full the tanks are; the state Craft deliberately does not hold

	// P20. The electrical bank, and it lives here for exactly the reason the fuel array does:
	// a body is authoritative for its own group's slots, so a separated stage carries its own
	// batteries away without a remapping table and without being handed a fresh full set.
	// `power_net` is what the last craftBodyPowerStep returned — positive watts charging,
	// negative draining — kept because the gauge wants it and re-deriving it would mean
	// running generation and draw a second time in the same frame.
	CraftPower power;
	float power_net;     // watts into (+) or out of (-) the batteries last step, for the HUD
	float exposure;      // 0..1 sunlight on the panels last step, for the HUD

	float throttle;      // 0..1, set by the player
	float thrust;        // newtons actually applied last step, for the HUD
	float density;       // normalised ambient density last step, for the HUD

	// 5.5. ATTITUDE CONTROL.
	//
	// `steer` is the rotation command, -1..+1, and it is POSITIVE COUNTER-CLOCKWISE —
	// the same sign as Box2D's angular velocity, as v2Cross and as sim/rcs.h's `rotate`.
	// One convention all the way from the stick to the solver, so nothing in between has
	// to remember to flip it. (The engines are the exception and they flip it exactly
	// once, in burnAndPush, with the arithmetic written out: a nozzle that swings one way
	// pushes the tail the other.)
	//
	// `translate` is the RCS translation demand in the craft's OWN axes, +y up its nose.
	// Only its direction is used; see sim/rcs.h on why a half-pushed stick still opens the
	// valve fully.
	//
	// `rcs_on` is the player's switch. An RCS block with the system off is dead weight,
	// which is exactly how it behaves in the game this is modelled on, and it is the only
	// way to hold an attitude without the thrusters fighting the player's next input.
	//
	// RCS IS UNFUELLED AT 5.5. There is no monopropellant tank and no consumption: the
	// thrusters fire as long as the switch is on. Adding a propellant would be a second
	// resource for craftGroupFuelBurn to split per group, and Phase 5 is about the
	// mechanics of the forces, not about the economy of them.
	float steer;
	vec2  translate;
	bool  rcs_on;

	// Read back for the HUD, and the only honest answer to "is the craft actually being
	// steered": `gimbal_rad` is the largest deflection any engine was ACTUALLY given last
	// substep — zero if nothing can gimbal, however hard the player pushes — and
	// `rcs_open` is how many nozzles fired.
	float gimbal_rad;
	int   rcs_open;

	// 5.5. The AXIAL component of the resultant thrust, newtons, in the craft's own frame.
	// This, and not `thrust`, is what sim/damage.h is handed: damage resolves the engine
	// load along the craft's +Y, and a gimballed engine puts only cos(deflection) of itself
	// there. At 5 degrees that is 0.4% and no join notices — but the number is right for
	// free here and wrong by an unbounded amount the first time a part mounts sideways.
	float thrust_axial;

	// 4.5. The real gravity field, and the C18 cross-section cache. `mu` is derived once at
	// init from CRAFTBODY_G and the terrain's reference radius (see sim/gravity.h); `cross`
	// is recomputed only when the craft's shape changes, which at Phase 4 is never.
	double       mu;
	CrossSection cross;
	float        gee;    // m/s^2 at the craft's radius last substep, for the HUD
	float        drag;   // newtons of drag APPLIED last substep, for the HUD
	// P18. Newtons of drag the AIR made last substep, before the explicit-integration
	// clamp took anything off it. The heat model reads this one; see craftBodyDragAero.
	float        drag_aero;
	float        rho;    // real ambient density, kg/m^3, last substep — not the normalised one

	// 5.3. Structural failure.
	//
	// `gvec` is the gravitational ACCELERATION actually used last substep, in physics-frame
	// coordinates. It is kept rather than re-derived from `gee` because the direction is the
	// half that matters — sim/damage.h subtracts this exact vector from the measured
	// acceleration, and a gravity that pointed at the frame's -y while the solver used the
	// planet's centre would read as a permanent sideways load on every join.
	//
	// `broke` holds the slots whose joins failed on the last step, WORST FIRST, and `breaks`
	// how many of them there are — scene/world.c reads the pair and does the cut, because the
	// cut is a change to the craft's group graph and this module owns only one group of it.
	// `break_total` never resets and is on the HUD: a rocket that is silently shedding joins
	// and one that is not are otherwise identical until the pieces drift apart.
	vec2 gvec;
	int  broke[CRAFTBODY_BREAK_MAX];
	int  breaks;
	int  break_total;

	// P17. IMPACT, the other half of what a contact means.
	//
	// `impact_dv` is the speed, in metres per second, that CONTACT took out of this body on
	// the worst substep of the last frame — the measured velocity delta with gravity and
	// thrust subtracted back off, which is the identical residual `checkBreaks` already hands
	// sim/damage.h as a force. It is computed there, from that same expression, so the number
	// that decides "was this a crash" and the number that decides "which join gave way"
	// cannot describe two different collisions.
	//
	// WHY THE WORST SUBSTEP AND NOT THE LAST: three substeps run per frame, and a craft that
	// hits a building stops on ONE of them. Keeping the last would report whatever happened
	// after the impact, which is a body at rest against a wall — an impact of nearly zero.
	//
	// Cleared at the START of craftBodyStep beside `breaks`, and for the same reason: a
	// caller polling once a frame must not act on the same crash twice.
	float impact_dv;

	// P17. The launch site, borrowed and nullable, and the static chain built from it. NULL
	// site means no building anywhere in this body's world, which is every body that is not
	// near the pad and every body orbiting anything else. `vab_body` is rebuilt exactly like
	// `ground` — destroyed and remade rather than moved — because a chain built in the old
	// frame is a wall in the wrong place after a re-anchor.
	const VabSite *vab;
	b2cBody       *vab_body;

	float radius;        // the craft's bounding radius, metres — the C17 rebuild margin
	float accum;         // fixed-step leftover, seconds
	int   rebuilds;      // how many times the terrain window has been rebuilt, for the HUD
	int   reanchors;     // how many times the frame has been replanted, for the HUD
} CraftBody;

// Build the world, the body and the first terrain window.
//
// The craft is placed at `pad_angle` with its LOWEST hull point `drop` metres above the
// ground — deliberately above rather than exactly on it, so that the rocket settling is
// observable. A craft that starts resting looks identical whether the contacts work or
// not; a craft that starts 0.5 m up and then stops falling has demonstrated them.
//
// Returns false, having built nothing, if any part's hull is one Box2D will not take, if
// `group` has no parts, or if `group` is NOT CONNECTED. The craft, the terrain and the
// atmosphere are BORROWED and must outlive the CraftBody. The atmosphere may be NULL, in
// which case every engine runs at its vacuum figure.
//
// The connectivity check is a refusal and not a warning: two islands sharing a group id
// compile to one body spanning the gap between them, and the result is a rocket flying in
// rigid formation with a booster it is not touching. That is far harder to diagnose from a
// screenshot than a craft that failed to build.
bool craftBodyInit(CraftBody *cb, const Craft *craft, const Terrain *t,
                   const Atmosphere *atmo, double pad_angle, float drop, int group);

void craftBodyExit(CraftBody *cb);

// 5.2. Recompile this body for whatever its group contains NOW — after sim/staging.h has
// moved parts out of it. The collision hull, the weld cache, the engine list, the running
// mass totals, the bounding radius, the drag cross-section and the terrain window are all
// rebuilt; the position, the angle, the motion, the frame and the tank levels survive.
//
// PLAN.md 5.2 is explicit that this must fit in one frame — *"a staging hitch is exactly the
// dip we are refusing to ship"* — which is why it is a recompile of one group rather than a
// teardown and re-init of the CraftBody: the Box2D world, the terrain window and the physics
// frame are all kept, and the work is one convex hull over the group's parts.
//
// VELOCITY IS NOT SIMPLY COPIED. Box2D's linear velocity is the velocity of the CENTRE OF
// MASS, and dropping a stage moves the centre of mass — so the new centre's velocity is
// derived from the old one and the body's spin. See comShift in the .c.
//
// Returns false if the group is now empty or disconnected, or if the recompiled hull is one
// Box2D refuses.
//
// ON FALSE, NOTHING CHANGED. The old body, its velocity and its hull are exactly as they were
// before the call — compileGroup builds the replacement to completion and only then swaps it
// in, so every one of its failure paths returns before cb->body is reassigned. This paragraph
// used to say the opposite ("the body has been DESTROYED and cb->body is NULL"), which was
// true of an earlier implementation and stopped being true when compileGroup was rewritten.
// P24 corrected the TEXT rather than the code, because the code is the half that is right: a
// refused rebuild is a separation that did not happen, not a craft that lost its hull.
//
// A caller written to the old promise would treat a refused rebuild as a dead craft and stop
// touching a body that is still flying. scene/world.c's three call sites all already do the
// right thing and say so in their own comments, but the header is what the next caller reads.
bool craftBodyRebuild(CraftBody *cb);

// 5.2. Build `dst` for `group`, continuing `src`'s motion — the separated half.
//
// `dst` gets its own Box2D world, a COPY of `src`'s physics frame and a copy of the fuel
// state, so the two halves are independent simulations from this instant on. See the note on
// one world per body at the top of this header for what that means for collision between
// them.
//
// MUST BE CALLED BEFORE craftBodyRebuild(src), and the order is not a style preference: the
// velocity handed to `dst` is read off `src`'s PRE-separation body, which is the last moment
// at which the two halves were one rigid object and therefore the only moment at which the
// question "how fast was this part of it moving" has one answer.
//
// Returns false, having built nothing, if the group is empty, disconnected, or produces a
// hull Box2D refuses.
bool craftBodySplit(CraftBody *dst, const CraftBody *src, int group);

// 5.2. Push two freshly separated halves apart: `impulse` newton-seconds along the craft's
// own +Y, applied to `above` and equal and opposite to `below`. `axis_rot` is the decoupler
// part's rotation within the craft, which is zero for everything in Phase 5.
//
// At each body's centre of mass, so it adds no spin — see the .c on why an invented line of
// action would be worse than none. The number comes from the decoupler's `separate` field in
// data/parts.txt (sim/part.h), so a designer changes how hard stages part by editing a data
// file, not this one.
void craftBodySeparate(CraftBody *above, CraftBody *below, float impulse, float axis_rot);

// Advance the simulation by the frame's dt.
//
// ORDER OF OPERATIONS, and every one of them matters:
//
//   1. Re-anchor the frame if the craft has gone far downrange (4.4). First, because
//      everything after it works in frame coordinates.
//   2. Rebuild or suspend the terrain window (C17), from the position the craft is at NOW,
//      so the ground it is about to move onto already exists.
//   3. Per fixed substep: take propellant out of the tanks, then push with whatever thrust
//      the propellant that was ACTUALLY there paid for. Burn before push, not after — a
//      rocket that thrusts on fuel it did not have is a rocket that reaches orbit in the
//      last tenth of a second of its burn.
//   4. Rewrite the fixture densities once, at the end, if any fuel was used. Once per frame
//      rather than once per substep because b2Body::ResetMassData re-integrates every
//      polygon, and a tank that is 0.03% emptier is not worth that three times.
// AND THEN THE MECHANISM CHANGED (P24, wave 7, 2026-09-06)
//
// Step 4 above is pre-5.1 history. There is no per-fixture density any more — 5.1 welded the
// whole group to ONE fixture, and that fixture is always built at density zero (see
// compileGroup) — and craftBodyStep calls weldSetMass, not b2cBodyResetMassData. weldSetMass
// re-integrates the group's hulls in sim/weld.c and hands Box2D the mass, centre of mass and
// inertia DIRECTLY through b2cBodySetMassData. b2cBodySetDensities and b2cBodyResetMassData
// were kept in b2c.h at the time this note was written, on the grounds that nothing in this
// file called either of them any more; both were DELETED on 2026-09-07 once a tree-wide sweep
// confirmed nothing anywhere else called them either, and b2cBodyFixtureCount went with them
// because b2cBodySetDensities had been its only caller. The "once per
// frame rather than once per substep" property step 4 describes is still exactly true, and for
// the same reason: what is being saved is weldCached's re-integration of the group's cached
// hull, not a re-integration inside Box2D that no longer runs.
//
// 5.3 ADDED, inside 3: the body's linear acceleration is MEASURED across each substep — the
// velocity Box2D ended with minus the one it started with, over the fixed step — and handed
// to sim/damage.h with the same substep's gravity and thrust. Measured and not predicted,
// because the whole point is to catch the accelerations the solver produces that nothing
// else knows about: a contact impulse appears in the velocity delta and appears nowhere in
// the forces this file applied.
//
// The substep loop STOPS at the first substep that breaks something. Stepping on with a
// craft whose group graph is about to change would simulate a rocket that no longer exists,
// and the leftover time is carried in the accumulator exactly as a dropped substep is.
void craftBodyStep(CraftBody *cb, float dt);

// 5.3. What broke on the last call to craftBodyStep. `craftBodyBreaks` is how many joins
// failed (0 on almost every frame, never more than CRAFTBODY_BREAK_MAX), and
// `craftBodyBrokenJoint` is the craft slot of the i'th of them, worst first.
//
// These are a REPORT, not an action: this module cannot cut the craft, because the cut
// changes group ids that other CraftBodies over the same Craft also read. scene/world.c
// does it, with the same stagingSplitAt + craftBodySplit + craftBodyRebuild sequence a
// decoupler takes — see sim/staging.h on why a break and a decoupler are the same operation.
//
// Both are cleared at the START of each craftBodyStep, so a caller that acts on them once
// per frame cannot act on the same break twice.
int craftBodyBreaks(const CraftBody *cb);
int craftBodyBrokenJoint(const CraftBody *cb, int i);

// 5.3. How many joins this body has shed since it was built. Monotonic, on the HUD.
int craftBodyBreakTotal(const CraftBody *cb);

// P17. The speed CONTACT took out of this body on the worst substep of the last frame, in
// metres per second. Zero on every frame of a flight that touches nothing.
//
// Hand it to sim/impact.h to find out whether that counts as a crash. It is deliberately a
// raw number here rather than a verdict: this module measures, sim/impact.h judges, and
// scene/world.c acts — the same three-way split 5.3 already runs (measure here, judge in
// sim/damage.h, cut in scene/world.c), for the same reason. A verdict computed here would
// bake a gameplay threshold into the physics layer, where the host suite cannot reach it.
//
// Cleared at the start of every craftBodyStep, so a caller polling once a frame cannot act
// on the same crash twice.
float craftBodyImpact(const CraftBody *cb);

// P17. Give this body a launch site to collide with, or NULL to take it away. BORROWED — the
// VabSite must outlive the CraftBody, exactly like the terrain and the atmosphere.
//
// The building is not built here: craftBodyStep puts it in the world when the craft comes
// within range of it and takes it out again when the craft leaves, which is precisely the
// C17 rule the terrain window already follows. A collider for a building 400 km away is a
// broadphase entry bought for nothing.
//
// A body created by craftBodySplit inherits the site from the body it came off, because a
// booster shed over the pad has to hit the same building the rocket would have.
void craftBodySetVab(CraftBody *cb, const VabSite *site);

// 0..1, clamped. The player's throttle.
void  craftBodySetThrottle(CraftBody *cb, float t);
float craftBodyThrottle(const CraftBody *cb);

// Propellant left, 1.0 full to 0.0 dry.
float craftBodyFuelFraction(const CraftBody *cb);

// P20. ELECTRICITY. The four names below are the whole of what the rest of the program needs
// to know about sim/electric.h — the scene layer never touches a CraftPower directly, for the
// same reason it never touches a CraftFuel directly.
//
// craftBodyPowerStep is called ONCE PER FRAME, not once per substep. Generation and draw are
// both constant across a frame's worth of substeps (nothing inside a substep changes how much
// sun a panel is in), so stepping it eight times would be eight times the work for the same
// answer plus eight chances to round a joule away. `exposure` is what electricSolarExposure
// returned; the caller owns it because the day/night light and the distance to the sun are
// scene knowledge, not body knowledge. Returns the net watts, and also stores it.
float craftBodyPowerStep(CraftBody *cb, float exposure, float dt);

// Charge left, 1.0 full to 0.0 flat — and 0.0 for a craft with no batteries at all, which is
// the honest reading rather than a divide by zero. `PowerNet` is the last step's net watts,
// positive charging. `IsPowered` is whether this body can still fly itself: always true with
// a crewed pod aboard, conditional on charge for a probe, false for a dropped booster.
float craftBodyChargeFraction(const CraftBody *cb);
float craftBodyPowerNet(const CraftBody *cb);
float craftBodySolarExposure(const CraftBody *cb);
bool  craftBodyIsPowered(const CraftBody *cb);

// 5.5. Attitude. `steer` is clamped to -1..+1 and is POSITIVE COUNTER-CLOCKWISE; the
// translation demand is in the craft's own axes and only its direction matters. Setting
// either is free — they are read at the next substep, not acted on here.
void craftBodySetSteer(CraftBody *cb, float s);
void craftBodySetTranslate(CraftBody *cb, float x, float y);
void craftBodySetRcs(CraftBody *cb, bool on);

// What was COMMANDED, and then what actually happened. The pair matters: a craft whose
// engines cannot gimbal and whose RCS is off reads a full steer command and a zero
// deflection with no nozzles open, which is the difference between "the stick is broken"
// and "this rocket has nothing to steer with".
float craftBodySteer(const CraftBody *cb);
bool  craftBodyRcsOn(const CraftBody *cb);
float craftBodyGimbal(const CraftBody *cb);     // radians, largest actual deflection
int   craftBodyRcsOpen(const CraftBody *cb);    // nozzles that fired on the last substep
int   craftBodyRcsBlocks(const CraftBody *cb);  // RCS parts in THIS group

// CHUTES/LEGS (P6). `craftBodyDeployChute` runs the sim/mechanics.h gates itself —
// altitude and airspeed of THIS body, right now — and returns whether a chute actually
// opened, because a refused command is worth reporting to whoever pressed the button. It
// is a no-op returning false on a body carrying no chute at all. The legs switch is free,
// like the RCS one: it is read at the next substep, and since LEG DEPLOY (P14) it is the
// TARGET the animated fraction below chases rather than a pose the renderer reads raw.
bool craftBodyDeployChute(CraftBody *cb);
int  craftBodyChutePhase(const CraftBody *cb);  // MechChutePhase, as an int for the HUD
void craftBodySetLegs(CraftBody *cb, bool out);
bool craftBodyLegsOn(const CraftBody *cb);

// LEG DEPLOY (P14). The body's current gear extension fraction, 0 packed to 1 deployed,
// mid-animation in between. This is what the flight draw scales the struts and pads by
// and nothing else may invent its own copy of the number.
float craftBodyLegFraction(const CraftBody *cb);

// P20. Advance the gear fraction and the canopy state machine WITHOUT stepping the solver,
// for a body the caller is not handing to Box2D this frame. craftBodyStep already does
// this internally; this is for the one caller that returns before reaching it — the parked
// (landed) branch in scene/world.c, where a craft on the pad would otherwise hold its gear
// packed no matter what the player pressed. Airspeed is taken as zero, which is what a
// parked craft's really is. See the note on the definition for the measurement.
void craftBodyStepGear(CraftBody *cb, float dt);

// Angular velocity, radians per second, positive counter-clockwise. Straight off the body:
// the number the player is trying to null when they steer.
float craftBodyAngularRate(const CraftBody *cb);

// 12.2. Kill the spin and leave the linear velocity alone. For ONE caller: a craft that is
// sitting on the ground with nothing commanded.
//
// WHY THIS EXISTS. A rocket resting on a terrain chain is a stack of contact constraints
// re-solved sixty times a second, and each solve leaves a residual — sim/landing.h opens
// with the linear half of exactly this problem. The angular half is worse, because nothing
// damps it: the pad imparts a fraction of a degree per second before the player has touched
// anything, and the moment the craft leaves the ground that spin is CONSERVED all the way
// to orbit. Measured on the default rocket: -0.4 deg/s standing still, +1.0 deg/s seven
// seconds after throttle-up, still +1.1 deg/s at 54 s, with no steer and no gimbal — about
// 60 degrees of tilt over a minute's ascent that the player never asked for.
//
// This is NOT angular damping. It applies only while the craft is on the ground and the
// player is commanding nothing, so it cannot touch a rotation anyone meant: once the
// throttle is open or the wheels are off the ground, the solver is on its own again.
void craftBodyZeroSpin(CraftBody *cb);

// Newtons applied on the last step, and the normalised ambient density it was computed at.
// Both are what HAPPENED, not what would happen — a craft with dry tanks reads zero thrust
// at full throttle, which is the honest answer and the one worth putting on a screen.
float craftBodyThrust(const CraftBody *cb);
float craftBodyDensity(const CraftBody *cb);

// 4.5. Newtons of drag, gravitational acceleration in m/s^2, and the REAL ambient density
// in kg/m^3, all as of the last substep. `craftBodyGee` on the overlay is what makes the
// 1/r^2 falloff observable — it must read 9.81 on the pad and visibly less at 100 km — and
// `craftBodyDrag` is what makes it obvious when the explicit-integration guard in
// applyFields is doing the clamping rather than the physics.
float craftBodyDrag(const CraftBody *cb);

// P18. The same substep's drag BEFORE that guard took anything off it — what the air did,
// rather than what the integrator would accept. Hull and canopies together, as with
// craftBodyDrag.
//
// sim/heating.c reads this one and the overlay reads the other, deliberately. Heat is the
// energy the atmosphere pulls out of the craft, and the clamp is a property of the fixed
// timestep rather than of the air; feeding it the clamped figure made a craft run COOLEST
// in the steepest, fastest reentry — the exact regime where the clamp bites hardest, and
// the only regime the heat model exists for.
//
// The two are equal whenever the guard is not clamping, which is almost always.
float craftBodyDragAero(const CraftBody *cb);
float craftBodyGee(const CraftBody *cb);
float craftBodyRho(const CraftBody *cb);

// The craft's mass NOW, kilograms — falls as the tanks drain.
float craftBodyMassNow(const CraftBody *cb);

// Height above the planet's REFERENCE radius, metres. Not above the terrain: that is
// craftBodyGroundClearance, and the two differ by the local relief.
float craftBodyAltitude(const CraftBody *cb);

// Speed along the frame's up, metres per second. Positive is climbing.
float craftBodyVerticalSpeed(const CraftBody *cb);

// How many times the frame has been replanted under the craft. On the overlay because a
// re-anchor that is firing every frame is a runaway, and one that never fires during a
// downrange ascent means the threshold is wrong — neither is visible any other way.
int craftBodyReanchors(const CraftBody *cb);

// The craft's origin in the PLANET frame, and the rotation gfx/partdraw.h wants — the two
// values worldDraw needs and nothing else. Deliberately not a "get the transform" that
// leaks the physics frame to a caller that would then have to know about it.
wvec2 craftBodyOrigin(const CraftBody *cb);
float craftBodyDrawRot(const CraftBody *cb);

// C15. False once the solver has put the craft to sleep, which is the observable proof that
// a landed craft costs nothing.
// -------------------------------------------------------------------------------
// 6.1. The rails hand-off — see sim/rails.h for what rails are and why.
// -------------------------------------------------------------------------------

// Is the player commanding a force right now — throttle over an unspent tank, or RCS
// switched on with a steer or translate demand behind it?
//
// The DEMAND rather than the measured thrust, and the difference matters: a craft on rails
// is not being stepped, so `craftBodyThrust` and `craftBodyRcsOpen` are frozen at the zero
// they had when it left the atmosphere and can never become non-zero again. sim/rails.h's
// `thrusting` argument is this.
bool craftBodyCommanded(const CraftBody *cb);

// The planet-frame position and velocity of the craft's CENTRE OF MASS. Either output may
// be NULL.
//
// NOT the same point as craftBodyOrigin. Box2D's linear velocity is the velocity of the
// centre of mass, so the centre is the only point on the body whose position and velocity
// are a consistent pair — and a consistent pair is exactly what a conic is fitted to. The
// two points differ by the centre-of-mass offset, a few metres on the Phase 5 craft, which
// is invisible on a single frame and is a real periapsis error once it has been integrated
// round an orbit.
void craftBodyComState(const CraftBody *cb, wvec2 *r, wvec2 *v);

// Recover the DRAW origin — what craftBodyOrigin would return — from a centre-of-mass
// position and a draw rotation. This is the inverse of the offset craftBodyComState added,
// and it is what scene/world.c feeds to gfx/partdraw while the craft is on rails and its
// Box2D body is not being stepped.
wvec2 craftBodyOriginFromCom(const CraftBody *cb, wvec2 com, float draw_rot);

// Put the body back into Box2D at a given state — coming OFF rails.
//
// `com` and `v` are the planet-frame position and velocity of the CENTRE OF MASS, matching
// what craftBodyComState handed out; `draw_rot` and `spin` are the attitude and angular
// rate railsEval carried across.
//
// The physics frame is REPLANTED under `com` first, because an orbit can move a craft a
// long way round the planet while it is on rails and the old anchor's "up" would be
// pointing sideways by the time it comes back. The terrain window is rebuilt only if one
// exists — normally it does not, because rails begin far above CRAFTBODY_GROUND_SUSPEND_Y.
void craftBodySetState(CraftBody *cb, wvec2 com, wvec2 v, float draw_rot, float spin);

// P24. Velocity and spin ONLY, in whatever frame the body already has — no replant, no
// ground window, no VAB chain.
//
// craftBodySetState is heavy BY DESIGN: it is for the moments a craft ARRIVES somewhere (off
// rails, across an SOI hand-off), where the anchor really is stale and the static geometry
// really does have to be rebuilt under it. The docking weld wanted none of that. It held
// position and rewrote velocity, once per body per frame, for as long as the magnets take to
// pull two craft together — and every one of those calls tore down and rebuilt both bodies'
// ground chain, and over the pad the VAB collider with it. Sixty rebuilds a second, per body,
// for seconds, to write two floats: precisely the per-frame rebuild that craftbody.c's
// reanchor counter calls a runaway. Frame maintenance during flight is craftBodyStep's job,
// and it already does it on a schedule of its own.
void craftBodySetMotion(CraftBody *cb, wvec2 v, float spin);

// -------------------------------------------------------------------------------
// 8.2. The SOI hand-off — moving a body from one world to another.
// -------------------------------------------------------------------------------

// Re-plant this body on a DIFFERENT celestial body, keeping its motion.
//
// `t` and `atmo` are the new world's terrain and atmosphere — borrowed, exactly as at
// init, and they must outlive the CraftBody. `atmo` may be NULL for an airless world, in
// which case every engine runs at its vacuum figure and there is no drag. `mu` is the new
// world's gravitational parameter. `com` and `v` are the centre of mass's position and
// velocity RELATIVE TO THE NEW WORLD'S CENTRE, which is the caller's job to work out —
// see sim/soi.h, where the frame change is one vector subtraction and is exact.
//
// WHAT SURVIVES: the craft, its group, its hull, its fuel, its throttle, its attitude and
// its rate. Nothing about the rocket changes; only what it is falling towards.
//
// WHY mu IS PASSED IN RATHER THAN DERIVED. `craftBodyInit` computes it as
// gravityMu(CRAFTBODY_G, t->radius) — a hard-coded 9.81 m/s^2 of surface gravity, which
// was correct while there was one world and is wrong the moment there are eight. The Moon
// pulls at 1.62 and Phobos at 0.0057, and a Terrain does not carry that number; only
// sim/bodies.h's table does. Deriving it here from a constant would land a craft on the
// Moon under Earth gravity, which is the exact bug this argument exists to prevent.
//
// The frame is replanted under `com` and the terrain window rebuilt if one exists, both
// for the reasons craftBodySetState gives — and both matter more here, since the ground
// being replaced belongs to a different planet.
void craftBodySetPrimary(CraftBody *cb, const Terrain *t, const Atmosphere *atmo,
                         double mu, wvec2 com, wvec2 v, float draw_rot, float spin);

// The gravitational parameter this body is currently falling towards, m^3 s^-2. On the
// HUD only as a way of proving the hand-off actually changed it.
double craftBodyMu(const CraftBody *cb);

bool craftBodyAwake(const CraftBody *cb);

// Height of the craft's LOWEST hull point above the terrain directly under it, metres.
// Negative means interpenetrating. This is the number that says whether the contacts are
// holding the rocket up or whether it is sinking, and it is on the debug overlay for
// exactly that reason.
float craftBodyGroundClearance(const CraftBody *cb);

// Box2D's own mass properties, so the overlay can show them next to sim/craft.h's analytic
// ones.
//
// THEY DO NOT MATCH EXACTLY, AND SHOULD NOT. Measured on the pad craft at 4.3: both report
// 4300 kg, but the centres of mass are 2.558 m (analytic) and 2.555 m (Box2D). The analytic
// one places each part's mass at its CENTRE; Box2D integrates over the real hull. The
// engine's hull is a trapezoid, 2.0 m wide at the base and 1.4 m at the top, so its
// centroid sits 0.0441 m BELOW its part centre — and 300 kg of 4300 moved down by 0.0441 m
// is 0.0031 m, which is the gap to the millimetre. Box2D's is the physically correct one.
// A gap that is NOT explained by a hull's shape means one of them is a different rocket.
void craftBodyMass(const CraftBody *cb, float *mass, float *comX, float *comY,
                   float *inertia);
