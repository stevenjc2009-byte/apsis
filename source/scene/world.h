// APSIS — the Phase 3 scene: a planet you can look at. Phase 3.6.
//
// This is the first thing in the project that is not a benchmark. scene/spike.c is a
// synthetic worst frame with no game in it; this draws the real modules — the radial
// heightmap (3.1), the chunk cache (3.2), the angular LOD (3.3), the clipped atmosphere
// band (3.4) and the wrapped star tile (3.5) — through the camera built in 3.6.
//
// Everything it draws was tested on the host days before anything could see it. 3.6 is
// where `ATLAS_ATMO` and the star tile stop being asserted-but-never-looked-at.
//
// THE SPIKE IS NOT DELETED, AND MUST NOT BE. It is the Phase 1 GO/NO-GO measurement
// (HARDWARE-TESTS.md H1) and the only scene whose numbers the vault quotes. main.c
// picks between the two at boot: hold SELECT as APSIS starts for the spike, otherwise
// this. One scene is initialised per run — there is no mid-run teardown, because
// re-initialising the atlas and the shader while a frame is in flight is a class of bug
// worth not having.

#pragma once

#include <stdbool.h>

bool worldInit(void);

// Reads the circle pad and L/R and moves the camera. Outside the C3D frame, for the
// same reason spikeUpdate is: C3D_GetProcessingTime cannot see anything outside it, so
// keeping simulation out there is what makes "work" and "cmdlist" mean two things.
void worldUpdate(float dt);

void worldDraw(void);
void worldExit(void);

// 12.3. THE PAUSE MENU — Resume / Save / Quit to title, on START.
//
// START used to leave the scene outright, and leaving was the only thing that wrote the
// world to the card (worldExit). That is the whole reason this exists: a player who wanted
// to keep a flight had to end it, and a console switched off mid-mission lost the session.
//
// `worldPauseOpen` opens the menu; while it is open `worldUpdate` steps NOTHING — no
// physics, no camera, no warp clock — so the ~50 ms write it can perform costs no dropped
// frame. `worldWantsExit` is the QUIT row, raised as a REQUEST because the scene cannot
// tear itself down from inside its own update: main.c owns the loop and breaks on it,
// taking exactly the path START took before, worldExit's automatic save included.
//
// `worldPaused` is for main.c, so the console legend can say what the buttons mean while
// the menu is up.
void worldPauseOpen(void);
bool worldPaused(void);
bool worldWantsExit(void);

// For the bottom-screen readout. All of these change constantly and all of them are
// things a screenshot has to be able to prove.
double worldAltitudeM(void);
double worldMetresPerPixel(void);
int    worldTerrainVertices(void);
int    worldTerrainLevel(void);
unsigned worldChunksGeneratedThisFrame(void);

// The craft (4.3). On the readout because none of it can be judged by looking at the
// rocket: a mass that is out by a factor of two, a centre of mass in the wrong part, or a
// terrain window that is not there all draw an identical picture.
//
// The analytic pair comes from sim/craft.h and the body pair from Box2D's integration over
// the real polygons. They are shown SIDE BY SIDE deliberately — computed by two different
// methods from two different representations, so if they ever disagree then one of them is
// describing a different rocket.
int   worldCraftParts(void);
float worldCraftAnalyticMass(void);
float worldCraftBodyMass(void);
float worldCraftAnalyticCoMY(void);
float worldCraftBodyCoMY(void);
float worldCraftInertia(void);

// Metres from the craft's lowest hull point to the ground under it. Negative is sinking.
// This is the number that says the C17 contacts are holding the rocket up, and the reason
// the rocket is spawned in the air rather than resting on the pad.
float worldCraftClearance(void);

// C15. False once the solver has put a settled craft to sleep.
bool worldCraftAwake(void);

// The C17 window: how many terrain points the physics knows about at all, and how many
// times that window has been rebuilt. On the pad the first is a few dozen out of a planet
// two million metres around, and the second stays at 1.
int worldCraftGroundPoints(void);
int worldCraftGroundRebuilds(void);

// 7.4b — where the rocket on the pad came from, and how many stage presses it has left.
//
// `worldShipFromSave` is true when sdmc:/apsis/craft.txt parsed into a craft with at least one
// part, false when this scene fell back to its own built-in stack. It is on the readout
// because a load that silently failed and a load that worked look the same on the pad: the
// fallback craft is a plausible rocket, and a player whose save did not take would see one.
//
// `worldStagePresses` is the same number the editor's staging panel showed before launch
// (editorStagePresses): how many presses this craft's staging takes AS BUILT. Two decouplers
// with a link between them read 1 here and not 2, and that difference — with `parts` unchanged
// — is what says 7.3's flag survived the save and reached the flight model.
//
// It does NOT count down. The craft graph is what it is derived from and staging does not
// change the graph (sim/staging.h reassigns welded group ids and nothing else), so this is a
// property of the design, fixed at launch. `bodies` on the row below is what moves when a
// press lands — and a press that fires a linked pair moves it by two.
bool worldShipFromSave(void);
int  worldStagePresses(void);

// 5.2. How many rigid bodies the scene is stepping, and the welded group id of the one the
// player is flying. Before the first separation these read `1` and `0` for ever; firing a
// decoupler makes them `2` and `1`. Both are on the readout because a stage that silently
// failed to separate and a stage that separated but left the camera behind look identical
// on screen, and this pair tells them apart — the first would still say `1`, the second
// would say `2` with the group id unchanged.
int worldBodyCount(void);
int worldCraftGroup(void);

// 6.6 — which of those bodies is being flown, and how many times that has been changed. The
// index is 0-based; the HUD shows it 1-based as `N/M`, a position in the list rather than an
// array subscript. The tally is for the device measurement rather than the player: `N/M` says
// where a run ended up, and only a cumulative count says how it got there.
int worldActiveIndex(void);
int worldSwitches(void);

// 5.3. How many joins have failed under load since the craft was built, summed over every
// body. On the readout because a break and a decoupler produce the same thing on screen —
// one more body — and this is the only number that says which of the two happened. It stays
// at zero for a whole nominal ascent, so a rocket quietly shedding welds under thrust shows
// up here immediately rather than at the moment its pieces visibly drift apart.
int worldBreakTotal(void);

// 5.4. How many bodies the debris budget has deleted (C16) — the oldest evicted to make room
// for a new one, plus everything that left both the screen and the atmosphere on its own.
// Beside `bodies` on the readout because the pair is the whole cull: `bodies` stopping at the
// cap while this climbs is the budget working, and `bodies` stopping while this does NOT climb
// is staging silently refusing, which is what the cap did before 5.4 and looked identical.
int worldDespawns(void);

// 4.4 — the flight readout. Throttle 0..1 as the player set it; fuel 1.0 full to 0.0 dry;
// thrust in newtons and TWR as they came out of the LAST step, so a craft with dry tanks
// reads zero at full throttle. Density is the normalised ambient figure the Isp was
// interpolated at — the only way to see, without a second rocket, that thrust really is
// rising as the air thins. Altitude is above the reference radius, not above the terrain.
// Reanchors is on here because a re-anchor firing every frame is a runaway and one that
// never fires during a downrange ascent means the threshold is wrong.
float worldCraftThrottle(void);
float worldCraftFuel(void);
float worldCraftThrust(void);
float worldCraftDensity(void);
float worldCraftMassNow(void);
float worldCraftAltitude(void);
float worldCraftVSpeed(void);
float worldCraftTWR(void);
int   worldCraftReanchors(void);

// 4.5. Drag in newtons, the local gravitational acceleration in m/s^2, and the real
// ambient density in kg/m^3, all from the last substep. `worldCraftGee` is the one that
// proves the field is radial rather than uniform: it reads 9.81 on the pad and falls
// visibly by 100 km, which nothing else on the screen shows.
float worldCraftDrag(void);
float worldCraftGee(void);
float worldCraftRho(void);

// 5.5. Attitude. The command the player gave, the deflection the engines were ACTUALLY
// given (degrees — the unit data/parts.txt quotes), the nozzles that fired against the RCS
// blocks this group owns, the system's on/off state, and the resulting spin in degrees per
// second. The command-and-result pairing is the instrument: a full steer with a zero gimbal
// and no open nozzles is a craft with nothing to steer with, not a broken control.
float worldCraftSteer(void);
float worldCraftGimbalDeg(void);
int   worldCraftRcsOpen(void);
int   worldCraftRcsBlocks(void);
bool  worldCraftRcsOn(void);
float worldCraftSpinDeg(void);

// 6.1. Rails. `worldCraftOnRails` is whether the flown craft is being evaluated from a
// conic rather than stepped by Box2D; the two counters are how many times ANY body has
// crossed the boundary each way since the scene loaded.
//
// The counters are the instrument, not the flag. One capture on the way up and one release
// on the way down is a correct flight; a pair that climbs together frame after frame is the
// boundary chattering, which the hysteresis in sim/rails.h exists to prevent and which
// nothing else on the screen would show — a craft coasting on rails and a craft coasting in
// Box2D look identical.
//
// `worldSimTime` is seconds of SIMULATED flight, the clock rails are evaluated against. It
// is not wall time: a dropped frame does not advance it.
bool   worldCraftOnRails(void);
int    worldRailsCaptures(void);
int    worldRailsReleases(void);
double worldSimTime(void);

// 6.4. Time warp. `worldWarpLevel` is the index into sim/warp.h's ladder that the player has
// asked for and been granted; `worldWarpMax` is the highest the world will currently allow,
// rebuilt from live state every frame; `worldWarpRate` is the multiplier that index means.
//
// The pair level/max is the instrument. Warp is refused whenever any body is off rails or
// anything is being commanded, and it is capped when the craft's own conic dips into the
// atmosphere — all three of which look identical from outside as "SELECT did nothing".
int    worldWarpLevel(void);
int    worldWarpMax(void);
double worldWarpRate(void);

// 6.2. The trajectory line and what C9 did to it: points sampled, segments that became
// vertices, segments rejected. Points is 0 when there is no drawable conic at all, which
// is the state a craft sitting still on the pad is in.
//
// Emitted and culled are the instrument. A cull that quietly rejects nothing and a cull
// that is working draw exactly the same picture at map zoom, where everything is on
// screen anyway; the only way to see the difference is to zoom in and watch `cull` climb
// while the line stays correct. Nothing on screen can show that.
int worldTrajPoints(void);
int worldTrajEmitted(void);
int worldTrajCulled(void);

// 6.5. The manoeuvre node and the orbit it predicts.
//
// `worldNodeActive` says a node has been placed; `worldNodeOk` says the orbit resulting
// from it is drawable. They are NOT the same: a retrograde burn large enough to cancel the
// craft's velocity produces a legitimate node with a degenerate conic, and a readout that
// collapsed the two would report "no node" for a node the player just placed and is
// currently dragging.
//
// The delta-v is reported both as a magnitude and as its two components, because the
// components are the thing being steered and the magnitude is the thing being spent.
// Apoapsis and periapsis are radii from the primary's CENTRE, not altitudes — the caller
// subtracts the planet radius, which is the same convention worldAltitudeM already uses.
bool   worldNodeActive(void);
bool   worldNodeOk(void);
double worldNodeDeltaV(void);
double worldNodeDvPro(void);
double worldNodeDvNorm(void);
double worldNodeEta(void);       // seconds until the burn; negative once it is in the past
int    worldNodePoints(void);
int    worldNodeEmitted(void);
int    worldNodeCulled(void);
double worldNodeApoapsis(void);
double worldNodePeriapsis(void);

// 8.5. The mission log, reduced to what fits on a 40-column console.
//
// `worldMissionScore` is achievements earned across every body, out of
// BODIES_COUNT * MISSION_FLAG_COUNT = 32. `worldMissionFlags` writes the CURRENT primary's
// four-character record ("----" through "AOLD") and always NUL-terminates within `cap`.
//
// The current body and not a total, because every other number on that console is measured
// from the primary (see the row-27 comment in main.c) and a record that was not would be
// the one field on the screen answering a different question.
int  worldMissionScore(void);
int  worldMissionMax(void);     // the perfect score: bodies x flags
void worldMissionFlags(char *out, int cap);

// 6.3. How many craft bodies sit at each MapLod tier this frame — index with
// MAP_LOD_FULL, MAP_LOD_QUAD, MAP_LOD_DOT, MAP_LOD_NONE. This is the instrument for C2
// and C3: at launch zoom every body is FULL, and at map zoom the flown one is DOT while
// the debris is NONE. Nothing on screen can tell a working collapse apart from a
// two-pixel rocket that was drawn the expensive way.
int worldCraftLodCount(int tier);

// 6.3. What the map layer did with the celestial bodies: how many collapsed to a C13 dot,
// and how many SOI rings survived the ring cull. With one body in the system both read 0
// permanently — see the note on s_system in scene/world.c.
int worldMapBodyDots(void);
int worldMapRingsDrawn(void);

// 8.2. WHICH BODY THE FLIGHT FRAME IS ABOUT, and how many spheres of influence have been
// crossed since the scene loaded.
//
// The name is the whole readout for the hand-off: altitude, speed, apoapsis and periapsis
// are all measured from the primary, so every existing number on the HUD changes meaning
// when this string changes and none of them says so. A craft in a 100 km orbit reads the
// same at Earth and at the Moon.
//
// The two counters are the instrument for the transition itself. A hand-off is ONE frame in
// the middle of a coast that can be ten minutes long, and its whole purpose is that nothing
// visibly happens — position and velocity cross exactly (sim/soi.h), so a screenshot either
// side of it looks identical apart from the name. Without a counter there is no way to tell
// "the boundary was crossed cleanly" from "the boundary was never detected". They are also
// what 8.2f reads its measurement off.
//
// `worldSoiEnters` counts falling into a child's sphere (Earth -> Moon), `worldSoiExits`
// counts leaving the current primary's (Earth -> Sun). Never reset.
const char *worldPrimaryName(void);
int         worldSoiEnters(void);
int         worldSoiExits(void);

// 8.3. THE THIRD SIMULATION MODE, read out for the HUD. `worldCraftLanded` is whether the
// FLOWN craft is parked on a surface right now — not whether it is merely touching the
// ground, which it can be for a whole bouncing descent without ever satisfying the dwell
// (sim/landing.h). It is also the flag that unlocks full time warp while landed, so the HUD
// showing it is the only way to tell "parked, warp available" apart from "still settling".
//
// The two counters are the instrument for the transition, the same role the SOI counters
// above play for a hand-off: a touchdown is one frame in the middle of a descent and its
// visible signature is that the craft simply stops, which is indistinguishable from the
// craft having come to rest in Box2D with the landing test broken. `worldTouchdowns` counts
// parks, `worldLiftoffs` counts departures — including the involuntary ones, where a stage
// fires or a joint breaks under a parked craft and it has to earn its landing again. Both
// are across ALL bodies, not just the flown one, so parked debris is counted too. Never
// reset.
bool worldCraftLanded(void);
int  worldTouchdowns(void);
int  worldLiftoffs(void);

// 8.4. REENTRY HEATING, read out for the HUD. All of it is sim/heating.h's one first-order
// balance driven by 4.5's drag force; none of it is a second physics.
//
// The temperature is KELVIN ABOVE AMBIENT and not an absolute — heating.h says why: no
// per-body ambient table to carry, and a craft standing on the pad reads exactly 0 on every
// world. `worldCraftHeatPeak` never decays, and is the number worth looking at after an
// entry, because the live figure has already started falling by the time the player reads it.
// `worldCraftGlowing` is the latched "hot enough to see" flag at the SAME threshold
// gfx/heatdraw.c fades the glow in from, so the HUD and the screen cannot disagree.
//
// `worldBurnups` counts DESTRUCTIONS, not frames over the limit: a burn-up raises one event
// and world.c hands it to 5.3's break machinery, which then sheds one joint a frame until the
// craft is in pieces. `worldHeatVerts` is the cull made visible exactly as worldPlumeVerts is
// — 6 per glowing body that is on screen, 0 for everything merely warm or rejected.
float worldCraftHeatK(void);
float worldCraftHeatPeak(void);
bool  worldCraftGlowing(void);
int   worldBurnups(void);
int   worldHeatVerts(void);

// 6.1 PROBE, compiled in with `make APSIS_RAILS_PROBE=1` and out of the shipping build.
// The LAST transition measured at the seam: how far the craft moved and how much its
// velocity changed when it swapped simulations, the altitude it happened at, +1 for a
// capture / -1 for a release / 0 for none yet, and how many captures railsCapture declined
// (the radial degeneracy in sim/rails.h). See scene/world.c for why the measurement is
// taken here instead of sampled off the HUD.
#ifdef APSIS_RAILS_PROBE
float worldRailsProbeDPos(void);
float worldRailsProbeDVel(void);
float worldRailsProbeAlt(void);
int   worldRailsProbeDir(void);
int   worldRailsProbeRefused(void);
#endif

// 4.6. Plume vertices emitted last frame, and how many engines could have emitted them.
// Six per engine, or zero — C12's two culls are all-or-nothing per quad, so this pair is
// the whole proof that they run: no screenshot can tell a culled flame from an engine
// that is simply off.
int worldPlumeVerts(void);
int worldPlumeSources(void);

// The terminator's light level under the camera, 0..1 (3.7). On the readout because the
// band is 76 km of ground: at any zoom close enough to see the landscape, the whole
// screen is one shade and a screenshot alone cannot tell "dusk" from "the ramp is
// broken". The number can.
float worldSunLight(void);
