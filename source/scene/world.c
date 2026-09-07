#include "scene/world.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <3ds.h>
#include <citro3d.h>

#include "audio/audio.h"
#include "debug/metrics.h"
#include "gfx/atlas.h"
#include "gfx/heatdraw.h"
#include "gfx/mapdraw.h"
#include "gfx/partdraw.h"
#include "gfx/plumedraw.h"
#include "gfx/trajdraw.h"
#include "gfx/screen.h"
#include "gfx/text.h"
#include "gfx/vertex.h"
#include "gen/font_uv.h"
#include "parts_txt.h"
#include "phys/craftbody.h"
#include "scene/craftstore.h"
#include "scene/config.h"
#include "scene/worldstore.h"
#include "sim/atmosphere.h"
#include "sim/bodies.h"
#include "sim/camera.h"
#include "sim/celestial_rules.h"   // CELESTIAL RULES (P8): sun kill, gas crush
#include "scene/flighthud.h"
#include "sim/craft.h"
#include "sim/daynight.h"
#include "sim/electric.h"
#include "sim/eva.h"        // EVA (P23): the astronaut, as a longitude
#include "sim/debris.h"
#include "sim/docking.h"    // DOCKING (P7): capture maths, weld, link table
#include "sim/explosion.h"  // DESTRUCTION (P17): the fireball pool
#include "sim/sepfx.h"      // SEPARATION (P20): the decoupler puff pool
#include "sim/gravity.h"
#include "sim/heating.h"
#include "sim/impact.h"     // DESTRUCTION (P17): the speed gate — bump, break, destroy
#include "sim/landing.h"
#include "sim/mapview.h"
#include "sim/mission.h"
#include "sim/plume.h"
#include "sim/rails.h"
#include "sim/soi.h"
#include "sim/stagelist.h"     // 7.4b: STAGE_MAX, the bound on one press's chain of cuts
#include "sim/staging.h"
#include "sim/starfield.h"
#include "sim/terrain.h"
#include "sim/trajectory.h"
#include "sim/tutorial.h"
#include "sim/vab.h"        // VAB (P17): the assembly building, as an outline and as a solid
#include "sim/terrain_chunk.h"
#include "sim/terrain_view.h"
#include "sim/node.h"
#include "sim/viewport.h"
#include "sim/warp.h"
#include "sim/worldsave.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TWO_PI 6.28318530717958647693

// The same planet the host tests characterise — Earth at the 1:20 system scale, the
// atmosphere from tests/test_atmosphere.c. Using different numbers here would mean the
// thing on the screen is not the thing 244 assertions are about.
//
// 8.2 DEMOTED THESE FOUR TO EARTH'S NUMBERS. Until the craft could be handed to another
// body they were the world's numbers and every altitude in this file was computed from
// them. They are now what Earth's row in sim/bodies.h says, kept here because
// tests/test_bodies.c asserts the table against a second independent copy of each and
// because the 8.1 probe tables above quote them — but NOTHING at runtime reads them any
// more. The live equivalents are PRIMARY_R, PRIMARY_ATMO_H and WORLD_MU below, all of
// which follow the hand-off.
#define PLANET_R    318550.0
#define SEED        0x5f3759dfU
#define BASE_CHUNKS 16384

#define ATMO_H   50000.0
#define SCALE_H  10000.0

// 8.2. The CURRENT primary's reference radius and atmosphere depth, read straight off the
// structures adoptPrimary fills in rather than kept as a third copy that could disagree
// with them. A macro and not a function because these are in the altitude arithmetic of
// half the file and every one of them wants to read like the constant it replaced.
#define PRIMARY_R       (s_terrain.radius)
#define PRIMARY_ATMO_H  (s_atmo.height)

// 6.1. The hysteresis band either side of ATMO_H within which a craft keeps whatever state
// it is already in. 500 m is about 0.3 s of a coast at orbital-insertion speed and about
// 6 s of one at the top of a lofted ballistic arc, so a craft crossing the boundary spends
// several frames inside the band and cannot chatter across it. It is also a tenth of the
// scale height, i.e. small enough that the drag being switched off at the top of the band
// rather than the bottom is a difference of e^-0.05 — 5% of an already negligible force.
#define RAILS_MARGIN 500.0

// The zoom range. 0.05 m/px puts a 20 m rocket across the whole screen, which is what
// Phase 4 will need.
//
// 8.2d REPLACED THE FAR END WITH A DERIVED NUMBER. It was `MPP_FAR 12000.0`, the far
// viewpoint tests/test_terrain_view.c measures, where Earth's whole disc is on screen with
// room around it. That was the right ceiling while the planet was the only thing in the
// sky, and it is the exact reason 8.1's probe found `map_v` to be 0 in all 1,201 frames:
// 400 px at 12,000 m/px is 4.8 Mm across and the Moon is 19.2 Mm away, so every other body
// in the table was off the edge of the screen at EVERY zoom the camera allowed. A transfer
// the player cannot see is a transfer the player cannot plan.
//
// The ceiling is now `cameraFitRadius` of whatever the current primary's reach is —
// primaryOuterRadius below — so it follows the hand-off like everything else. At Earth that
// is the SOI, 46.2 Mm, which lands the Moon about 45 px from the centre of a 240 px screen;
// at the Sun it is Mars's apoapsis. The 0.1 margin is a tenth of the diameter of clear space
// round the edge, so the outermost thing is inside the screen rather than exactly on it.
#define MPP_NEAR       0.05
#define MPP_FIT_MARGIN 0.10
#define MPP_START      0.25    // the "landed" viewpoint from the 3.3 table

#define START_ALT 40.0

// Where the sun is, in the planet frame. The camera starts at angle 0, so 0 puts the
// launch site at local noon — fully lit, which is the only sensible state to open in.
//
// The sun does NOT move. PLAN.md 3.7 asks for the terminator, not a day/night cycle, and
// a day length is a number that belongs with time warp in Phase 6: picking one here would
// be inventing a constant that Phase 6 then has to argue with. `dayNightSetSunAngle` is
// already the whole of what turning it on takes.
#define SUN_ANGLE 0.0

// 512 rungs is 1024 vertices — well past the 600 the LOD has ever produced, so
// `truncated` staying zero means something rather than being arranged.
#define MAX_RUNGS 512

// Six vertices per part. Two parts is what Phase 4 is ("one part that flies" — a tank and
// an engine); the headroom is here so 4.3's real craft does not have to touch the buffer
// size, and so a truncation would mean something if it ever happened.
//
// P24, wave 6 — THIS WAS SIZED AGAINST MAX_PARTS = 16, A PHASE 4 CONSTANT NOBODY UPDATED.
// s_craft has held CRAFT_PART_MAX (160) parts per body since 5.x — LEG_DEPLOY_MAX_VERTS's
// own comment below already says as much — so any craft over 16 parts was silently
// truncating this span rather than failing loudly, exactly the failure mode LEG_DEPLOY and
// CHUTE were deliberately sized against CRAFT_PART_MAX to avoid. MAX_PARTS had no other
// reader anywhere in this file, so it is retired rather than left to mislead the next
// person who greps for it.
#define PART_MAX_VERTS (6 * CRAFT_PART_MAX)

// 4.6. One quad per ENGINE, and in the worst case every part is one — a cluster is a
// legitimate craft and sizing this to "the engines we have today" would make Phase 5's
// first eight-engine stage silently drop flames instead of failing loudly.
//
// P24, wave 6 — SAME STALE-CONSTANT BUG AS PART_MAX_VERTS ABOVE, fixed the same way: every
// engine is a part, so this term can never legitimately need more headroom than the part
// budget it sits beside, and it was undercounted by the same retired MAX_PARTS = 16.
#define PLUME_MAX_VERTS (6 * CRAFT_PART_MAX)

// PLASMA (P9). The reentry shock STACK: HEAT_PLASMA_QUADS translucent quads stepped back
// along -velocity from 8.4's glow anchor, six vertices each. Emitted only while a body is
// actually glowing AND configParticles() allows it — every ascent, every coast and every
// settings toggle spends none of this.
//
// P24, wave 7 — "THE WORST CASE IS ONE GLOWING BODY PER FRAME" WAS NOT TRUE, and this term
// was sized on it. Third instance of the stale-assumption bug the two comments above already
// record, and it hid in the prose rather than in a retired constant, which is why the wave-6
// sweep walked straight past it.
//
// The draw loop that spends this runs `for (b = 0; b < s_bodyCount; b++)` and calls
// plasmaDrawBuild once per body, each gated on that body's OWN glow — nothing anywhere
// restricts it to a single body. And multiple simultaneously-glowing bodies are not an
// exotic case, they are a designed one: heatInherit hands the new body the parent's heat
// state when 5.3's break machinery splits a craft, so a fiery breakup is precisely the event
// that produces several hot bodies at once. The frame the feature exists to dramatise is the
// frame the budget assumed could not happen.
//
// Now WORLD_BODY_MAX * HEAT_PLASMA_QUADS * 6 — sized against the hard cap the loop is bounded
// by, the same way PART_MAX_VERTS and PLUME_MAX_VERTS above were repaired, so it cannot drift
// again when body counts change. Costs 126 more vertices than the old figure.
//
// Never a memory-safety bug: plasmaDrawBuild bounds-checks against the caller's `max`, which
// world.c passes as (MAX_VERTS - s_used), the real remaining room. The cost of the undercount
// was SILENT STARVATION of whatever draws after it — and the flight HUD is last, so the fuel
// and electricity readout is what a player would have lost, during a breakup, for the frames
// it mattered most.
#define PLASMA_MAX_VERTS (WORLD_BODY_MAX * HEAT_PLASMA_QUADS * 6)

// HEAT (8.4). The glow anchor itself: one quad per glowing body, six vertices, emitted by
// heatDrawBuild immediately before the plasma stack above and from the same per-body loop.
//
// P24, wave 7 — THIS TERM DID NOT EXIST. Not undercounted; absent. The MAX_VERTS sum below
// carried no named term for the fireball at all, so up to WORLD_BODY_MAX * 6 vertices were
// spent every breakup frame that nothing in the budget had charged for — the same "drawers
// spending s_used with no term charging for them" shape that SEPFX/EVA/HUD were added for.
//
// The anonymous trailing `+ 6` in the MAX_VERTS sum is LEFT WHERE IT IS. It is undocumented,
// nothing in the file explains it, and it may well have been meant as exactly this quad for a
// single body — but "may well have been" is not evidence, and quietly removing six vertices
// on a guess is how a budget becomes wrong again. Six vertices is 120 bytes; over-counting
// them costs nothing that matters and keeps this change to what was actually proven.
#define HEAT_MAX_VERTS (WORLD_BODY_MAX * 6)

// STARFIELD (P9). The near depth layer: STAR_NEAR_COUNT point sprites drawn from the
// ATLAS_STAR cell, six vertices each. Unlike everything else in this sum there is no cull
// to hide behind — sim/starfield.c wraps each sprite toroidally INSIDE the screen, so all
// twelve are on screen by construction whenever the flight scene draws at all. That is
// 72 vertices of standing cost, which is why the count is a #define and not content: it
// cannot grow without reopening this term. Together with PLASMA_MAX_VERTS above it puts
// the two P9 features at 90 added vertices in the absolute worst frame, inside the 120
// they were allowed.
#define NEARSTAR_MAX_VERTS (STAR_NEAR_COUNT * 6)

// 6.2. The trajectory line. 128 points is 127 segments and 762 vertices — by a wide
// margin the largest single consumer in this buffer, and the reason C9 exists at all:
// the PICA200 has no line primitive, so every segment is a quad. The count is a
// compromise measured against the two failure modes at either end. Too few and a closed
// orbit is a visible polygon at map zoom; too many and the vertex cost dwarfs the rest
// of the scene for a line that is one pixel wide.
#define TRAJ_POINTS    128
#define TRAJ_MAX_VERTS (TRAJ_VERTS_PER_SEG * (TRAJ_POINTS - 1))

// 6.3. The map layer. Bounded by what CAN be drawn rather than by what currently is:
// SYSTEM_MAX_BODIES bodies, each contributing at most one proxy quad and one SOI ring of
// at most MAP_RING_MAX_SEG segments. 6240 vertices, about 125 KB of the linear heap the
// vertex buffer already lives in — sized for the solar system Phase 8.1 brings, so the
// budget does not have to be reopened when the bodies arrive.
#define MAP_MAX_VERTS (MAP_VERTS_PER_QUAD * SYSTEM_MAX_BODIES * (1 + MAP_RING_MAX_SEG))

// 6.5. The predicted orbit after a planned burn is a second conic of exactly the same
// shape as the first, sampled by the same code, so it costs the same again. Counted
// separately rather than doubling TRAJ_MAX_VERTS because the two are drawn by two calls
// with two styles, and a reader tracing the budget should be able to see both.
#define NODE_MAX_VERTS TRAJ_MAX_VERTS

// LAUNCHPAD (P3). The home pad and its service tower: ten flat quads, six vertices
// each, enumerated in the LAUNCHPAD block above worldDraw. Emitted only after ONE
// viewportAccepts test accepts the whole structure, so the common case — anywhere
// else on the planet — spends none of this. Counted separately from the terrain's
// 2 * MAX_RUNGS beside it because it is GPU_TRIANGLES submitted as its own span, not
// part of the ground's strip.
#define PAD_MAX_VERTS (10 * 6)

// VAB (P17). The assembly building, drawn by the SAME padQuad emitter as the pad from a
// SEPARATE cull test — it stands from s = -30 m to s = -74 m and rises to 44 m, which is
// entirely outside PAD_CULL_R_M's 22 m circle, so folding it into padEmit would either
// draw it when the pad is on screen and it is not, or (worse) cull it away while the
// player is flying into it. Nine quads: two masses, two roof lips, the big door, its
// frame, the vertical bay stripe and two ground-level buttresses.
#define VAB_MAX_VERTS (9 * 6)

// DESTRUCTION (P17). The fireball. Every live explosion is TWO ten-segment triangle fans —
// a ragged outer ball and a hotter core — drawn from the white atlas cell, because the
// atlas has no fire cell and inventing one would be a texture change per frame (C19). It
// was one quad until 2026-08-23, when the emulator run that was meant to photograph a
// crash photographed an orange RECTANGLE (scratchpad/p17k/t041); see boomEmit.
// EXPLOSION_MAX is 6, which is one per body slot less the two that cannot both be
// mid-blast, and the pool evicts oldest-first rather than refusing, so this term is a hard
// ceiling and not a hope: 6 x 2 x 14 x 3 = 504 vertices at the very worst.
#define BOOM_SEGS      14
#define BOOM_MAX_VERTS (EXPLOSION_MAX * 2 * BOOM_SEGS * 3)

// PARACHUTE CANOPY (P17). Steve's audit found the canopy was never drawn at all: a
// deployed chute looked exactly like a packed one. Each canopy is now four quads — two
// half-panels of fabric, and two rigging lines from the skirt down to the mount — six
// vertices each. Sized against CRAFT_PART_MAX for the same reason the legs are: chutes
// cannot outnumber parts, and the emitter culls per chute.
#define CHUTE_MAX_VERTS (4 * 6 * CRAFT_PART_MAX)

// LEG DEPLOY (P14). Two struts and two foot pads — four quads, six vertices each, 24
// per extended leg. Sized against CRAFT_PART_MAX, not MAX_PARTS, because s_craft
// already holds every flown body's parts in one CRAFT_PART_MAX array and legs cannot
// outnumber parts; the emitter below viewport-culls per leg, so this is the absolute
// ceiling and not the common frame. Emitted into the SAME span as the parts, which is
// why it needs its own term here rather than hiding inside PART_MAX_VERTS's budget.
#define LEG_DEPLOY_MAX_VERTS (24 * CRAFT_PART_MAX)

// 10.7. The tutorial's one line, in the 10.5 font: at most TUT_TEXT_MAX glyphs, six
// vertices each. A separate term rather than folded into the +6 because it is drawn from a
// DIFFERENT texture (gfx/text.h) and therefore in its own span — a reader working out why
// worldDraw ends with a second draw call should find the reason in the budget too.
#define TUT_TEXT_MAX      28
// TWICE, because the line is drawn twice — a shadow pass and then the text. See TUT_SHADOW_*
// below for why, and worldDraw for the two textDraw calls that spend this.
#define TUT_MAX_VERTS     (TUT_TEXT_MAX * 6 * 2)

// TRAJECTORY MARKERS (P8). The Ap/Pe/SOI labels ride the SAME font span as the
// tutorial line, so the span's budget has to name them: worst case is the ap and
// pe strings at their full glyph-buffer limit plus the one-glyph SOI hand-off
// letter, each drawn TWICE like the tutorial text — a shadow pass, then the fill.
//
// P24, wave 8 — WAS "15-glyph buffer limit", AND THE BUFFER HAS NOT BEEN 16 BYTES (15 usable
// characters) SINCE THE PASS gfx/trajdraw.h's own comment on `ap_label`/`pe_label` records:
// "24 bytes and not 16 ... nine digits of kilometres runs out just past Neptune's orbit at
// this scale". Both label fields are `char[24]` today, so the truncation-safe worst case
// textDraw can actually be handed is 23 usable characters each, not 15 — this term was sized
// against the OLD buffer and never repriced when TrajMarkerScreen's fields grew, exactly the
// stale-constant shape PART_MAX_VERTS and PLUME_MAX_VERTS were fixed for in wave 6.
//
// Never a memory-safety bug, the same way every other term in this sum is not: textDraw takes
// `MAX_VERTS - s_used` as its own max and self-limits (see worldDraw's marker-label loop). The
// cost was 16 fewer real characters per label than the budget assumed — 192 vertices of silent
// starvation for whatever draws later in the shared span, the flight HUD worst of all.
#define MARKER_LABEL_MAX_VERTS ((23 + 23 + 1) * 2 * 6)

// P24, wave 8 — THE RINGS THEMSELVES WERE NEVER IN THIS SUM, only their labels above. gfx/
// trajdraw.c's trajMarkerBuild draws up to three octagon rings — Ap, Pe and the SOI hand-off —
// straight into the SAME main span the trajectory line above occupies (ATLAS_WHITE-style quads
// through s_vbo via emitRing, NOT the font span MARKER_LABEL_MAX_VERTS prices), and all three
// CAN be live at once: an eccentric orbit has both an apoapsis and a periapsis, and a craft on
// that same orbit can simultaneously be approaching an SOI boundary. TRAJ_MARKER_SEGS (8)
// octagon segments at TRAJ_VERTS_PER_SEG (6) vertices each is TRAJ_MARKER_VERTS (48) per ring
// (gfx/trajdraw.h); three rings is 144 vertices this budget never charged for.
//
// Never a memory-safety bug: emitRing bounds-checks against the caller's `max - used` exactly
// like every other builder in this file — trajdraw.c's own wave-7 note on trajMarkerBuild even
// says a dropped ring is "unlikely today given the documented vertex budget", a budget that,
// until this line, did not actually contain this term. The cost of the omission is the same
// silent starvation every other missing term in this file has cost: whatever draws after the
// trajectory layer in s_used order got 144 fewer vertices of real headroom than the sum below
// claimed, and the flight HUD — already exactly HUD_MAX_VERTS tight, see below — is what pays
// for it first.
#define MARKER_RING_MAX_VERTS (3 * TRAJ_MARKER_VERTS)

// THE METRICS OVERLAY (P24, wave 7). TWO lines of debug readout — "FPS %5.2f  FRAME
// %5.2fMS" and "WORK %5.2fMS" — drawn from `char met[2][32]` in the SAME font span as the
// tutorial line above, shadow pass then fill, so twice each.
//
// THIS TERM DID NOT EXIST. The overlay borrowed the tutorial line's budget and quietly
// overspent it: TUT_MAX_VERTS is sized for 28 glyphs drawn twice (336 vertices), and the
// two metrics lines at their realistic lengths are about 26 and 13 glyphs, so ~468. No NaN
// and no garbage input needed — ordinary frame times overrun it. And this is not a rare
// combinatorial corner: it is what happens when you turn METRICS on in the pause menu.
//
// Sized on the BUFFER (31 usable glyphs each, snprintf's own limit) rather than on what
// the format strings realistically produce, because the format strings are `%5.2f` and a
// wide enough float widens them — a budget derived from "what a sane reading looks like"
// is exactly the assumption this file has been cleaning out all wave.
//
// ADDED TO THE SUM, NOT MAX'D AGAINST TUT_MAX_VERTS, and that is a deliberate choice worth
// recording because the tighter option is genuinely available: worldDraw forces `tut` to
// NULL whenever configMetrics() is on, so the tutorial line and this overlay provably
// cannot both draw in one frame, and a max() would save 336 vertices.
//
// Rejected anyway. That mutual exclusion is one line in one function that nothing enforces
// and no test covers — the moment someone makes the tutorial visible with metrics on, a
// max() budget is silently wrong and the failure is a truncated flight HUD, drawn last, on
// the frames a player most needs it. This whole wave has been repairs to budgets derived
// from a true-at-the-time sentence rather than from the bound the code actually has. The
// bound this code actually has is "both spans can spend", so the budget says both. The
// price is ~740 vertices, about 15 KB — real, and cheaper than the class of bug it buys
// out of.
#define MET_TEXT_MAX      31
#define MET_MAX_VERTS     (MET_TEXT_MAX * 6 * 2 * 2)

// Top-left of the top screen, at 1x. LEFT because that is the half the rocket is not in
// at launch — it lifts off from the middle of the screen and the camera keeps it there —
// and TOP because the bottom of the top screen is where the terrain is. Scale 1 puts 24
// glyphs into 144 px, comfortably inside 400.
#define TUT_TEXT_X        8.0f
#define TUT_TEXT_Y        10.0f
#define TUT_TEXT_SCALE    1

// A ONE-PIXEL DARK SHADOW, down and right, drawn under the line.
//
// MEASURED, and this is why it exists: the first pass drew STAR (#E8F0FF) straight onto the
// daytime sky and the screenshot showed it barely legible — the sky at ground level is a
// mid blue and a near-white 5x7 glyph on it has almost no edge (scratchpad/shots10,
// crop_t018_none.png). There is no depth buffer here, so the shadow is simply submitted
// first and the text over it; both live in the same span and the same bind, so it costs one
// extra glyph's worth of vertices and no extra draw call.
//
// Offset ONE pixel, not two: the glyph cell is 6x8 and a two-pixel shadow closes the gaps
// inside E, R and 8 at this size, which turns a legibility fix into a legibility problem.
#define TUT_SHADOW_DX     1.0f
#define TUT_SHADOW_DY     1.0f

// 1.0.1. A SOLID BACKING PANEL UNDER THE LINE, because the shadow above was not enough.
//
// He read it on a real console — "some text is slightly unreadable when launching the
// rocket in the top left" — and the measurement agrees. Sampled off a NATIVE-resolution
// frame, which is the only scale at which this is visible at all: the daytime sky at
// launch altitude is (88, 136, 205), and the STAR line as it actually RESOLVES — 1 px
// strokes in a 6x8 cell, blended with the sky on either side of them — is
// (159, 177, 203). That is a contrast ratio of **1.65:1**, against 4.5:1 for readable
// body text and 3:1 even for large text. The 1 px shadow measures 2.03:1 against the
// same sky, so it was not carrying it either.
//
// Note what the measurement RULES OUT. Pure STAR (#E8F0FF) on that sky is only 3.0:1
// BEFORE any blending, so no amount of outlining, thickening or scaling up in STAR can
// reach 4.5:1 — the background has to go. VOID behind STAR is about 18:1, and unlike a
// colour-only fix it is independent of altitude, terrain and time of day.
//
// It costs SIX VERTICES and one draw call, and NO extra texture bind: it is drawn from
// the atlas's flat-white cell while the atlas is still bound, after the parts layer and
// before textBind. The alternative was an 8-way dark outline, which would have cost eight
// extra passes over every glyph — the wrong trade on hardware already running at 19.2 ms.
#define TUT_PANEL_PAD_X   3.0f
#define TUT_PANEL_PAD_Y   2.0f
#define TUT_PANEL_ALPHA   0.85f
#define TUT_PANEL_VERTS   6

// 14.x. The metrics overlay's line pitch, from TUT_TEXT_Y to its second line.
// One glyph cell is 8 px tall at scale 1; 12 px leaves four clear between the
// lines, the same rhythm two console rows of text read at.
#define MET_LINE_STEP     12.0f

// 12.3. THE PAUSE MENU — the fix for "there is no way to save without leaving".
//
// It is on START, and START used to quit outright (main.c). That is not a control being
// taken away: every other button in the flight scene is bound — A stages, B steps warp
// down, X is the translate modifier, Y toggles RCS, L and R zoom, L+R switches craft,
// SELECT steps warp up, the D-pad is throttle and steering, and the touch panel is the
// node's. There was nothing left to bind a save to, which is exactly what worldExit's
// comment said. A menu on the key that already means "I am done here" costs no gameplay
// binding at all, and QUIT still does what START did.
//
// Five lines at most — the title, three rows and the hint — each drawn twice, shadow then
// text, for the same reason the tutorial line is (see TUT_SHADOW_DX). The tutorial line is
// suppressed while the menu is up, so in practice these two budgets are never both spent;
// the term is here anyway because a vertex budget that relies on two features never
// coinciding is one refactor away from being wrong.
#define PAUSE_TEXT_MAX    28
// Title + one row per PAUSE_COUNT entry + the settings line while it is open +
// the hint. One entry per possible PauseLine — a count below that is a stack
// write past the array the first time the menu gains a row.
#define PAUSE_LINES       8
#define PAUSE_MAX_VERTS   (PAUSE_TEXT_MAX * 6 * 2 * PAUSE_LINES)

// Five rows now: the metrics toggle joined the two settings rows. TOP moved up
// from 104 so the fifth row ends where the fourth used to — its glyph ink
// stops just above the hint at PAUSE_HINT_Y, and the open settings line still
// lands at TOP + STEP*5 = 208, exactly where it sat with four rows. The step
// itself is untouched, so the rows read exactly as densely as they always did.
#define PAUSE_COUNT       5
#define PAUSE_TITLE_Y     52.0f
#define PAUSE_TITLE_SCALE 2
#define PAUSE_TOP_Y       78.0f
#define PAUSE_STEP_Y      26.0f
#define PAUSE_SCALE       2
#define PAUSE_HINT_Y      198.0f
#define PAUSE_HINT_SCALE  1

// How long the SAVE confirmation stays on screen. 90 frames is 1.5 s at 59.83 Hz — long
// enough to read after the ~50 ms write has already hitched the frame, short enough that
// it is gone before the player has finished resuming.
#define PAUSE_SAVED_FRAMES 90

// P24, wave 6 — THREE DRAWERS WERE SPENDING s_used WITH NO TERM CHARGING FOR THEM. push()
// bounds-checks every vertex it writes, so none of the three was ever a crash or a
// corruption; the failure was silent truncation, and because the budget below was ALSO
// undercounted (PART_MAX_VERTS/PLUME_MAX_VERTS above, until this same pass), the margin
// that was quietly absorbing all four gaps had already been spent. The three new terms
// below close that.
#define SEPFX_MAX_VERTS (SEPFX_MAX * SEPFX_PUFFS * 6)

// EVA (P23). s_eva is a single static Eva, not an array — one astronaut can be outside at
// a time — and evaEmit draws exactly thirteen quads through evaPushQuad for that one
// figure: four limb bars (legs, arms) and nine body/helmet panels. Count the evaBar/evaQuad
// calls in evaEmit again if this ever needs re-deriving; there is no smaller named constant
// to hang it on because the figure is fixed geometry, not a pool.
#define EVA_MAX_VERTS (13 * 6)

// FLIGHT HUD (P20), bottom screen — scene/flighthud.c. See the note at the bottom-screen
// block in worldDraw for why this term matters more than its size suggests: the HUD is
// drawn LAST and shares s_used with the whole top screen, so it is the FIRST thing
// starved once the budget runs out, and what a player loses is the fuel/electricity
// readout steve asked for, not a crash.
//
// flightHudPanels is thirteen fixed uiDrawRect/uiDrawOutline calls — two standalone
// panels, three pushBar gauges (trough + fill + a four-bar outline each, 6+6+24 = 36
// vertices apiece), the bus-dark warning wash and the footer strip — none of it
// conditional on game state: 6+6 + 3*36 + 6 + 6 = 132 vertices.
#define HUD_PANEL_MAX_VERTS 132

// flightHudText is font-texture glyphs, six vertices each, the same basis TUT_MAX_VERTS
// and MARKER_LABEL_MAX_VERTS above use. What bounds each line is not "what a sane reading
// looks like" but the actual buffer the string is built in — the same rule
// MARKER_LABEL_MAX_VERTS follows for the Ap/Pe labels:
//
//   7 * 6    the primary's name — const char*, not through a buffer, bounded by the
//            longest entry in sim/bodies.c ("Mercury" / "Jupiter")
//   4+5+8    "FUEL" / "POWER" / "THROTTLE" — literal labels
//   9 * 47 * 6   FUEL/POWER/THROTTLE readouts plus ALT, SPD, V/S, TWR, MASS, SKIN — nine
//            lines, every one of them snprintf'd into flighthud.c's `char buf[48]`, so 47
//            usable characters is what actually bounds them, not the two or three digits
//            a real flight produces
//   47 * 6   the header's WARP/PARTS line — the two are mutually exclusive, both via buf
//   47 * 6   the footer's state line — EVA/BUS DARK/DOCKING literals or the SUN reading,
//            mutually exclusive, and the buf-built SUN line dominates the others
//   3 * 6    "RCS" — literal, additive with the footer line
//   9 * 6    "GEAR DOWN" — literal, additive, the longest of the three gear labels
#define HUD_TEXT_MAX_VERTS (6 * (7 + 4 + 5 + 8 + 9 * 47 + 47 + 47 + 3 + 9))
#define HUD_MAX_VERTS       (HUD_PANEL_MAX_VERTS + HUD_TEXT_MAX_VERTS)

#define MAX_VERTS (2 * MAX_RUNGS + STAR_MAX_VERTS + NEARSTAR_MAX_VERTS \
                   + PART_MAX_VERTS + PLUME_MAX_VERTS + PLASMA_MAX_VERTS \
                   + HEAT_MAX_VERTS \
                   + LEG_DEPLOY_MAX_VERTS + CHUTE_MAX_VERTS \
                   + TRAJ_MAX_VERTS + NODE_MAX_VERTS + MAP_MAX_VERTS \
                   + PAD_MAX_VERTS + VAB_MAX_VERTS + BOOM_MAX_VERTS \
                   + TUT_MAX_VERTS + MET_MAX_VERTS + MARKER_LABEL_MAX_VERTS \
                   + MARKER_RING_MAX_VERTS \
                   + TUT_PANEL_VERTS + PAUSE_MAX_VERTS \
                   + SEPFX_MAX_VERTS + EVA_MAX_VERTS + HUD_MAX_VERTS + 6)

// P24, wave 8 — re-derives MARKER_RING_MAX_VERTS from trajdraw.h's own two constants rather
// than trusting the `3 * TRAJ_MARKER_VERTS` literal above to stay in step with them: a future
// change to TRAJ_MARKER_SEGS (say, a rounder ring) or to how many markers trajMarkerBuild can
// draw at once would silently reopen exactly the gap this wave closed, and the whole point of
// putting a number in a comment is that the compiler, not the next reader, catches that.
_Static_assert(MARKER_RING_MAX_VERTS == 3 * TRAJ_MARKER_SEGS * TRAJ_VERTS_PER_SEG,
              "MARKER_RING_MAX_VERTS must price exactly three marker rings (Ap, Pe, SOI) at "
              "TRAJ_MARKER_SEGS * TRAJ_VERTS_PER_SEG vertices each -- re-derive from "
              "trajMarkerBuild's actual ring count and gfx/trajdraw.h's TRAJ_MARKER_SEGS / "
              "TRAJ_VERTS_PER_SEG if this fires");

// P24, wave 8 — re-derives the 23-usable-character bound in MARKER_LABEL_MAX_VERTS from
// TrajMarkerScreen's own field sizes (sizeof(...) - 1 for the NUL) rather than trusting the
// "23" literal to stay in step with gfx/trajdraw.h: this exact drift (a label buffer widened
// for range, the vertex budget never told) is the bug this wave fixed, and a bare literal
// would just let the next widening reopen it unnoticed.
_Static_assert(sizeof(((TrajMarkerScreen *)0)->ap_label) - 1 == 23,
              "MARKER_LABEL_MAX_VERTS assumes ap_label holds 23 usable characters -- if "
              "TrajMarkerScreen.ap_label's size changed, re-derive MARKER_LABEL_MAX_VERTS "
              "from its new sizeof()");
_Static_assert(sizeof(((TrajMarkerScreen *)0)->pe_label) - 1 == 23,
              "MARKER_LABEL_MAX_VERTS assumes pe_label holds 23 usable characters -- if "
              "TrajMarkerScreen.pe_label's size changed, re-derive MARKER_LABEL_MAX_VERTS "
              "from its new sizeof()");

#define CIRCLE_FULL 150.0   // circle pad reading at full deflection, approximately

// How far above the ground the eye is held when the stick is pushed down. 5 m at the
// closest zoom (0.05 m/px, a 12 m tall screen) puts the surface 100 px below the screen
// centre — low in frame, still in frame. A smaller clearance buries the horizon; a much
// larger one makes "down" stop working long before the ground looks close.
#define CAM_GROUND_CLEARANCE 5.0

// The camera's terrain-following floor (sim/camera.h CameraFloorFn). This is the whole
// of the fix for "panning down puts the eye inside a mountain": the old limit was a flat
// PLANET_R + 5, and terrain peaks stand kilometres above the reference radius.
static double groundRadiusAt(const void *ctx, double angle)
{
	return terrainRadiusAt((const Terrain *)ctx, angle);
}

static int             s_locProjection;

static Vertex *s_vbo;
static unsigned s_used;

static Terrain       s_terrain;
static TerrainCache *s_cache;
static Atmosphere    s_atmo;
static Camera        s_cam;

static TerrainStripPoint *s_strip;
static TerrainStripInfo   s_info;

static DayNight s_day;

// The light level at each rung of the strip, filled in the same pass that finds the
// lowest ground radius (which is where the sqrt the terminator needs is already paid
// for) and read back two layers later when the ground is pushed. 512 floats is 2 KB —
// small enough for .bss, unlike the cache and the strip next to it.
static float s_light[MAX_RUNGS];

// The star field's scroll is driven by how far the camera has TRAVELLED, and the
// camera's angle comes back from atan2 already wrapped to +/-PI. Feeding that straight
// in would snap the sky by 250 px every time the camera crossed longitude 180. Tracked
// unwrapped instead, exactly as tests/test_camera.c had to do to measure the pan.
static double s_arc;        // metres travelled along the planet, unwrapped
static double s_prevAngle;

// 12.1. THE CAMERA FOLLOWS THE FLOWN CRAFT. sim/camera.h's `cameraFollow` rides the
// craft's per-frame motion, so all this side has to keep is where the craft was LAST
// frame — and a way to know when that memory is worthless.
//
// It is worthless whenever the craft's position jumped for a reason that is not motion:
// an SOI hand-off rebases every coordinate in the scene at once, a staging split moves
// the centre of mass because mass left the body, and switching craft or loading a world
// changes which object is being followed at all. Riding a delta across any of those would
// fling the eye by the size of the discontinuity. `s_followSeeded = false` means "take
// this frame's position as both ends of the delta", which costs exactly one frame of not
// following and is invisible.
static wvec2 s_followPrev;
static bool  s_followSeeded;
static int   s_followIdx = -1;   // which body s_followPrev belongs to

// EVA (P23). The astronaut, and the camera's memory of where they were. sim/eva.h owns what
// an astronaut IS; this side owns when the hatch may open, what the stick does while it is
// open, and how the figure is drawn.
//
// A SECOND FOLLOW MEMORY rather than reusing s_followPrev, because the two targets can hand
// over in either direction on any frame and a shared slot would ride the delta between a
// rocket and a person standing five metres away from it — a jump the eye reads as a glitch.
// Each has its own seed flag, each is cleared when the other takes the camera, and the cost
// is one wvec2 and one bool.
static Eva   s_eva;
static wvec2 s_evaFollowPrev;
static bool  s_evaFollowSeeded;

// Frames of the "CANNOT LEAVE THE CRAFT" refusal left to show on the flight HUD. A latch and
// not a live test, because the refusal is a reaction to a BUTTON PRESS: a live "you may not
// get out" line would sit on the footer for the whole ascent, saying nothing, and would then
// be invisible at the moment it was actually earned.
static int   s_evaDenied;
#define EVA_DENY_FRAMES 90   // TOAST_FRAMES' one and a half seconds, for the same reason

// P24. Whether gatherHud's cached digest belongs to THIS visit to the flight scene. It lives
// out here, and not as a static inside gatherHud, only so that worldInit can clear it — the
// bottom render target is shared with the title screen, so a cached digest that survives a
// scene change can suppress the first redraw of a flight that looks exactly like the last one.
static bool  s_hudDigestHave;

// 12.3. The pause menu's whole state. `s_wantExit` is a request rather than an exit: the
// scene cannot tear itself down from inside worldUpdate — main.c owns the loop and the
// C3D frame around it — so QUIT raises this and main.c breaks on it at the top of the
// next frame, which is the same path START took before.
static bool s_paused;
static int  s_pauseSel;
static bool s_wantExit;
static int  s_savedFlash;   // frames of the save confirmation left to draw
static bool s_savedOk;      // what that confirmation says — the write's real return value

// ---------------------------------------------------------------------------
// The craft (4.3).
//
// A real rocket now: data/parts.txt is parsed HERE, on the device, from the copy bin2s
// embedded in .rodata — the same bytes the host suite parses off disk with the same
// parser, so a malformed part is a red test rather than a crash on a handheld. The stack
// is assembled by NODE (sim/craft.h), turned into ONE Box2D body (phys/craftbody.h), and
// drawn as ONE batch (gfx/partdraw.h).
//
// The 4.2 stand-in that used to live here had no body, no mass and did not move. Its job
// was to prove the atlas and the UV convention on a screen, and it did. Everything below
// the PartSprite array is unchanged from it, exactly as 4.2 predicted: only the SOURCE of
// the array changed.
//
// The rocket starts CRAFT_DROP metres in the air rather than resting on the pad. A craft
// that starts at rest looks identical whether the terrain contacts work or not; a craft
// that falls and then STOPS has demonstrated them. That is C17's on-screen proof.
// ---------------------------------------------------------------------------
#define PAD_ANGLE  0.0
#define CRAFT_DROP 0.5f

// 4.4. Throttle change per second while the D-pad is held — a full 0-to-100 sweep in one
// second.
#define THROTTLE_RATE 1.0f

// 5.2/5.4. THE DEBRIS BUDGET (C16). How many welded bodies can exist at once: the stage being
// flown plus everything that has been dropped, broken off, and is still falling. Eight rather
// than 5.2's four because 5.3 made bodies appear without the player asking — a rocket that
// hits the ground hard sheds a join per frame, and a cap of four was reached by the second
// impact.
//
// EIGHT AND NOT MORE. Every body is stepped in full every frame: 5.2 measured the permanent
// cost of one extra body at about 0.06 ms of work and 5.3 measured 0.07, so eight bodies is
// roughly half a millisecond of a 13.00 ms budget spent on wreckage. Sixteen would be a
// millisecond spent on things the player has stopped caring about.
//
// 5.4 IS WHAT MAKES A CAP HONEST. Until now the cap was a REFUSAL — a full array meant a
// decoupler silently did nothing and a join that failed under load silently held. That reads
// as a bug in the physics rather than a budget, because nothing on screen says why. Now the
// cap evicts: the OLDEST loose body makes room (`debrisOldest`), and separately, anything that
// has left both the screen and the atmosphere is deleted on its own (`debrisExpired`). The
// policy is sim/debris.h and is host-tested; this file only supplies the answers and does the
// freeing.
//
// The ACTIVE body is never evicted and never expires, at any altitude. Flying out of the
// atmosphere is the point of the game.
#define WORLD_BODY_MAX 8

// 8.6. The save format's cap and this one are the same number in two places, because sim/
// cannot include scene/ (Makefile.host globs source/sim/*.c and nothing else, deliberately).
// This is the check that stops them drifting: a world save that silently could not hold the
// bodies the scene can create would only ever fail on the run where the player blew their
// rocket into the most pieces, which is the run they most want back.
_Static_assert(WORLD_BODY_MAX <= WORLDSAVE_BODY_MAX,
               "the debris budget outgrew the save format - raise WORLDSAVE_BODY_MAX");

// FREE PLACEMENT. The editor refuses to make more groups than flight can build bodies for,
// so every island is launchable. This is the check that stops the two numbers drifting.
_Static_assert(CRAFT_GROUP_MAX <= WORLD_BODY_MAX,
               "the editor can build more islands than flight has bodies for");

// 8.6. Whether this build reads and writes sdmc:/apsis/world.sav at all.
//
// OFF in every probe build. A probe injects a specific state and measures it; a world.sav
// left on the SD card by an earlier run would silently replace that state, and the number
// that came back would be a measurement of something else entirely. Writing one on the way
// out would be worse still - it would poison every run after it.
#if defined(APSIS_WARP_PROBE) || defined(APSIS_SOI_PROBE) || \
    defined(APSIS_MISSION_PROBE) || defined(APSIS_HEAT_PROBE) || \
    defined(APSIS_RAILS_PROBE) || defined(APSIS_NODE_PROBE) || \
    defined(APSIS_MAP_PROBE) || defined(APSIS_SAVE_PROBE) || \
    defined(APSIS_C14_PROBE) || defined(APSIS_OVERDRAW_PROBE)
#define WORLD_PERSIST 0
#else
#define WORLD_PERSIST 1
#endif

static PartTable  s_parts;
static Craft      s_ship;

// 7.4b. True when the rocket on the pad came off the SD card rather than out of worldInit's
// fallback. The HUD prints it because "did my craft actually load" is otherwise unanswerable
// from the pad — a saved stack that happens to resemble the default one looks identical.
static bool       s_shipFromSave;

// 7.4b. How many stage presses this craft takes AS BUILT — the same number the editor's panel
// showed before launch, carried across the save file.
//
// It is a constant, computed once at launch, and the first version of this was wrong about
// that. It was written as "presses remaining" and recomputed after every firing, which read
// `pr2` before the first press and `pr2` after it on the device (scratchpad/shots74e). The
// reason is that STAGING DOES NOT REMOVE PARTS FROM THE CRAFT — sim/staging.h reassigns their
// welded `group` and leaves the graph alone — so stageListBuild, which reads the graph, keeps
// seeing every decoupler for ever.
//
// The countdown was not reinstated by filtering the list to the flown group. That would mean
// re-deriving the fire order in this file from `group` and `stage_link`, which is precisely the
// second source of truth sim/stagelist.h exists to avoid: the panel, the flight button and the
// readout would each have their own copy of the rule and any two of them could disagree.
//
// As a constant it still carries the whole of what 7.4 has to show — that `stage_link` survived
// the round trip to the SD card and reached the flight model. `parts` says which rocket this is
// and `pr` says how many presses its staging was configured to take; linking a pair in the
// editor lowers this by one with `parts` unchanged. What the press ITSELF did is already on the
// row below, in `bodies`.
static int        s_stagePresses;

// ---------------------------------------------------------------------------
// 10.7 — THE FIRST-FLIGHT TUTORIAL, and 10.6's engine voice.
//
// The state machine itself is sim/tutorial.c, host-tested; this file only feeds it what
// is happening and draws the line it asks for. See sim/tutorial.h for why the ordering
// rule and the dwell live over there rather than as ifs in here.
//
// WHY A FILE DECIDES WHETHER TO SHOW IT. sim/ opens nothing, so "is this the player's
// first flight" is answered here: the presence of sdmc:/apsis/flown.txt. It is written
// ONCE, on the frame the tutorial finishes, and never read for anything else — so a
// player who deletes it gets the tutorial back, and a player who never finishes it gets
// it again next time, which is the right answer for a five-step sequence somebody
// abandoned halfway.
//
// It deliberately does NOT live in the world save (scene/worldstore.c). That file is a
// snapshot of a flight and can be replaced, deleted or refused; whether this player has
// ever seen the tutorial is a property of the INSTALL, not of a saved game.
#define FLOWN_PATH "sdmc:/apsis/flown.txt"

static Tutorial s_tut;
static bool     s_tutMarked;   // flown.txt written this session — write it once, not 60/s

// 10.6. The engine voice is edge-driven for ignition and level-driven for the rumble, so
// the previous frame has to be remembered: "the engine just lit" is not a state the sim
// has, it is a transition.
//
// THRUST and not throttle, deliberately. A throttle pushed up on empty tanks lights
// nothing, and an ignition cue there would be a bang with no rocket behind it.
static float s_prevThrust;

// 5.2. One CraftBody per welded group. `s_active` is the one the player flies — the group
// that KEPT its id through the separation, which is the half the craft's root part is in
// (sim/staging.h). Everything else in the array is falling.
static CraftBody  s_body[WORLD_BODY_MAX];
static int        s_bodyCount;
static int        s_active;
static wvec2      s_bodyOrigin[WORLD_BODY_MAX];
static float      s_bodyRot[WORLD_BODY_MAX];

// 6.1. Rails, one state per body. See sim/rails.h for what they are and what "no
// discontinuity" is being promised.
//
// THE SIMULATION CLOCK LIVES HERE, and 6.1 is the first thing that has needed one: every
// phase up to now advanced the world by a dt and never asked what time it was. A conic is
// evaluated AT a time, so rails cannot work without one. It is a double because Phase 6.4
// warps to 100,000x — a float runs out of fractional seconds after about a day of warped
// flight, and an orbit evaluated at a time that has stopped advancing smoothly is a craft
// that stutters round its own trajectory.
//
// It advances by the same `dt` the physics gets, and by nothing else, so it is exactly the
// integral of the frames that have been simulated. It is NOT wall time: a dropped frame
// must not move the craft, for the same reason craftBodyStep is fixed-step.
static RailsState s_rails[WORLD_BODY_MAX];
static double     s_simTime;
static int        s_captures;   // rails entered, ever — on the HUD, see below
static int        s_releases;   // and left

// The policy is one object for the whole scene: every craft in the same atmosphere goes on
// rails at the same height, and a per-craft policy would be a per-craft physics.
//
// 8.2 MADE IT WRITABLE. `atmo_top` was ATMO_H, a constant, because there was one
// atmosphere; it is now the current primary's, rewritten by adoptPrimary. It has to
// follow: the Moon has no air at all, so rails there begin at altitude zero and a craft
// that used Earth's 50 km would coast down to 50 km ABOVE THE LUNAR SURFACE still in
// Box2D, burning solver time on a body with nothing to be dragged by. The hysteresis band
// is unchanged and stays a property of the policy rather than of any planet.
//
// One object for the whole scene, still, and that is now a real constraint rather than a
// free choice: every craft in the scene shares the current primary. See adoptPrimary.
static RailsPolicy s_railsPolicy = { ATMO_H, RAILS_MARGIN };

// 8.3. Landing, one state and one fix per body. See sim/landing.h for what "landed" means
// and why the release test is asymmetric.
static LandingState s_landed[WORLD_BODY_MAX];
static SurfaceFix   s_fix[WORLD_BODY_MAX];
static int          s_touchdowns;   // craft parked, ever — on the HUD, see below
static int          s_liftoffs;     // and unparked

// One policy for the whole scene, like the rails one above and for the same reason: a
// per-craft landing rule would be a per-craft physics.
//
// THE NUMBERS, AND WHERE THEY COME FROM. Every one of them is set by something already in
// the game rather than picked to look reasonable:
//
//   touch_clear 0.50 m — phys/craftbody.h's craftBodyGroundClearance is the LOWEST HULL
//     POINT above the terrain under it, and a rocket held up by contact constraints sits
//     within a few millimetres either side of zero. Half a metre is two orders of magnitude
//     more than the residual and still far smaller than the 4.4 m the default craft's landing
//     end is tall, so it cannot be satisfied by anything but actually touching.
//
//   land_speed 0.50 m/s — one thirtieth of a pixel per frame at MPP_NEAR = 0.05 m/px. A
//     craft moving slower than this is, at the tightest zoom the camera has, not moving.
//
//   land_spin 0.10 rad/s = 5.7 deg/s — deliberately looser than the 0.063 rad/s (3.6 deg/s)
//     uncommanded roll the default craft carries off the pad, which is a real measured
//     number and is on the end-of-phases list as its own item. A threshold below it would
//     make the stock rocket unlandable for a reason that has nothing to do with landing.
//
//   dwell 0.50 s = 30 frames — half a second is roughly two bounces of a rocket dropped from
//     a metre at 9.81 m/s^2, so it outlasts the settling rather than sampling the middle of
//     it. tests/test_landing.c asserts exactly that with a twenty-bounce sequence.
//
// tests/test_landing.c repeats these literals, because it grades the policy and world.c is
// device-only. If either copy is changed the other has to be.
static const LandingPolicy s_landingPolicy = {
	.touch_clear = 0.50f,
	.land_speed  = 0.50f,
	.land_spin   = 0.10f,
	.dwell       = 0.50f,
};

// 8.4. Reentry heating, one state per body. Same shape as the rails and landing arrays above
// and for the same reason: heat is a property of a BODY, not of the craft design, and a
// booster shed at Mach 6 keeps the heat it had when it left.
//
// `s_heatBreak` is the one-frame handshake between the heat model and 5.3's break machinery.
// sim/heating.h refuses to own a second destruction path, so a burn-up sets this flag and
// breakJoints — the function that already knows how to take a rocket apart — acts on it.
static HeatState s_heat[WORLD_BODY_MAX];
static bool      s_heatBreak[WORLD_BODY_MAX];
static int       s_burnups;    // heat destructions, ever — on the HUD
static HeatPolicy s_heatPolicy;

// The heat a piece takes with it when a body splits, whether the split was a decoupler, a
// structural break or a burn-up. Temperature and peak CARRY OVER — a booster shed at Mach 6
// is already that hot and did not just appear cold — but `failed` is CLEARED.
//
// Clearing it is the whole reason this is a function rather than a plain copy. A piece that
// is still above fail_t raises its own HEAT_BURNUP on its next stepped frame and sheds a
// joint of its own, so a craft that gets too hot comes apart COMPLETELY, one joint a frame,
// instead of splitting once and then flying on in two halves. That cascade is what makes
// burn-up read as destruction without sim/heating.h having to own a destruction path.
static HeatState heatInherit(const HeatState *parent)
{
	HeatState hs = *parent;
	hs.failed = false;
	return hs;
}

// 6.4. Time warp. The level is an index into sim/warp.h's ladder, not a multiplier, so the
// two buttons below can only ever land on a rate the policy has agreed to.
//
// WARP IS A PROPERTY OF THE WHOLE WORLD, not of the flown craft. The clock every body reads
// is `s_simTime`, so running it fast while ANY body is still being integrated by Box2D
// would advance that body's conic-less neighbours around it without advancing it — a
// booster left behind in the atmosphere would appear to hang in the air while the planet
// turned underneath it. Hence sim/warp.h's `all_on_rails` gate, evaluated over every live
// body rather than over the active one.
//
// `s_warpMax` is stored rather than recomputed for the readout because it is the number
// that explains a refused button press: the HUD shows level and ceiling together, so
// "SELECT does nothing" is legible as "the ceiling is already here" instead of as a dead
// button.
static int s_warpLevel;
static int s_warpMax;

// 6.2. The flown craft's conic, resampled every frame, plus what the cull did with it.
//
// `s_trajOk` is the guard against the same degeneracy rails refuses a capture for: a
// craft sitting still on the pad has zero angular momentum, so its "orbit" has a NaN
// argument of periapsis and every sampled point comes back NaN. Drawing that produces
// either nothing or a garbage triangle across the screen, and neither says why. The test
// is finiteness of the elements themselves rather than a threshold on the state, because
// that is exactly the quantity that goes wrong.
static wvec2 s_traj[TRAJ_POINTS];
static int   s_trajPts;      // points sampled this frame, 0 when there is no valid conic
static int   s_trajEmit;     // segments that became vertices
static int   s_trajCull;     // segments C9 rejected before they could
static bool  s_trajOk;

// density 0.7: the step next to the craft is (1+d)/(1-d) = 5.7x finer than the step
// opposite it. open_frac 0.6 stops an escape trajectory before it runs off to infinity.
static const TrajPolicy s_trajPolicy = { 0.7, 0.6 };

// Cyan, fading from the craft towards the far end so the line shows which way round the
// orbit the craft is travelling — a uniform ring cannot. 1.5 px half-width is the Phase 1
// spike's line, which is what the frame budget was measured against.
static const TrajStyle s_trajStyle = { 1.5f, 0.25f, 0.82f, 0.79f, 0.85f, 0.20f };

// 6.5. The manoeuvre node, and the conic the craft would be on after burning it.
//
// The node itself is one small struct of pure numbers (see sim/node.h); everything below
// is the machinery for showing it. `s_nodeTraj` is a SECOND point buffer rather than a
// reuse of `s_traj`, because both conics are on screen at once — that is the entire point
// of a manoeuvre node, comparing where you are going with where you would go.
//
// The style is amber against the current orbit's cyan. Two lines of the same colour with
// a common point of tangency are genuinely hard to tell apart at map zoom, and the one
// that matters is the one you have not flown yet, so the planned orbit is the warmer and
// slightly brighter of the two.
static ManoeuvreNode s_node;
static Orbit s_curOrbit;     // the conic drawn this frame; the node is planned against it
static bool  s_curOrbitOk;
static wvec2 s_nodeTraj[TRAJ_POINTS];
static int   s_nodePts;
static int   s_nodeEmit;
static int   s_nodeCull;
static bool  s_nodeOk;
static Orbit s_nodeOrbit;

static const TrajStyle s_nodeStyle = { 1.5f, 0.98f, 0.62f, 0.16f, 0.90f, 0.30f };

// TRAJECTORY MARKERS (P8). The conic's annotations, computed on the frame they are
// drawn: the pure geometry lands in s_mk (sim/trajectory.c) and what survived
// projection in s_mkScr (gfx/trajdraw.c), whose labels ride the font pass below.
// No history is kept between frames — a hyperbola must not inherit an ellipse's Ap.
static TrajMarkers      s_mk;
static TrajMarkerScreen s_mkScr;

// Touch-drag scaling. A full-width drag of the 320 px touch screen is NODE_DV_FULL m/s of
// prograde change: 200 m/s is about a fifth of what it takes to circularise from this
// planet's low orbit, so a single drag is a coarse setting and a series of them is a fine
// one, which is the behaviour a resistive panel can actually deliver. A full-HEIGHT drag
// of the 240 px screen slides the node a whole revolution around the orbit.
#define NODE_DV_FULL     200.0
#define NODE_TIME_COL    80      // touch x below this slides the node in time, not in dv
#define NODE_TAP_PX      4       // a press-and-release inside this is a tap, not a drag
#define NODE_DV_MAX      5000.0  // clamp, so a stylus skip cannot ask for an escape burn
#define NODE_TOUCH_W     320     // the 3DS touch panel, in its own coordinates
#define NODE_TOUCH_H     240
#define NODE_LEAD_S      60.0    // where a node goes when the orbit has no apoapsis
#define NODE_OPEN_SLIDE  600.0   // seconds a full-height drag covers on an open conic

// Drag state. Latched at touch-DOWN and read for the whole gesture, so the node follows
// the stylus absolutely rather than accumulating per-frame deltas: a resistive panel drops
// samples, and an accumulating drag turns every dropped sample into permanent drift.
static u16    s_touchX0, s_touchY0;
static bool   s_touchMoved;
static bool   s_dragTime;    // the gesture started in the time column
static double s_dragPro, s_dragNorm, s_dragT;

// 6.3. The body tree the map layer iterates. 8.1 FILLED IT IN: it held one body — the
// planet that had been here since Phase 3, re-expressed as a System root so the map had
// something to walk — and now holds all eight of `sim/bodies.h`, built by `bodiesBuild`.
//
// The home planet did not change when the other seven arrived. Earth's row in that table
// reproduces PLANET_R, 9.81, SEED and the 3.4 atmosphere exactly, and tests/test_bodies.c
// asserts each of them against a second, independent copy of the literal. So the rocket is
// standing on the same ground it was standing on before Phase 8.
//
// 8.2 CHANGED THE FLIGHT FRAME FROM A CONSTANT INTO A VARIABLE. Until 8.2 `s_primary` was
// written once, at init, and read at three places; the camera was in Earth's planet-frame,
// the terrain and the atmosphere were Earth's, and every craft was integrated against a mu
// that was a compile-time expression. All four now follow the craft. `adoptPrimary` below
// swaps the whole flight frame over to a different body, and `handOffSOI` decides when.
//
// What the Sun being the root still means: it changes what the MAP can walk, and now also
// which body's sphere a craft can be handed OUT to. A craft that leaves Earth is promoted
// to the Sun and orbits it, which is what an interplanetary transfer is.
//
// WHAT DREW NOTHING AT 8.1, AND WHY 8.2d FIXED IT: the map layer. Every one of the seven
// new bodies was off the top screen at every zoom the camera allowed — the Moon is
// 19,220 km away and the far zoom limit was a flat `MPP_FAR` of 12,000 m/px, which puts it
// 1,600 px beyond a 400 px screen; Mars was three orders of magnitude worse again. `map_v`
// was 0 in all 1,201 frames of the 8.1 probe sweep, exactly as it had been with one body.
// The far limit is now derived from the primary's own reach (see MPP_FIT_MARGIN and
// primaryOuterRadius), which is what puts the Moon on the screen; 8.2f re-runs this sweep.
//
// The LOD classification DOES move, and that was worth measuring rather than predicting —
// the first draft of this comment asserted the dot tier would never fire, and the probe
// said otherwise. Over the 8.1 MPP_NEAR -> 12,000 ramp, `sdmc:/apsis/mapprobe.csv` read:
//
//        0.25 ..    51.5 m/px    full 8  quad 0  dot 0    map_v 0
//       52.0 ..    93.7          full 7  quad 1  dot 0    map_v 0
//       94.7 ..   205.4          full 6  quad 2  dot 0    map_v 0
//      207.6 ..   373.9          full 6  quad 1  dot 1    map_v 0
//      377.8 .. 11876.8          full 6  quad 0  dot 2    map_v 0
//
// C13's dot tier fires on Phobos and Deimos, whose 563 m and 310 m radii go sub-pixel long
// before anything else does, and the off-screen test then throws the dot away — `pinned`
// exempts a body from C3's SIZE reject, not from being off the edge of the screen. The
// useful part is the four columns summing to 8 in every frame: that is the observable proof
// that the tree really holds eight bodies and the map really walks all of them, which is
// what 8.1 had to demonstrate on device. With one body it read 1.
//
// The zoom range that would actually reach the Moon was 8.2d's job, where a transfer is
// something the player has to be able to SEE before they can plan it. Stated here so the
// zeros are a known state rather than a suspected bug.
static System s_system;
static int    s_primary;

// 8.2. The current primary's gravitational parameter, and the only piece of it that needs a
// variable of its own. The radius and the atmosphere depth live in `s_terrain` and `s_atmo`
// and are read back out through PRIMARY_R / PRIMARY_ATMO_H, so there is exactly one copy of
// each; neither struct carries mu, so this is the third. Written by adoptPrimary and by
// nothing else.
static double s_primaryMu;

// 8.2. How many spheres of influence have been entered and left this session. Not state —
// nothing reads them back — but a hand-off is a single frame in the middle of a ten-minute
// coast, and a counter is the only way to see one happened after the fact. The HUD shows
// both (8.2e) and the device measurement in 8.2f is read off them.
static int s_soiEnters;
static int s_soiExits;

// 8.5. The mission log. ONE per world and not one per body, unlike s_rails/s_landed/
// s_heat above: those are properties of a piece of hardware and are thrown away when it
// is, whereas this is what the PLAYER has done and has to outlive every craft in the
// scene — including the one that just burned up.
//
// Every earn below is driven unconditionally from the flight loop, with no "have I told
// them yet" test at the call site, because missionEarn already is that test (see
// sim/mission.h). A second one here is exactly how the log and the table start to
// disagree.
static MissionLog s_mission;

// 8.6. The world on its way to and from the SD card.
//
// ONE of them, at file scope, and never on the stack: WORLDSAVE_MAX_BYTES is about 46 KB and
// the struct itself is about 7 KB, against a 32 KB main thread stack on the 3DS. The buffer
// the text goes through is scene/worldstore.c's, for the same reason.
static WorldSave s_save;

// 6.3. C2's ladder. 12 px is roughly where a six-part rocket stops having distinguishable
// parts; 3 px is where a sized quad stops being worth more than a fixed dot; 1 px is C3's
// own threshold, stated in the constraint itself.
static const MapLodPolicy s_mapPolicy = { 12.0, 3.0, 1.0 };

// Pale blue-white for a body or craft proxy, dim cyan for an SOI boundary. `ring_tol_px`
// 0.5 is half a pixel of chord sag — invisible, and what keeps a small ring down at
// MAP_RING_MIN_SEG segments instead of tessellating a circle nobody can resolve.
static const MapStyle s_mapStyle = {
	0.85f, 0.90f, 1.00f, 0.95f,
	0.30f, 0.70f, 0.75f, 0.35f,
	1.0f,
	0.5
};

static MapDrawStats s_mapStats;

// 6.3. Per-body LOD, decided ONCE per frame and read by three separate loops — the plumes,
// the parts and the proxies. Deciding it three times would be three chances for them to
// disagree, and that failure shows up on screen as a flame with no rocket attached to it.
static MapLod s_bodyLod[WORLD_BODY_MAX];
static int    s_lodCount[4];

// 6.3 PROBE. Compiled in with `make APSIS_MAP_PROBE=1`, and out of the shipping build.
//
// The claim 6.3 has to prove is a curve, not a state: as the player zooms out, the craft's
// contribution to the vertex buffer must fall from N part sprites, to one quad, to one
// two-pixel dot. Sampling that with the screenshot harness cannot work — its finest step is
// a two-second key hold, and two seconds of CAM_ZOOM_RATE is a 148x change in zoom, which
// steps clean over the entire MAP_LOD_QUAD band in a single sample. The tier would be FULL
// in one shot and DOT in the next, and the band in between would be unmeasured.
//
// So the probe drives the zoom itself, one geometric step per FRAME, and writes a row per
// frame. Every tier boundary is then crossed with dozens of samples either side of it, and
// the evidence is a table rather than an inference.
//
// It changes nothing but the zoom input: same craft, same physics, same draw path.
#ifdef APSIS_MAP_PROBE
#define MAP_PROBE_FRAMES 1200
static FILE *s_mapProbeLog;
static int   s_mapProbeFrame = -1;   // -1 until worldDraw has run once
static int   s_mapProbeRamp;         // how many times the ramp has actually stepped
static bool  s_mapProbeDone;         // the sweep has finished — do NOT reopen and truncate
#endif

// 6.4 PROBE. Compiled in with `make APSIS_WARP_PROBE=1`, and out of the shipping build.
//
// PLAN.md's verify for 6.4 is "frame time at max warp vs 1x — expect no meaningful
// difference". Two things stop that being measurable in the shipping build.
//
// The first is that THE DEFAULT CRAFT CANNOT REACH SPACE. It carries an uncommanded roll and
// is torn apart by drag at about 3,765 m, so it never gets on rails, and a craft that is not
// on rails may not warp at all — the measurement would be 1x against 1x. So the probe places
// body 0 directly into a circular orbit at WARP_PROBE_ALT and marks it captured. That is the
// same RailsState a real capture would have produced; nothing about the warp path is faked.
//
// The second is that the ladder is nine steps and the key harness cannot press SELECT nine
// times with any accuracy. So the probe drives the level from the frame counter, holding each
// rung for WARP_PROBE_HOLD frames, and writes a row per frame. The comparison is then between
// two long stretches of the same run rather than between two runs.
//
// It changes nothing else: same craft, same draw path, same physics for anything off rails.
#ifdef APSIS_WARP_PROBE
#ifndef WARP_PROBE_HOLD
// Frames per rung of the frame-driven ladder. 3 s at 60 Hz, long enough for a p50 that is not
// just the emulator settling after the level changed. SET IT TO 0 to hand the ladder back to
// SELECT and B: that is the only way to prove the buttons work at all, because the shipping
// craft cannot reach space and so is never on rails to warp from.
#define WARP_PROBE_HOLD 180
#endif
#define WARP_PROBE_ALT  100000.0         // circular, and twice ATMO_H so it never re-enters
#ifndef WARP_PROBE_VFRAC
// Fraction of circular speed to inject at. 1.0 is the measurement run: a circular orbit
// whose periapsis IS its own radius, clear of the air, so warpMaxLevel reaches the top rung
// and the run measures the warp. Below about 0.9 the periapsis drops into the atmosphere and
// the run measures the CLAMP instead — which is the whole point of being able to override it.
#define WARP_PROBE_VFRAC 1.0
#endif
#ifndef WARP_PROBE_MPP
// The zoom the probe starts at, in metres per pixel. See worldInit for why it is not
// MPP_START. Override it with MPP_START to reproduce the first, terrain-only run.
#define WARP_PROBE_MPP 7000.0
#endif
// 6.5 PROBE. Built with `-DAPSIS_NODE_PROBE=1`, and it REQUIRES the 6.4 warp probe's
// orbital injection to be built in too, because the shipping craft cannot reach space and a
// manoeuvre node on a craft standing on the pad has nothing to plan against. The full line is
//
//     make EXTRA_CFLAGS='-DAPSIS_WARP_PROBE=1 -DWARP_PROBE_HOLD=0 -DAPSIS_NODE_PROBE=1'
//
// with WARP_PROBE_HOLD=0 so the warp ladder stays at 1x and this probe measures the node
// rather than the two together. Reusing 6.4's injection rather than writing a second one is
// deliberate: two probes that put the craft in "the same" orbit by two routes would
// eventually stop agreeing, and the difference would be attributed to whatever was being
// measured at the time.
//
// The probe walks the node's prograde delta-v up a ladder of rungs, holding each for
// NODE_PROBE_HOLD frames, and logs both what the code predicted and what the closed-form
// answer is. For a PROGRADE burn from a CIRCULAR orbit the burn point becomes the new
// periapsis and the new apoapsis follows from vis-viva alone, so the check is arithmetic
// the renderer cannot influence.
#ifdef APSIS_NODE_PROBE
#ifndef NODE_PROBE_HOLD
#define NODE_PROBE_HOLD 120
#endif
#define NODE_PROBE_RUNGS 8
static const double s_nodeProbeDv[NODE_PROBE_RUNGS] = {
	0.0, 25.0, 50.0, 100.0, 200.0, 400.0, 800.0, 1600.0
};
static FILE *s_nodeProbeLog;
static int   s_nodeProbeFrame = -1;
static bool  s_nodeProbeDone;
#endif

static FILE *s_warpProbeLog;
static int   s_warpProbeFrame = -1;      // -1 until worldDraw has run once
static bool  s_warpProbeDone;            // see the 6.3 probe: do NOT reopen and truncate
#endif

// 6.1 PROBE. Compiled in with `make APSIS_RAILS_PROBE=1` to take the measurement PLAN.md
// asks for, and out of the shipping build.
//
// Sampling the HUD either side of the crossing cannot prove continuity: the harness can
// only screenshot every two seconds, and two seconds at orbital speed is two kilometres.
// So the seam is measured AT the seam — the state is read from the outgoing simulation and
// from the incoming one on the same frame, and the difference between them is the
// discontinuity, in metres and metres per second, with nothing in between to hide it.
//
// APSIS_RAILS_TOP overrides the boundary the policy uses so the crossing is reachable in a
// short run. It changes NOTHING else: the atmosphere gradient and the drag model keep the
// shipping ATMO_H, so the flight up to the boundary is the same flight.
#ifdef APSIS_RAILS_PROBE
#ifndef APSIS_RAILS_TOP
#define APSIS_RAILS_TOP ATMO_H
#endif
static const RailsPolicy s_probePolicy = { (double)APSIS_RAILS_TOP, RAILS_MARGIN };
#define RAILS_POLICY (&s_probePolicy)

static float s_probeDPos;    // metres the craft moved across the last transition
static float s_probeDVel;    // metres per second it changed by
static float s_probeAlt;     // altitude the last transition happened at
static int   s_probeDir;     // +1 the last one was a capture, -1 a release, 0 none yet
static int   s_probeRefused; // captures railsCapture declined — the radial degeneracy
#else
#define RAILS_POLICY (&s_railsPolicy)
#endif

// 8.2 PROBE. Compiled in with `make EXTRA_CFLAGS=-DAPSIS_SOI_PROBE`, and out of the
// shipping build.
//
// WHY THIS CANNOT BE A HOST TEST, which is the whole reason it exists. tests/test_soi.c
// already flies a lunar flyby twice — once through craftUpdateSOI and once through
// soiTransition + craftReparent — and asserts the two agree on absolute position to 1 m.
// That is the CONIC half of the hand-off, and it is proven. The half it cannot reach is
// everything under source/phys/: Makefile.host globs `sim/*.c` only, so craftBodySetPrimary,
// the physics-frame replant inside it, and the railsCapture that re-derives the conic
// against the new mu have no host coverage at all and never can have. They run here or they
// are unproven.
//
// FLYING THERE IS NOT AN OPTION EITHER. A real Earth -> Moon transfer needs a phased
// injection burn the key harness cannot perform — `tools/run_azahar_keys.ps1` presses
// buttons on a schedule and cannot close a loop — and 6.4's warp is refused outright while
// an engine is lit, so the coast would take real hours. So the craft is INJECTED, exactly
// as 6.4's probe injects a circular orbit: placed on rails just outside the Moon's sphere,
// heading in, with the clock wound to SOI_PROBE_WARP.
//
// The geometry is chosen to avoid the one state the hand-off cannot survive. A craft aimed
// at the Moon's CENTRE has zero angular momentum about it, which is the radial degeneracy
// sim/rails.h documents — railsCapture would refuse the re-capture and the probe would
// measure the refusal rather than the transition. SOI_PROBE_VTAN is the impact parameter
// that avoids it: 30 m/s of cross-track at the boundary puts periapsis about 380 km from
// the Moon's centre, well clear of its 86.85 km surface, so the craft flies past and leaves
// again and the run yields an EXIT as well as an ENTER.
//
// SOI_PROBE_VIN is 100 m/s inbound and is bounded from above by Earth, not by the Moon: the
// injection state is 20.2 Mm out, where escape is 314 m/s, and a faster approach would push
// the craft's Earth conic hyperbolic and hand it to the Sun before it ever reached the Moon.
#ifdef APSIS_SOI_PROBE
#ifndef SOI_PROBE_WARP
#define SOI_PROBE_WARP 7          // sim/warp.h's ladder: index 7 is 10,000x
#endif
#define SOI_PROBE_MARGIN 1.05     // start this many SOI radii out from the Moon
#define SOI_PROBE_VIN    100.0    // m/s toward the Moon, relative to it
#define SOI_PROBE_VTAN    30.0    // m/s across the approach — the impact parameter

static FILE  *s_soiProbeLog;
static int    s_soiProbeFrame;

// The measurement itself: how far the craft moved, IN THE ROOT FRAME, across the last
// hand-off. Root frame and not the primary's, because the primary is the thing that
// changed — a difference taken in either body's own frame would be the size of the offset
// between them and would say nothing. Both must read 0 for soi.h's "exact in position and
// velocity" to be a measurement rather than a claim.
static double s_soiProbeDPos;
static double s_soiProbeDVel;
static int    s_soiProbeLast;   // +1 the last event was an entry, -1 an exit, 0 none yet
static double s_soiProbeT;      // sim time it happened at
static int    s_soiProbeRefused; // re-captures railsCapture declined at the hand-off
#endif

// 8.4 PROBE. Compiled in with `make EXTRA_CFLAGS=-DAPSIS_HEAT_PROBE`, and out of the
// shipping build.
//
// PLAN.md's verify for 8.4 is a reentry that gets hot, glows, and can be destroyed by the
// heat. Three things stop that being reachable in the shipping build.
//
// The first is the one 6.4 hit: THE DEFAULT CRAFT CANNOT REACH SPACE, so it can never come
// back down through the air at orbital speed. So the probe places body 0 directly on an
// entry state — inside the atmosphere, at orbital speed, aimed down — and leaves it OFF
// RAILS, which is the one difference from 6.4's injection. Rails would freeze the craft on
// a conic and sim/heating.h only runs on a body Box2D is actually stepping.
//
// The second is that THE CAMERA DOES NOT FOLLOW THE CRAFT. It is panned by hand and nothing
// in the shipping build ever moves it on its own, while an entry happens 45 km up and
// hundreds of kilometres downrange of the pad. Without a pin, a screenshot of the glow would
// be a screenshot of empty sky, and §12 says a visual claim has to be looked at. So the
// probe pins the camera to the flown body's centre of mass every frame. That pin is the
// only thing in this file that moves the camera by itself, which is exactly why it is
// probe-only and not a quiet change to the shipping camera.
//
// The third is that the HUD carries the temperature to four digits in one corner and the
// whole entry is over in under a minute. So the probe writes a row per frame — the same
// shape 6.4 and 8.2 write — and the temperature curve is read out of the CSV rather than
// off twenty PNGs.
//
// It changes nothing else: same craft, same draw path, same heating, same break machinery.
#ifdef APSIS_HEAT_PROBE
#ifndef HEAT_PROBE_ALT
// Entry interface altitude, metres. Below ATMO_H (50 km) so the craft is in air from the
// first frame, and below the rails floor (ATMO_H + RAILS_MARGIN) so railsWanted cannot
// capture it out from under the measurement on frame one.
#define HEAT_PROBE_ALT 45000.0
#endif
#ifndef HEAT_PROBE_VFRAC
// Fraction of circular speed at the interface. 1.0 is a decaying orbit rather than a
// contrived one: the craft arrives carrying exactly the energy an orbiting craft has, which
// is the case the heating model exists for.
#define HEAT_PROBE_VFRAC 1.0
#endif
#ifndef HEAT_PROBE_FPA
// Flight path angle BELOW the local horizon, in degrees. 15 is steep for a real entry and
// deliberately so: it is the shortest path from the interface into the glow, and the run has
// to fit inside one key-harness capture. A shallower entry heats by the same arithmetic,
// only more slowly — override it to check that.
#define HEAT_PROBE_FPA 15.0
#endif
#ifndef HEAT_PROBE_MPP
// The zoom to watch it from, metres per pixel. MPP_START's 0.25 is a 100 m window: the craft
// is about 12 m long, so the glow — 2.2 craft radii at its widest — fills a good part of the
// 400x240 top screen and can actually be judged in a PNG rather than guessed at.
#define HEAT_PROBE_MPP 0.25
#endif

static FILE *s_heatProbeLog;
static int   s_heatProbeFrame;
#endif

// 8.5 PROBE. Compiled in with `make EXTRA_CFLAGS=-DAPSIS_MISSION_PROBE`, and out of the
// shipping build.
//
// WHAT IT HAS TO GET PAST. MISSION_ORBIT is earned inside the success branch of
// `railsCapture` in stepOrRail, and neither existing probe can reach that branch: 6.4's
// warp probe and 8.2's SOI probe both write `s_rails[0].on = true` at init, so the craft is
// ALREADY on rails and the capture never runs. Flying there is not an option either, for the
// reason 6.4's block sets out at length — the default craft is torn apart by drag at about
// 3,765 m and never reaches space at all.
//
// So this probe injects a coasting state and leaves rails OFF, the same way 8.4's does. On
// the first frame `railsWanted` sees an altitude above the rails floor and no thrust, and the
// SHIPPING `railsCapture` runs — the same call, in the same place, that a real ascent would
// reach. Nothing about the earn path is faked; only the way the craft got up there is.
//
// MISSION_PROBE_VFRAC is the whole instrument. At 1.0 the injection is circular and the earn
// must happen; the two overrides below are the red checks, and both are states a real player
// reaches:
//
//     1.45  faster than escape (sqrt(2) = 1.414), so the conic is a HYPERBOLA. railsCapture
//           still succeeds — rails carry any coasting body, bound or not — so this isolates
//           `orbitIsClosed` and nothing else. A craft leaving on an escape trajectory must
//           not be credited with an orbit.
//     0.70  bound, but the ellipse's periapsis lands at about 0.32 of the injection radius,
//           which is deep inside the planet. This isolates the periapsis test: a suborbital
//           arc is not an orbit however high its apoapsis is.
#ifdef APSIS_WORLDSAVE_PROBE
// 8.6. The world-save round trip, measured on the device, once, at a fixed frame.
//
// FRAME 300 - five seconds in - and not frame 0, because a snapshot taken on the boot frame
// is a snapshot of .bss: the clock is still zero, the tanks are still full, the craft has not
// moved and every tally is zero. A round trip that only ever carries zeros is a round trip
// that would pass with the writer commented out.
#define WSP_FRAME 300
static bool     s_wsProbeDone;
static unsigned s_wsProbeFrame;
#endif

#ifdef APSIS_C14_PROBE
// 9.1. What culling ledger item C14 would actually be worth.
//
// C14 as written says "only the active craft is integrated; every other craft is six numbers
// advanced analytically". What the game does instead is decide per body, on altitude and
// thrust, through the same rails hysteresis — so a spent booster tumbling at 8 km is still in
// the solver while an identical one above the atmosphere is not.
//
// Before that difference is either implemented or written off it has to be PRICED, and the
// price is one number: how many milliseconds a frame go into craftBodyStep for bodies that
// are not the one the player is flying. Everything else — the landed park, the rails branch —
// returns before the step and costs nothing, so this is the whole of the saving C14 could
// ever produce.
//
// Ticks and not milliseconds in the hot path: the conversion is a division, and it happens
// once, at exit, on numbers that have already been summed.
static u64 s_c14ActiveTicks;   // craftBodyStep for b == s_active
static u64 s_c14OtherTicks;    // craftBodyStep for every other body
static u64 s_c14StepFrames;    // frames in which at least one body was stepped
static u64 s_c14OtherSteps;    // how many inactive-body steps ran in total
static u64 s_c14WorstOther;    // the worst single frame's inactive total, in ticks
static u64 s_c14FrameOther;    // this frame's inactive total, folded into the worst each frame
static int s_c14MaxBodies;     // most bodies alive at once during the run
#endif

#ifdef APSIS_MISSION_PROBE
#ifndef MISSION_PROBE_ALT
#define MISSION_PROBE_ALT 100000.0    // twice ATMO_H, so the rails floor is cleared outright
#endif
#ifndef MISSION_PROBE_VFRAC
#define MISSION_PROBE_VFRAC 1.0       // fraction of circular speed — see above
#endif
#ifndef MISSION_PROBE_MPP
#define MISSION_PROBE_MPP 2000.0      // enough to hold the whole orbit on the top screen
#endif

static FILE *s_missionProbeLog;
static int   s_missionProbeFrame;
#endif

// The CURRENT primary's gravitational parameter.
//
// 8.2 TURNED THIS FROM A CONSTANT EXPRESSION INTO A VARIABLE. It was
// `gravityMu(9.81, PLANET_R)` — a compile-time constant folded into every use site, derived
// exactly as phys/craftbody.c derived its own, and correct for as long as there was one
// planet. It is now `s_primaryMu`, written by adoptPrimary from `bodyMu(bodiesGet(body))`,
// which is `g * r^2` on the body's own two numbers. At Earth it evaluates to the same
// 9.81 * 318550^2 it always did, which is why nothing about flight at Earth changes.
//
// The macro is kept rather than the sites being rewritten to `s_primaryMu` because it names
// what the number IS at ten call sites — the mu the rails, the node preview and the warp
// probe are all working against — and because the diff for 8.2 is then only the definition.
#define WORLD_MU (s_primaryMu)

// P20. The Sun's position in the CURRENT PRIMARY's frame, refreshed once per frame in the
// step loop. Solar panels need the craft's distance from the Sun, and a craft's position is
// held about its primary — so the distance is |r_about_primary + this|, which is the same
// walk celestialRuleApply already does for the solar kill zone. Zero when the primary IS the
// Sun, which makes that expression collapse to the craft's own radius with no special case.
static wvec2 s_sunOffset;

// 5.4. Spawn order, and how many bodies have been deleted since the scene loaded.
//
// `s_bodyAge` is a SEQUENCE NUMBER per slot, not a time — sim/debris.h says why. Slots are
// reused by the swap-remove in `dropBody`, so the array index is not an age and cannot be used
// as one; that is exactly the mistake this array exists to prevent.
static unsigned   s_bodyAge[WORLD_BODY_MAX];
static unsigned   s_bodySeq;
static int        s_despawns;

// 6.6. How many times the flown body has been changed. The HUD's `N/M` already shows which
// one is flown, so this is not for the player — it is what the device measurement counts, a
// cumulative number surviving in a CSV column where `N/M` only says where the run ended up.
static int        s_switches;

// 5.3's break counter, for the bodies that no longer exist. See worldBreakTotal.
static int        s_breaksGone;

// ---------------------------------------------------------------------------
// DESTRUCTION (P17). Steve, verbatim: "I don't want the parts just to fall apart. I want
// them to explode and be destroyed depending on the speed. If it's just a little bump,
// don't explode them. But if I'm actually crashing into it, then, yes, explode the
// vehicle."
//
// 5.3 already had a crash response and it is the one he is objecting to: damage.h works
// out WHICH join is overloaded and cuts it, so a rocket hitting the ground sheds one join
// per frame and comes apart into tidy pieces over about six frames. That behaviour is
// still here and still correct for a hard-but-survivable landing — a leg folding, a
// booster snapping off. What was missing is the OTHER answer, for the speeds where a
// vehicle does not disassemble at all.
//
// `destroyCrashed` runs BEFORE `breakJoints` for exactly that reason: at destroy speeds
// the join-shedding path must never get a turn, or the frame that should have been a
// fireball is instead the first frame of a disassembly. sim/impact.h owns the thresholds
// and is host-tested; this file only spends the verdict.
//
// s_boom is the drawn half. It is stepped once per FRAME and not per substep — a fireball
// is scenery and its clock is the one the player watches.
static ExplosionPool s_boom;
static int           s_destroyed;   // bodies destroyed outright since the scene loaded

// P20's decoupler puff. A separate pool from s_boom and not a low-severity fireball, because
// the two are different EVENTS and steve asked for them separately: a fireball is a sphere
// that grows for a second and cools through orange to soot, a separation is a half-second fan
// of gas leaving a seam sideways. Trying to say both with one pool would mean an `sev` low
// enough to be small and a shape that was still round, which is the picture the pre-P20 build
// already had — none.
//
// Stepped beside s_boom, on the same once-per-FRAME unwarped clock and for the same reason:
// it is scenery, and its clock is the one the player watches.
static SepFxPool s_sepfx;

// Seconds still owed to the wreck before the pad is rebuilt, or 0 when nothing is pending.
//
// MEASURED, NOT ASSUMED. The first cut of destroyCrashed rebuilt the world on the same frame
// the flown craft was destroyed, and the emulator run that was supposed to photograph the
// fireball photographed nothing: scratchpad/p17j, t=41 falling toward the pad, t=42 already
// re-seated on it, no fireball in either frame and none possible in between — the camera was
// back at the launch site before a single frame of the explosion could be drawn. An explosion
// nobody can see is not the destruction steve asked for, so the rebuild now waits out the
// fireball's whole life with the camera left where the crash happened.
static float s_respawn;

// VAB (P17). The site the assembly building stands on. `present` is switched off when the
// craft is flying round something that is not the home planet, because the building lives
// at one longitude on one body and a copy of it orbiting Duna is not a feature.
//
// It is a FILE-SCOPE SINGLE OBJECT whose address is handed to every CraftBody, and the
// bodies borrow it rather than copy it: craftBodySetVab stores the pointer. That is what
// makes `present = false` take effect everywhere at once when the primary changes,
// instead of leaving a stale copy inside each body's collision world.
static VabSite       s_vabSite = { PAD_ANGLE, true };

// 5.2. Resolved ONCE per craft slot at load: the atlas sprite, and the engine's plume
// attachment if the part has one. The per-body sprite lists below are rebuilt from these
// when the groups change, so a staging event never re-runs atlasSpriteIndex's strcmp.
static int   s_slotSprite[CRAFT_PART_MAX];
static vec2  s_slotPlumeAt[CRAFT_PART_MAX];
static float s_slotNozzle[CRAFT_PART_MAX];   // 0 for a part with no engine node

// The draw lists, GROUPED BY BODY: body b's parts are s_craft[s_craftFirst[b] ..
// +s_craftLen[b]). Grouped rather than interleaved because each body has its own transform
// and partDrawBuild takes one transform for a run — and because keeping the runs adjacent is
// what lets every body's parts still go out in ONE C3D_DrawArrays, which is C19.
static PartSprite s_craft[CRAFT_PART_MAX];
static int        s_craftFirst[WORLD_BODY_MAX];
static int        s_craftLen[WORLD_BODY_MAX];
static int        s_craftCount;

// 4.6. One entry per engine. `s_plumeVerts` is what the readout reports: it is the CULL made
// visible, because six vertices per engine when the throttle is up and zero when it is down
// is the only cheap proof C12's two culls are running rather than merely written.
static PlumeSource s_plume[CRAFT_PART_MAX];
static int         s_plumeFirst[WORLD_BODY_MAX];
static int         s_plumeLen[WORLD_BODY_MAX];
static int         s_plumeCount;
static int         s_plumeVerts;

// 8.4. The same proof for the glow layer: six vertices per glowing body and zero for every
// body that is merely warm or off screen. A reentry that reports 0 here has been culled, and
// an ascent that reports 6 has not. `s_heatPx` is the layer's own overdraw charge, summed by
// the same loop so that a body the viewport rejected is charged nothing.
static int         s_heatVerts;
static unsigned    s_heatPx;

// The body the player is flying, or NULL if the craft failed to build. Every accessor at the
// bottom of this file goes through it, so "there is no craft" is expressed once.
static CraftBody *activeBody(void)
{
	return (s_bodyCount > 0 && s_active >= 0 && s_active < s_bodyCount)
	       ? &s_body[s_active] : NULL;
}

// 5.2. Rebuild the per-body draw lists from the craft's CURRENT group ids. Called at load and
// once per staging event — never per frame. O(bodies x parts), which is 4 x 96 integer
// compares at the worst size this scene can reach.
// 7.4b + 8.6. Everything about the scene that is a FUNCTION OF THE CRAFT, recomputed from
// `s_ship`. It was inline in worldInit while there was one way to get a craft; 8.6 gives it a
// second - a world save carries its own design - and two copies of this loop is exactly how a
// rocket restored from a world save would end up drawn with the sprites of the one it replaced.
//
// Returns false only if the atlas manifest is missing a sprite the craft asks for, which is a
// stale build rather than a bad save: re-run tools/gen_atlas.py.
static bool resolveCraftDerived(void)
{
	{
		StageList sl;
		stageListBuild(&s_ship, &sl);
		s_stagePresses = stageListActivationCount(&sl);
	}

	// Sprite indices are resolved ONCE, here. atlasSpriteIndex is a strcmp over the
	// manifest; doing it per frame would put a string compare in the hot path to look
	// up something that cannot change. Nothing here restates a size or a position —
	// the offsets come from the node-derived assembly, the sizes from the atlas.
	for (int i = 0; i < s_ship.count; i++) {
		const Part *p = &s_parts.part[s_ship.part[i].part];
		s_slotSprite[i] = atlasSpriteIndex(p->sprite);
		if (s_slotSprite[i] < 0)
			return false;   // the manifest is stale — re-run tools/gen_atlas.py

		// 4.6. An engine hangs its flame off the node data/parts.txt already named
		// with `engine bottom` — the SAME node phys/craftbody.c pushes thrust
		// through. Reading it from `engine_node` rather than assuming "the bottom of
		// the sprite" is what stops the flame and the force ever pointing different
		// ways once Phase 5 has an engine mounted sideways.
		s_slotNozzle[i] = 0.0f;
		if (p->engine_node >= 0) {
			s_slotPlumeAt[i] = v2Add(s_ship.part[i].offset,
			                         v2Rot(partNodePoint(p, p->engine_node,
			                                             s_ship.part[i].flip != 0),
			                               s_ship.part[i].rot));
			s_slotNozzle[i]  = p->width;
		}
	}

	return true;
}

static void rebuildDrawLists(void)
{
	s_craftCount = 0;
	s_plumeCount = 0;

	for (int b = 0; b < s_bodyCount; b++) {
		s_craftFirst[b] = s_craftCount;
		s_plumeFirst[b] = s_plumeCount;

		for (int i = 0; i < s_ship.count; i++) {
			if (s_ship.part[i].group != s_body[b].group)
				continue;

			// P18: the flip bit rides along, so a fin the player mirrored in the VAB flies
			// looking the way it looked when they built it. It is the LAST field of
			// PartSprite (gfx/partdraw.h), which is what keeps this positional initialiser
			// correct rather than quietly re-assigning the tint.
			s_craft[s_craftCount++] = (PartSprite){
				s_slotSprite[i], s_ship.part[i].offset, s_ship.part[i].rot, 1, 1, 1, 1,
				s_ship.part[i].flip
			};

			if (s_slotNozzle[i] > 0.0f)
				s_plume[s_plumeCount++] = (PlumeSource){
					s_slotPlumeAt[i], s_ship.part[i].rot, s_slotNozzle[i]
				};
		}

		s_craftLen[b] = s_craftCount - s_craftFirst[b];
		s_plumeLen[b] = s_plumeCount - s_plumeFirst[b];
	}
}

// 5.4. Delete body `b`: free its solver and close the gap in every parallel array.
//
// SWAP-REMOVE — the last body is moved down into the hole — rather than a shift, because every
// loop in this file runs 0..s_bodyCount and none of them cares what order the bodies are in.
// A shift would move up to seven CraftBody structs to preserve an order nothing reads.
//
// MOVING A CraftBody BY STRUCT ASSIGNMENT IS SAFE, and that is load-bearing enough to state:
// every pointer it holds points OUTWARD (`world`, `body` and `ground` into Box2D's heap;
// `terrain`, `craft` and `atmo` at objects this file owns), nothing holds a pointer back at
// it, and `b2cAddStaticChain` copies the terrain window's vertices into Box2D rather than
// keeping the `win.xy` array. If a later phase gives Box2D a user-data pointer to a CraftBody,
// this function is where that breaks.
//
// The ACTIVE body is refused outright. Everything above this call already declines to pick it,
// so reaching here with `b == s_active` is a bug, and returning is how it stays one bug instead
// of a scene with no rocket in it.
// 6.1. Put body `b` back into Box2D at the state its conic says it has reached, if it is on
// rails; do nothing if it is not.
//
// Anything that is about to READ or REBUILD a body's Box2D state has to call this first. A
// craft on rails has a frozen Box2D body sitting wherever it was when the conic took over,
// and that may be half an orbit away from where the craft actually is — so a split, a hull
// rebuild or an impulse applied to it would all be applied in the wrong place.
static void railsRelease(int b)
{
	// P24, wave 6 — THE INDEX IS BOUNDED BEFORE IT INDEXES. Every one of today's three call
	// sites passes a body slot that is already in range, so this has never fired; what it
	// buys is that the next one cannot get it wrong quietly. An out-of-range `b` here does
	// not read a stray flag and stop — it reads `rs->on` out of bounds and, if that garbage
	// is non-zero, goes on to WRITE a Box2D state through `&s_body[b]` and then store into
	// `s_bodyOrigin[b]` and `s_bodyRot[b]`, corrupting three parallel arrays at once. That
	// is the difference between a bug that shows up as one wrong rocket and a bug that
	// shows up as the whole world quietly wrong, which is why the guard is worth a compare.
	if (b < 0 || b >= WORLD_BODY_MAX)
		return;

	RailsState *rs = &s_rails[b];
	if (!rs->on)
		return;

	wvec2 r, v;
	float rot;
	railsEval(rs, s_simTime, &r, &v, &rot);
	craftBodySetState(&s_body[b], r, v, rot, rs->spin);
	rs->on = false;
	s_releases++;

#ifdef APSIS_RAILS_PROBE
	// The other half of the seam measurement: what Box2D reports the instant after it has
	// been handed the state, against the state it was handed. This one catches an error the
	// capture side cannot — the physics frame is replanted in craftBodySetState, and a
	// mistake in that transform lands here and nowhere else.
	{
		wvec2 r2, v2;
		craftBodyComState(&s_body[b], &r2, &v2);
		s_probeDPos = (float)wvDist(r2, r);
		s_probeDVel = (float)wvDist(v2, v);
		s_probeAlt  = (float)(wvLen(r) - PRIMARY_R);
		s_probeDir  = -1;
	}
#endif

	s_bodyOrigin[b] = craftBodyOrigin(&s_body[b]);
	s_bodyRot[b]    = craftBodyDrawRot(&s_body[b]);
}

// 8.3. Unpark body `b`, if it is parked. The landing counterpart of railsRelease, and it is
// called in the same places for the same reason: anything about to REBUILD a body has to
// undo the analytic mode first.
//
// It hands the fix back into Box2D exactly as railsRelease hands a conic back, and for the
// identical reason: stepOrRail treats the fix as the authority for where a parked craft is
// (see the parked branch there), so the flag must never be cleared without first making the
// solver's transform agree with it. Today the two are the same number — nothing moves a
// parked body — and writing it this way is what keeps that from becoming a silent assumption.
//
// A REBUILT CRAFT IS A DIFFERENT SHAPE, so it has to earn its landing again: its hull, its
// mass and its contact points have all changed, and the fix that described the old one no
// longer describes it. It settles again within the dwell if it is still standing.
static void unpark(int b)
{
	if (b < 0 || b >= s_bodyCount || !s_landed[b].landed)
		return;

	wvec2 com, vel;
	float rot;
	surfaceFixEval(&s_fix[b], &com, &vel, &rot);
	craftBodySetState(&s_body[b], com, vel, rot, 0.0f);

	s_landed[b] = (LandingState){ 0 };
	s_liftoffs++;
}

static void dropBody(int b)
{
	if (b < 0 || b >= s_bodyCount || b == s_active)
		return;

	// Keep 5.3's break tally before the body carrying it stops existing — see worldBreakTotal.
	s_breaksGone += craftBodyBreakTotal(&s_body[b]);

	craftBodyExit(&s_body[b]);

	const int last = s_bodyCount - 1;
	if (b != last) {
		s_body[b]       = s_body[last];
		s_bodyOrigin[b] = s_bodyOrigin[last];
		s_bodyRot[b]    = s_bodyRot[last];
		s_bodyAge[b]    = s_bodyAge[last];
		s_rails[b]      = s_rails[last];   // 6.1. The rails follow the body, not the slot.
		s_landed[b]     = s_landed[last];  // 8.3. And so does the landing, for the same reason.
		s_fix[b]        = s_fix[last];
		s_heat[b]       = s_heat[last];       // 8.4. And so does the heat.
		s_heatBreak[b]  = s_heatBreak[last];
		if (s_active == last)
			s_active = b;
	}

	s_bodyCount--;
	s_despawns++;

	// The deleted body's parts keep their group id in s_ship. Nothing draws them — every draw
	// and physics loop is filtered by a LIVE body's group — and no id is ever reused, because
	// sim/staging.c allocates the next one up. Deleting them from the craft would mean
	// renumbering every part above them, which is a change to the craft graph that the editor
	// (Phase 7) has to own rather than a despawn.
	rebuildDrawLists();
}

// 5.4. One DebrisInfo per body, in slot order, for sim/debris.h.
//
// The screen test is `viewportAccepts` on the body's bounding circle — the same predicate the
// parts and the plumes use (sim/viewport.h), so a body is "off screen" here exactly when every
// one of its parts would have been rejected by partDrawBuild. Using a second, looser test
// would despawn something that is still being drawn.
static int buildDebris(DebrisInfo *out)
{
	const float mpp = (float)s_cam.mpp;

	for (int b = 0; b < s_bodyCount; b++) {
		const wvec2 d     = wvSub(s_bodyOrigin[b], s_cam.pos);
		const vec2  local = v2((float)d.x, (float)d.y);
		const vec2  c     = cameraProject(&s_cam, local);

		// Metres to pixels by hand rather than through cameraProject, because a RADIUS has no
		// direction to project: the camera's rotation would turn it into a point offset.
		const float r_px = craftGroupRadius(&s_ship, s_body[b].group) / mpp;

		out[b].age       = s_bodyAge[b];
		out[b].on_screen = viewportAccepts(c, r_px, APSIS_TOP_W, APSIS_TOP_H);
		out[b].active    = (b == s_active);
		out[b].altitude  = craftBodyAltitude(&s_body[b]);
	}

	return s_bodyCount;
}

// 5.4. Delete everything that has left both the screen and the atmosphere (C16).
//
// ONE AT A TIME, re-sweeping after each. `dropBody` swap-removes, so any index list built
// before a deletion is stale the moment one happens — and a stale index here would free the
// wrong body. Re-running the sweep costs eight projections on a frame where something was
// already being deleted, and it is obviously correct, which the alternative (patching the
// remaining indices around the swap) is not.
//
// Returns how many went. Zero on almost every frame.
static int expireDebris(void)
{
	if (s_bodyCount <= 1)
		return 0;   // only the flown body exists, and it is exempt — nothing to sweep

	int gone = 0;

	for (int guard = 0; guard < WORLD_BODY_MAX; guard++) {
		DebrisInfo info[WORLD_BODY_MAX];
		const int  n = buildDebris(info);

		int slot;
		if (debrisExpired(info, n, (float)s_atmo.height, &slot, 1) < 1)
			break;

		dropBody(slot);
		gone++;
	}

	return gone;
}

// 5.4. Make one slot free for a body that is about to be created, by evicting the oldest loose
// one. Returns false only if there is nothing to evict — i.e. the array is full of the active
// body, which cannot happen with WORLD_BODY_MAX above 1.
//
// The caller must re-read anything it holds by index or by pointer afterwards: an eviction
// swap-removes and can move any body, including the one the caller was looking at.
static bool makeRoom(void)
{
	if (s_bodyCount < WORLD_BODY_MAX)
		return true;

	DebrisInfo info[WORLD_BODY_MAX];
	const int  n = buildDebris(info);

	const int oldest = debrisOldest(info, n);
	if (oldest < 0)
		return false;

	dropBody(oldest);
	return true;
}

// 5.2. Fire the next decoupler on the body the player is flying.
//
// ORDER IS LOAD-BEARING and every step of it is commented in phys/craftbody.h:
//   1. work out which decoupler, BEFORE anything moves;
//   2. move the parts (sim/staging.c);
//   3. split off the new body — it reads its velocity from the OLD, un-rebuilt body, which
//      is the last moment the two halves were one rigid object;
//   4. rebuild the body being flown, now that it is smaller;
//   5. push the two apart.
//
// Returns false and puts the group ids back if any of it is refused, so a failed staging
// leaves a flyable rocket rather than a craft whose parts belong to a body that does not
// exist.
static bool fireOneStage(void)
{
	// 5.4. Evict BEFORE anything is read by index or by pointer: makeRoom can move any body,
	// so `activeBody()` below has to be fetched after it, not before. Until 5.4 a full array
	// meant the decoupler silently did nothing.
	if (!makeRoom())
		return false;

	CraftBody *src = activeBody();
	if (!src)
		return false;

	// 6.1. A craft on rails is not where its Box2D body thinks it is — the body has been
	// frozen wherever it was when the conic took over, possibly half an orbit ago. Every
	// step below reads that body: the split copies its velocity, the rebuild recomputes its
	// hull around its transform, the separation impulse is applied to it. So the craft comes
	// OFF rails first and both halves are integrated from this frame on. Each of them asks
	// for rails again next frame, on its own state, which is the correct answer anyway —
	// they are two orbits now, not one.
	railsRelease(s_active);
	unpark(s_active);   // 8.3. Same reason, one mode down: a rebuilt craft is a new shape.

	const int slot = stagingNext(&s_ship, src->group);
	if (slot < 0)
		return false;

	// P20's separation puff, MEASURED HERE AND SPAWNED AT THE BOTTOM — before step 2 moves
	// anything. The seam is the decoupler's own centre, and its world position is craft space
	// through the body's transform, exactly the way gfx/partdraw.c places the part's sprite:
	// origin + rot(offset). Taken now because `craftBodyRebuild` below recomputes the body's
	// centre of mass around a craft that is a stage shorter, and reading the origin after that
	// would put the puff wherever the arithmetic landed rather than where the joint was.
	//
	// It is only STORED here. The actual sepfxSpawn is after craftBodySeparate has succeeded,
	// because the two failure paths below put the group ids back and return false, and a puff
	// of gas from a separation that did not happen is worse than no puff at all.
	const CraftPart *seam    = &s_ship.part[slot];
	const float      seamRot = craftBodyDrawRot(src) + seam->rot;
	const vec2       seamOff = v2Rot(seam->offset, craftBodyDrawRot(src));
	const wvec2      seamPos = wvAdd(craftBodyOrigin(src),
	                                 wv((double)seamOff.x, (double)seamOff.y));

	const int from = src->group;
	const int g    = stagingFire(&s_ship, slot);
	if (g < 0)
		return false;

	CraftBody *dst = &s_body[s_bodyCount];
	if (!craftBodySplit(dst, src, g)) {
		craftGroupAssignSubtreeFrom(&s_ship, slot, g, from);
		return false;
	}
	if (!craftBodyRebuild(src)) {
		// P24, SPLIT OUT FROM THE `||` ABOVE because the two failures need different
		// cleanup and the short-circuit hid that. craftBodySplit tidies up after itself on
		// every one of its own failure paths; what it does NOT do is undo a split that
		// SUCCEEDED, and this arm is exactly that case — `dst` holds a live Box2D world and
		// body, `s_bodyCount` was never incremented, and the rollback below then pointed
		// the parts back at `src`. The world was orphaned: nothing had a handle to it and
		// worldExit's loop only walks up to s_bodyCount, so it was never destroyed.
		//
		// src itself is fine to keep flying — since P24 a refused compileGroup leaves the
		// old body untouched (see phys/craftbody.c), so this is a separation that did not
		// happen rather than a craft that lost its hull.
		craftBodyExit(dst);
		craftGroupAssignSubtreeFrom(&s_ship, slot, g, from);
		return false;
	}
	s_bodyAge[s_bodyCount]  = s_bodySeq++;
	s_rails[s_bodyCount].on = false;   // 6.1. It asks for rails on its own next frame.
	s_landed[s_bodyCount]   = (LandingState){ 0 };   // 8.3. And it is airborne until it settles.
	s_heat[s_bodyCount]     = heatInherit(&s_heat[s_active]);   // 8.4. It leaves as hot as it was.
	s_heatBreak[s_bodyCount] = false;
	s_bodyCount++;

	// The impulse is the decoupler's own `separate` figure from data/parts.txt, and the axis
	// is that part's rotation within the craft — so how hard stages part is a data decision.
	const Part *d = &s_parts.part[s_ship.part[slot].part];
	craftBodySeparate(src, dst, d->sep_impulse, s_ship.part[slot].rot);

	// P20. The stage has actually let go, so now the gas can be seen leaving. Scaled by the
	// decoupler's own WIDTH — the same number data/parts.txt uses to draw it — so a 3.75 m
	// separator makes a bigger bang than a probe-sized one without a second field to tune.
	sepfxSpawn(&s_sepfx, seamPos, seamRot, d->width);

	rebuildDrawLists();
	return true;
}

// 7.4b — ONE PRESS, AND THE FIRST PLACE `stage_link` IS ACTED ON.
//
// 7.3 added a flag to each decoupler meaning "fire me on the same press as the stage before
// me" and 7.4a taught the save file to carry it. Nothing had ever read it: PLAN.md's phases
// build the configuration before the thing configured, so until a craft could be saved and
// flown there was no press to merge. This is that press.
//
// It does NOT build a StageList. sim/stagelist.h derives the order by sorting decouplers by
// depth, and stagingNext picks the deepest one — the same rule, so asking stagingNext again
// after each cut walks the same sequence the panel drew, without a 500-byte StageList on the
// stack of a frame that is already splitting a rigid body. The panel and the button cannot
// disagree because they are reading the same field off the same part.
//
// The cap is STAGE_MAX and not "until it stops": every iteration is a decoupler that has left
// the craft, so the loop is already finite, but a craft is a file the player can hand-edit and
// a bound that does not depend on the data being sane is worth four bytes.
//
// Returns how many stages went, 0 if the press did nothing.
static int fireStage(void)
{
	if (!fireOneStage())
		return 0;

	int fired = 1;
	while (fired < STAGE_MAX) {
		const CraftBody *src = activeBody();
		if (!src)
			break;

		// The NEXT decoupler's own flag decides whether it goes now or on the following press.
		const int nxt = stagingNext(&s_ship, src->group);
		if (nxt < 0 || !s_ship.part[nxt].stage_link)
			break;

		if (!fireOneStage())
			break;   // out of body slots, or a split that refused — the rest waits for a press
		fired++;
	}
	return fired;
}

// 5.3. Act on a join that failed under load, on any body — not just the one being flown.
//
// It is the SAME five steps fireStage takes, in the same order and for the same reasons, with
// two differences and no others:
//
//   * `stagingSplitAt` instead of `stagingFire`, because the part whose join gave way is
//     almost never a decoupler and `stagingFire` would refuse it. Both end in the same cut —
//     see sim/staging.h on why that function exists.
//   * NO SEPARATION IMPULSE. A decoupler pushes because it is a spring; a weld that snaps
//     does not. The two halves leave at the velocity they already had, and whatever pulled
//     them apart hard enough to break the join keeps doing it.
//
// One join per body per frame, which is what phys/craftbody.h caps the report at. Runs after
// every body has stepped, never inside the loop, so a body added here is not stepped twice on
// the frame it appears.
//
// Returns how many cuts were actually made — 0 on every frame of a flight that does not end
// badly.
// 8.4. Which join a burn-up takes out. The HIGHEST-numbered non-root slot in the group —
// which, by sim/craft.h's invariant that a part's parent is always a LOWER index, is a leaf:
// the piece furthest out along the attachment tree. A craft coming apart in the air therefore
// sheds its extremities first and works inward, which is both what a real vehicle does and
// the only order that does not need a subtree size computed for every candidate.
//
// Returns -1 for a group with nothing but its root left. That is not a failure — it is a
// single part, there is no join to break, and the body simply stays hot.
static int heatBreakSlot(int group)
{
	const int root = craftGroupRoot(&s_ship, group);
	for (int slot = s_ship.count - 1; slot >= 0; slot--) {
		if (s_ship.part[slot].group == group && slot != root)
			return slot;
	}
	return -1;
}

static int breakJoints(void)
{
	int made = 0;

	// s_bodyCount grows inside this loop; the bound is read fresh each turn on purpose, so a
	// body created by a break can itself break on a LATER frame but not on this one (it has
	// not stepped, so its `breaks` is zero and it would be skipped anyway).
	for (int b = 0; b < s_bodyCount; b++) {
		// 6.1. A body on rails has no solver, no contacts and no measured acceleration, so it
		// has no loads and nothing to break. Skipping it explicitly rather than relying on its
		// `breaks` still holding the zero from its last real step: that zero is true today and
		// would stop being true the moment anything else wrote to the field.
		// 8.3. A parked body has no solver either, for exactly the same reason and with
		// exactly the same consequence: no contacts, no measured acceleration, no loads.
		if (s_rails[b].on || s_landed[b].landed)
			continue;

		// 5.3's overloaded join first. It outranks a burn-up because it is the more specific
		// answer to "which join gave way": the solver measured a force on that exact one.
		int slot = craftBodyBrokenJoint(&s_body[b], 0);
		if (slot < 0 && !s_heatBreak[b])
			continue;

		// 5.4. A full array used to mean the join silently held, which on screen is a rocket
		// that hits the ground and bounces. Now the oldest piece of wreckage makes room.
		//
		// RESTART THE SWEEP after an eviction: makeRoom swap-removes, so `b` may now be a
		// different body and any pointer into s_body is stale. Restarting is bounded — each
		// one costs a body — and re-reading a break that has already been acted on is
		// harmless, because stagingSplitAt refuses a slot that is already a group root.
		//
		// 8.4. This test is BEFORE the burn-up flag is consumed, so an eviction cannot swallow
		// a burn-up: the flag survives the restart and is acted on next time round.
		if (s_bodyCount >= WORLD_BODY_MAX) {
			if (!makeRoom())
				break;
			b = -1;
			continue;
		}

		// 8.4. No overloaded join, so this is a burn-up. The flag is consumed HERE, whether or
		// not a slot is found and whether or not the cut goes through, so it is a one-frame
		// handshake that can never latch into a body shedding a joint every frame forever.
		const bool heat = (slot < 0);
		if (heat) {
			s_heatBreak[b] = false;
			slot = heatBreakSlot(s_body[b].group);
			if (slot < 0)
				continue;   // a single part: no join to break, and it just stays hot
		}

		CraftBody *src = &s_body[b];

		const int from = src->group;
		const int g    = stagingSplitAt(&s_ship, slot);
		if (g < 0)
			continue;   // the group's own root: nothing below it to leave with

		CraftBody *dst = &s_body[s_bodyCount];
		if (!craftBodySplit(dst, src, g)) {
			// Same rollback as fireStage: put the parts back where they were, so a refused
			// break leaves a flyable rocket rather than parts owned by a body that does not
			// exist. See sim/staging.h.
			craftGroupAssignSubtreeFrom(&s_ship, slot, g, from);
			continue;
		}
		if (!craftBodyRebuild(src)) {
			// P24. The same orphaned Box2D world fireOneStage had, for the same reason —
			// see the twin of this block there. A successful split that is then rolled back
			// has to be undone by hand; nothing else holds a handle to dst's world.
			craftBodyExit(dst);
			craftGroupAssignSubtreeFrom(&s_ship, slot, g, from);
			continue;
		}
		s_bodyAge[s_bodyCount]   = s_bodySeq++;
		s_rails[s_bodyCount].on  = false;   // 6.1. It asks for rails on its own next frame.
		s_landed[s_bodyCount]    = (LandingState){ 0 };   // 8.3. Wreckage is airborne until it settles.
		s_heat[s_bodyCount]      = heatInherit(&s_heat[b]);   // 8.4. And it leaves as hot as it was.
		s_heatBreak[s_bodyCount] = false;
		s_bodyCount++;
		made++;

		// 8.4. Consume the burn-up rather than latch it, and only once a cut has actually been
		// made. A body still above fail_t raises its own HEAT_BURNUP again next frame and sheds
		// another joint, so a craft that stays too hot comes apart COMPLETELY, one joint a
		// frame, rather than splitting once. A body that has cooled below fail_t never raises
		// it again. Either way the cascade is bounded by the number of joins the body has:
		// heatBreakSlot returns -1 for a single part, and `s_burnups` therefore counts real
		// destructions rather than running away on a lone glowing tank.
		if (heat)
			s_heat[b].failed = false;

		// The pieces the break created need their draw transforms before the frame draws
		// them; every other body already got these at the end of its own step.
		s_bodyOrigin[b] = craftBodyOrigin(src);
		s_bodyRot[b]    = craftBodyDrawRot(src);
		s_bodyOrigin[s_bodyCount - 1] = craftBodyOrigin(dst);
		s_bodyRot[s_bodyCount - 1]    = craftBodyDrawRot(dst);
	}

	if (made > 0)
		rebuildDrawLists();
	return made;
}

static void push(float x, float y, float u, float v, float r, float g, float b, float a)
{
	if (s_used >= MAX_VERTS)
		return;
	Vertex *o = &s_vbo[s_used++];
	o->x = x;  o->y = y;
	o->u = u;  o->v = v;
	o->colour = vertexPackRGBA(r, g, b, a);
}

// Camera pixels (origin at the screen centre, +y up) to the renderer's screen pixels
// (origin bottom-left), which is what Mtx_OrthoTilt(0..W, 0..H) expects.
static inline float toScreenX(float px) { return px + (float)APSIS_TOP_W * 0.5f; }
static inline float toScreenY(float py) { return py + (float)APSIS_TOP_H * 0.5f; }

// -------------------------------------------------------------------------------
// 8.2. Changing which body the flight frame is about.
// -------------------------------------------------------------------------------
//
// Everything in this file that is not the map works in the PRIMARY'S PLANET FRAME: the
// camera position is a radius vector from its centre, the terrain is its surface, the
// atmosphere is its air, and every conic in `s_rails` is about its mu. Until 8.2 that body
// was Earth and was chosen at init; a craft that flew to the Moon arrived at a place the
// scene had no way to describe.
//
// This is the whole of the change. `s_terrain` and `s_atmo` are re-initialised IN PLACE, so
// every pointer already handed out to them — `cb->terrain` and `cb->atmo` inside each of the
// eight CraftBodies, `s_cam`'s floor context, the terrain cache's own back-pointer — stays
// valid and starts describing the new body on the next line. That is why they are singletons
// and not per-body allocations: the alternative is eight pointer fix-ups that must all be
// remembered, and forgetting one leaves a rocket standing on a planet it has left.
//
// WHAT IS DELIBERATELY NOT RE-RUN: dayNightInit. `SUN_ANGLE` is 0.0 and 3.7 states the sun
// does not move, so the terminator has no body dependence to update — the lit hemisphere at
// the Moon is the same +x hemisphere it is at Earth. Making the sun's direction follow the
// body's true position about the Sun would be a real improvement and would also change
// Earth's lighting, which 8.1 was careful to leave bit-identical. It is not in 8.2's scope.
static void adoptPrimary(int body)
{
	const BodyDef *def = bodiesGet(body);
	if (!def)
		return;

	s_primary = body;

	// VAB (P17). The launch site exists at ONE longitude on ONE planet. Set here rather
	// than at the call sites for the same argument the ARRIVED note below makes: this
	// function is the definition of "the craft is at this body now", so boot, restore and
	// SOI hand-off all get the same answer, and a craft that flies to the Moon does not
	// find a second assembly building waiting for it at the Moon's zero longitude.
	//
	// The bodies read this through the pointer they were handed, so switching it off here
	// is enough — the next frame's range gate sees `present == false` and takes the static
	// chain back out of whichever collision world still had it.
	s_vabSite.present = (body == BODY_EARTH);

	// 8.5. ARRIVED. Here rather than at the two call sites because this function IS the
	// definition of "the craft is at this body now" — worldInit and handOffSOI both reach
	// the scene through it, so an arrival cannot be recorded by one and missed by the other.
	// Earth is earned on frame one, at t = 0, which is correct: the player IS at Earth.
	missionEarn(&s_mission, body, MISSION_ARRIVED, s_simTime);

	bodyInitTerrain(def, &s_terrain);
	bodyInitAtmosphere(def, &s_atmo);

	// mu is the one number neither struct carries. `bodyMu` is g * r^2 on the row's own
	// two figures, which at Earth is 9.81 * 318550^2 — exactly the constant WORLD_MU used
	// to fold to, so flight at Earth is unchanged.
	s_primaryMu = bodyMu(def);

	// The cache holds arcs of the OLD planet's surface and there is no way to tell them
	// apart from the new one's; re-initialising is what throws them away. It is also the
	// single most expensive thing a hand-off does, and 8.2f measures it.
	terrainCacheInit(s_cache, &s_terrain, BASE_CHUNKS);

	// 6.1's boundary follows the air — BUT IT MUST ALSO CLEAR THE GROUND, and 8.2 shipped
	// with only the first half of that. It is fixed here because 8.3 is the phase that first
	// tries to land somewhere other than Earth, and it is the reason a lunar landing could
	// not work at all.
	//
	// `atmo_top` was `s_atmo.height` alone. An airless body's height is 0, so rails there
	// began at altitude ZERO — and altitude is measured from the REFERENCE radius, not from
	// the terrain. The Moon's relief runs to about +3,050 m, so a craft descending onto
	// anything higher than the reference sphere stayed on rails, on a conic with no ground in
	// it, and flew straight through the mountain. Only a craft aiming at a basin more than
	// RAILS_MARGIN below the reference radius ever came off rails in time.
	//
	// The floor is now the higher of the air and the highest terrain the body has, so the
	// release always happens above every peak. At Earth the air is 50,000 m and the terrain
	// reaches 12,367 m, so the maximum is still 50,000 and EARTH IS UNCHANGED — 8.1's and
	// 8.2's measurements stand. At the Moon it becomes 3,050 m: capture above 3,550, release
	// below 2,550, both clear of the surface everywhere.
	//
	// terrainMaxHeight is the body's GLOBAL maximum rather than the relief under the craft,
	// which is conservative on purpose: the alternative is a boundary that moves as the craft
	// flies over hills, and a hysteresis whose threshold moves is not a hysteresis.
	{
		const double air  = s_atmo.height;
		const double rock = (double)terrainMaxHeight(&s_terrain);
		s_railsPolicy.atmo_top = (air > rock) ? air : rock;
	}
}

// 8.2d. HOW FAR OUT THE VIEW HAS TO REACH at the current primary, in metres from its
// centre. One number, used for both the camera's hard radius backstop and the far end of
// its zoom range, so the two cannot disagree about what "as far out as it goes" means.
//
// It was 40,000,000 m, flat, and Earth-shaped: enough to hold the Moon's 19.2 Mm orbit and
// nothing else, which was correct while Earth was the only body a craft could be at.
//
// THE SOI IS THE RIGHT BOUND for anything that has one. Past its own sphere the craft is
// not here any more — handOffSOI has taken it somewhere else — so there is nothing beyond
// that boundary for this frame to show, and stopping there is what keeps the Moon's view
// (SOI 3.3 Mm) from being the same view as Earth's (46.2 Mm).
//
// THE ROOT HAS NO SPHERE. soi.h gives it HUGE_VAL precisely so that no arithmetic can
// exceed it, which makes it useless as a distance. The system itself is the bound instead:
// the apoapsis of the outermost thing orbiting it. At the Sun that is Mars at 12.5 Gm, and
// the `radius * 4.0` floor is only there so a root with no children still returns something
// finite rather than its own surface.
static double primaryOuterRadius(void)
{
	const Body *prim = &s_system.bodies[s_primary];

	if (prim->parent >= 0)
		return prim->soi;

	double outer = prim->radius * 4.0;
	for (int i = 0; i < s_system.count; i++) {
		if (s_system.bodies[i].parent != s_primary)
			continue;

		const Orbit *o = &s_system.bodies[i].orbit;
		const double apo = o->a * (1.0 + o->e);
		if (apo > outer)
			outer = apo;
	}

	return outer * 1.2;
}

// The camera limits that depend on which body this is, and so have to follow it.
//
// Separate from adoptPrimary only because of an ordering knot at init: `cameraInit` needs
// PRIMARY_R to place the camera, so the terrain has to exist first, and this needs the
// camera to exist — cameraFitRadius reads the screen size off it. Both call sites call the
// two in the same order, one line apart.
//
// `cameraSetFloor` is NOT here. Its context pointer is `&s_terrain`, which adoptPrimary
// re-fills in place and never moves, so the floor already follows the body without being
// told.
static void primaryCameraRange(void)
{
	const double outer = primaryOuterRadius();

	// r_min is a hard backstop at the deepest the terrain can ever reach, so a camera with
	// no floor still cannot walk to the planet centre. The floor set at init is what
	// actually stops the eye, and it follows the ground.
	cameraSetRadiusRange(&s_cam,
	                     PRIMARY_R + (double)terrainMinHeight(&s_terrain),
	                     PRIMARY_R + outer);

	cameraSetZoomRange(&s_cam, MPP_NEAR,
	                   cameraFitRadius(&s_cam, PRIMARY_R + outer, MPP_FIT_MARGIN));
}

// 8.6. Build the world the game starts with: the player's saved rocket (or the fallback
// stack), on the pad, at t = 0, with nothing on rails, nothing hot and no warp.
//
// It was inline in worldInit until 8.6, and it is a function now because there are two ways
// for a boot to end up here - a fresh start, and a world save that parsed but could not be
// BUILT. The second one needs a playable scene to fall back to, and the only honest fallback
// is the one a fresh start would have given.
//
// It tears down whatever bodies exist first, so calling it twice is safe. That matters: the
// recovery path calls it on a scene applyWorld has already half-populated.
// P24, wave 6. Defined beside the docking statics it clears, ~1300 lines below; called from
// buildFreshWorld and worldInit, which are both above them. See the definition for why each
// one had to be cleared.
//
// P24, wave 7 — MOVED UP from just above worldInit, because buildFreshWorld now needs it too
// and sits earlier in the file. Nothing else changed about it.
static void dockingSceneReset(void);

static bool buildFreshWorld(void)
{
	// DOCKING (P7): a fresh world has never docked anything, even if the flight
	// it replaces had.
	//
	// P24, wave 7 — dockingLinksClear() ALONE WAS NOT ENOUGH, and the comment above is
	// exactly why the gap survived: it says "a fresh world has never docked anything", which
	// is true, and then clears only the PERSISTED link table. The in-progress docking state —
	// s_dockWeld (a soft dock that has been armed but not yet welded) and s_dockJoined — lives
	// in separate statics that this function never touched.
	//
	// That did not matter while buildFreshWorld was only ever reached from worldInit, which
	// calls dockingSceneReset() a few lines before it. This wave added a SECOND caller: the
	// destroyCrashed() respawn in worldUpdate, which rebuilds the world mid-session with no
	// worldInit in between. The two features were written independently and never reconciled.
	//
	// What it costs: dockingBodyOfGroup matches purely on the `.group` id, with no generation
	// or epoch to tell an old group 3 from a new one. So a player carrying an armed-but-unwelded
	// dock between two groups elsewhere in the scene, whose ACTIVE craft is then destroyed hard
	// enough to respawn, keeps those stale ids — and the moment ordinary staging recreates the
	// same group numbers in the NEW flight, dockingStep's resume branch finds both ids live and
	// blends the velocity and spin of two completely unrelated bodies through craftBodySetMotion.
	// That is the precise corruption the note above dockingSceneReset calls "far worse", already
	// fixed once for the return-to-title path and missed here.
	//
	// Calling the whole reset rather than hand-clearing the two statics: a second hand-written
	// copy of that list is a second place to forget the next static someone adds, which is the
	// mistake being repaired right now. It is ADDED BESIDE the original call, not instead of
	// it: dockingSceneReset clears s_dockWeld and s_dockJoined and nothing else, so dropping
	// dockingLinksClear() here would have traded this bug for the persisted link table
	// surviving a respawn — the same class of defect, pointed the other way.
	dockingLinksClear();
	dockingSceneReset();

	// P24, wave 7 — AND THE ASTRONAUT, for the identical reason. evaReset is called at all
	// three of the other places a flight can begin (applyWorld, worldInit, handOffSOI) and not
	// here. A player who is OUTSIDE the craft when it is destroyed keeps s_eva.on set across
	// the respawn, so the camera-follow branch goes on tracking a phantom astronaut — and
	// unlike the rocket-follow branch beside it, which re-seeds itself whenever there is
	// nothing to follow, the EVA branch has no self-correction. Flight controls stay gated off
	// behind `flying = !s_eva.on`, and re-boarding needs the astronaut within EVA_BOARD_M of
	// the new craft, which spawns at the pad while the astronaut is wherever they died. The
	// player is left walking a ghost with no way back into their own rocket short of quitting
	// to the title, which is the one path that already reset this.
	evaReset(&s_eva);
	s_evaFollowSeeded = false;
	s_evaDenied       = 0;

	for (int b = 0; b < s_bodyCount; b++)
		craftBodyExit(&s_body[b]);
	s_bodyCount = 0;
	s_active    = 0;

	// 7.4b. THE PLAYER'S OWN ROCKET COMES FIRST. If the editor has written a craft to
	// sdmc:/apsis/craft.txt, that is what launches; the stack below is what flies when it
	// has not, which is every first run and every run after the file is deleted.
	//
	// The fallback is kept rather than replaced by an empty pad for two reasons. Every
	// frame figure from 4.x to 6.x was measured on this exact craft, so deleting it would
	// silently invalidate the baselines those phases are verified against — and a build
	// that cannot fly until the player has built something is a build where a regression in
	// flight cannot be reproduced without first driving the editor.
	//
	// An EMPTY saved craft counts as no save. craftFileParse accepts a header-only file,
	// and launching nothing would look exactly like the load having failed.
	craftInit(&s_ship, &s_parts);
	s_shipFromSave = craftStoreLoad(&s_ship, &s_parts) && s_ship.count > 0;

	if (!s_shipFromSave) {
		craftInit(&s_ship, &s_parts);
		if (craftSetRoot(&s_ship, "rcs_block") < 0)
			return false;
		if (craftAttach(&s_ship, "tank_small", 0, "bottom", "top") < 0)
			return false;
		if (craftAttach(&s_ship, "engine_small", 1, "bottom", "top") < 0)
			return false;
		if (craftAttach(&s_ship, "decoupler_small", 2, "bottom", "top") < 0)
			return false;
		if (craftAttach(&s_ship, "tank_small", 3, "bottom", "top") < 0)
			return false;
		if (craftAttach(&s_ship, "engine_small", 4, "bottom", "top") < 0)
			return false;
	}

	if (!resolveCraftDerived())
		return false;

	// 5.1. One body per welded group. The pad craft has one group until the decoupler
	// fires; 5.2's fireStage adds the second body and the array holds both.
	if (!craftBodyInit(&s_body[0], &s_ship, &s_terrain, &s_atmo,
	                   PAD_ANGLE, CRAFT_DROP, CRAFT_GROUP_ROOT))
		return false;
	s_bodyCount = 1;
	s_active    = 0;

	// VAB (P17). Handed to body 0 only: every body below is made by craftBodySplit, which
	// copies the site pointer across (and NOT the Box2D handle, which belongs to one world).
	// The building materialises in a body's collision world when that body comes within
	// VAB_NEAR_M of it and is taken back out when it leaves, so a craft in orbit is not
	// paying for a static chain it cannot reach.
	craftBodySetVab(&s_body[0], &s_vabSite);

	// 5.4. The flown body takes age 0 and the sequence starts at 1. It is never expired or
	// evicted, so its age is only ever read as "not the oldest loose one" — but leaving it
	// at whatever was in .bss would make that a coincidence rather than a fact.
	s_bodyAge[0] = 0;
	s_bodySeq    = 1;
	s_despawns   = 0;
	s_breaksGone = 0;
	s_switches   = 0;   // 6.6

	// P24, wave 6 — SLOT 0's LANDED STATE WAS NEVER RESET HERE. Every other place in this
	// file that populates a body slot clears s_landed/s_fix/s_bodyOrigin/s_bodyRot for the
	// slot it just wrote — the free-placement loop below, fireOneStage, breakJoints, and the
	// restore path in applyWorld all do it — and this function populated slot 0 and then
	// skipped it. That is reachable, not theoretical: applyWorld can fail PARTWAY THROUGH,
	// after it has already written s_landed[0] = true for the world it was trying to load,
	// and its own recovery path calls straight into buildFreshWorld (see the comment above
	// this function). Without this reset, the brand-new pad rocket that buildFreshWorld just
	// created in slot 0 inherited that stale `landed = true` and the previous world's
	// SurfaceFix along with it — a fresh craft on the pad, treated as already parked against
	// ground that belongs to a world which no longer exists.
	s_landed[0]     = (LandingState){ 0 };
	s_fix[0]        = (SurfaceFix){ 0 };
	s_bodyOrigin[0] = craftBodyOrigin(&s_body[0]);
	s_bodyRot[0]    = craftBodyDrawRot(&s_body[0]);

	// 6.1. The clock starts at zero and nothing is on rails: the craft is on the pad,
	// which is the one place in the scene where being on rails is definitely wrong.
	s_simTime  = 0.0;
	s_captures = 0;
	s_releases = 0;
	for (int i = 0; i < WORLD_BODY_MAX; i++)
		s_rails[i].on = false;

	// P24, wave 7 — FOUR MORE SESSION COUNTERS THAT THIS FUNCTION FORGOT. It resets eight
	// of them (s_despawns, s_breaksGone, s_switches above; s_captures, s_releases here;
	// s_burnups below; s_warpLevel, s_warpMax at the end) and skipped exactly these four.
	// They are read by the HUD, so a rocket sitting on the pad with nothing flown reported
	// the PREVIOUS flight's touchdown, liftoff and SOI-transition counts as if they were
	// its own — the numbers are the whole point of the readout, and stale numbers are worse
	// than an absent readout because they look like data.
	//
	// Reachable the ordinary way, not just through a failed load: main.c's scene loop
	// (`while (scene >= 0)`) re-enters the world scene in the SAME process, so every
	// file-scope static in this file survives from one flight to the next. Fly, land,
	// return to the builder, launch again — the second flight starts with `TD 1`.
	s_touchdowns = 0;
	s_liftoffs   = 0;
	s_soiEnters  = 0;
	s_soiExits   = 0;

	// P24, wave 7 — AND THE PLANNED BURN, which is not a counter but is the same omission
	// with a bigger consequence. s_node is written wholesale by exactly one function,
	// applyWorld (the restore path); neither this function nor worldInit ever touched it.
	// So a manoeuvre node planned on a previous flight — or carried in by a save that then
	// failed to load and fell back here — stayed live: worldNodeActive() kept answering
	// true, and the map and HUD drew a planned burn belonging to a craft and an orbit that
	// no longer exist, on a rocket still bolted to the pad. Zeroing it makes "a fresh world
	// has no plan in it" true by construction rather than by luck.
	s_node = (ManoeuvreNode){ 0 };

	// 8.4. Nothing is hot on the pad. Every slot is cleared and not just the live one,
	// because a body spawned later inherits from a slot that must already be sane.
	//
	// The POLICY is not set here - worldInit sets it, before either path runs. It used to
	// be set here, and 8.6's restore path does not come through this function: a restored
	// world therefore flew with a zeroed HeatPolicy, whose destruction limit is 0 K, and
	// the 0.000863 K the save had faithfully carried was already over it. The two-boot
	// test read `bodies 5 ... b9` two seconds after a load - the rocket destroyed by its
	// own heat model, five parts, nine burn-up events, with `brk 0` proving no joint had
	// failed. A per-scene constant belongs where every path can see it.
	s_burnups    = 0;
	for (int i = 0; i < WORLD_BODY_MAX; i++) {
		s_heat[i]      = (HeatState){ 0 };
		s_heatBreak[i] = false;
	}

	// FREE PLACEMENT. Islands the editor left detached are their own welded groups, and
	// each one launches as its own body beside the rocket — craftBodySplit continues
	// body 0's motion, which on the pad is rest, so an island spawns where it was built
	// and settles under gravity exactly like a separated booster. The editor's group cap
	// (static assert above) guarantees every island finds a body slot.
	for (int g = 1; g < CRAFT_GROUP_MAX && s_bodyCount < WORLD_BODY_MAX; g++) {
		if (craftGroupCount(&s_ship, g) < 1)
			continue;
		if (!craftBodySplit(&s_body[s_bodyCount], &s_body[0], g))
			return false;

		s_bodyAge[s_bodyCount]   = s_bodySeq++;
		s_rails[s_bodyCount].on  = false;
		s_landed[s_bodyCount]    = (LandingState){ 0 };   // airborne until it settles
		s_heat[s_bodyCount]      = heatInherit(&s_heat[0]);   // cold: nothing has flown yet
		s_heatBreak[s_bodyCount] = false;
		s_bodyOrigin[s_bodyCount] = craftBodyOrigin(&s_body[s_bodyCount]);
		s_bodyRot[s_bodyCount]    = craftBodyDrawRot(&s_body[s_bodyCount]);
		s_bodyCount++;
	}

	// 6.4. Real time, and it stays there until the player asks otherwise. A scene that
	// started warped would advance the clock before the first frame had been drawn.
	s_warpLevel = 0;
	s_warpMax   = 0;

	return true;
}

// ---------------------------------------------------------------------------
// DESTRUCTION (P17) — the pass that answers a crash with a fireball.
//
// WHY IT IS A SEPARATE SWEEP AND NOT PART OF breakJoints. breakJoints asks a per-JOIN
// question: which connection in this stack is carrying more than it is rated for. That is
// the right question for a heavy landing and the wrong one for a crash, because its answer
// is always a cut — and a stack that answers every frame with one more cut is precisely
// the "parts just fall apart" steve is objecting to. This sweep asks a per-BODY question
// with a different kind of answer: was the deceleration this frame survivable at all. If
// it was not, the body stops existing and a fireball takes its place, and breakJoints
// never gets to see it. Running FIRST is therefore not an ordering preference, it is the
// mechanism.
//
// WHAT dv IS. craftbody.c measures, per substep, the acceleration that is NOT gravity and
// NOT this craft's own thrust, times the substep — the speed that CONTACT took away in one
// 1/120 s. It is not |v|: a rocket doing 300 m/s in clean air has an enormous speed and a
// dv of nearly zero, and should not explode, which is the whole distinction steve drew
// between "a little bump" and "actually crashing into it". The thresholds are in
// sim/impact.h and are host-tested there.
//
// THE ACTIVE BODY IS THE AWKWARD ONE. dropBody refuses to delete the body being flown
// (see its guard), because every path in this file assumes s_active names a live slot, and
// there is no "you have crashed" state anywhere in this game to park the player in. So the
// player's own destruction spawns its fireball and then rebuilds the scene from the craft
// file — the same buildFreshWorld boot and load already share, which puts a fresh rocket
// on the pad. That is SFS's answer too, and it is the only one here that cannot soft-lock:
// the alternative is a scene with no flyable body in it.
static void destroyCrashed(void)
{
	for (int b = 0; b < s_bodyCount; b++) {
		const float dv = craftBodyImpact(&s_body[b]);
		if (!impactDestroys(dv))
			continue;

		// The fireball goes in FIRST, while the body still exists to be asked where it is.
		// Severity scales the ball with how much over the threshold the hit was, so a
		// marginal crash is a small one and a lithobrake at orbital speed fills the screen.
		explosionSpawn(&s_boom, s_bodyOrigin[b], impactSeverity(dv));
		s_destroyed++;

		if (b == s_active) {
			// The wreck and everything with it stops existing NOW — the parts are gone the
			// frame they are destroyed, which is the difference steve drew between exploding
			// and falling apart. What waits is the REBUILD: s_respawn holds the pad back for
			// the fireball's whole life so the explosion is actually on screen for it.
			//
			// Every body goes, not just the flown one. The flown craft's debris is its own
			// stages, and leaving them flying around a scene whose player has just been
			// destroyed would mean the camera stayed on wreckage while the pad rebuilt
			// underneath it.
			for (int k = 0; k < s_bodyCount; k++)
				craftBodyExit(&s_body[k]);
			s_bodyCount = 0;
			s_active    = 0;
			rebuildDrawLists();

			// The camera's follow block already has the "nothing to follow" case — it holds
			// position rather than snapping anywhere — so a scene with no bodies in it is a
			// state this file already knew how to draw. activeBody() returns NULL throughout.
			s_respawn = EXPLOSION_LIFE;
			return;   // s_bodyCount and every index above are now something else entirely
		}

		// A swap-remove, so slot b now holds what used to be the last body and MUST be
		// re-tested rather than stepped over. The same restart expireDebris does, for the
		// same reason.
		dropBody(b);
		b--;
	}
}

// 8.6. The live scene into a snapshot. The inverse of applyWorld below, and the two are next
// to each other on purpose: a field added to one and forgotten in the other is a field that
// silently resets on every load, which is the failure mode this whole phase exists to avoid.
static void captureWorld(WorldSave *w)
{
	worldSaveClear(w);

	w->sim_time   = s_simTime;
	w->primary    = s_primary;
	w->active     = (s_bodyCount > 0) ? s_active : -1;
	w->body_count = s_bodyCount;
	w->body_seq   = s_bodySeq;
	w->warp_level = s_warpLevel;

	w->mission = s_mission;
	w->node    = s_node;

	w->captures    = s_captures;
	w->releases    = s_releases;
	w->touchdowns  = s_touchdowns;
	w->liftoffs    = s_liftoffs;
	w->burnups     = s_burnups;
	w->soi_enters  = s_soiEnters;
	w->soi_exits   = s_soiExits;
	w->despawns    = s_despawns;
	w->switches    = s_switches;
	w->breaks_gone = s_breaksGone;

	// DOCKING (P7): the link table rides the save as `link` lines.
	dockingLinksToSave(w);

	for (int b = 0; b < s_bodyCount; b++) {
		WorldSaveBody *sb = &w->body[b];

		sb->group = s_body[b].group;
		sb->age   = s_bodyAge[b];

		// From whichever simulation is actually running this body - the same split handOffSOI
		// makes, and for the same reason: a body on rails has a frozen Box2D transform, and a
		// body off them has no conic. Reading the wrong one saves a craft that has not moved
		// since it was captured.
		if (s_rails[b].on) {
			railsEval(&s_rails[b], s_simTime, &sb->com, &sb->vel, &sb->rot);
			sb->spin = s_rails[b].spin;
		} else {
			craftBodyComState(&s_body[b], &sb->com, &sb->vel);
			sb->rot  = craftBodyDrawRot(&s_body[b]);
			sb->spin = craftBodyAngularRate(&s_body[b]);
		}

		sb->throttle = craftBodyThrottle(&s_body[b]);
		sb->rails    = s_rails[b];
		sb->landed   = s_landed[b];
		sb->fix      = s_fix[b];
		sb->heat     = s_heat[b];

		// Per slot, straight off the body's own CraftFuel - see sim/worldsave.h on why this is
		// not one fraction.
		sb->fuel_count = s_body[b].fuel.count;
		for (int i = 0; i < sb->fuel_count; i++)
			sb->fuel[i] = s_body[b].fuel.remaining[i];

		// P24. And the charge, out of the identically-shaped CraftPower beside it. This was
		// MISSING: the save carried the tanks and not the batteries, so craftPowerInit's
		// full charge survived every reload and a probe the player had deliberately run flat
		// came back at 100%. The same omission, in the same pair of tables, that the docking
		// merge had.
		sb->charge_count = s_body[b].power.count;
		for (int i = 0; i < sb->charge_count; i++)
			sb->charge[i] = s_body[b].power.charge[i];
	}
}

// 8.6. A snapshot back into the live scene. `s_ship` must ALREADY hold the craft the snapshot
// was taken with - worldStoreLoad parses both out of the same file, in that order, which is
// the whole reason the design travels inside the save (sim/worldsave.h).
//
// Returns false if the world described cannot be built. On false the scene is left with
// however many bodies it managed, which is why the only caller follows it with
// buildFreshWorld: a half-applied world is not a world.
static bool applyWorld(const WorldSave *w)
{
	// Whatever is on the pad goes first. This runs at boot, where buildFreshWorld has just
	// built the default stack, and every body owns a Box2D world - leaving them would leak
	// the lot on a save that has more bodies than slots freed.
	for (int b = 0; b < s_bodyCount; b++)
		craftBodyExit(&s_body[b]);
	s_bodyCount = 0;
	s_active    = 0;

	// The rocket in the save is a DIFFERENT rocket, so the sprite table, the plume anchors and
	// the as-built stage count all have to follow it before anything is drawn or staged.
	if (!resolveCraftDerived())
		return false;

	// The clock BEFORE adoptPrimary, which timestamps with it.
	s_simTime = w->sim_time;

	// The whole of "which world is this" - terrain, atmosphere, mu, the chunk cache and 6.1's
	// rails floor - through the one function that knows how, rather than restated here. A load
	// and an SOI hand-off cannot then reach different conclusions about the same body.
	adoptPrimary(w->primary);
	primaryCameraRange();

	// AFTER adoptPrimary, which earns an arrival into the log on its way past. The saved log
	// already holds that arrival - it was earned the first time the player got here - so
	// restoring it afterwards keeps the record the PLAYER made and discards the one this boot
	// invented on their behalf.
	s_mission = w->mission;
	s_node    = w->node;

	// DOCKING (P7): the saved docked pairs replace whatever this boot had, so a
	// freshly loaded world's ports are occupied exactly as the save left them.
	dockingLinksFromSave(w);

	s_bodySeq   = w->body_seq;
	s_warpLevel = w->warp_level;

	// NOT saved: the warp CEILING is recomputed from the restored orbit on the first stepped
	// frame, and a stale one would let the player warp somewhere 6.4's clamp had refused.
	s_warpMax = 0;

	s_captures    = w->captures;
	s_releases    = w->releases;
	s_touchdowns  = w->touchdowns;
	s_liftoffs    = w->liftoffs;
	s_burnups     = w->burnups;
	s_soiEnters   = w->soi_enters;
	s_soiExits    = w->soi_exits;
	s_despawns    = w->despawns;
	s_switches    = w->switches;
	s_breaksGone  = w->breaks_gone;

	// P24, wave 7 — THE COUNT THAT VALIDATES THIS INDEX IS NOT THE COUNT THAT SIZES WHAT IT
	// INDEXES. worldsave.c checks body_count against WORLDSAVE_BODY_MAX (worldsave.h:164)
	// on both its parse paths, at lines 105 and 640. The loop below then uses that same
	// number to index s_body, s_bodyOrigin, s_bodyRot, s_rails, s_landed and s_heat — every
	// one of which is sized by WORLD_BODY_MAX. Two constants, both 8 today, and the static
	// assert nearby only forbids WORLD_BODY_MAX from EXCEEDING its save-format sibling. It
	// says nothing about the sibling being raised, which is precisely what someone widening
	// the save format would do: a save with body_count in 9..WORLDSAVE_BODY_MAX would then
	// pass the parser's own check and run straight off the end of six parallel arrays.
	//
	// Not live today. It is guarded anyway because this is the exact shape of the vertex-
	// budget bugs this wave has spent its time on — one constant sizes the storage, a
	// different constant vets the index, and nothing ties them together at the point of use.
	// A clamp here ties them together where the indexing actually happens, which is the only
	// place that cannot drift.
	//
	// Clamped rather than rejected: refusing to load costs the player the whole flight, and
	// the bodies past WORLD_BODY_MAX are debris slots (C16), not the craft they are flying.
	// Dropping the tail loses the least and keeps the save loadable.
	int body_count = w->body_count;
	if (body_count > WORLD_BODY_MAX)
		body_count = WORLD_BODY_MAX;

	for (int b = 0; b < body_count; b++) {
		const WorldSaveBody *sb = &w->body[b];

		// Built on the pad and then moved, because there is no other way in: craftBodyInit is
		// the only function that compiles a group's collision hull, and it always places what
		// it built at PAD_ANGLE. The placement is overwritten below before a single frame is
		// stepped, so the craft is never actually at the pad.
		if (!craftBodyInit(&s_body[b], &s_ship, &s_terrain, &s_atmo,
		                   PAD_ANGLE, CRAFT_DROP, sb->group))
			return false;

		// Counted as soon as it exists, so a failure further down still leaves it for the
		// caller's teardown to free rather than leaking a Box2D world.
		s_bodyCount = b + 1;

		// The tanks, and then a rebuild. Writing the levels alone would leave the fixture
		// densities, the weld cache and the running mass totals all describing a FULL rocket:
		// craftBodyRebuild is the function that recomputes those three from the fuel, and
		// craftbody.h states that the tank levels are exactly what it keeps.
		s_body[b].fuel.count = sb->fuel_count;
		for (int i = 0; i < sb->fuel_count; i++)
			s_body[b].fuel.remaining[i] = sb->fuel[i];
		if (!craftBodyRebuild(&s_body[b]))
			return false;

		// P24. The batteries, AFTER the rebuild because the rebuild has nothing to do with
		// them — charge is not mass and does not move a fixture — and because putting it
		// here keeps it next to the one thing it must not disturb: `count`, which
		// craftPowerInit set from the craft. A version-1 or version-2 world has no charge
		// line at all and arrives with charge_count 0; that body is LEFT with the full
		// batteries craftPowerInit gave it, which is exactly what those builds did, rather
		// than being handed a zero nobody measured.
		if (sb->charge_count > 0) {
			for (int i = 0; i < sb->charge_count && i < s_body[b].power.count; i++)
				s_body[b].power.charge[i] = sb->charge[i];
		}

		// Position, velocity, attitude AND mu, in the one call handOffSOI uses. craftBodySetState
		// would do the first three and leave mu as craftBodyInit derived it - from a hard-coded
		// 9.81 m/s^2, which craftbody.h says in terms is Earth's. A craft restored on the Moon
		// would fall at Earth gravity, and it would look almost right.
		craftBodySetPrimary(&s_body[b], &s_terrain, &s_atmo, s_primaryMu,
		                    sb->com, sb->vel, sb->rot, sb->spin);
		craftBodySetThrottle(&s_body[b], sb->throttle);

		// VAB (P17). Per body and AFTER the placement, not before: craftBodySetVab decides
		// there and then whether this body is close enough to need the building in its
		// collision world, and asking that question while the craft is still sitting at
		// PAD_ANGLE would answer yes for every restored body in the solar system.
		craftBodySetVab(&s_body[b], &s_vabSite);

		s_bodyAge[b] = sb->age;
		s_rails[b]   = sb->rails;
		s_landed[b]  = sb->landed;
		s_fix[b]     = sb->fix;
		s_heat[b]    = sb->heat;

		// Deliberately not saved, and cleared rather than restored: s_heatBreak is the one-frame
		// handshake between the heat model and breakJoints (see its declaration). It is never
		// live across a frame boundary, so there is nothing in it for a save to carry.
		s_heatBreak[b] = false;

		// The draw transform comes from the frame craftBodySetPrimary has just replanted, so it
		// is read here and not left to the first stepOrRail: this scene is about to be drawn.
		s_bodyOrigin[b] = craftBodyOrigin(&s_body[b]);
		s_bodyRot[b]    = craftBodyDrawRot(&s_body[b]);
	}

	// The slots ABOVE the restored ones, cleared for the reason buildFreshWorld clears all of
	// them: a body spawned later - a stage dropped, a joint broken - inherits the slot it is
	// given, and this function has only written the first body_count of them.
	//
	// P24, wave 7 — reads the CLAMPED body_count, not w->body_count. Same result today
	// (with both constants at 8 the two can only differ in a case where this loop would not
	// run at all), but the clamped value is the one that says what this loop means: "the
	// slots above the ones actually restored". Leaving the raw field here would be a second
	// place that has to be found and changed the day the save format widens.
	for (int b = body_count; b < WORLD_BODY_MAX; b++) {
		s_heat[b]      = (HeatState){ 0 };
		s_heatBreak[b] = false;
	}

	// Clamped rather than trusted. worldSaveParse already refuses an out-of-range index, but
	// this is the value the whole scene indexes with and a wrong one is an out-of-bounds read
	// on every frame after it.
	s_active = (w->active >= 0 && w->active < s_bodyCount) ? w->active : 0;

	// The camera, rebuilt on the craft rather than on the pad - the same call worldInit makes,
	// with the same zoom, only centred on where the player actually is. Restoring a craft in
	// orbit and leaving the eye at the launch site would look exactly like the load failing.
	if (s_bodyCount > 0) {
		wvec2 r, v;
		craftBodyComState(&s_body[s_active], &r, &v);
		cameraInit(&s_cam, r, s_cam.mpp, APSIS_TOP_W, APSIS_TOP_H);
		primaryCameraRange();
		cameraSetFloor(&s_cam, groundRadiusAt, &s_terrain, CAM_GROUND_CLEARANCE);
	}

	// 12.1. The loaded craft is somewhere else entirely — the previous session's follow
	// position would be a delta the width of an orbit.
	s_followSeeded = false;
	s_followIdx    = -1;

	// EVA (P23). A saved world does not record an astronaut, so loading one puts the crew
	// back inside. Leaving s_eva alone would strand a walker at the PREVIOUS world's
	// longitude, on a planet that may not even be the same planet, with the camera pinned
	// to them and the loaded rocket nowhere on screen.
	evaReset(&s_eva);
	s_evaFollowSeeded = false;
	s_evaDenied       = 0;

	return true;
}

bool worldInit(void)
{
	// P24. The cached HUD digest belongs to the LAST visit to this scene, and the bottom
	// render target it gates does not survive one — the title screen draws its menu on the
	// same target. Forgetting this is what let a second flight of the same craft run under a
	// picture of the title menu: identical body, parts, tanks, throttle and altitude produce
	// an identical digest, memcmp sees no change, and nothing ever marks the screen dirty.
	s_hudDigestHave = false;

	// P24, the same bug in the same shape, one scene along. `s_wantExit` is a REQUEST that
	// main.c honours by breaking out of the scene loop — and main.c's outer `while (scene >= 0)`
	// then comes straight back here for the next flight, in the same process, with every static
	// in this file exactly as the last flight left it. QUIT TO TITLE set the flag and nothing
	// ever put it down, so the SECOND launch of a session read a request left over from the
	// FIRST: main.c's `if (flight && worldWantsExit()) break;` fired on frame one, before a
	// single frame drew, and the player bounced back to the title. Forever, for the rest of the
	// process. That is `s_wantTitle` in scene/editor.c, exactly, which is what made it worth
	// going looking for siblings.
	//
	// `s_paused` is the second half and was hidden behind the first: QUIT leaves the menu OPEN
	// (it raises the request and breaks, rather than closing the menu it is leaving), so with
	// the flag above fixed and this one not, the next flight would begin already paused, under
	// an overlay the player never opened.
	//
	// The other three go with them rather than because of a bug of their own — worldPauseOpen
	// sets the selection, the options row and the flash on every open, so none of those can go
	// stale. They are cleared here so that "the pause menu's whole state" is one block in one
	// place, and the next person adding a row does not have to work out which half of it needed
	// resetting. `s_pauseOpts` is the exception and is NOT here: it is declared further down the
	// file, next to the pause update it belongs to, and worldPauseOpen already clears it.
	s_wantExit   = false;
	s_paused     = false;
	s_pauseSel   = 0;
	s_savedFlash = 0;
	s_savedOk    = false;

	// P24, wave 6 — THE DOCKING STATE, the two members of this family that were missed.
	// buildFreshWorld already calls dockingLinksClear() with a comment saying in as many words
	// that "a fresh world has never docked anything, even if the flight it replaces had", so
	// the principle was already established here; these two statics live in THIS file rather
	// than in sim/docking.c and were not swept up with it.
	//
	// Through a function because both of them, and the DockWeld type itself, are declared a
	// thousand lines below this one, beside the docking step they belong to. Moving them up
	// here would put them a long way from everything that reads them; a forward declaration
	// keeps each thing where it is legible. See dockingSceneReset for what each one costs.
	dockingSceneReset();

	// 1.0.1. The shader belongs to screen.c and outlives every scene — see screenShader
	// in gfx/screen.h for the Old 3DS crash that came of each scene owning its own.
	s_locProjection =
		shaderInstanceGetUniformLocation(screenShader()->vertexShader, "projection");
	if (s_locProjection < 0)
		return false;

	if (!atlasInit())
		return false;

	// 10.7. The font is a second texture and a second bind (gfx/text.h) — one extra draw
	// call on the frames the tutorial is on screen, and none once it has finished.
	if (!textInit())
		return false;

	s_vbo = linearAlloc(MAX_VERTS * sizeof(Vertex));
	if (!s_vbo)
		return false;

#ifndef APSIS_HUD_DEBUG
	// P20. FLIGHT OWNS THE BOTTOM SCREEN NOW. The scene that draws a screen is the scene
	// that claims it — the same contract editorInit and titleInit are already on — so that
	// flight reached by a boot chord, with no title before it, still gets a HUD. The call is
	// idempotent, so arriving from the title (which already holds the target) is free.
	//
	// NOT fatal on failure: a flight with no bottom screen is still a flight, and worldDraw
	// tests screenBottom() before it draws. Refusing to launch because a 320x240 render
	// target would not allocate would be the wrong trade for the player.
	//
	// Under APSIS_HUD_DEBUG this is skipped and main.c keeps the telemetry console instead;
	// see scene/flighthud.h for what that build is for.
	screenInitBottomTarget();
#endif

	// 10.7. FIRST FLIGHT? The marker file is the whole test — see FLOWN_PATH above.
	{
		FILE *f = fopen(FLOWN_PATH, "r");
		if (f) {
			fclose(f);
			tutorialSkip(&s_tut);
			s_tutMarked = true;
		} else {
			tutorialReset(&s_tut);
			s_tutMarked = false;
		}
	}
	s_prevThrust = 0.0f;

	// The cache is 40 KB of chunk slots and the strip is 4 KB of rungs. Both on the
	// heap rather than in .bss: the 3DS gives a homebrew app a fixed stack and this
	// would be most of it.
	s_cache = malloc(sizeof(TerrainCache));
	s_strip = malloc(sizeof(TerrainStripPoint) * MAX_RUNGS);
	if (!s_cache || !s_strip)
		return false;

	// 8.1. The solar system, from the table. See s_system above for what this changed and
	// what it deliberately did not.
	if (bodiesBuild(&s_system, 0.0) != BODIES_COUNT)
		return false;
	// The home planet, read from its row rather than restated. 8.2 routes it through the
	// same adoptPrimary the hand-off uses, so launching at Earth and arriving at the Moon
	// set the scene up by exactly the same code — there is no init-only path that a
	// hand-off could fail to reproduce. PLANET_R, SEED, ATMO_H and SCALE_H remain in this
	// file as Earth's documented numbers, and tests/test_bodies.c holds an independent copy
	// of each and asserts the table matches, so the two cannot drift apart without a red
	// test.
	// 8.5. BEFORE adoptPrimary, which earns the arrival at Earth — initialising after it
	// would clear the very entry it just wrote.
	missionInit(&s_mission);

	adoptPrimary(BODY_EARTH);
	dayNightInit(&s_day, SUN_ANGLE, DAYNIGHT_TWILIGHT, DAYNIGHT_AMBIENT);

	// DESTRUCTION (P17). Cleared here and NOT in buildFreshWorld: the scene is re-entered
	// every time the player leaves the title and these are statics, so a fireball left live
	// in .bss would reappear in the next session. buildFreshWorld deliberately does not
	// touch it, because the player's own destruction calls that function and the fireball
	// that caused it has to survive being respawned.
	explosionInit(&s_boom);
	// P20's puffs, cleared in the same place and for the same reason. Unlike a fireball there
	// is no case for one surviving anything: a separation is over in half a second and cannot
	// be the event that sent the player back to the pad.
	sepfxInit(&s_sepfx);
	s_destroyed = 0;
	s_respawn   = 0.0f;

	const double r0 = PRIMARY_R + START_ALT;
	cameraInit(&s_cam, wv(r0, 0.0), MPP_START, APSIS_TOP_W, APSIS_TOP_H);

	// Both zoom and radius limits, from the body — see primaryCameraRange. It has to come
	// after cameraInit, which is why it is not inside adoptPrimary.
	primaryCameraRange();
	cameraSetFloor(&s_cam, groundRadiusAt, &s_terrain, CAM_GROUND_CLEARANCE);

	// 12.1. A fresh camera has no history to ride. The scene is re-entered every time the
	// player leaves the title, and these are statics, so leaving the previous session's
	// position in here would fling the eye on the first frame of the new one.
	s_followSeeded = false;
	s_followIdx    = -1;

	// EVA (P23), and these are statics too: a player who quit to the title while standing
	// on the pad and then flew again would otherwise start the new flight outside a rocket
	// that has not launched yet.
	evaReset(&s_eva);
	s_evaFollowSeeded = false;
	s_evaDenied       = 0;

	// -- the craft (4.3) ----------------------------------------------------------
	{
		// bin2s does not null-terminate, which is exactly why partTableParse takes a
		// length instead of a string. The device and the host read identical bytes.
		PartParseError err;
		if (!partTableParse(&s_parts, (const char *)parts_txt, parts_txt_size, &err))
			return false;

		// 5.2. A TWO-STAGE STACK, built from the top down. Phases 4.3 to 5.1 flew a single
		// stage — engine as the root with a tank above it — and that craft cannot be staged
		// at all, so PLAN.md 5.2's verify ("max frame time during staging") had nothing to
		// measure. This is the smallest craft that has something to drop.
		//
		// THE ROOT IS THE PAYLOAD, AND THAT IS WHY THE BUILD ORDER FLIPPED. sim/staging.h
		// fires the DEEPEST decoupler first and hands the discarded stage everything below
		// the cut, both measured along the `parent` chain from the root. With the engine as
		// the root, "below the cut" would have meant the payload — the rocket would have
		// thrown away its upper stage and flown on as a booster. Making the root the top of
		// the stack is what makes down mean down.
		//
		// The craft's ORIGIN moves with the root, so every craft-space figure the 4.3-5.1
		// overlay showed (the 2.558 m centre of mass in particular) is measured from a
		// different point now. The numbers are not comparable to the ones in the log before
		// this date; the rocket they describe is a different rocket.
		//
		// 5.5 ADDS AN RCS BLOCK AT THE TOP, and it is here for the same reason 5.2 added the
		// decoupler: the phase's verify cannot be run on a craft that does not have the part.
		// A build with no RCS block would leave every line of sim/rcs.c and pushRcs
		// unreachable in the shipping binary, which 5.4 already proved is how a feature ends
		// up "tested" by a check that could not have failed.
		//
		// It goes ABOVE the payload tank rather than between the stages so it stays with the
		// half the player is still flying after separation — an attitude control system that
		// falls away with the booster is one that exists only when it is not needed. Slot 0
		// is therefore the block and the whole stack moves down one index.
		// 8.6. THE SAVED WORLD FIRST, and the default one only if there is not one or it cannot
		// be built.
		//
		// The order is a bug fix and not a preference. worldStoreLoad guarantees that a FAILED
		// load leaves the craft empty - which is right, and is what stops half a file being
		// flown - but that makes the craft it is handed unsafe to be one the scene is already
		// using. The first version built the fresh world and then offered `s_ship` to the load:
		// with no world.sav on the card the load failed, emptied the craft the pad rocket had
		// just been built from, and the device probe came back reading `parts,0` with every
		// body refusing to rebuild. Loading first has nothing to lose.
		//
		// BEFORE THE FIRST FRAME IS DRAWN, and not on a button. 7.4c measured the SD card at
		// about 50 ms for one craft file and 8.6 measured its own on the device: worldStoreLoad
		// 50.469 ms, worldStoreSave 65.654 ms. Three to four frames of a 16.71 ms budget, and no
		// amount of threading makes that fit inside one. Nothing has been presented at this
		// point, so there is no frame here to hitch; worldExit writes it back after the last one
		// for the same reason.
		// 8.4/8.6. THE HEAT POLICY, BEFORE EITHER PATH. It is a constant of the physics and
		// not of the pad, and both the restored world and the fresh one are about to be
		// stepped by it. See the note where buildFreshWorld clears the per-body heat for the
		// bug that put it here.
		s_heatPolicy = heatingDefaultPolicy();

		bool restored = false;
#if WORLD_PERSIST
		if (worldStoreLoad(&s_save, &s_ship, &s_parts) && applyWorld(&s_save)) {
			restored       = true;
			s_shipFromSave = true;
		} else if (worldStoreExists()) {
			// P24, wave 7 — A SAVE THAT EXISTS AND CANNOT BE USED IS MOVED ASIDE, HERE, before
			// anything else gets the chance to write over it.
			//
			// The two branches of this `if` look symmetrical and are not. `worldStoreLoad`
			// answers false for "there is no save" and for "there is one and it is unusable"
			// with the same bool, and until now both landed on buildFreshWorld — which is
			// correct, and is not the bug. The bug is what happens at the END of that session:
			// worldExit calls worldStoreSave unconditionally, so the fresh pad world is written
			// straight over the file that failed to parse. One bad load and the player's world
			// is destroyed, permanently, by the recovery rather than by the fault. Nothing ever
			// printed anything; the first symptom is a world that is simply gone.
			//
			// worldStoreExists() is what separates the two cases, and it has to be asked HERE
			// rather than inferred from the failure, because by this point `s_save` has been
			// zeroed by worldStoreLoad's own failure guarantee and carries no trace of what was
			// on the card. The file is renamed to world.sav.bad: the fresh session saves into an
			// empty slot, and the bytes the player actually lost survive on the card.
			//
			// The result is deliberately IGNORED. A failed rename leaves the file where it was,
			// which is exactly the old behaviour and no worse — and refusing to boot, or
			// refusing to save later, would turn a bad save into a bricked slot. Preserving is
			// best-effort by design.
			(void)worldStorePreserveUnusable();
		}
#endif

		// A save that is absent, corrupt, or describes a craft whose groups no longer build lands
		// here, on a scene the player can fly. The alternative is a boot that refuses and a save
		// file the player cannot delete without a PC. buildFreshWorld tears down whatever
		// applyWorld managed to build before it gave up, which is why it is safe to call second.
		if (!restored && !buildFreshWorld())
			return false;

#ifdef APSIS_WARP_PROBE
		// The craft, already in orbit. Circular because a circular orbit has its periapsis
		// at its own radius, which is what puts it clear of the atmosphere and lets
		// warpMaxLevel reach the top of the ladder — an ellipse that grazes the air would
		// measure the CLAMP instead of the warp, which is a different test.
		{
			const double r0 = PRIMARY_R + WARP_PROBE_ALT;
			const wvec2  r  = wv(r0, 0.0);
			const wvec2  v  = wv(0.0, WARP_PROBE_VFRAC * sqrt(WORLD_MU / r0));
			s_rails[0].orbit = orbitFromState(r, v, WORLD_MU, 0.0);
			s_rails[0].rot   = 0.0f;
			s_rails[0].spin  = 0.0f;
			s_rails[0].t_cap = 0.0;
			s_rails[0].on    = true;
		}

		// And the zoom to watch it from. MPP_START (0.25 m/px) is a 100 m window on the
		// launchpad, 100 km from the craft: the first 6.4 run measured a frame in which the
		// craft, its map dot and all 127 trajectory segments were culled, i.e. terrain and
		// sky only. That is a clean controlled comparison — the scene is identical on every
		// rung, so any difference IS the warp — but it is the cheapest frame in the game, so
		// it is worth also asking the question of a frame that is actually drawing the thing
		// being warped. WARP_PROBE_MPP fits the whole 418 km orbit on the 400x240 top screen
		// (worst case is the far side, 737 km from a camera pinned to the surface by
		// cameraSetFloor, so 7000 m/px leaves margin in both axes). The conic is fixed, so
		// the trajectory geometry is the same on every rung either way; only the craft's dot
		// moves along it.
		s_cam.mpp = WARP_PROBE_MPP;
#endif

#ifdef APSIS_SOI_PROBE
		// 8.2. The craft, injected on an inbound lunar approach. See the probe's own block
		// above for why it is injected rather than flown and why the approach is offset.
		{
			wvec2 rm, vm;
			orbitStateAt(&s_system.bodies[BODY_MOON].orbit, 0.0, &rm, &vm);

			const double soi = s_system.bodies[BODY_MOON].soi;
			const double L   = wvLen(rm);

			// Radially out from EARTH through the Moon, and the perpendicular to it. The
			// craft starts on the far side of the Moon from Earth so that "inbound" is
			// also "downward" in Earth's frame, which keeps the Earth conic bound.
			const wvec2 u = wv(rm.x / L, rm.y / L);
			const wvec2 t = wv(-u.y, u.x);

			const double d = SOI_PROBE_MARGIN * soi;
			const wvec2  r = wv(rm.x + u.x * d, rm.y + u.y * d);
			const wvec2  v = wv(vm.x - u.x * SOI_PROBE_VIN + t.x * SOI_PROBE_VTAN,
			                    vm.y - u.y * SOI_PROBE_VIN + t.y * SOI_PROBE_VTAN);

			s_rails[0].orbit = orbitFromState(r, v, WORLD_MU, 0.0);
			s_rails[0].rot   = 0.0f;
			s_rails[0].spin  = 0.0f;
			s_rails[0].t_cap = 0.0;
			s_rails[0].on    = true;
		}
#endif

#if defined(APSIS_MISSION_PROBE) && !defined(APSIS_SOI_PROBE)
		// 8.5. The craft, dropped onto a coasting state. OFF RAILS on purpose: rails being
		// off is the entire point, because the earn lives in the capture that turns them on.
		//
		// SKIPPED when 8.2's SOI probe is also compiled in. That probe injects its own
		// lunar approach a few lines above, and it is the only thing in the tree that
		// produces a hand-off — so it is the only way to see MISSION_LEFT earned at all.
		// Building both together therefore means "8.2's flight, 8.5's log": the CSV below
		// still writes, only the injection defers. Composing probes is not new; 6.5's node
		// probe REQUIRES 6.4's warp probe for the same kind of reason.
		{
			const double r0 = PRIMARY_R + MISSION_PROBE_ALT;
			const double sp = MISSION_PROBE_VFRAC * sqrt(WORLD_MU / r0);
			craftBodySetState(&s_body[0], wv(r0, 0.0), wv(0.0, sp),
			                  craftBodyDrawRot(&s_body[0]), 0.0f);
			s_rails[0].on = false;
		}
		s_cam.mpp = MISSION_PROBE_MPP;
#endif

#ifdef APSIS_HEAT_PROBE
		// 8.4. The craft, dropped onto an entry state. OFF RAILS on purpose — see the probe's
		// own block above for why, and for why the camera has to be pinned as well.
		{
			const double r0  = PRIMARY_R + HEAT_PROBE_ALT;
			const double sp  = HEAT_PROBE_VFRAC * sqrt(WORLD_MU / r0);
			const double fpa = HEAT_PROBE_FPA * (M_PI / 180.0);

			// +x is straight up at angle 0, which is where worldInit has already built the
			// craft, so the local horizontal is +y and "down" is -x. The rotation is read back
			// rather than assumed: it is whatever craftBodyInit gave the craft on the pad,
			// which is upright at this same angle, i.e. nose-first into the flow. The spin is
			// zeroed so the run measures the entry and not 8.4's interaction with the default
			// craft's known uncommanded roll.
			const wvec2 r = wv(r0, 0.0);
			const wvec2 v = wv(-sp * sin(fpa), sp * cos(fpa));
			craftBodySetState(&s_body[0], r, v, craftBodyDrawRot(&s_body[0]), 0.0f);
			s_rails[0].on = false;
		}
		s_cam.mpp = HEAT_PROBE_MPP;
#endif

		rebuildDrawLists();
		s_bodyOrigin[0] = craftBodyOrigin(&s_body[0]);
		s_bodyRot[0]    = craftBodyDrawRot(&s_body[0]);
	}

	s_arc       = 0.0;
	s_prevAngle = cameraAngle(&s_cam);
	return true;
}

// 6.1. Advance one body — by Box2D, or by its conic. C14.
//
// The order is: decide, transition if the decision changed, then produce this frame's
// origin and rotation. Deciding first means the transition happens on the frame the
// threshold is crossed rather than the frame after it, so no frame is ever drawn from a
// state that has already been superseded.
//
// A REFUSED CAPTURE IS NOT AN ERROR AND IS NOT RETRIED SPECIALLY. railsCapture declines
// states with no usable conic — a perfectly vertical ballistic arc is the common one, see
// sim/rails.h — and the body simply keeps being stepped. The next frame asks again, and
// once the craft has any horizontal velocity at all the capture takes. That is why the
// `wanted` test is re-evaluated every frame instead of latched.
// 8.4. The seconds of PHYSICAL time a non-stepped frame represents — the same `warpAdvance`
// s_simTime itself is advanced by, and exactly `dt` at level 0.
//
// Cooling is a real process the simulation clock owns, so a body on rails or parked cools at
// whatever rate the clock is running at. This is deliberately NOT what the landing dwell in
// stepOrRail uses: the dwell is about a rocket settling on its legs, which happens in real
// seconds and would be stepped straight over by a warped frame, whereas cooling is the craft
// losing heat to the universe and does not care how fast the player is watching. Warping an
// hour away really should leave a craft cold; coming back to one still glowing would read as
// a bug, and would be one.
static float warpedDt(float dt)
{
	return (float)warpAdvance(s_warpLevel, (double)dt);
}

// -------------------------------------------------------------------------------
// CELESTIAL RULES (P8). The Sun kill and the gas-giant crush, applied per body per
// frame. The verdicts are sim/celestial_rules.h's, pure and host-tested; this block
// only executes them, through the destruction machinery 8.4 already owns.
//
// WHY THE HEAT STATE CARRIES THE VERDICT. A burn-up here is not a temperature — near
// the Sun there is no air for heating.h's drag-power balance to measure, and inside a
// giant the killer is pressure, not heat — but it DESTROYS like a burn-up: one join
// off the attachment tree per frame until nothing is left standing, debris rules and
// despawn and all. So the rule latches `s_heat[].failed`, the same bit HEAT_BURNUP
// sets, raises the same `s_heatBreak` handshake, and counts in the same `s_burnups`.
// breakJoints' post-cut reset of `failed` (see 8.4 there) is what turns the latch into
// a cascade: each cut re-arms it below, so a craft inside the zone sheds one part per
// frame — sixty joins a second, which puts any craft buildable today under half a
// second and even a full 160-slot worst case at 2.7 s, the "~2 s regardless of
// shields" the spec asks for.
//
// THE LATCH IS ALSO THE ACCOUNTING EDGE. `s_burnups` and the mission-log death line
// are written ONCE per entry into a kill zone — on the frame `failed` first sticks —
// and never again while the body stays doomed. Without that edge a lone tank sitting
// in the photosphere would tick the counter once a frame for ever; with it, the
// counter reads destruction EPISODES, which is what main.c's row-29 note says it
// counts. The bit never clears afterwards, matching heating.h's own "failed stays
// set": a craft the Sun has begun to kill does not get better by leaving.
//
// RAILS ARE RELEASED FIRST, deliberately. breakJoints skips rails bodies — they have
// no solver, so they have no joins to report — and a craft coasting into the Sun on
// its conic would otherwise sail through the kill zone untouchable. Dropping out of
// rails hands the exact state back to Box2D (railsRelease), the body becomes stepped,
// and the cascade reaches it the same frame. It costs an s_releases tally, which is
// honest: the craft DID leave rails.
// -------------------------------------------------------------------------------
static void celestialRuleApply(int b, wvec2 r_about_primary)
{
	const BodyDef *here = bodiesGet(s_primary);

	// Two questions, asked in the order they can fire. The primary's own rule first:
	// a gas giant must be the primary before anything can be inside it (its SOI is
	// millions of kilometres across against cloud tops a few hundred kilometres
	// high), and when the primary IS the Sun this branch already covers the dive.
	CelestDeath how   = here ? celestialRule(here, wvLen(r_about_primary))
	                         : CELEST_DEATH_NONE;
	int         where = s_primary;

	// Then the Sun's, whatever the primary is: a craft falling sunward from Earth is
	// still about Earth when it crosses the thermal radius. The Sun is the ROOT of
	// the system, so its position is the root frame's origin and the craft's distance
	// from it is primary-frame position plus the primary's own state about the root —
	// exactly the walk systemBodyState already does for any body.
	if (how == CELEST_DEATH_NONE && s_primary != BODY_SUN) {
		const BodyDef *sun = bodiesGet(BODY_SUN);
		wvec2 rp;
		systemBodyState(&s_system, s_primary, s_simTime, &rp, NULL);
		if (sun && celestialRule(sun, wvLen(wvAdd(r_about_primary, rp))) != CELEST_DEATH_NONE) {
			how   = CELEST_DEATH_SOLAR;
			where = BODY_SUN;
		}
	}

	if (how == CELEST_DEATH_NONE)
		return;

	// A doomed body cannot stay on its conic. breakJoints skips rails bodies — no
	// solver, so nothing to report and nothing to shed — so a craft coasting into a
	// kill zone would sail through untouched behind its own death sentence. Releasing
	// here hands the exact state back to Box2D (railsRelease) and makes the body
	// stepped, which is what puts it in the cascade this same frame.
	if (s_rails[b].on)
		railsRelease(b);

	// The accounting edge, and behind it the cascade. See the block comment above.
	if (!s_heat[b].failed) {
		s_heat[b].failed = true;
		s_burnups++;
		missionLogDeath(&s_mission, where, how == CELEST_DEATH_SOLAR
		                                         ? MISSION_DEATH_SOLAR
		                                         : MISSION_DEATH_CRUSH,
		                s_simTime);
	}

	// Re-arm every frame the body still has something left to shed. heatBreakSlot
	// answers -1 for a lone part, which is what stops the flag (and therefore the
	// cut attempts) once the craft is down to one piece; the piece itself stays hot
	// and latched, which is the truth of it.
	if (heatBreakSlot(s_body[b].group) >= 0)
		s_heatBreak[b] = true;
}

// P20. How much sun a craft at `r_about_primary` is in, 0..1. Two effects, and they are
// separate on purpose: the day/night term is the planet's shadow (a panel in orbit at
// midnight generates nothing, whatever the distance) and the distance term is the inverse
// square (a panel at Jupiter generates a fraction of what it does at home, at noon).
// DAYNIGHT_AMBIENT is handed across because sim/electric.h remaps [ambient, 1] onto [0, 1] —
// the terrain wants a legible night side and a panel wants a dark one, and this is the one
// place both come from the same number so they cannot disagree about the terminator.
static float solarExposureAt(wvec2 r_about_primary)
{
	const float light = dayNightLightAtPoint(&s_day, r_about_primary.x, r_about_primary.y);
	return electricSolarExposure(light, DAYNIGHT_AMBIENT,
	                             wvLen(wvAdd(r_about_primary, s_sunOffset)));
}

static void stepOrRail(int b, float dt)
{
	CraftBody  *cb = &s_body[b];
	RailsState *rs = &s_rails[b];

	// P20. ELECTRICITY, and it runs HERE — above the parked branch and above the rails
	// branch — because it is the one system that must not care which of the three modes a
	// body is in. A satellite on rails is precisely the craft whose batteries matter most,
	// and a lander parked on the night side is the other one; putting this after either
	// early-return would silently freeze charge for exactly the two cases the feature exists
	// for. It costs nothing to run for a body that has no electrical parts: craftPowerStep
	// finds zero generation and zero draw and returns zero.
	//
	// The WARPED dt, like heatingCool, so a battery drains over a six-hour coast at 100,000x
	// in the six hours the clock says rather than in the two real seconds the player waited.
	//
	// s_bodyOrigin[b] is LAST frame's position, which is the same approximation the drawing
	// code works from and is wrong by one frame of travel — metres, against a terminator
	// thousands of kilometres away.
	craftBodyPowerStep(cb, solarExposureAt(s_bodyOrigin[b]), warpedDt(dt));

	// 8.3. PARKED IS TESTED FIRST, because it is the only one of the three modes that can
	// be true while the other two look plausible: a landed craft is below the rails floor
	// (so `railsWanted` says no) and sitting on the ground (so Box2D would happily step it
	// and grind contacts sixty times a second for the rest of the game).
	//
	// THE FIX IS THE AUTHORITY, not the Box2D transform — exactly the relationship the rails
	// branch below has with the conic. A parked body is never stepped, so in practice the two
	// agree; drawing from the fix means they still agree if anything ever moves the body while
	// it is parked, and it is what makes "surface persistence" a stored quantity that a test
	// can be pointed at rather than a side effect of not calling the solver.
	//
	// The release test reads three ZEROES for clearance, speed and spin, and that is not a
	// shortcut: those are the true values for a body that is not being simulated. It is also
	// exactly the trap the rails branch documents below in reverse — the test must not depend
	// on a reading only the solver would have refreshed — which is why landing.h makes
	// `commanded` the only live input a parked craft has.
	if (s_landed[b].landed) {
		const LandingEvent ev = landingUpdate(&s_landingPolicy, &s_landed[b],
		                                      0.0f, 0.0f, 0.0f,
		                                      craftBodyCommanded(cb), dt);
		if (ev != LANDING_LIFTOFF) {
			// 8.4. A parked body has no drag force to read — there is no solver running to
			// produce one — but a craft that has just come down from orbit arrives hot and
			// must be seen to cool on the pad rather than freezing at whatever it landed at.
			// That is exactly the case sim/heating.h's `heatingCool` exists for.
			heatingCool(&s_heatPolicy, &s_heat[b], warpedDt(dt));

			// LANDING GEAR / CHUTE ON A PARKED BODY (P20). Everything above this line
			// is a force or a contact, and a landed craft rightly has neither stepped.
			// The gear fraction and the canopy state machine are neither: they are
			// CLOCKS about the airframe, and freezing them is what made a gear command
			// on the pad do nothing at all — see craftBodyStepGear for the measurement.
			//
			// UNWARPED dt, unlike the cooling above it. Deploying gear is something the
			// player does and then watches, over eight tenths of a second; at 100,000x
			// it would be out before the frame that commanded it had finished drawing,
			// and the animation would never be seen. Heat has to follow the warped clock
			// because it is a physical process the player is waiting out; a mechanism is
			// not.
			craftBodyStepGear(cb, dt);

			wvec2 com;
			float rot;
			surfaceFixEval(&s_fix[b], &com, NULL, &rot);
			s_bodyRot[b]    = rot;
			s_bodyOrigin[b] = craftBodyOriginFromCom(cb, com, rot);
			return;
		}

		// Lifted off. Hand the fix back into Box2D before stepping, the same way railsRelease
		// hands a conic back: position and attitude from the fix, velocity and spin exactly
		// zero. Without this the craft would resume from whatever transform the solver last
		// left — which is the same number today, and would silently stop being so the first
		// time anything else touches a parked body.
		{
			wvec2 com, vel;
			float rot;
			surfaceFixEval(&s_fix[b], &com, &vel, &rot);
			craftBodySetState(cb, com, vel, rot, 0.0f);
		}

		// Fall through and be stepped THIS frame rather than next: the player has the throttle
		// open and a frame of nothing happening is the outcome 6.1 went to the same trouble to
		// avoid.
		s_liftoffs++;
	}

	// THE ALTITUDE MUST COME FROM WHICHEVER SIMULATION IS RUNNING. A body on rails has a
	// frozen Box2D transform — craftBodyAltitude would keep reporting the height it left the
	// atmosphere at, the release test would never become true, and the craft would stay on
	// rails all the way into the ground. This is not hypothetical: it is what this function
	// did when it was first written.
	double alt;
	if (rs->on) {
		wvec2 r;
		railsEval(rs, s_simTime, &r, NULL, NULL);
		alt = wvLen(r) - PRIMARY_R;
	} else {
		alt = (double)craftBodyAltitude(cb);
	}

	const bool wanted = railsWanted(RAILS_POLICY, rs->on, alt, craftBodyCommanded(cb));

	if (wanted && !rs->on) {
		wvec2 r, v;
		craftBodyComState(cb, &r, &v);
		if (railsCapture(rs, r, v, WORLD_MU, s_simTime,
		                 craftBodyDrawRot(cb), craftBodyAngularRate(cb))) {
			s_captures++;

			// 8.5. ORBIT — but only for the craft the player is flying, and only if this
			// is really an orbit. Two conditions, and both are load-bearing:
			//
			// `orbitIsClosed` rejects the hyperbola a flyby is captured on. Rails capture
			// any coasting body, so without this a craft falling past the Moon at escape
			// speed would be credited with orbiting it, and MISSION_LEFT would then never
			// be able to produce a flyby at all.
			//
			// The periapsis test is the SAME number the warp safety clamp uses
			// (`s_railsPolicy.atmo_top`, the rails floor, which is whichever is higher of
			// the air and the terrain) — so "in orbit" here means exactly what "safe to
			// warp" means everywhere else in this file, rather than a second opinion that
			// could disagree with it. A suborbital arc whose periapsis is underground is
			// not an orbit no matter how high its apoapsis is.
			if (b == s_active && orbitIsClosed(&rs->orbit) &&
			    orbitPeriapsis(&rs->orbit) > PRIMARY_R + s_railsPolicy.atmo_top)
				missionEarn(&s_mission, s_primary, MISSION_ORBIT, s_simTime);
#ifdef APSIS_RAILS_PROBE
			// What the conic says the craft is at, RIGHT NOW, against what Box2D said it
			// was at one line ago. Both at t = s_simTime, so any difference is the
			// transition's own error and nothing else's.
			wvec2 r2, v2;
			railsEval(rs, s_simTime, &r2, &v2, NULL);
			s_probeDPos   = (float)wvDist(r2, r);
			s_probeDVel   = (float)wvDist(v2, v);
			s_probeAlt    = (float)alt;
			s_probeDir    = 1;
#endif
		}
#ifdef APSIS_RAILS_PROBE
		else {
			s_probeRefused++;
		}
#endif
	} else if (!wanted && rs->on) {
		// The same hand-back staging uses, from the SAME clock the frame is about to draw:
		// position, velocity, attitude and spin all cross unchanged, which is the whole of
		// what PLAN.md's "no discontinuity" asks for.
		railsRelease(b);
	}

	if (rs->on) {
		// 8.3. A body on rails is nowhere near the ground and is not accumulating any
		// evidence that it is. Zeroing the dwell rather than leaving it is the same
		// discipline landingUpdate itself applies to an interrupted settle: a partial
		// dwell banked before a launch must not be waiting to be topped up on landing.
		s_landed[b].dwell = 0.0f;

		// 8.4. Same reason as the parked branch, one mode up: rails begin above the atmosphere,
		// so a body on them has no drag and no heat input, but it can absolutely have arrived
		// there hot — a craft that skips off the top of an entry is the obvious case.
		heatingCool(&s_heatPolicy, &s_heat[b], warpedDt(dt));

		wvec2 com;
		float rot;
		railsEval(rs, s_simTime, &com, NULL, &rot);

		// CELESTIAL RULES (P8). The conic is where the craft WILL be, so a kill zone on
		// it kills from exactly here: the verdict runs against the evaluated position,
		// and if it fires, celestialRuleApply has already released the body back to
		// Box2D (rails are skipped by breakJoints, which would leave a doomed craft
		// untouchable), so the cascade reaches it this very frame.
		celestialRuleApply(b, com);

		s_bodyRot[b]    = rot;
		s_bodyOrigin[b] = craftBodyOriginFromCom(cb, com, rot);
		return;
	}

#ifdef APSIS_C14_PROBE
	// 9.1. The C14 price tag. Only this call is timed: everything that returned above —
	// the parked body, the body on rails — never reaches the solver and is already the
	// cull C14 is asking for.
	{
		const u64 t0 = svcGetSystemTick();
		craftBodyStep(cb, dt);
		const u64 d = svcGetSystemTick() - t0;

		if (b == s_active) {
			s_c14ActiveTicks += d;
		} else {
			s_c14OtherTicks += d;
			s_c14FrameOther += d;
			s_c14OtherSteps++;
		}
	}
#else
	craftBodyStep(cb, dt);
#endif
	s_bodyOrigin[b] = craftBodyOrigin(cb);
	s_bodyRot[b]    = craftBodyDrawRot(cb);

	// 12.2. A craft on the ground with nothing commanded is held spin-free. See
	// craftbody.h's craftBodyZeroSpin for why: the contact solver leaves an angular
	// residual, nothing in the game damps it, and the instant the rocket lifts off that
	// residual is conserved all the way up — a degree per second of roll the player never
	// asked for, and about sixty degrees of tilt over a minute's ascent.
	//
	// GROUND CONTACT IS THE ONLY CONDITION, and the throttle deliberately is not one.
	// The first version of this gated on `!craftBodyCommanded(cb)` as well, and the
	// measurement is why it does not any more: with that gate the pad read a clean
	// +0.0 deg/s and the craft still left the ground at -1.4 deg/s, then held -1.4
	// unchanged from t=8 s to t=55 s while both engines burned. Constant spin under
	// thrust means thrust imparts no torque; the whole of it is one impulse at the
	// instant the hull breaks contact, which happens with the throttle already open and
	// is therefore exactly the moment a throttle-zero rule cannot reach.
	//
	// `touch_clear` is the same band the touchdown test uses — it straddles zero
	// clearance because a rocket held up by contact constraints rests a fraction of a
	// centimetre proud of the chain. Above it the solver is on its own again, so nothing
	// the player meant in flight can be touched. The one thing this does cost: a craft
	// cannot begin to topple while it is still touching the ground. That is steve's
	// call, taken 2026-08-19.
	if (craftBodyGroundClearance(cb) <= s_landingPolicy.touch_clear)
		craftBodyZeroSpin(cb);

	// 8.3. The touchdown test, and it runs ONLY here — after a real step, on a body whose
	// clearance, speed and spin were all produced by this frame's solver. That is the whole
	// asymmetry sim/landing.h describes: the measurements are trustworthy exactly once, on
	// the frame they were made.
	//
	// `dt` and not the warped step: the dwell is about a rocket settling on its legs, which
	// happens in real seconds. At 1x they are the same number anyway, and a craft that is
	// being warped is on rails or parked and never reaches this line.
	{
		wvec2 com, vel;
		craftBodyComState(cb, &com, &vel);

		const LandingEvent ev = landingUpdate(&s_landingPolicy, &s_landed[b],
		                                      craftBodyGroundClearance(cb),
		                                      (float)wvLen(vel),
		                                      craftBodyAngularRate(cb),
		                                      craftBodyCommanded(cb), dt);
		if (ev == LANDING_TOUCHDOWN) {
			// The fix is taken from the state that satisfied the test, not from a fresh
			// read a few lines later — they are the same here, and writing it this way
			// means they stay the same if anything is ever inserted between them.
			surfaceFixCapture(&s_fix[b], com, craftBodyDrawRot(cb));
			s_touchdowns++;

			// 8.5. LANDED, for the flown craft only. A spent booster that happens to
			// survive its own fall is not a landing the player made, and crediting it
			// would mean a Moon landing could be earned by dropping litter on the way
			// past. `s_touchdowns` above still counts every body, because that counter is
			// an instrument and this is an achievement.
			if (b == s_active)
				missionEarn(&s_mission, s_primary, MISSION_LANDED, s_simTime);
		}

		// 8.4. The heat, from the SAME step's numbers and nowhere else. `craftBodyDragAero`
		// is 4.5's drag force magnitude in newtons and `wvLen(vel)` the speed it was computed
		// against, so their product is exactly the power the craft is putting into the air —
		// see sim/heating.h on why that, and not a stagnation-point flux, is the heat source.
		//
		// P18: the AERO figure, not craftBodyDrag. The two differ only when applyFields'
		// explicit-integration clamp is biting, and that clamp is a property of the fixed
		// timestep rather than of the atmosphere — reading the clamped number made a craft
		// run coolest in the steepest, fastest reentry, which is the one case the heat model
		// is for.
		//
		// REAL `dt`, not the warped one the two cooling branches above use. A body being
		// stepped is a body Box2D is integrating at a fixed 1/60 s, and warp cannot engage
		// while any body is off rails (sim/warp.h's `all_on_rails`), so at this line the two
		// are the same number anyway — writing the real one is what keeps that true if the
		// warp gate is ever loosened.
		const HeatEvent hev = heatingUpdate(&s_heatPolicy, &s_heat[b],
		                                    craftBodyDragAero(cb), (float)wvLen(vel),
		                                    craftBodyMassNow(cb), dt);
		if (hev == HEAT_BURNUP) {
			// One flag, and 5.3's machinery does the destroying. sim/heating.h refuses to own
			// a second failure path for the reason stated there: two systems deciding
			// independently when a craft is destroyed is how the two answers eventually
			// disagree. breakJoints picks it up at the end of this frame.
			s_heatBreak[b] = true;
			s_burnups++;
		}

		// CELESTIAL RULES (P8). The stepped body's verdict, from the SAME centre-of-mass
		// state the heat above was computed from — a rule that read a different position
		// from the one everything else this frame acted on would kill a craft that was
		// never where it died.
		celestialRuleApply(b, com);
	}
}

// 6.2. Build the flown craft's orbit and sample it, densest at the craft (C9).
//
// TWO SOURCES OF STATE, and it matters which one is used. A craft on rails already HAS
// elements — reading its frozen Box2D transform instead would draw the orbit it was on
// when it left the atmosphere, which is subtly wrong in a way that looks right. A craft
// off rails has no elements, so they are derived from its centre-of-mass state, the same
// pair 6.1's capture uses.
//
// WHAT THIS DELIBERATELY DOES NOT MODEL: drag. In atmosphere the conic drawn here is the
// orbit the craft would follow if the air vanished, which is not where it is going. That
// is what SFS shows too, and the alternative — integrating a predicted path forward
// through the atmosphere every frame — is exactly the per-frame integration this project
// is built to avoid.
static void sampleTrajectory(void)
{
	// NOT s_trajEmit / s_trajCull. Those belong to the DRAW, and main.c prints the readout
	// between worldUpdate and worldDraw — so zeroing them here made the HUD read `e 0 c 0`
	// for ever, whatever the cull was really doing. Measured that way in run shots62a, and
	// it is exactly the failure the counters exist to make visible, arriving in the counters
	// themselves. They are cleared in worldDraw instead, on the frame that does not draw.
	s_trajPts    = 0;
	s_trajOk     = false;
	s_curOrbitOk = false;

	const CraftBody *cb = activeBody();
	if (!cb)
		return;

	Orbit o;
	if (s_rails[s_active].on) {
		o = s_rails[s_active].orbit;
	} else {
		wvec2 r, v;
		craftBodyComState(cb, &r, &v);
		o = orbitFromState(r, v, WORLD_MU, s_simTime);
	}

	// The degeneracy guard. See s_trajOk.
	if (!isfinite(o.a) || !isfinite(o.e) || !isfinite(o.argp) || !isfinite(o.t0))
		return;

	// ...and the case finiteness does NOT catch, which is the one that actually happens.
	// A craft sitting on the pad has zero velocity, so its eccentricity vector is exactly
	// -r/|r|: e is 1, argp is a perfectly ordinary number, nothing is NaN — and the
	// semi-latus rectum p = a(1-e^2) is ZERO, so the conic equation r = p/(1 + e cos nu)
	// returns 0 at every true anomaly and all 128 samples land on the planet's centre.
	// That draws a bright spike out of the middle of the world, which is a much more
	// alarming thing to see than nothing at all. Any real orbit has p of the order of the
	// planet's radius, so 1 metre is nowhere near a legitimate value.
	if (!(orbitSemiLatus(&o) > 1.0))
		return;

	const double nu = orbitTrueAnomalyAt(&o, s_simTime);
	if (!isfinite(nu))
		return;

	s_trajPts = trajSample(&o, nu, &s_trajPolicy, s_traj, TRAJ_POINTS, TRAJ_POINTS);
	s_trajOk  = (s_trajPts >= 2);

	// 6.5 needs the same conic, and it needs it to have passed the same three guards. Kept
	// here rather than rebuilt in sampleNodeTrajectory so the planned orbit is always
	// derived from the orbit actually being drawn — two derivations could disagree by a
	// frame, and a manoeuvre node that is planned against a slightly different orbit from
	// the one under it is the kind of bug that reads as "the prediction is just wrong".
	s_curOrbit   = o;
	s_curOrbitOk = true;
}

// 6.5. The conic the craft would be on after burning the planned node.
//
// Sampled with the SAME trajSample and the SAME policy as the current orbit, deliberately:
// two conics drawn by two different samplers would differ in point density and the eye
// reads that as one of them being wrong. The only difference is the style.
//
// Anchored on the node's own time, not on the sim clock. `trajSample`'s first argument
// after the orbit is the true anomaly to centre the density on, and for the planned orbit
// the interesting place is where the burn happens, not where the craft is now — the craft
// is not on this conic at all yet.
static void sampleNodeTrajectory(void)
{
	s_nodePts = 0;
	s_nodeOk  = false;

	if (!s_node.active || !s_curOrbitOk)
		return;

	if (!nodeResultOrbit(&s_curOrbit, &s_node, &s_nodeOrbit))
		return;

	// The same p > 1 m guard as the current orbit. A big enough retrograde burn cancels the
	// velocity outright, and a zero-velocity state has a zero semi-latus rectum, so without
	// this the planned orbit collapses to a spike through the planet's centre — which is a
	// legitimate thing for a player to ask for by accident and must not look like a crash.
	if (!(orbitSemiLatus(&s_nodeOrbit) > 1.0))
		return;

	const double nu = orbitTrueAnomalyAt(&s_nodeOrbit, s_node.t);
	if (!isfinite(nu))
		return;

	s_nodePts = trajSample(&s_nodeOrbit, nu, &s_trajPolicy,
	                       s_nodeTraj, TRAJ_POINTS, TRAJ_POINTS);
	s_nodeOk  = (s_nodePts >= 2);
}

// 6.4. What the world will currently allow the clock to be multiplied by.
//
// Rebuilt every frame from live state rather than latched, so the ceiling falls the instant
// the craft touches the air again or the player touches the throttle, and the level is
// pulled down with it. A latched ceiling would let a warp survive its own reason for being
// permitted, which is exactly the frame where 100,000x carries a craft through its reentry.
//
// The conic comes from the RAILS state, not from orbitFromState. It is only read when every
// body is already on rails, and a body on rails has real elements — deriving them again from
// a frozen Box2D transform would answer with the orbit the craft was on when it left the
// atmosphere. Same distinction sampleTrajectory makes, for the same reason.
static WarpLimit warpLimitNow(float dt)
{
	WarpLimit l;

	// 8.3 WIDENED THIS FROM "on rails" TO "on rails OR parked". sim/warp.h documents the
	// field as "EVERY simulated body is analytic right now", and a parked craft is analytic
	// in the strongest sense there is: it is a sim/landing.h SurfaceFix, two numbers that do
	// not depend on time at all. A body sitting still on the ground was the one case that
	// satisfied the field's stated meaning while failing its test, and it held the clock at
	// 1x for a craft that had nothing left to integrate.
	l.all_on_rails = (s_bodyCount > 0);
	for (int b = 0; b < s_bodyCount; b++) {
		if (!s_rails[b].on && !s_landed[b].landed) {
			l.all_on_rails = false;
			break;
		}
	}

	const CraftBody *act = activeBody();
	l.commanded = (act != NULL) && craftBodyCommanded(act);
	l.parked    = (s_active >= 0 && s_active < s_bodyCount && s_landed[s_active].landed);

	// Radius, not altitude: sim/warp.h works in distance from the primary's centre so it
	// never has to know what a planet is. The rails floor is where rails begin, so it is
	// also the height above which there is nothing to fall back into.
	//
	// 8.3 CHANGED THIS FROM `PRIMARY_ATMO_H` TO THE RAILS FLOOR, and on Earth the two are
	// the same number (the air is 50,000 m and the terrain reaches 12,367, so the floor is
	// the air) — every 6.4 and 8.2 measurement stands. On an AIRLESS body they are not: the
	// atmosphere height is 0, so the old expression declared every lunar orbit with a
	// periapsis above the reference radius "clear of the air" and handed it 100,000x. The
	// Moon's peaks are 3,050 m above that radius, so a warped frame could carry a craft
	// through a mountain at 1,667 s a frame. Same bug as the rails floor in adoptPrimary,
	// same cause — altitude zero is not the ground — and it is fixed in the same place by
	// reading the same number.
	l.safe_r = PRIMARY_R + s_railsPolicy.atmo_top;

	if (l.all_on_rails && s_active >= 0 && s_active < s_bodyCount && s_rails[s_active].on) {
		const Orbit *o = &s_rails[s_active].orbit;
		l.period      = orbitPeriod(o);
		l.periapsis_r = orbitPeriapsis(o);
	} else {
		// Nothing usable, and nothing that needs to be: either all_on_rails is false here
		// and warpMaxLevel returns 0 before it reads either of these, or (8.3) the flown
		// craft is parked and `parked` short-circuits above them. Set anyway rather than
		// left uninitialised, because "the guard happens to run first" is not a guarantee.
		l.period      = 0.0;
		l.periapsis_r = 0.0;
	}

	l.dt = (double)dt;
	return l;
}

// 6.5. Where a freshly placed node goes.
//
// The next APOAPSIS, because that is where the overwhelming majority of real manoeuvres
// start: it is the circularisation burn, the transfer injection and the plane-change all at
// once, and a player who wants somewhere else can drag it. An open conic has no apoapsis, so
// it falls back to a minute ahead — somewhere the craft will genuinely be, which is the only
// property that matters for a default.
static void placeNodeDefault(void)
{
	double t;
	if (orbitIsClosed(&s_curOrbit) && nodeTimeAtTrue(&s_curOrbit, M_PI, s_simTime, &t))
		nodePlace(&s_node, t);
	else
		nodePlace(&s_node, s_simTime + NODE_LEAD_S);
}

// 6.5. The stylus. The ONLY free input on the machine: every button is spoken for by
// staging, throttle, steering, RCS, zoom and warp, and PLAN.md asks for "handles", which is
// a drag by any other name. Phase 7 owns the bottom screen properly; until then this is a
// blind trackpad, which is why the readout on row 30 has to say what the numbers are doing.
//
// Left NODE_TIME_COL pixels slide the node around the orbit; the rest of the panel sets the
// burn. Splitting by REGION rather than by a modifier button is what keeps this to one
// gesture and no chord, and the split is at touch-DOWN so a drag cannot change its mind
// halfway across the screen.
static void updateNode(void)
{
	const u32 down = hidKeysDown();
	const u32 held = hidKeysHeld();
	const u32 up   = hidKeysUp();

	touchPosition tp;
	hidTouchRead(&tp);

	if (down & KEY_TOUCH) {
		s_touchX0    = tp.px;
		s_touchY0    = tp.py;
		s_touchMoved = false;
		s_dragTime   = (tp.px < NODE_TIME_COL);
		s_dragPro    = s_node.dv_pro;
		s_dragNorm   = s_node.dv_norm;
		s_dragT      = s_node.t;
	}

	if (held & KEY_TOUCH) {
		const int dx = (int)tp.px - (int)s_touchX0;
		const int dy = (int)tp.py - (int)s_touchY0;

		if (dx > NODE_TAP_PX || dx < -NODE_TAP_PX ||
		    dy > NODE_TAP_PX || dy < -NODE_TAP_PX)
			s_touchMoved = true;

		if (s_touchMoved && s_node.active) {
			if (s_dragTime) {
				// A full-height drag is one revolution. Relative to where the node was
				// when the gesture started, so lifting and re-placing the stylus refines
				// rather than jumps.
				const double per  = orbitPeriod(&s_curOrbit);
				const double span = (per > 0.0) ? per : NODE_OPEN_SLIDE;
				s_node.t = s_dragT + span * ((double)dy / (double)NODE_TOUCH_H);
			} else {
				// Screen y grows DOWNWARD and "up" should mean "outward", hence the
				// negation on the normal axis. Rewound to the gesture's starting delta-v
				// first, so this is an absolute set from the anchor and not an
				// accumulation — see the note on s_touchX0.
				s_node.dv_pro  = s_dragPro;
				s_node.dv_norm = s_dragNorm;
				nodeAdjust(&s_node,
				           NODE_DV_FULL * ((double)dx / (double)NODE_TOUCH_W),
				           NODE_DV_FULL * (-(double)dy / (double)NODE_TOUCH_H),
				           NODE_DV_MAX);
			}
		}
	}

	// A tap, not a drag. In the time column it clears the node; anywhere else it places one.
	// Deliberately asymmetric: placing is the common action and gets the big target, while
	// clearing is destructive and gets the narrow one.
	if ((up & KEY_TOUCH) && !s_touchMoved) {
		if (s_dragTime) {
			if (s_node.active)
				nodeClear(&s_node);
		} else if (!s_node.active && s_curOrbitOk) {
			placeNodeDefault();
		}
	}
}

// -------------------------------------------------------------------------------
// 8.2. The hand-off itself.
// -------------------------------------------------------------------------------
//
// Tests the ACTIVE craft against the current primary's sphere and against the spheres of
// that primary's children, and if it has crossed one, moves the entire scene into the new
// body's frame. Returns true if a transition happened, so the caller can ask again.
//
// WHY THE ACTIVE CRAFT DECIDES FOR EVERYTHING. There is one `s_terrain`, one `s_atmo` and
// one camera, so there is one flight frame, and every CraftBody in `s_body` is expressed in
// it. A discarded booster cannot be at Earth while the payload is at the Moon — not because
// that is wrong physics, but because this scene has nowhere to put it. So the craft the
// player is flying chooses the frame and the debris is carried along in it. The debris is
// still integrated correctly: it is at a real position about the new primary and it is
// dragged and pulled by the new primary, which is what actually happens to it. What is lost
// is that a booster left in low Earth orbit follows the payload to the Moon on paper. C16's
// despawn (5.4) removes it within seconds of the transition anyway, since it is by then both
// off-screen and outside the atmosphere.
//
// EVERY STATE IS READ BEFORE ANYTHING IS CHANGED. adoptPrimary re-fills `s_terrain` and
// `s_atmo` in place, and craftBodySetPrimary replants each body's physics frame on the new
// terrain; reading a body's state after either has happened would be reading it through a
// world it is not in yet. The `st` array below is the whole reason this function is longer
// than it looks like it should be.
//
// THE OVERSHOOT UNDER WARP IS REAL AND IS NOT FIXED HERE. At 100,000x one frame is about
// 1,667 s of sim time, in which a craft near the Moon moves some 1,300 km — against a lunar
// sphere 3,300 km in radius. The crossing is therefore detected up to a frame late and the
// craft is handed over from slightly inside the sphere rather than exactly at it. The error
// is in the ACCELERATION history, not in position or velocity, which cross exactly; it is
// the same approximation KSP and Spaceflight Simulator make; and 6.4's warp ceiling already
// drops the rate near a body. Solving it properly means root-finding the crossing time
// inside the frame, which is a Phase 9 optimisation question and not a Phase 8 one.
#define SOI_HANDOFF_MAX 4   // chained crossings resolvable in one frame; see the caller

static bool handOffSOI(void)
{
	if (s_bodyCount <= 0 || s_active < 0 || s_active >= s_bodyCount)
		return false;

	// Where the flown craft is, in the CURRENT primary's frame, from whichever simulation
	// is actually running it. A craft on rails has a frozen Box2D transform and a craft off
	// rails has no conic, so there is no single place to read this from — this is the same
	// split stepOrRail makes and for the same reason.
	wvec2 r, v;
	if (s_rails[s_active].on)
		railsEval(&s_rails[s_active], s_simTime, &r, &v, NULL);
	else
		craftBodyComState(&s_body[s_active], &r, &v);

	int next = s_primary;
	const SoiEvent ev = soiTransition(&s_system, s_primary, r, s_simTime, &next);
	if (ev == SOI_NONE)
		return false;

	// The offset between the two frames at this instant: where the OLD primary is, seen
	// from the NEW one. Adding it to a state expressed about the old body re-expresses it
	// about the new body and MOVES NOTHING — that identity is what soi.h means by the patch
	// being exact in position and velocity, and it is what 8.2f measures on device.
	wvec2 dr, dv;
	systemRelativeState(&s_system, s_primary, next, s_simTime, &dr, &dv);

#ifdef APSIS_SOI_PROBE
	// The craft's state in the ROOT frame, before anything is touched. Differenced against
	// the same quantity after the rebase, this is the discontinuity — see the probe block
	// for why the root frame is the only one the difference means anything in.
	wvec2 rp0, vp0;
	systemBodyState(&s_system, s_primary, s_simTime, &rp0, &vp0);
	const wvec2 abs0r = wvAdd(r, rp0);
	const wvec2 abs0v = wvAdd(v, vp0);
#endif

	struct {
		wvec2 r, v;
		float rot, spin;
		bool  on;
	} st[WORLD_BODY_MAX];

	for (int b = 0; b < s_bodyCount; b++) {
		st[b].on = s_rails[b].on;
		if (st[b].on) {
			railsEval(&s_rails[b], s_simTime, &st[b].r, &st[b].v, &st[b].rot);
			st[b].spin = s_rails[b].spin;
		} else {
			craftBodyComState(&s_body[b], &st[b].r, &st[b].v);
			st[b].rot  = craftBodyDrawRot(&s_body[b]);
			st[b].spin = craftBodyAngularRate(&s_body[b]);
		}
		st[b].r = wvAdd(st[b].r, dr);
		st[b].v = wvAdd(st[b].v, dv);
	}

	// 8.5. LEFT — the OLD primary, and it has to be earned before adoptPrimary overwrites
	// `s_primary` with the new one. Reaching this line IS leaving: handOffSOI has already
	// decided the craft is outside this body's sphere of influence.
	missionEarn(&s_mission, s_primary, MISSION_LEFT, s_simTime);

	adoptPrimary(next);
	primaryCameraRange();

	for (int b = 0; b < s_bodyCount; b++) {
		// The new world and the re-expressed state together. craftBodySetPrimary swaps the
		// borrowed terrain and atmosphere BEFORE replanting the frame, which is the ordering
		// craftbody.c's comment calls the whole correctness of the function.
		craftBodySetPrimary(&s_body[b], &s_terrain, &s_atmo, s_primaryMu,
		                    st[b].r, st[b].v, st[b].rot, st[b].spin);

		// The draw transform is derived from the physics frame that was just replanted, so
		// it has to be re-read here and not left to next frame's stepOrRail: this frame is
		// about to be drawn.
		s_bodyOrigin[b] = craftBodyOrigin(&s_body[b]);
		s_bodyRot[b]    = craftBodyDrawRot(&s_body[b]);

		// The old conic was about the old mu and is meaningless now. A body that was on
		// rails asks for them again immediately, against the new primary; one that was not
		// stays in Box2D, where craftBodySetPrimary has just put it correctly.
		//
		// A REFUSED RE-CAPTURE IS NOT AN ERROR. railsCapture declines a state with no usable
		// conic (sim/rails.h), and the body then simply keeps being stepped and asks again
		// next frame through stepOrRail — the same path 6.1 already relies on.
		//
		// 8.3. And the landing goes with it, for a sharper version of the same reason. A
		// SurfaceFix is a radius and a bearing about the CURRENT primary's centre
		// (sim/landing.h), so carrying one across a hand-off would re-plant the body at that
		// radius about a DIFFERENT body — an Earth surface fix evaluated about the Moon puts
		// the craft 318,550 m from the Moon's centre, out in empty space. Nothing can still be
		// standing on a world that is no longer the primary.
		//
		// Cleared, not re-captured: a body genuinely resting on the NEW primary's surface will
		// satisfy the policy again inside `dwell` seconds through stepOrRail, and one that is
		// not resting on anything must not be frozen in place. It deliberately does NOT count
		// as a lift-off — s_liftoffs counts the player leaving a surface, and inflating it
		// here would make the HUD read a departure that never happened.
		s_landed[b] = (LandingState){ 0 };

		s_rails[b].on = false;
		if (st[b].on) {
			const bool got = railsCapture(&s_rails[b], st[b].r, st[b].v, s_primaryMu,
			                              s_simTime, st[b].rot, st[b].spin);
#ifdef APSIS_SOI_PROBE
			if (!got)
				s_soiProbeRefused++;
#else
			(void)got;
#endif
		}
	}

#ifdef APSIS_SOI_PROBE
	// The other half of the seam. Read back through whichever simulation now owns the craft
	// — which is the point: this path goes through craftBodySetPrimary's physics-frame
	// replant and through railsCapture's re-derivation against the new mu, and neither of
	// those exists on the host.
	{
		wvec2 r1, v1;
		if (s_rails[s_active].on)
			railsEval(&s_rails[s_active], s_simTime, &r1, &v1, NULL);
		else
			craftBodyComState(&s_body[s_active], &r1, &v1);

		wvec2 rp1, vp1;
		systemBodyState(&s_system, next, s_simTime, &rp1, &vp1);

		s_soiProbeDPos = wvDist(wvAdd(r1, rp1), abs0r);
		s_soiProbeDVel = wvDist(wvAdd(v1, vp1), abs0v);
		s_soiProbeLast = (ev == SOI_ENTER) ? 1 : -1;
		s_soiProbeT    = s_simTime;
	}
#endif

	// The camera is a radius vector from the primary's centre, so it moves with everything
	// else and the view does not jump. `s_prevAngle` is re-read from the moved camera so
	// the star field's unwrapped arc (3.5) does not see a false several-radian sweep on the
	// transition frame — it would smear the stars across the screen for one frame.
	s_cam.pos   = wvAdd(s_cam.pos, dr);
	s_prevAngle = cameraAngle(&s_cam);

	// 12.1. Every coordinate in the scene just moved by `dr`, including the craft's. The
	// follow's memory of where the craft was is in the OLD primary's frame, and riding that
	// delta would move the camera by the whole rebase a second time.
	s_followSeeded = false;

	// EVA (P23). An SOI hand-off means the ground the astronaut was standing on belongs to
	// a different planet now, and their longitude is measured against a terrain that is no
	// longer loaded. There is no correct place to put them, so they go back inside — which
	// cannot happen in practice (the hatch only opens while landed, and a landed craft does
	// not cross an SOI boundary) and is here because "cannot happen" is not "must not be
	// handled".
	evaReset(&s_eva);
	s_evaFollowSeeded = false;

	// 6.5's node was planned in the old primary's orbital frame against the old conic and
	// means nothing in the new one. Cleared rather than transformed, which is exactly what
	// 6.6's craft switch already does when the orbit under the node changes.
	nodeClear(&s_node);

	if (ev == SOI_ENTER)
		s_soiEnters++;
	else
		s_soiExits++;

	return true;
}

// 12.3. The rows, in the order a paused player wants them: the one that costs
// nothing first, the one that writes to the card second, then the two settings —
// sound, and the frame-time overlay — and the one that ends the flight last, so a
// mis-aimed press lands on RESUME and not on QUIT.
// OPTIONS opens the sound row below (13.x); it is a toggle, not a sub-menu.
// METRICS is the same shape of thing: A flips configMetrics() and the overlay
// over the live scene is the feedback, so there is nothing to open beneath it.
static const char *const s_pauseRow[PAUSE_COUNT] = {
	"RESUME",
	"SAVE",
	"OPTIONS",
	"METRICS",
	"QUIT TO TITLE",
};

// True while the pause menu is showing its settings row — the sound volume, adjusted
// with LEFT/RIGHT. The menu stays open under it; there is no second screen to get lost in.
static bool s_pauseOpts;

// One drawn line of the menu. A table rather than five hand-written textDraw pairs so the
// shadow pass and the text pass cannot drift apart — they read the same x, y and scale.
typedef struct {
	const char *s;
	float       y;
	float       scale;
	float       r, g, b;
} PauseLine;

// One frame of the pause menu, in place of the whole simulation. Nothing is stepped, the
// camera does not move and the warp clock does not advance: the point of a pause is that
// the rocket is exactly where it was left when the player comes back to it.
static void pauseUpdate(void)
{
	const u32 down = hidKeysDown();

	// The same three input sources title.c's menu reads (scene/title.c), so the two menus
	// in the game answer to the same thing. D-pad, C-stick and circle pad.
	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);
	if (step)
		s_pauseSel = (s_pauseSel + step + PAUSE_COUNT) % PAUSE_COUNT;

	// 13.x. The settings row. LEFT/RIGHT step the master volume by a tenth while it is
	// open; each change applies to the mixer that frame and is written to config.txt.
	if (s_pauseOpts && s_pauseSel == 2) {
		const int vol = ((down & (KEY_RIGHT | KEY_CSTICK_RIGHT | KEY_CPAD_RIGHT)) ? 1 : 0) -
		                ((down & (KEY_LEFT  | KEY_CSTICK_LEFT  | KEY_CPAD_LEFT))  ? 1 : 0);
		if (vol != 0) {
			configSetVolume(configVolume() + 0.1f * (float)vol);
			audioPlay(AUDIO_SND_UI_TICK);
		}
	}

	// B resumes as well as RESUME does. A menu you can only leave by finding the right row
	// is a menu a player opens by accident and then has to think about.
	if (down & KEY_B) {
		s_paused = false;
		s_pauseOpts = false;
		return;
	}

	if (!(down & KEY_A))
		return;

	switch (s_pauseSel) {
	case 0:
		s_paused = false;
		s_pauseOpts = false;
		break;

	case 1:
		// EXACTLY the pair worldExit performs, in the same order — captureWorld reads the
		// live bodies, worldStoreSave writes them out. Not a second save path: a manual save
		// that wrote a different snapshot from the automatic one would be a save file whose
		// contents depend on how the player left, which is the bug this feature is meant to
		// remove rather than introduce.
		//
		// It hitches. 7.4c measured the write at about 50 ms, three frames of a 16.71 ms
		// budget — and this is the one moment in the game where that costs nothing, because
		// the simulation is stopped and there is no frame for it to drop.
		captureWorld(&s_save);
		s_savedOk    = worldStoreSave(&s_save, &s_ship);
		s_savedFlash = PAUSE_SAVED_FRAMES;
		break;

	case 2:
		// OPTIONS toggles the settings row. Nothing else on the menu moves while it is
		// open — the rows stay put so the highlight never jumps under the player's thumb.
		s_pauseOpts = !s_pauseOpts;
		audioPlay(AUDIO_SND_UI_TICK);
		break;

	case 3:
		// METRICS, the OPTIONS row's sibling: one press, one flipped bit in
		// config.txt. The tick is the acknowledgement — the overlay itself only
		// shows over the live scene.
		configSetMetrics(!configMetrics());
		audioPlay(AUDIO_SND_UI_TICK);
		break;

	default:
		// A request, not an exit. See s_wantExit.
		s_wantExit = true;
		break;
	}
}

void worldPauseOpen(void)
{
	s_paused     = true;
	s_pauseSel   = 0;
	s_pauseOpts  = false;
	s_savedFlash = 0;
}

bool worldPaused(void)    { return s_paused; }
bool worldWantsExit(void) { return s_wantExit; }

// ---------------------------------------------------------------------------
// DOCKING (P7). Magnetic capture between loose bodies, a soft weld that kills
// their relative motion over ~0.25 s before the merge, and the link table
// that keeps a freshly undocked pair from snapping straight back together.
//
// WHY HERE AND NOT IN phys/: the capture decision is pure (sim/docking.h) and
// host-tested; what lives in this block is only the plumbing around it —
// deriving port poses from live bodies, blending Box2D velocities, and the one
// dropBody/rebuild pair that turns two bodies into one. Everything this block
// mutates, it mutates through functions that already existed.
//
// ONE WELD AT A TIME, on purpose: a second capture while the first is still
// damping would mean three bodies sharing one momentum target, and a player
// who can see the first pull finish cannot press fast enough to need more.
// ---------------------------------------------------------------------------

typedef struct {
	int   grp_a, grp_b;      // the two sections, by GROUP id: indices shift under
	                         // dropBody's swap-last, group ids do not
	int   port_a, port_b;    // craft slots of the two ports doing the holding
	int   face_a, face_b;    // which face of each port captured: 0 top, 1 bottom.
	                         // Read off the geometry ONCE at capture rather than
	                         // re-derived during the pull, because pre-weld the two
	                         // sections' craft-space offsets no longer say where
	                         // anything physically is - only the world poses do,
	                         // and those move every frame.
	float t;                 // seconds since capture, against DOCK_WELD_TIME
} DockWeld;

static DockWeld s_dockWeld = { -1, -1, -1, -1, 0, 0, 0.0f };

// DOCKING FEEDBACK (P20). Seconds left on the "DOCKED" line in the flight HUD's footer.
//
// WHY A TIMER AND NOT A FLAG THE HUD CLEARS. The weld is instantaneous and the thing it
// produces — one body where there were two — leaves nothing behind that the HUD could keep
// reading. Without a clock the confirmation would be visible for exactly one frame, which on
// a screen the player is not looking at (they are watching the two craft on the top screen)
// is the same as never showing it. Five seconds is long enough to glance down after the
// halves stop moving and short enough not to sit on the SUN readout it displaces.
//
// It is only ever set when the player's OWN body is half of the pair: two derelicts meeting
// off screen are not news, and announcing them would train the player to ignore the line.
#define DOCK_JOINED_SHOW_S 5.0f
static float s_dockJoined;

// P24, wave 6 — WHAT A SECOND FLIGHT MUST NOT INHERIT FROM THE FIRST. Forward-declared above
// worldInit, which is where this is called from.
//
// s_dockJoined is the DOCKED banner's countdown, and it is only ever decremented inside
// dockingStep. worldUpdate returns before dockingStep while the pause menu is open, so docking
// and then immediately quitting to the title FREEZES the remainder rather than spending it —
// and the next flight's brand-new, never-docked rocket wears "DOCKED" in its footer for
// whatever was left. gatherHud tests `s_dockJoined > 0.0f` and nothing else; there is no craft
// or group it is correlated with, because until now there did not need to be.
//
// s_dockWeld is the far worse half: an in-progress soft weld holding two GROUP IDS and two
// craft SLOT INDICES. Group numbering restarts from CRAFT_GROUP_ROOT on every fresh world, so
// those ids are not stale in any way something could detect — they are plausible. The resume
// branch at the top of dockingStep runs unconditionally, and in a flight that already has two
// live groups (a reloaded multi-body save, or a stage fired inside the first few frames) both
// resolve to real bodies; craftBodySetMotion then blends the velocity and spin of two bodies
// with nothing to do with each other, from port poses read against the PREVIOUS craft's part
// layout. A single-body flight self-heals on the same frame, which is why this has never been
// seen — that is luck about the shape of the craft in the save, not a guard.
static void dockingSceneReset(void)
{
	s_dockWeld   = (DockWeld){ -1, -1, -1, -1, 0, 0, 0.0f };
	s_dockJoined = 0.0f;
}

static const char *const DOCK_FACE_NAME[2] = { "top", "bottom" };

static bool dockingLive(int b)
{
	return !s_rails[b].on && !s_landed[b].landed;
}

// Index of the body flying `group`, or -1. Linear over eight entries once per
// frame per lookup, because the alternative is keeping a second index that can
// disagree with s_body[] every time expireDebris swaps.
static int dockingBodyOfGroup(int group)
{
	for (int b = 0; b < s_bodyCount; b++)
		if (s_body[b].group == group)
			return b;
	return -1;
}

// One port face's WORLD pose: where it is, how that point moves, which way it
// captures, and how far its magnets reach. Faces are named by the node on them,
// so a part whose hull is not symmetric about its own centre still poses right.
static DockPortPose dockingPortPose(int b, int slot, const char *face)
{
	DockPortPose pose;
	pose.pos = v2(0.0f, 0.0f);
	pose.vel = v2(0.0f, 0.0f);
	pose.axis = v2(0.0f, 1.0f);
	pose.reach = 0.0f;

	const CraftPart *cp   = &s_ship.part[slot];
	const Part       *def = &s_parts.part[cp->part];
	const int         ni  = partNodeIndex(def, face);
	if (ni < 0)
		return pose;

	// Craft space -> world through the body's draw transform, the same mapping
	// the weld rewrites offsets with, so what capture sees is exactly what a
	// merge at this instant would bake in.
	const wvec2 org = craftBodyOrigin(&s_body[b]);
	const float rot = craftBodyDrawRot(&s_body[b]);
	const vec2 nodep = partNodePoint(def, ni, cp->flip != 0);
	const vec2 local = v2Add(cp->offset, v2Rot(nodep, cp->rot));
	pose.pos = v2Add(v2((float)org.x, (float)org.y), v2Rot(local, rot));

	// The face points out of its own side of the ring: +Y for a top node, -Y for
	// a bottom one, composed with the part's mounting turn and then the body's.
	// The mirror negates x and leaves y alone, so which side of the part a node is on is
	// the one thing a flip cannot change — nodep is used anyway so that nothing here has
	// to know that.
	const float sign = (nodep.y >= 0.0f) ? 1.0f : -1.0f;
	pose.axis = v2Rot(v2(0.0f, sign), cp->rot + rot);

	// Velocity of THAT point, not the CoM's: v + omega x r, with r measured from
	// the centre of mass because that is whose velocity Box2D reports.
	wvec2 com, vel;
	craftBodyComState(&s_body[b], &com, &vel);
	const vec2 r = v2Sub(pose.pos, v2((float)com.x, (float)com.y));
	pose.vel = v2Add(v2((float)vel.x, (float)vel.y),
	                 v2Scale(v2(-r.y, r.x), craftBodyAngularRate(&s_body[b])));

	pose.reach = def->dock_range;
	return pose;
}

// The gap between the two welded ports' captured faces, and the unit vector
// along it. Recomputed every frame rather than cached at capture: both bodies
// are still free to move, and the pull must aim at where the faces are NOW.
static vec2 dockingGapVec(const DockWeld *w, float *gap)
{
	const int ia = dockingBodyOfGroup(w->grp_a);
	const int ib = dockingBodyOfGroup(w->grp_b);
	if (ia < 0 || ib < 0) {
		*gap = 0.0f;
		return v2(0.0f, 1.0f); // caller aborts on the missing body before using this
	}
	const DockPortPose pa = dockingPortPose(ia, w->port_a, DOCK_FACE_NAME[w->face_a]);
	const DockPortPose pb = dockingPortPose(ib, w->port_b, DOCK_FACE_NAME[w->face_b]);
	const vec2 d = v2Sub(pb.pos, pa.pos);
	*gap = v2Len(d);
	return (*gap > 1e-4f) ? v2Scale(d, 1.0f / *gap) : v2(0.0f, 1.0f);
}

// The soft weld: blend the two bodies toward their common momentum and ease the
// remaining gap closed, then merge when they have nearly stopped relative to
// each other. THE DAMPING, documented: linear velocities approach the
// momentum-conserving common velocity exponentially with time constant
// DOCK_WELD_TIME/4, so after one DOCK_WELD_TIME about 98% of the relative
// motion is gone — smooth to the eye, quick enough not to be flown away from.
// Spin is damped toward the mass-weighted mean rate the same way (a proxy for
// inertia weighting: neither body's inertia is worth an accessor here). The gap
// closes along the port-to-port line at up to DOCK_APPROACH_SPEED, shared
// inversely to mass so the merged centre of mass never accelerates.
static void dockingStep(float dt)
{
	// The "DOCKED" confirmation runs down on the REAL frame clock, not the warped one: it
	// is a message being read by a person, and a five-second message that the simulation
	// clock eats in a single frame has not been shown to anybody.
	if (s_dockJoined > 0.0f) {
		s_dockJoined -= dt;
		if (s_dockJoined < 0.0f)
			s_dockJoined = 0.0f;
	}

	// ---- maintain the link table -------------------------------------------
	//
	// A link between ports now on DIFFERENT bodies means an undock happened
	// (staging cut the seam). The pair stays locked against re-capture until
	// they have genuinely departed — beyond capture range — at which point the
	// link has done its job and future approaches may dock again.
	for (int i = dockingLinkCount() - 1; i >= 0; i--) {
		const DockLink *l = dockingLinkGet(i);
		const int ga = s_ship.part[l->a_slot].group;
		const int gb = s_ship.part[l->b_slot].group;
		if (ga == gb)
			continue; // still one body: docked, occupied, nothing to review
		const int ba = dockingBodyOfGroup(ga);
		const int bb = dockingBodyOfGroup(gb);
		if (ba < 0 || bb < 0)
			continue; // one half is not being simulated right now; keep the lock
		// Face choice is irrelevant here and "top" is used for both sides on
		// purpose: the departure test has a whole capture range of slack, and a
		// port's two nodes differ by half its height - 0.25 m against a 3 m
		// threshold. The pose function still needs a name to look up a node.
		const DockPortPose pa = dockingPortPose(ba, l->a_slot, DOCK_FACE_NAME[0]);
		const DockPortPose pb = dockingPortPose(bb, l->b_slot, DOCK_FACE_NAME[0]);
		if (v2Len(v2Sub(pb.pos, pa.pos)) >
		    ((pa.reach < pb.reach) ? pa.reach : pb.reach))
			dockingLinkDrop(i); // properly departed: the pair may dock again someday
	}

	// ---- progress the active soft weld -------------------------------------
	if (s_dockWeld.grp_a >= 0) {
		s_dockWeld.t += dt;

		const int ia = dockingBodyOfGroup(s_dockWeld.grp_a);
		const int ib = dockingBodyOfGroup(s_dockWeld.grp_b);

		// Anything that went onto rails, parked, or despawned mid-pull releases
		// the magnet: docking a frozen body would be welding to a conic.
		if (ia < 0 || ib < 0 || !dockingLive(ia) || !dockingLive(ib)) {
			s_dockWeld.grp_a = -1;
			return;
		}

		CraftBody *A = &s_body[ia];
		CraftBody *B = &s_body[ib];

		wvec2 ra, va, rb, vb;
		craftBodyComState(A, &ra, &va);
		craftBodyComState(B, &rb, &vb);
		// The blend is float-layer physics, so the orbital doubles are narrowed
		// ONCE here and widened again only at the setState call - the discipline
		// -Wdouble-promotion enforces everywhere else in this file. Positions are
		// not narrowed: setState holds them untouched, so nothing here reads them.
		const vec2 va_f = v2((float)va.x, (float)va.y);
		const vec2 vb_f = v2((float)vb.x, (float)vb.y);

		const float ma = A->mass_now, mb = B->mass_now;
		const float msum = (ma + mb > 0.0f) ? ma + mb : 1.0f;

		const float k = 1.0f - expf(-dt / (DOCK_WELD_TIME * 0.25f));

		// Each body's velocity target: the momentum-conserving common velocity,
		// plus its share of the magnetic pull along the current port-to-port
		// line. Shares are inverse to mass, so the pair's centre of mass never
		// accelerates - the pull moves the halves together, not the assembly.
		float gap = 0.0f;
		const vec2 dir = dockingGapVec(&s_dockWeld, &gap);
		const float pull = (gap * 4.0f < DOCK_APPROACH_SPEED)
		                       ? gap * 4.0f
		                       : DOCK_APPROACH_SPEED;
		const float wa = mb / msum, wb = ma / msum;
		// The momentum-conserving common velocity, mass-weighted: this is where
		// the pair would drift if the magnets let go mid-pull.
		const vec2 vc = v2((va_f.x * ma + vb_f.x * mb) / msum,
		                   (va_f.y * ma + vb_f.y * mb) / msum);
		const vec2 target_a = v2Add(vc, v2Scale(dir, pull * wa));
		const vec2 target_b = v2Sub(vc, v2Scale(dir, pull * wb));
		const vec2 new_va = v2Add(va_f, v2Scale(v2Sub(target_a, va_f), k));
		const vec2 new_vb = v2Add(vb_f, v2Scale(v2Sub(target_b, vb_f), k));

		// Spin bleeds toward the mass-weighted mean with the same exponential -
		// a proxy for inertia weighting, which is not worth an accessor here:
		// the settle test below does not need a perfect angular solution, only
		// one that visibly stops.
		const float om_a = craftBodyAngularRate(A);
		const float om_b = craftBodyAngularRate(B);
		const float om   = (om_a * ma + om_b * mb) / msum;
		const float new_oma = om_a + (om - om_a) * k;
		const float new_omb = om_b + (om - om_b) * k;

		// ONE state write per body: position held, velocity and spin replaced.
		//
		// P24: through craftBodySetMotion and no longer through craftBodySetState. The
		// two calls did the same thing to the velocity, and craftBodySetState ALSO
		// replanted each body's physics frame and rebuilt its terrain chain — and, on
		// the pad, the VAB collider — sixty times a second each, for the whole length
		// of the pull. Nothing here needs a replant: position is being held, and
		// craftBodyStep maintains the frame during flight anyway.
		craftBodySetMotion(A, (wvec2){ (double)new_va.x, (double)new_va.y }, new_oma);
		craftBodySetMotion(B, (wvec2){ (double)new_vb.x, (double)new_vb.y }, new_omb);

		// Settled? Merge. Nearly-touching and nearly-still are the conditions the
		// soft weld exists to reach before the geometry becomes one body. The
		// relative velocity is read from the PRE-write pair: one frame of lag is
		// nothing at 0.05 m/s, and it keeps the test honest about the state the
		// solver will actually be stepping from.
		const vec2 rel = v2Sub(vb_f, va_f);
		if (gap < 0.05f && v2Len(rel) < 0.05f &&
		    fabsf(om_a - om_b) < 0.05f) {
			const int keep_is_a = dockingPickSurvivor(ma, mb) == 0;
			const int keep_grp = keep_is_a ? s_dockWeld.grp_a : s_dockWeld.grp_b;
			const int gone_grp = keep_is_a ? s_dockWeld.grp_b : s_dockWeld.grp_a;
			CraftBody *K = keep_is_a ? A : B;
			CraftBody *D = keep_is_a ? B : A;
			const int port_keep = keep_is_a ? s_dockWeld.port_a : s_dockWeld.port_b;
			const int port_gone = keep_is_a ? s_dockWeld.port_b : s_dockWeld.port_a;

			// Fuel crosses with the parts: the dying body's tank table is the
			// authoritative state for its OWN slots (fuel.h), so the survivor
			// copies those entries wholesale before the slots change hands.
			// P24: and the CHARGE with it, for exactly the same reason and out of
			// exactly the same shape of table — sim/electric.h's charge[] is one
			// float per craft slot, "shaped exactly like sim/fuel.h, on purpose".
			// Copying one and not the other meant a half that had been drifting in
			// shadow on its probe core came back aboard with the survivor's stale
			// copy of those slots, which is whatever they held at the moment of the
			// SPLIT: a flat battery reading full, or a charged one reading dead.
			for (int i = 0; i < s_ship.count; i++)
				if (s_ship.part[i].group == gone_grp) {
					K->fuel.remaining[i] = D->fuel.remaining[i];
					K->power.charge[i]   = D->power.charge[i];
				}

			const bool ok = dockingWeld(&s_ship, keep_grp, gone_grp,
			                            v2((float)craftBodyOrigin(K).x, (float)craftBodyOrigin(K).y),
			                            craftBodyDrawRot(K),
			                            v2((float)craftBodyOrigin(D).x, (float)craftBodyOrigin(D).y),
			                            craftBodyDrawRot(D),
			                            port_keep);
			if (ok) {
				// The survivor compiles across both sections; the dying body's
				// world goes back to the pool via the one removal path that
				// knows about s_active and the swap-last.
				//
				// P24, wave 7 — THE ANSWER IS READ. It used to be discarded, alone
				// among this file's six craftBodyRebuild call sites; every other one
				// checks it and rolls the group assignment back. This site cannot roll
				// back: docking.h is explicit that on success dockingWeld retires the
				// freed group id and never reuses it, and the incoming section's
				// offsets have already been rewritten from the dying body's frame into
				// the survivor's. The merge is committed by the time we get here, so
				// completing it is the only self-consistent thing left to do — what a
				// discarded `false` cost was any chance of NOTICING.
				//
				// What a failure means is worth stating, because it bounds how much
				// this is worth: craftbody.h's P24 doctrine is that a refused
				// compileGroup leaves the body that was there untouched, so K keeps
				// flying on its PRE-dock hull and mass while s_ship says it now owns
				// the incoming parts. Those parts draw, and are weightless and
				// non-colliding. That is a strange craft, not a dead one.
				// It is also very hard to reach: the merged group is a strict superset
				// of a group that already compiled, and a hull over a superset cannot
				// come out with fewer points, so the geometric refusals are unreachable
				// here by construction. What is left is allocation failure.
				const bool rebuilt = craftBodyRebuild(K);
				dockingLinkAdd(port_keep, port_gone);
				const int di = (int)(D - s_body);
				const int ki = (int)(K - s_body);
				const int last = s_bodyCount - 1;
				// DOCKING FEEDBACK (P20). Read BEFORE dropBody, because the
				// swap-last inside it rewrites both indices and s_active with
				// them — asking afterwards would be asking about a different
				// body. Only the player's own dock is announced; see the note
				// on DOCK_JOINED_SHOW_S.
				if (s_active == di || s_active == ki)
					s_dockJoined = DOCK_JOINED_SHOW_S;
				if (di == s_active)
					s_active = ki; // the player keeps flying: now one craft
				dropBody(di);

				// ...and if it DID fail, it gets exactly one more go, here rather
				// than above, because dropBody has just called craftBodyExit on the
				// dying half and handed a whole Box2D world back to the heap. Since
				// allocation failure is the only cause that survives the reasoning
				// above, this second attempt runs in materially different conditions
				// from the first — it is not a blind retry, and it is not a raised
				// retry count standing in for a diagnosis. One dock, one extra call.
				//
				// The survivor has MOVED by now: dropBody swap-lasts, so if K was the
				// last body its contents are at `di` and the `K` pointer is stale.
				// ki != di always (they are two different bodies), so `ki == last`
				// implies di != last, which is exactly the case where the swap ran.
				if (!rebuilt) {
					CraftBody *const S = &s_body[ki == last ? di : ki];
					(void)craftBodyRebuild(S);
				}
			}
			// A refused weld just releases: no link recorded, sections drift.
			s_dockWeld.grp_a = -1;
			return;
		}

		// Two seconds without settling means the pull lost (something kept
		// thrusting, or a fixture the settle test can never satisfy). Release
		// rather than weld across a visible gap.
		if (s_dockWeld.t > 8.0f * DOCK_WELD_TIME) {
			s_dockWeld.grp_a = -1;
			return;
		}
		return;
	}

	// ---- fresh captures ------------------------------------------------------
	for (int i = 0; i < s_bodyCount; i++) {
		if (!dockingLive(i))
			continue;
		for (int j = i + 1; j < s_bodyCount; j++) {
			if (!dockingLive(j))
				continue;

			for (int si = 0; si < s_ship.count; si++) {
				const Part *di_ = &s_parts.part[s_ship.part[si].part];
				if (!partIsDockingPort(di_) || s_ship.part[si].group != s_body[i].group)
					continue;
				for (int sj = 0; sj < s_ship.count; sj++) {
					const Part *dj_ = &s_parts.part[s_ship.part[sj].part];
					if (!partIsDockingPort(dj_) || s_ship.part[sj].group != s_body[j].group)
						continue;

					// One dock per port, and a pair that JUST undocked stays
					// locked until it has left range (maintained above).
					if (dockingLinksOccupied(si) || dockingLinksOccupied(sj))
						continue;
					if (dockingLinksPaired(si, sj))
						continue;

					static const char *const faces[2] = { "top", "bottom" };
					for (int fi = 0; fi < 2; fi++) {
						const DockPortPose pa = dockingPortPose(i, si, faces[fi]);
						for (int fj = 0; fj < 2; fj++) {
							const DockPortPose pb = dockingPortPose(j, sj, faces[fj]);
							if (!dockingCanCapture(&pa, &pb))
								continue;
							// Capture: the magnet engages. The faces that met are
							// remembered so the pull aims at the same pair of
							// nodes every frame after.
							s_dockWeld.grp_a  = s_body[i].group;
							s_dockWeld.grp_b  = s_body[j].group;
							s_dockWeld.port_a = si;
							s_dockWeld.port_b = sj;
							s_dockWeld.face_a = fi;
							s_dockWeld.face_b = fj;
							s_dockWeld.t      = 0.0f;
							return;
						}
					}
				}
			}
		}
	}
}

// ---------------------------------------------------------------------------
// EVA (P23) — LEAVING THE CRAFT.
//
// Everything the astronaut needs from the world, and the one input that opens the hatch.
// sim/eva.h holds the state machine and is host-tested; this is the part that has to know
// what a craft is.
//
// THE BINDING IS SELECT + B, and it is the last one on the machine. Every key is spoken for
// (6.6's "A CHORD BECAUSE NOTHING ELSE IS LEFT" lists them), so a chord it had to be, and the
// three keys that already carry one — X, Y and B — are the three whose solo meaning survives
// being suppressed while SELECT is down. B is warp-DOWN, and warp-down is now gated on SELECT
// not being held, exactly as warp-UP on Y already was for the RCS chord. That symmetry is the
// reason B was chosen over A: A both stages and deploys the chute, and gating the single most
// important control in the game behind "as long as you are not also touching SELECT" is a way
// to lose a rocket.
//
// It is ONE key for both directions. Out when inside, back in when outside and close enough —
// the same shape as the legs and RCS toggles beside it, and one less thing to remember than a
// second chord for boarding.
// ---------------------------------------------------------------------------

// The flown craft's longitude about the primary, which is the frame the astronaut lives in.
// Taken from the centre of mass and not from the root part, so it is the same point the
// camera follows and the two cannot disagree about where the rocket is.
static double craftTheta(const CraftBody *cb)
{
	wvec2 r, v;
	craftBodyComState(cb, &r, &v);
	return atan2(r.y, r.x);
}

// Does this body carry someone who could get out? CREW, not partIsCommand: a probe core is a
// command part and flies a rocket perfectly well, and there is nobody inside it. Sending an
// astronaut out of an unmanned satellite is the kind of thing that reads as a bug the first
// time a player sees it and as a joke the second.
static bool craftHasCrew(const CraftBody *cb)
{
	if (!cb || !cb->craft || !cb->craft->table)
		return false;
	const Craft *c = cb->craft;
	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != cb->group)
			continue;
		if (c->table->part[c->part[i].part].crew > 0)
			return true;
	}
	return false;
}

// May the hatch open right now? Landed, crewed, and a craft to be landed in. `worldCraftLanded`
// is the same test the HUD and the mission log use, so "landed" means one thing in this game.
static bool evaCanExit(const CraftBody *cb)
{
	return cb && worldCraftLanded() && craftHasCrew(cb);
}

// The SELECT+B press, in both directions. Returns nothing: every outcome is a state change
// the HUD reads next frame, including the refusal.
static void evaToggle(const CraftBody *cb)
{
	if (s_eva.on) {
		// Boarding needs a craft to board. If the rocket the astronaut climbed out of has
		// since been destroyed there is nothing to get into and nothing sensible to do, so
		// the press is refused rather than teleporting them into a fireball.
		if (cb && evaBoard(&s_eva, craftTheta(cb), PRIMARY_R)) {
			s_evaFollowSeeded = false;   // the camera hands back to the rocket next frame
			s_followSeeded    = false;
			audioPlay(AUDIO_SND_UI_OK);
		} else {
			s_evaDenied = EVA_DENY_FRAMES;
			audioPlay(AUDIO_SND_UI_TICK);
		}
		return;
	}

	if (!evaCanExit(cb)) {
		s_evaDenied = EVA_DENY_FRAMES;
		audioPlay(AUDIO_SND_UI_TICK);
		return;
	}

	evaExit(&s_eva, craftTheta(cb), PRIMARY_R);
	s_evaFollowSeeded = false;   // the camera takes over on the astronaut next frame
	audioPlay(AUDIO_SND_UI_OK);
}

// Where the astronaut is standing, in the primary's frame — the figure's BOOTS, on the
// terrain at their own longitude. Seated per-frame off terrainRadiusAt for the reason the
// launchpad is: the ground here has noise and craters in it, and a walker on a chord across
// them would sink into every dip.
static wvec2 evaWorldPos(void)
{
	const double th = s_eva.theta;
	const double r  = terrainRadiusAt(&s_terrain, th);
	return wv(r * cos(th), r * sin(th));
}

// ---------------------------------------------------------------------------
// P20 — THE FLIGHT HUD's STATE.
//
// Gathered once per frame into one struct, so the panel pass and the text pass are drawing
// the same numbers and so the dirty test below has one thing to compare.
//
// THE DIRTY TEST IS WHY THIS IS NOT JUST READ IN worldDraw. gfx/screen.h's C20 skip only
// works if a scene marks the bottom dirty BEFORE screenBeginFrame, and the HUD's state moves
// on almost every frame in flight and on none of them while the rocket sits on the pad with
// the engine off. Comparing the DISPLAYED precision rather than the raw floats is what makes
// that second case actually skip: the altitude float jitters in the last bits from contact
// solving, and testing it directly would redraw sixty times a second to show the same "ALT
// 0 m" it showed last frame.
// ---------------------------------------------------------------------------
static FlightHud s_hud;

// Round half away from zero, which is what printf's %.1f and %.2f do. Written out rather than
// reached for as lroundf because altitude is signed and a plain `+ 0.5f` rounds a negative
// number the wrong way — an altitude of -10050 m would bucket with -10000 instead of -10100.
static int hudRound(float v)
{
	return (int)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

// The formatted state, as the integers the HUD actually prints plus the gauge fills quantised
// to a pixel of bar. Two frames with the same digest are two frames that would draw the same
// picture, which is exactly the question screenMarkBottomDirty is asking.
static void hudDigest(const FlightHud *h, int *d, int n)
{
	int i = 0;
	d[i++] = (int)(h->fuel     * 296.0f);      // GAUGE_W: a pixel of fill
	d[i++] = (int)(h->charge   * 296.0f);
	d[i++] = (int)(h->throttle * 296.0f);
	d[i++] = (int)(h->fuel     * 100.0f + 0.5f);
	d[i++] = (int)(h->charge   * 100.0f + 0.5f);
	d[i++] = (int)(h->throttle * 100.0f + 0.5f);
	d[i++] = (int)(h->exposure * 100.0f + 0.5f);
	d[i++] = (int)h->power_net;
	// P24 — the three quantisations below ROUND, and the ones around them truncate, because
	// each one has to match how scene/flighthud.c prints that same number. `%d` of a float
	// truncates and `%.1f`/`%.2f` round, so a digest that truncated a printed-rounded value
	// went one bucket stale: TWR ticking 1.234 -> 1.236 at a held throttle prints 1.23 ->
	// 1.24 while (int)(twr*100) stays 123 both times, and the footer keeps the old digit
	// until something else in the digest moves. Same shape for altitude in km and mass in
	// tonnes. The metre, m/s, kg and kelvin rows are NOT rounded here — they are printed
	// with %d, so truncation is what matches them.
	d[i++] = (h->altitude >= 10000.0f || h->altitude <= -10000.0f)
	         ? hudRound(h->altitude / 100.0f)   // one decimal of km, printed %.1f
	         : (int)h->altitude;                // metres, printed %d
	d[i++] = (int)h->vspeed;
	d[i++] = (int)h->speed;
	d[i++] = hudRound(h->twr * 100.0f);
	d[i++] = h->mass >= 1000.0f ? hudRound(h->mass / 100.0f) : (int)h->mass;
	d[i++] = (int)h->heat;
	d[i++] = h->warp;
	d[i++] = h->parts;
	// LANDING GEAR (P20). The extension is quantised to a percent — finer than the
	// three-state label strictly needs, and deliberately so: the digest gates the BOTTOM
	// screen only, so the cost of the extra sensitivity is at most one redraw per percent
	// during the 0.83 s the gear is actually moving.
	//
	// MEASURED, NOT ASSUMED. Leaving the gear out of this digest is a real bug and it was
	// live: scratchpad/p20legs9 has the top screen showing the struts fully out and, in the
	// SAME frame, a footer still reading GEAR UP. A craft parked on the pad changes nothing
	// else in this digest, so the bottom screen simply never redrew.
	d[i++] = (int)(h->leg_frac * 100.0f + 0.5f);
	// DOCKING (P20) rides the same word rather than taking a slot of its own: it has three
	// values, the word has bits spare, and a footer line that appeared without the bottom
	// screen redrawing would be exactly the gear bug again. Shifted clear of the flags above
	// so a state of 2 cannot be mistaken for a flag being set.
	//
	// EVA (P23) rides it too, from bit 8 up — dock_state's three values occupy bits 6 and 7.
	// Same argument as the gear: the astronaut appearing on the footer without the bottom
	// screen redrawing is exactly the bug scratchpad/p20legs9 caught, and a walking astronaut
	// changes NOTHING else in this digest, because the craft they climbed out of is parked.
	d[i++] = (h->rcs_on ? 1 : 0) | (h->powered ? 2 : 0)
	       | (h->has_fuel ? 4 : 0) | (h->has_battery ? 8 : 0)
	       | (h->legs_on ? 16 : 0) | (h->has_legs ? 32 : 0)
	       | (h->dock_state << 6)
	       | (h->eva_on ? 256 : 0) | (h->eva_board ? 512 : 0)
	       | (h->eva_denied ? 1024 : 0);
	// The primary's name is a pointer into a static table, so the pointer IS the identity —
	// and the one thing that has to be caught is it CHANGING, on an SOI transition.
	d[i++] = (int)(intptr_t)h->body;
	while (i < n)
		d[i++] = 0;
}

// One more than hudDigest writes, so adding a field is one edit and not two — the tail is
// zero-filled and a short digest is still a correct one.
#define HUD_DIGEST_N 20

static void gatherHud(void)
{
	const CraftBody *cb = activeBody();

	memset(&s_hud, 0, sizeof s_hud);
	s_hud.body = worldPrimaryName();
	s_hud.warp = s_warpLevel;

	// EVA (P23). OUTSIDE the `if (cb)` below, because two of the three are true whether or
	// not there is still a craft to go back to: an astronaut whose rocket exploded is very
	// much still outside, and the footer has to keep saying so.
	s_hud.eva_on     = s_eva.on;
	s_hud.eva_denied = s_evaDenied > 0;
	s_hud.eva_board  = s_eva.on && cb &&
	                   evaArcToCraft(&s_eva, craftTheta(cb), PRIMARY_R) <= (double)EVA_BOARD_M;

	if (cb) {
		s_hud.has_fuel    = craftGroupFuelCapacity(cb->craft, cb->group)   > 0.0f;
		s_hud.fuel        = craftBodyFuelFraction(cb);
		s_hud.has_battery = craftGroupChargeCapacity(cb->craft, cb->group) > 0.0f;
		s_hud.charge      = craftBodyChargeFraction(cb);
		s_hud.power_net   = craftBodyPowerNet(cb);
		s_hud.exposure    = craftBodySolarExposure(cb);
		s_hud.powered     = craftBodyIsPowered(cb);
		s_hud.throttle    = craftBodyThrottle(cb);
		s_hud.rcs_on      = craftBodyRcsOn(cb);
		// LANDING GEAR (P20). The command and the actual extension, kept apart all the
		// way to the glyph — see the FlightHud comment. `cb->legs` is the count of leg
		// parts craftBodyRebuild collected, and a zero there is what hides the readout.
		s_hud.has_legs    = cb->legs > 0;
		s_hud.legs_on     = craftBodyLegsOn(cb);
		s_hud.leg_frac    = craftBodyLegFraction(cb);
		s_hud.parts       = craftGroupCount(cb->craft, cb->group);

		// DOCKING (P20). CAPTURED outranks JOINED on purpose: undocking and re-capturing
		// inside the five seconds is a real thing a player does while lining a station up,
		// and a stale "DOCKED" sitting over a live approach would be worse than no line.
		//
		// The capture is only the PLAYER's when their group is one of the welded pair — the
		// magnet runs for every live body, including two derelicts meeting off screen.
		if (s_dockWeld.grp_a >= 0 &&
		    (cb->group == s_dockWeld.grp_a || cb->group == s_dockWeld.grp_b))
			s_hud.dock_state = HUD_DOCK_CAPTURED;
		else if (s_dockJoined > 0.0f)
			s_hud.dock_state = HUD_DOCK_JOINED;

		// Altitude, vertical speed and TWR through the public readouts, because those three
		// already answer correctly for a craft on rails and reading the body directly would
		// freeze them the moment it went up (see worldCraftAltitude's own note).
		s_hud.altitude = worldCraftAltitude();
		s_hud.vspeed   = worldCraftVSpeed();
		s_hud.twr      = worldCraftTWR();

		// ORBITAL speed about the primary — the magnitude of the centre-of-mass velocity,
		// taken from the SAME pair the trajectory is drawn from, so the number and the conic
		// on the top screen can never disagree.
		//
		// MEASURED on the pad: 0 m/s. The planets here do not rotate (SUN_ANGLE is fixed and
		// there is no day length yet), so there is no surface velocity to carry and the
		// ground frame and the inertial frame are the same frame. If a rotation period is
		// ever added this reading starts at a few hundred m/s on the pad, which is correct
		// and is not a bug in this line.
		wvec2 r, v;
		craftBodyComState(cb, &r, &v);
		s_hud.speed = (float)wvLen(v);

		s_hud.mass = worldCraftMassNow();
		s_hud.heat = worldCraftHeatK();
	} else {
		// No craft: the gauges read empty and honest, and `powered` is true because there is
		// nothing to warn about. Everything else is the memset's zero.
		s_hud.powered = true;
	}

	// P24: `have` is a FILE static and not a function static, because it has to be cleared
	// from worldInit. Left as a function static it outlived the scene, and the bottom target
	// does not: fly from the pad, quit to the title (which draws its own menu on that same
	// target), then fly the same craft again, and the first digest of the new flight is
	// bit-identical to the last digest of the old one — same body, same parts, same full
	// tanks, zero throttle, zero altitude. memcmp reported no change, so the screen was
	// never marked dirty and the flight ran under a picture of the title menu until some
	// tracked number finally moved.
	static int prev[HUD_DIGEST_N];
	int        now[HUD_DIGEST_N];

	hudDigest(&s_hud, now, HUD_DIGEST_N);
	if (!s_hudDigestHave || memcmp(now, prev, sizeof now) != 0) {
		memcpy(prev, now, sizeof now);
		s_hudDigestHave = true;
		screenMarkBottomDirty();
	}
}

void worldUpdate(float dt)
{
	// 12.3. BEFORE ANY OF IT. Returning here is what freezes the scene: no physics step, no
	// camera, no warp clock, no fuel burn.
	if (s_paused) {
		pauseUpdate();
		if (s_savedFlash > 0)
			s_savedFlash--;
		return;
	}

	circlePosition cp;
	hidCircleRead(&cp);

	const double pad_x = cameraDeadzone((double)cp.dx / CIRCLE_FULL);
	const double pad_y = cameraDeadzone((double)cp.dy / CIRCLE_FULL);

	const u32 held = hidKeysHeld();
	int zoom = 0;
	if (held & KEY_R) zoom += 1;   // R zooms OUT — more metres per pixel
	if (held & KEY_L) zoom -= 1;

#ifdef APSIS_MAP_PROBE
	// The ramp. MPP_NEAR -> the camera's far limit over MAP_PROBE_FRAMES frames,
	// geometrically, then it holds at the far end. Frame-driven rather than dt-driven on
	// purpose: Azahar does not run at 60 Hz, and a dt-driven ramp would put a different
	// number of samples in each tier on every run, which is the one thing a table like this
	// must not do.
	//
	// 8.2d. The top of the sweep is `s_cam.mpp_max`, read off the camera, and not the
	// MPP_FAR constant it used to be — that constant no longer exists, because the far end
	// now follows the primary. Reading it off the camera is also what makes the probe sweep
	// the range the player actually has rather than a second copy of it.
	(void)zoom;
	if (s_mapProbeFrame >= 0 && s_mapProbeFrame < MAP_PROBE_FRAMES) {
		const double top = s_cam.mpp_max;
		const double k   = exp(log(top / MPP_NEAR) / (double)MAP_PROBE_FRAMES);
		if (s_mapProbeRamp == 0)
			s_cam.mpp = MPP_NEAR;   // start the sweep at the bottom of the range, not at MPP_START
		s_cam.mpp *= k;
		if (s_cam.mpp > top)
			s_cam.mpp = top;
		s_mapProbeRamp++;
	}
#else
	cameraZoom(&s_cam, zoom, (double)dt);
#endif

	// EVA (P23). The stick is the astronaut's legs while the hatch is open, so the camera
	// pan and the RCS translate below both have to stand down — a camera that panned while
	// walking would slide the eye off the figure the stick is moving, and a translate demand
	// would fire the thrusters of an empty rocket from outside it.
	//
	// The walk happens HERE, in the same place the pan it replaces used to, so the frame
	// that draws the astronaut is the frame their legs moved. Only pad_x is read: this is a
	// 2D game on a planet's surface and there is no up to walk in.
	if (s_eva.on)
		evaWalk(&s_eva, (float)pad_x, dt, PRIMARY_R);

	// 5.5. X is the TRANSLATE modifier: while it is held the circle pad is the RCS
	// translation stick and the camera does not pan. A modifier rather than a second stick
	// because the Old 3DS has one, and rather than a mode toggle because translation is
	// something a player does for a second at a time while docking or nudging a landing —
	// a mode you can forget you are in would leave the camera dead with no clue why.
	const bool translating = (held & KEY_X) != 0;
	if (!translating && !s_eva.on)
		cameraPan(&s_cam, pad_x, pad_y, (double)dt);

	// SELECT CHORDS, EITHER ORDER (P20). Both flight chords used to read "SELECT is held
	// AND the other key went down this frame", which quietly demanded that the player
	// press SELECT strictly first. Two fingers arriving on the same frame — or in the
	// wrong order by one frame — did nothing at all, and nothing on screen said why.
	//
	// MEASURED, NOT ASSUMED. scratchpad/p20key3 flew with hidKeysHeld() printed on the
	// HUD: pressing X first and SELECT second reads 1028 (KEY_X|KEY_SELECT) and fires,
	// and the same two keys the other way round read 4 (KEY_SELECT alone). Whatever eats
	// the second press, a chord that only works one way round is a bug for a player too,
	// so the test is now symmetric: it fires on whichever key COMPLETES the pair.
	//
	// It still cannot double-fire. Each side needs a down edge on a different key, and
	// two keys cannot both have their down edge on the same frame and both find the other
	// already `held`-from-last-frame — held includes this frame's presses, so a genuine
	// same-frame chord fires exactly once, on the first arm that matches.
	const u32  chordDown = hidKeysDown();
	const bool selHeld   = (held & KEY_SELECT) != 0;
	const bool selDown   = (chordDown & KEY_SELECT) != 0;
	#define SEL_CHORD(k) ((selHeld && (chordDown & (k))) || \
	                      (((held & (k)) != 0) && selDown))

	// 6.6. SWITCH THE FLOWN CRAFT ON L+R, edge-triggered on whichever shoulder completes the
	// chord.
	//
	// A CHORD BECAUSE NOTHING ELSE IS LEFT. Every button on the Old 3DS is bound — A stages,
	// B steps warp down, X is the translate modifier, Y toggles RCS, L and R zoom, SELECT
	// steps warp up, the D-pad is throttle and steering, START exits — and since 6.5 the
	// touch panel is the node's. L+R is the one combination that already means nothing: the
	// two contributions to `zoom` above are +1 and -1, so holding both nets to zero and the
	// camera sits still. Every other chord would have to steal from a control that does
	// something, and this one steals from a control that, held together, does not.
	//
	// BEFORE the physics loop below, so the body that steps, stages, throttles and steers
	// this frame is the one the player just switched to — and, more importantly, before
	// `expireDebris()`. A body that is off screen and above the atmosphere is one frame away
	// from being swept, and switching to it after the sweep would hand the player a craft
	// that had already been deleted.
	//
	// The node goes with it. `s_node` is planned against `s_curOrbit`, which belongs to
	// whichever body is active; carrying it across would leave a burn plotted against another
	// craft's orbit and read as the planner having gone wrong. Cleared rather than
	// reinterpreted, for the same reason 6.4 refuses to warp rather than guess.
	{
		const u32 downNow = hidKeysDown();
		if (s_bodyCount > 1 && (held & KEY_L) && (held & KEY_R) &&
		    (downNow & (KEY_L | KEY_R))) {
			s_active = (s_active + 1) % s_bodyCount;
			nodeClear(&s_node);
			s_switches++;
		}
	}

	// 10.6/10.7. What HAPPENED this frame, for the sound cues and the tutorial. Collected
	// out here rather than read back afterwards because both of the interesting events are
	// edges inside the block below and neither leaves a lasting trace: fireStage returns the
	// number of parts it dropped and then the rocket simply has fewer parts, and breakJoints
	// is the same. A test taken after the fact — "did the part count fall?" — would also fire
	// on expireDebris, which is not a bang.
	int       tookStage  = 0;   // parts separated by the player pressing A
	int       tookBreak  = 0;   // parts torn off by load or heat
	const int burnupsWas = s_burnups;

	// The craft, before the camera's arc is read below — so a frame draws the position the
	// physics just produced rather than the one from the frame before it.
	{
		CraftBody *act = activeBody();

		// EVA (P23). THE ROCKET'S CONTROLS ARE DEAD WHILE THE CREW ARE OUTSIDE IT. Every
		// binding in this block is gated on it, and that is not tidiness: the astronaut only
		// gets out of a LANDED craft, so a throttle press from out here would light the
		// engines of a rocket standing on the pad and fly it away without them. Staging would
		// scatter it, steering would tip it over, and the chute would pop on the ground.
		//
		// Written as one flag read at the top rather than a gate per binding, so a binding
		// added later inherits it by sitting inside the block instead of by being remembered.
		const bool flying = !s_eva.on;

		// 5.2. STAGE ON A. Edge-triggered, not held: a decoupler fires once, and a held
		// button at 60 Hz would empty a whole rocket in a fifth of a second. KEY_A was free —
		// L and R are zoom (3.6), the D-pad is throttle (4.4) and the circle pad pans.
		if (flying && act && (hidKeysDown() & KEY_A))
			tookStage = fireStage();

		// 4.4. Throttle on the D-pad: held up ramps in, held down ramps out. A ramp rather
		// than a step because a digital pad has no in-between, and a rocket that can only be
		// at 0 or 100 cannot be flown. THROTTLE_RATE is the full sweep in one second, which
		// is fast enough not to feel like waiting and slow enough to stop at a half.
		//
		// 5.2. The ACTIVE body only. A dropped booster keeps whatever throttle it had when
		// it left (phys/craftbody.c copies it across), which is what a real one does — the
		// player is no longer flying it and cannot turn it down.
		act = activeBody();   // fireStage may have rebuilt it
		int th = 0;
		if (held & KEY_DUP)   th += 1;
		if (held & KEY_DDOWN) th -= 1;
		if (flying && act && th != 0)
			craftBodySetThrottle(act,
			                     craftBodyThrottle(act) + (float)th * THROTTLE_RATE * dt);

		// 5.5. STEER ON THE D-PAD's OTHER AXIS, and RCS on Y.
		//
		// Left and right were the only free pair left: the circle pad pans the camera (3.6),
		// L and R zoom it, up and down are the throttle, A stages and B is the pause the
		// scene does not have yet. Putting steering on the pad instead would have cost the
		// camera, which is the control the player uses to work out WHY the rocket is
		// tipping over.
		//
		// It is a STEP, not a ramp like the throttle: a digital pad has no in-between, and
		// unlike a throttle an attitude command is something you hold for a moment and let
		// go of. Ramping it would make the first half-second of every correction weaker
		// than the player asked for, which reads as lag.
		//
		// LEFT IS COUNTER-CLOCKWISE, which is +1 (craftbody.h's convention all the way
		// down), and it turns the nose to the left of the screen when the craft is upright.
		float st = 0.0f;
		if (held & KEY_DLEFT)  st += 1.0f;
		if (held & KEY_DRIGHT) st -= 1.0f;
		if (act)
			craftBodySetSteer(act, flying ? st : 0.0f);

		// The translation demand, in the CRAFT's OWN AXES — pad up pushes along the nose,
		// pad right out of its right side, whatever way the craft happens to be pointing.
		// Craft-relative rather than screen-relative because the thrusters are bolted to
		// the craft: a screen-relative demand would need the body's angle and would make
		// the same stick position mean a different thing every second while tumbling.
		if (act)
			craftBodySetTranslate(act,
			                      (flying && translating) ? (float)pad_x : 0.0f,
			                      (flying && translating) ? (float)pad_y : 0.0f);

		// 13.x. Y is TIME WARP UP now — SELECT, its old key, opens the pause menu (main.c).
		// The RCS toggle moves to the SELECT+Y chord: hold SELECT, tap Y. It stays
		// edge-triggered for the same reason as before, and the chord cannot misfire while
		// warping because warp-up reads Y only when SELECT is NOT held.
		//
		// C-stick up also steps warp up, for the New 3DS's extra stick; the Old 3DS has no
		// C-stick, which is why Y carries the binding rather than relying on it.
		if (flying && act && SEL_CHORD(KEY_Y))
			craftBodySetRcs(act, !craftBodyRcsOn(act));

		// CHUTES/LEGS (P6). Everything this feature adds to flight input is inside this
		// one marked block; nothing above or below it changed.
		//
		// LEGS on the SELECT+X chord, edge-triggered exactly like the RCS chord above it.
		// There is no unbounded key left to take — see 6.6's "A CHORD BECAUSE NOTHING
		// ELSE IS LEFT" — and X alone is the translate modifier, whose co-fire here is
		// harmless: a tap of the chord carries no circle-pad demand, so nothing
		// translates while the legs toggle, and the translation demand set earlier this
		// frame is overwritten by nothing.
		if (flying && act && SEL_CHORD(KEY_X))
			craftBodySetLegs(act, !craftBodyLegsOn(act));

		// EVA (P23). SELECT+B, the last chord the machine has. See the EVA block above
		// worldUpdate for why B and not A, and why one key does both directions.
		//
		// NOT gated on `flying`: this is the control that ENDS an EVA, so gating it on
		// being aboard would open a hatch that could never be closed again.
		if (SEL_CHORD(KEY_B))
			evaToggle(act);
		#undef SEL_CHORD

		// CHUTE on the STAGE BUTTON, SFS muscle memory: the same press that fires a
		// decoupler asks any packed canopy on the surviving body to open. The mechanics.h
		// gates make that safe to lean on — too high or too fast REFUSES, so every ascent
		// stage press is a silent no-op and a descent press under 250 m/s opens the
		// drogue. `act` is already the post-staging body (refreshed above, after
		// fireStage may have rebuilt it).
		if (flying && act && (hidKeysDown() & KEY_A))
			craftBodyDeployChute(act);

		// 6.4. TIME WARP, decided before the clock moves.
		//
		// The ceiling first, then the buttons, then a final clamp. The last step is not
		// redundant: the ceiling can fall on a frame the player pressed nothing at all — a
		// craft whose periapsis has just dipped into the atmosphere, or an engine that has
		// just been lit — and without it the level would keep whatever it was and the clock
		// would run fast through exactly the event that lowered the ceiling.
		//
		// SELECT steps up and B steps down, both edge-triggered. Every other control is
		// taken: the circle pad pans, X is the translate modifier, L and R zoom, the D-pad
		// is throttle and steering, A stages, Y warps up (SELECT+Y toggles RCS) and START
		// pauses. B and the C-stick were what was left. Edge-triggered because held at
		// 60 Hz either one would run the whole nine-step ladder in under a sixth of a second.
		const WarpLimit lim = warpLimitNow(dt);
		s_warpMax = warpMaxLevel(&lim);

		const u32 warpDown = hidKeysDown();
		if ((warpDown & KEY_Y) && !(hidKeysHeld() & KEY_SELECT))
			s_warpLevel = warpStep(s_warpLevel, +1, &lim);
		if (warpDown & KEY_CSTICK_UP)
			s_warpLevel = warpStep(s_warpLevel, +1, &lim);
		// EVA (P23). SELECT is now a modifier for B as well, so warp-down stands down while
		// it is held — the same gate warp-up on Y has carried since the RCS chord took it,
		// and for the same reason: a chord whose solo key also fires does two things on one
		// press, and the player only asked for one.
		if ((warpDown & KEY_B) && !(hidKeysHeld() & KEY_SELECT))
			s_warpLevel = warpStep(s_warpLevel, -1, &lim);

#ifdef APSIS_WARP_PROBE
		// Frame-driven, for the same reason 6.3's zoom ramp is: the key harness cannot press
		// SELECT nine times to a schedule, and a run whose rungs land in different places
		// every time cannot be compared with itself. Holds at the top rather than wrapping,
		// so a long run keeps sampling 100,000x instead of falling back to 1x.
		//
		// `#if` rather than `if`, because at WARP_PROBE_HOLD=0 — the setting that hands the
		// ladder back to the buttons, which 6.5's probe builds with — the compiler folds the
		// division and warns about it even though the runtime guard would never reach it.
#if WARP_PROBE_HOLD > 0
		if (s_warpProbeFrame >= 0) {
			const int want = s_warpProbeFrame / WARP_PROBE_HOLD;
			s_warpLevel = (want < WARP_LEVELS) ? want : WARP_LEVELS - 1;
		}
#endif
#endif

#ifdef APSIS_SOI_PROBE
		// 8.2. Held at one rung for the whole run rather than ramped: the crossing must
		// happen at a rate that is the SAME on the frame before it and the frame after it,
		// or the frame-cost comparison in 8.2f would be measuring a change of warp level.
		// The clamp below still gets the last word, so if the conic ever dipped into the
		// air the level would fall and `level` in the CSV would say so.
		s_warpLevel = SOI_PROBE_WARP;
#endif

		s_warpLevel = warpClamp(s_warpLevel, &lim);

		// 6.1. The simulation clock, advanced before anything reads it, so that the state a
		// frame draws is the state AT the time it reports — not one frame behind it.
		//
		// 6.4. And by the WARPED amount, which at level 0 is exactly `dt` — warpAdvance
		// multiplies by a rate of exactly 1.0 there, so an unwarped frame is bit-for-bit
		// what it was before time warp existed. That is the property the 6.4 measurement
		// rests on: if 1x had changed, "no meaningful difference at 100,000x" would be
		// comparing against a moved baseline.
		s_simTime += warpAdvance(s_warpLevel, (double)dt);

		// Every body steps, including the ones falling away. See WORLD_BODY_MAX on why none
		// of them is ever removed.
		//
		// 6.1. Except the ones on rails, which are evaluated instead of integrated. The
		// decision is taken per body and per frame, from the body's own altitude, so a
		// discarded booster on a suborbital arc keeps its Box2D physics while the stage that
		// made orbit does not.
#ifdef APSIS_C14_PROBE
		s_c14FrameOther = 0;
		if (s_bodyCount > s_c14MaxBodies)
			s_c14MaxBodies = s_bodyCount;
		s_c14StepFrames++;
#endif
		// P20. Where the Sun is, in the primary's frame, refreshed ONCE for the whole body
		// list. Every body in `s_body` orbits the same primary, so this walk is identical for
		// all of them, and systemBodyState is not free — doing it inside stepOrRail would pay
		// for it once per stage on a rocket that has just shed four boosters. See
		// solarExposureAt on what reads it.
		s_sunOffset = wv(0.0, 0.0);
		if (s_primary != BODY_SUN)
			systemBodyState(&s_system, s_primary, s_simTime, &s_sunOffset, NULL);

		for (int b = 0; b < s_bodyCount; b++)
			stepOrRail(b, dt);
#ifdef APSIS_C14_PROBE
		// The WORST frame and not just the mean: C14 is a frame-time argument, and a mean
		// that stays flat while one frame in a thousand doubles is exactly the shape of
		// answer this project's 13.0 ms target exists to reject.
		if (s_c14FrameOther > s_c14WorstOther)
			s_c14WorstOther = s_c14FrameOther;
#endif

		// DESTRUCTION (P17). The fireballs age BEFORE the new ones are spawned, so a ball
		// lit this frame is drawn at age zero — white-hot and full size — instead of opening
		// one frame in. By the unwarped `dt` and not the warped one: an explosion is scenery
		// the player is watching, and at 100,000x it would otherwise be over inside the
		// frame that started it.
		explosionStep(&s_boom, dt);

		// P20's separation puffs, on the same unwarped clock and beside the pool they were
		// modelled on. Warp is the whole argument for `dt` here rather than `warpedDt(dt)`:
		// staging IS reachable under warp (it drops the craft off rails, see fireOneStage),
		// and at 1,000x a 0.55 s puff would be born and dead inside one frame — the player
		// would press the button and see nothing, which is the exact bug this feature exists
		// to remove.
		sepfxStep(&s_sepfx, dt);

		// DESTRUCTION (P17). The wreck's fireball has had its frame; when it has had all of
		// them, the pad comes back. Counted on the same unwarped `dt` the pool ages on, so the
		// wait is exactly as long as the thing it is waiting for. Nothing below this needs to
		// run while it is counting: there are no bodies to step, break or expire.
		if (s_respawn > 0.0f) {
			s_respawn -= dt;
			if (s_respawn <= 0.0f) {
				s_respawn = 0.0f;
				// A failure here leaves the scene as buildFreshWorld left it and there is
				// nothing better to do about it from inside a physics step.
				(void)buildFreshWorld();
				rebuildDrawLists();
			}
		}

		// Anything that hit something hard enough not to survive it —
		// BEFORE the joins are examined, because a body that is about to be a fireball must
		// not spend this frame shedding one connection like a heavy landing. See the block
		// above destroyCrashed for why the ordering is the whole mechanism.
		destroyCrashed();

		// 5.3. Anything that let go under load, after every body has stepped.
		tookBreak = breakJoints();

		// 5.4. Then anything that has stopped being worth simulating (C16). AFTER the breaks,
		// not before: a body created this frame gets a full frame of existence before it can be
		// judged, and its `s_bodyOrigin` has just been set, which is what the screen test reads.
		expireDebris();

		// 8.2. LAST, once every body is at s_simTime and the list has stopped changing.
		//
		// After stepOrRail rather than before it, so the boundary test reads states that are
		// all at the same instant — before it, a body on rails would be evaluated at the new
		// time while a body in Box2D was still at the previous one, and the two halves of the
		// scene would disagree about where the boundary is. After expireDebris because the
		// loop inside walks `s_bodyCount`, and a hand-off that rebased a body the next line
		// was about to delete would be work thrown away.
		//
		// IN A LOOP, because soi.h performs at most one transition per call and one frame of
		// time warp really can cross two boundaries: 100,000x moves a craft further than the
		// Moon's sphere is wide, so leaving it and entering the Sun's can be the same frame.
		// The cap is a backstop against a boundary arrangement that could oscillate — the
		// tests say none does — and not an expected limit; four is more chained crossings
		// than the eight-body table can physically produce.
		for (int i = 0; i < SOI_HANDOFF_MAX && handOffSOI(); i++)
			;

		// DOCKING (P7): capture and the soft weld, after every body is at
		// s_simTime and the list has stopped changing - the same stability the
		// SOI hand-off demands, and for the same reason: a merge despawns a body
		// through dropBody's swap-last, which must not reshuffle indices under a
		// loop that is still walking them.
		dockingStep(dt);
	}

	// 10.6. SOUND, after the physics and before anything draws — so a bang and the frame
	// that shows it are the same frame.
	//
	// Everything here reads the ACTIVE body only. A dropped booster still burning off screen
	// makes no noise, which is wrong in physics and right in a game: the player is flying one
	// rocket and the mix has to say which one.
	{
		const CraftBody *snd  = activeBody();
		const float      thr  = snd ? craftBodyThrottle(snd) : 0.0f;
		const float      thst = snd ? craftBodyThrust(snd)   : 0.0f;

		// Normalised 0..1, which is what audioEngine documents it wants — NOT craftBodyRho,
		// which is real kg/m^3 and would be 53x too loud at Venus's surface and 1/60th at
		// Mars's. Taken from the same atmosphereDensity the plume and the engine already use,
		// so the sound, the flame and the thrust curve can never disagree about the altitude.
		const double alt = snd ? (double)craftBodyAltitude(snd) : 0.0;
		const float  pr  = (float)atmosphereDensity(&s_atmo, alt);

		// IGNITION on the leading edge of thrust, not of throttle: an engine commanded up
		// with dry tanks produces no thrust and must not go bang. `thst` is the resultant the
		// physics just applied, so this fires exactly when the rocket actually lights.
		if (thst > 0.0f && s_prevThrust <= 0.0f)
			audioPlay(AUDIO_SND_IGNITION);
		s_prevThrust = thst;

		audioEngine(thst > 0.0f, thr, pr);

		if (tookStage > 0)
			audioPlay(AUDIO_SND_STAGE);

		// FAILURE covers both ways a rocket comes apart without being asked: a joint that let
		// go under load, and a part that burned off. One cue for both, because from the
		// player's seat they are the same event — something broke.
		if (tookBreak > 0 || s_burnups != burnupsWas)
			audioPlay(AUDIO_SND_FAIL);
	}

	// 10.7. THE TUTORIAL, driven from the state this frame ended in.
	//
	// `staged` is the return of fireStage and not "the A button", because the lesson is
	// "drop the empty stage", and a press that fired nothing has not taught it. The other
	// four are read straight off the controls or the craft — sim/tutorial.c owns the dwell
	// and the ordering, so there is nothing to decide here beyond what happened.
	if (!tutorialDone(&s_tut)) {
		const CraftBody *tb = activeBody();
		const u32        hk = hidKeysHeld();
		TutorialInput    in;
		in.throttle   = tb ? craftBodyThrottle(tb) : 0.0f;
		in.altitude   = tb ? craftBodyAltitude(tb) : 0.0f;
		in.steered    = (hk & (KEY_DLEFT | KEY_DRIGHT)) != 0;
		in.staged     = (tookStage > 0);
		in.zoomed_out = (hk & KEY_R) != 0;
		tutorialUpdate(&s_tut, &in, dt);
	}

	// 12.1. FOLLOW THE FLOWN CRAFT.
	//
	// HERE, and not next to `cameraPan` above, for the reason the 8.4 probe's pin gives in
	// its own comment: this has to read the position the frame ENDED at. A follow taken
	// before the physics step trails the craft by one frame of travel, which at entry speed
	// is 466 m — 1,864 px at 0.25 m/px, off a 400 px screen.
	//
	// AFTER the pan, so the two compose the way the player expects: the stick moves the eye
	// relative to the rocket, and the rocket carries that offset along with it. Before the
	// pan they would fight, because the clamp inside cameraFollow would undo part of the
	// stick's travel on the same frame it was applied.
	// EVA (P23). THE ASTRONAUT TAKES THE CAMERA. While the hatch is open the eye rides the
	// person, not the rocket — they are what the stick is moving, and a camera left on the
	// launchpad would let the player walk their astronaut clean off the screen and lose them.
	//
	// It is the SAME cameraFollow, with its own previous-position memory (see s_evaFollowPrev
	// for why the two are not one slot). The rocket's own follow is skipped entirely on these
	// frames and its seed is dropped, so boarding hands the camera back with a re-seed rather
	// than a delta across the five metres between them.
	if (s_eva.on) {
		const wvec2 pos = evaWorldPos();
		if (!s_evaFollowSeeded)
			s_evaFollowPrev = pos;
		cameraFollow(&s_cam, s_evaFollowPrev, pos);
		s_evaFollowPrev   = pos;
		s_evaFollowSeeded = true;
		s_followSeeded    = false;
	} else
	{
		const CraftBody *tgt = activeBody();
		if (tgt) {
			wvec2 com, vel;
			craftBodyComState(tgt, &com, &vel);

			// A different body than last frame (6.6's L+R switch, or a load), or a stage
			// that just fired and moved the centre of mass by shedding mass, means the
			// remembered position is not this craft's previous position. See s_followPrev.
			if (!s_followSeeded || s_followIdx != s_active || tookStage > 0)
				s_followPrev = com;

			cameraFollow(&s_cam, s_followPrev, com);

			s_followPrev   = com;
			s_followIdx    = s_active;
			s_followSeeded = true;
		} else {
			// Nothing to follow — every craft destroyed. The camera stays where the player
			// left it rather than snapping anywhere, and the next craft re-seeds.
			s_followSeeded = false;
		}
	}

#ifdef APSIS_HEAT_PROBE
	// 8.4. Pin the camera to the flown craft. Here rather than next to cameraPan because it
	// has to read the position this frame ENDED at — a pin taken before the step would trail
	// the craft by 466 m at entry speed, which at 0.25 m/px is 1,864 pixels off a 400 px
	// screen, i.e. exactly the empty sky the pin exists to avoid.
	//
	// `s_cam.pos` is written directly, the same way the SOI rebase writes it, so cameraSetFloor
	// is bypassed. That is safe here and only here: the whole run happens above 30 km and the
	// floor only ever matters within CAM_GROUND_CLEARANCE of the terrain.
	{
		const CraftBody *pin = activeBody();
		if (pin) {
			wvec2 pr, pv;
			craftBodyComState(pin, &pr, &pv);
			s_cam.pos   = pr;
			s_prevAngle = cameraAngle(&s_cam);
		}
	}
#endif

	// 6.2. Resample the flown craft's conic. IN worldUpdate, not in worldDraw, and for the
	// same reason spikeUpdate is outside the C3D frame: C3D_GetProcessingTime cannot see
	// anything out here, so keeping the sampling on this side is what makes the "work" and
	// "cmdlist" numbers on the readout mean two different things. Only the projection and
	// the extrusion happen inside the frame.
	sampleTrajectory();

	// 6.5. The node is edited AFTER the current conic is rebuilt and BEFORE the planned one
	// is sampled, because it is planned against the orbit that was just built and it must
	// not lag a frame behind the stylus — a handle that answers late feels broken in a way
	// that no amount of precision makes up for.
	updateNode();

#ifdef APSIS_NODE_PROBE
	// AFTER the stylus has had its say and BEFORE the planned conic is sampled, so the
	// numbers logged at the bottom of worldDraw belong to the delta-v this frame drew and
	// not to the one before it. Nothing here touches the drag state, so a run with a real
	// stylus attached would fight the ladder rather than corrupt it.
	if (s_nodeProbeFrame >= 0 && !s_nodeProbeDone) {
		int rung = s_nodeProbeFrame / NODE_PROBE_HOLD;
		if (rung >= NODE_PROBE_RUNGS) rung = NODE_PROBE_RUNGS - 1;
		if (!s_node.active && s_curOrbitOk)
			placeNodeDefault();
		if (s_node.active) {
			s_node.dv_pro  = s_nodeProbeDv[rung];
			s_node.dv_norm = 0.0;
		}
	}
#endif

	sampleNodeTrajectory();

	// EVA (P23). The refusal latch ticks down here, BEFORE gatherHud reads it — so the frame
	// that shows the last of it is a frame the digest saw, and the line disappears with a
	// bottom-screen redraw rather than lingering on a stale target.
	if (s_evaDenied > 0)
		s_evaDenied--;

	// Unwrapped arc travelled, for the star field. See the note on s_arc.
	const double a = cameraAngle(&s_cam);
	double d = a - s_prevAngle;
	while (d >  M_PI) d -= TWO_PI;
	while (d < -M_PI) d += TWO_PI;
	s_arc += d * PRIMARY_R;
	s_prevAngle = a;

	// P20. The bottom screen's state, gathered LAST so it describes the frame that has just
	// been stepped rather than the one before it, and gathered in the update rather than in
	// the draw because screenMarkBottomDirty has to be called before screenBeginFrame (see
	// gfx/screen.h's C20 contract).
	gatherHud();
}

// ---------------------------------------------------------------------------
// LAUNCHPAD (P3) — the home pad and its service tower.
//
// Flight until now spawned the rocket onto anonymous regolith: the place every
// flight begins had no identity on screen. Two structures fix that, both flat
// ATLAS_WHITE quads — no new texture, because BRANDING.md's greys exist as
// vertex colours already and concrete has no texels worth a second sheet of
// VRAM:
//
//   * a CONCRETE SLAB under the spawn point — top face at h = 0, exactly the
//     surface physFrameSet plants the craft on (phys/craftbody.c), so a landed
//     rocket reads as standing ON concrete rather than behind its outline;
//     a lighter deck lip catching the top edge; a dark centre marking under
//     the stack; and a skirt reaching PAD_SLAB_BURY metres below the surface,
//     so no terrain pixel ever gaps the join;
//   * a LATTICE SERVICE TOWER beside it — mast, shorter back rail, three
//     cross-braces zig-zagging between them, a maintenance arm reaching over
//     the deck, and a Burn-coloured beacon on top.
//
// THE FRAME. Geometry is authored in (s, h): arc offset s in metres SCREEN-
// RIGHT of the datum and height h in metres above the LOCAL surface, turned
// into a planet-frame point by walking theta BACK along the arc (screen-right
// is DECREASING theta — camera.h) and adding h to the terrain radius AT THAT
// LONGITUDE. Sampling terrainRadiusAt per corner is what seats the slab on the
// actual ground instead of on a chord across it: over 28 m of deck the
// curvature is under two millimetres, but the noise terms are free to spend
// those millimetres, so four extra height calls is the difference between
// seated and floating.
//
// WHY IT DRAWS WHEREVER IT IS VISIBLE rather than only while landed: "landed
// at the home pad" is Box2D contact state spread across every body, and a pad
// that pops in when the last wheel settles would be a worse lie than permanent
// scenery. The pad belongs to the spawn longitude of whatever primary is
// loaded — PAD_ANGLE, riding adoptPrimary exactly like the terrain under it —
// and C1 does the gating instead: ONE viewportAccepts circle round the whole
// structure, rejected before a single vertex exists. A frame flown anywhere
// else spends two trig calls and a compare.
//
// CLEARANCE, DOCUMENTED AS REQUIRED. The widest stock stack is 4 m (tank_wide)
// and lifts off straight up the radial from s = 0. The mast's inner face is at
// s = PAD_TOWER_OFFSET = 18 m — sixteen metres of lateral air on the ascent
// line — and the tower tops out at PAD_TOWER_H = 15 m, below where any
// plausible gravity turn has begun to bank. The maintenance arm reaches
// inboard to s = 15.5 m, still eleven-plus metres clear of the stack.
//
// LIGHT AND OVERDRAW ACCOUNTING. One dayNightLightAtAngle evaluation at the
// pad longitude per emitted frame, multiplied into every colour the way the
// terrain multiplies its per-rung light — the concrete goes down with its
// ground instead of glowing alone on the night side. Each quad banked its true
// shoelace pixel area into s_padPx as it was pushed, and the submit charges
// that to MET_LAYER_TERRAIN rather than borrowing a screen: this layer exists
// precisely so the meter can see it.
//
// BUDGET. Ten quads against PAD_MAX_VERTS's ten; every emitter funnels through
// padPushQuad, so an eleventh quad cannot arrive without being counted there.
// ---------------------------------------------------------------------------

#define PAD_SLAB_HALF_W  14.0f   // metres of deck either side of the datum
#define PAD_SLAB_BURY     1.6f   // skirt depth below the surface, metres
#define PAD_DECK_LIP      0.45f  // lighter deck strip's thickness, metres
#define PAD_MARK_HALF     1.5f   // centre marking half-width, metres
#define PAD_TOWER_OFFSET 18.0f   // mast inner face's arc offset, metres screen-right
#define PAD_TOWER_H      15.0f   // mast top above the surface, metres
#define PAD_BRACE_W       0.22f  // cross-brace half-thickness, metres
#define PAD_CULL_R_M     22.0f   // bounding circle round the whole structure, metres

// The light level the pad was last emitted with, and the pixels it spent. File-scope
// for the same reason s_plumeVerts is: the submit that spends them is not the code
// that counted them.
static float    s_padLight = 1.0f;
static unsigned s_padPx;

// A pad-frame point (see THE FRAME above) in CAMERA pixels — origin at the screen CENTRE,
// which is what cameraProject returns and what viewportAccepts takes (sim/viewport.h).
//
// 2026-09-07. SPLIT OUT FOR THE SAME REASON evaProjectCam WAS, and found by grepping for the
// shape after the EVA one was fixed: padEmit and vabEmit both fed padProject's RENDER-pixel
// output to viewportAccepts, which reads centre-origin coordinates. The +200 in x turns the
// accept band from "within half a screen either side" into "no further right of centre than
// the cull radius", so the launchpad and the VAB are thrown away as soon as the camera moves
// far enough LEFT of them — the exact frame a player flying off the pad would look back.
// PAD_CULL_R_M is 22 m, about 116 px at the landed zoom, so the pad survives roughly a
// quarter-screen of travel and then vanishes with nothing on screen to explain it.
//
// MEASURED, and red-armed. Zoom is useless as the lever here because both sides of the
// compare scale with mpp, so the camera was walked instead: an EVA astronaut striding left
// moves the camera without moving the craft, which slides the pad rightwards across the
// screen. mpp at the landed zoom reads 0.252 m/px off the slab's known 28 m span, so
// PAD_CULL_R_M is about 87 px and the buggy band cuts out at that; eighteen walk steps put
// the pad datum +146 px right of centre, cull centre about +154, comfortably past it and
// still far inside the correct limit of 200 + 87.
//
// Two builds differing ONLY by that one call — the fix, and a `-DAPSIS_REDARM_PADCULL`
// arm restoring the screen-space form (2,375,500 vs 2,375,524 bytes, different md5, so the
// define provably reached the compiler) — were run through identical steps. On the pad at
// step t064 both are the same picture, which is the control: the red build is healthy and
// gets to the same place. At step t146 the fixed build draws the concrete slab, its lip and
// the hold-down block under the rocket; the red build draws bare regolith and the nozzle
// ends in dirt. So the check goes red when the bug is present, which is the only thing that
// makes the green run mean anything.
static vec2 padProjectCam(float s, float h)
{
	const double th = (double)PAD_ANGLE - (double)s / PRIMARY_R;
	const double r  = terrainRadiusAt(&s_terrain, th) + (double)h;
	const vec2  rel = v2((float)(r * cos(th) - s_cam.pos.x),
	                     (float)(r * sin(th) - s_cam.pos.y));
	return cameraProject(&s_cam, rel);
}

// The same point in renderer screen pixels, which is the frame the quads land in.
static void padProject(float s, float h, float *sx, float *sy)
{
	const vec2 c = padProjectCam(s, h);
	*sx = toScreenX(c.x);
	*sy = toScreenY(c.y);
}

// Four projected corners onto the buffer as one white-cell quad, lit by the pad's
// light, with its pixel area banked for the overdraw meter. Every emitter below
// funnels through here, so winding order and area accounting exist in one place —
// the same argument uidraw.c's quad() makes.
static void padPushQuad(const float x[4], const float y[4],
                        float cr, float cg, float cb)
{
	// P24, wave 6 — WHOLE QUADS ONLY. Without this, a buffer that has room for some but not
	// all six vertices lets push()'s own per-vertex check pass some of them and drop the
	// rest, which is not a smaller quad but a torn sliver of geometry — a rendering fault,
	// not a budget one. legPushQuad already guards this way; the pad was drawing before it
	// and never got the same fix.
	if (s_used + 6 > MAX_VERTS)
		return;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float r = cr * s_padLight;
	const float g = cg * s_padLight;
	const float b = cb * s_padLight;

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[1], y[1], u1, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);
	push(x[3], y[3], u0, v0, r, g, b, 1.0f);

	// Shoelace half-area, absolute. fabsf because clockwise-vs-anticlockwise
	// depends on things nobody editing geometry should have to remember.
	const float area = 0.5f * fabsf((x[0] - x[1]) * (y[2] - y[1])
	                                + (x[2] - x[1]) * (y[0] - y[1]));
	// P24, wave 6 — EVERY COMPARISON AGAINST NaN IS FALSE. `area < 0.0f` let a NaN area sail
	// through as "not negative" and land in `(unsigned)NaN`, which is undefined behaviour on
	// this target. sim/sepfx.c's clampf and sim/plume.c's clamp01 already spell this the
	// safe way — testing for the value we want to KEEP, not the one we want to reject — so a
	// NaN fails the test and falls to zero instead of being cast.
	s_padPx += (unsigned)(!(area > 0.0f) ? 0.0f : area);
}

// An axis-aligned pad-frame rectangle, corners (s0,h0)..(s1,h1).
static void padQuad(float s0, float h0, float s1, float h1,
                    float cr, float cg, float cb)
{
	float x[4], y[4];
	padProject(s0, h0, &x[0], &y[0]);
	padProject(s1, h0, &x[1], &y[1]);
	padProject(s1, h1, &x[2], &y[2]);
	padProject(s0, h1, &x[3], &y[3]);
	padPushQuad(x, y, cr, cg, cb);
}

// A bar of half-thickness t between two pad-frame points — what a cross-brace is,
// given that the PICA200 has no line primitive (gfx/screen.h) and a brace is a line
// that grew up.
static void padBar(float s0, float h0, float s1, float h1, float t,
                   float cr, float cg, float cb)
{
	const float ds  = s1 - s0;
	const float dh  = h1 - h0;
	const float len = sqrtf(ds * ds + dh * dh);
	// P24, wave 7 — WAS `len <= 0.0f`, WHICH IS FALSE FOR NaN. The third bar function in
	// this file, legBar, already carries the correct spelling — with the SAME comment text
	// sitting above it. That is the tell: legBar was fixed at some point and the fix was
	// never carried back to its two siblings, so identical prose above three identical
	// functions quietly stopped describing two of them. A fix does not travel to the copy.
	//
	// What a NaN costs here specifically: the two lines below are `-dh / len * t` and
	// `ds / len * t`, so a NaN len makes both offsets NaN and four NaN corners go into the
	// vertex buffer. Nothing errors. The pad simply stops drawing, and a missing launch pad
	// reads as a rendering bug in something else entirely.
	//
	// Unreachable TODAY through padBar: every one of its callers passes compile-time
	// literals, so ds and dh cannot be anything but finite. Fixed anyway, because the cost
	// is one character of spelling and because leaving one of three identical guards wrong
	// is how the next reader concludes the wrong spelling is the house style.
	if (!(len > 0.0f))
		return;   // a zero-length brace is a point, and no primitive draws points

	const float ns = -dh / len * t;
	const float nh =  ds / len * t;

	float x[4], y[4];
	padProject(s0 + ns, h0 + nh, &x[0], &y[0]);
	padProject(s1 + ns, h1 + nh, &x[1], &y[1]);
	padProject(s1 - ns, h1 - nh, &x[2], &y[2]);
	padProject(s0 - ns, h0 - nh, &x[3], &y[3]);
	padPushQuad(x, y, cr, cg, cb);
}

static void padEmit(void)
{
	// C1, whole-structure edition: one circle round everything the pad could
	// draw, tested before anything is built. The radius converts to pixels here
	// because the cull speaks pixels and the pad speaks architecture.
	if (!viewportAccepts(padProjectCam((PAD_TOWER_OFFSET - PAD_SLAB_HALF_W) * 0.5f,
	                                   (PAD_TOWER_H - PAD_SLAB_BURY) * 0.5f),
	                     (float)((double)PAD_CULL_R_M / s_cam.mpp),
	                     APSIS_TOP_W, APSIS_TOP_H))
		return;

	// s_padPx is NOT reset here. VAB (P17) added a second emitter that banks into the same
	// counter from its own cull test, and either one of the two can be culled on any given
	// frame — so the reset moved out to layer 3b, where it happens exactly once per frame
	// whether or not anything is drawn. Resetting here would have made a frame that shows
	// the building and not the pad report the VAB's pixels on top of the last frame the pad
	// was visible for.
	s_padLight = dayNightLightAtAngle(&s_day, (double)PAD_ANGLE);

	// The slab: body, then the deck lip that catches light along its top edge,
	// then the centre marking the stack parks over. Drawn back-to-front within
	// the group for the usual no-depth-buffer reason.
	padQuad(-PAD_SLAB_HALF_W, -PAD_SLAB_BURY, PAD_SLAB_HALF_W, 0.0f,
	        0.36f, 0.37f, 0.39f);
	padQuad(-PAD_SLAB_HALF_W, -PAD_DECK_LIP, PAD_SLAB_HALF_W, 0.0f,
	        0.52f, 0.53f, 0.55f);
	padQuad(-PAD_MARK_HALF, -PAD_DECK_LIP, PAD_MARK_HALF, 0.0f,
	        0.16f, 0.17f, 0.19f);

	// The tower. Every offset is metres from the datum; the mast's inner face
	// lands exactly on PAD_TOWER_OFFSET, which CLEARANCE above promises. The
	// back rail stops three metres short of the mast so the silhouette reads as
	// lattice rather than as two parallel slabs, and the braces alternate their
	// lean between the two — the classic zig-zag that says "structure".
	const float tx = PAD_TOWER_OFFSET;
	padQuad(tx,        0.0f, tx + 1.2f, PAD_TOWER_H,
	        0.227f, 0.251f, 0.286f);   // Hull dark, BRANDING.md
	padQuad(tx + 2.0f, 0.0f, tx + 2.6f, PAD_TOWER_H - 3.0f,
	        0.32f, 0.35f, 0.39f);
	padBar(tx + 1.2f, 1.0f,  tx + 2.0f, 4.5f,
	       PAD_BRACE_W, 0.42f, 0.45f, 0.49f);
	padBar(tx + 2.6f, 4.5f,  tx + 2.0f, 8.0f,
	       PAD_BRACE_W, 0.42f, 0.45f, 0.49f);
	padBar(tx + 1.2f, 8.0f,  tx + 2.0f, 11.5f,
	       PAD_BRACE_W, 0.42f, 0.45f, 0.49f);

	// The maintenance arm reaching over the deck toward the rocket, and the
	// beacon on the mast top. Burn orange (BRANDING.md), read as a LIGHT — not
	// hazard amber, which this palette reserves for things that separate or
	// explode, and a service tower does neither on its own.
	padQuad(tx - 2.5f, PAD_TOWER_H - 1.0f, tx + 2.6f, PAD_TOWER_H - 0.4f,
	        0.541f, 0.573f, 0.620f);   // Hull shade, BRANDING.md
	padQuad(tx + 0.3f, PAD_TOWER_H, tx + 0.9f, PAD_TOWER_H + 0.6f,
	        1.0f, 0.604f, 0.235f);
}

// ---------------------------------------------------------------------------
// VAB (P17) — the assembly building, DRAWN.
//
// Steve asked for "an actual VAB that has a solid object", and the solid half of that is
// sim/vab.c: an eight-point static chain that craftbody.c puts into the collision world
// whenever a craft comes within VAB_NEAR_M of it. This is the other half — the same
// silhouette, drawn, so that what the rocket hits is what the player can see.
//
// THE OUTLINE AND THE PICTURE ARE THE SAME NUMBERS. Every constant below comes from
// sim/vab.h, which is why the door and the stripe are the only two rectangles here that
// invent their own: a building drawn one metre wider than the chain it collides with is a
// rocket exploding against thin air, and there is no way to see that it has happened. The
// two decorative panels are strictly INSIDE the outline for that reason.
//
// WHY THE OTHER SIDE OF THE PAD. The tower is at s = +18, screen-right, and the ascent
// line goes straight up from s = 0. Putting the building at negative s means the two
// structures frame the rocket instead of stacking on one side of it, and it means a craft
// that tips over on the pad has something to hit in EITHER direction.
//
// ITS OWN CULL, NOT THE PAD'S. PAD_CULL_R_M is a 22 m circle around the pad and its tower.
// This building reaches to s = -74 and 44 m up, which is entirely outside that circle, so
// sharing padEmit's test would cull the VAB away exactly when the player has flown far
// enough left to be about to hit it. vabBounds returns the circle that does contain it.
static void vabEmit(void)
{
	if (!s_vabSite.present)
		return;

	float cs, ch, rm;
	vabBounds(&cs, &ch, &rm);

	if (!viewportAccepts(padProjectCam(cs, ch), (float)((double)rm / s_cam.mpp),
	                     APSIS_TOP_W, APSIS_TOP_H))
		return;

	s_padLight = dayNightLightAtAngle(&s_day, (double)PAD_ANGLE);

	// The two masses, back to front: the tall assembly bay behind, the low transfer aisle
	// in front of it. The aisle is the lighter of the two because it is nearer the light in
	// the reading of the silhouette, and because a flat single-tone block that big stops
	// looking like a building.
	padQuad(VAB_FAR_S, -VAB_BURY, VAB_STEP_S, VAB_HIGH_H,
	        0.227f, 0.251f, 0.286f);   // Hull dark, BRANDING.md
	padQuad(VAB_STEP_S, -VAB_BURY, VAB_LOW_S, VAB_LOW_H,
	        0.32f, 0.35f, 0.39f);

	// Roof lips. Same trick as the launchpad deck lip: a thin lighter strip along the top
	// edge is what stops a rectangle reading as a hole in the sky.
	padQuad(VAB_FAR_S, VAB_HIGH_H - 1.4f, VAB_STEP_S, VAB_HIGH_H,
	        0.541f, 0.573f, 0.620f);   // Hull shade, BRANDING.md
	padQuad(VAB_STEP_S, VAB_LOW_H - 1.1f, VAB_LOW_S, VAB_LOW_H,
	        0.541f, 0.573f, 0.620f);

	// The high bay door, and the vertical stripe up the bay above it — the two features
	// that make this shape read as an assembly building and not as a warehouse. Both are
	// set in from the walls so neither can be mistaken for the collision edge.
	padQuad(VAB_STEP_S + 2.5f, 0.0f, VAB_FAR_S + 4.0f, 21.0f,
	        0.14f, 0.15f, 0.17f);
	padQuad(VAB_STEP_S + 2.5f, 21.0f, VAB_FAR_S + 4.0f, 22.2f,
	        0.941f, 0.706f, 0.161f);   // Hazard, BRANDING.md: a door that moves
	padQuad(VAB_FAR_S + 6.0f, 23.5f, VAB_FAR_S + 10.0f, VAB_HIGH_H - 1.4f,
	        0.42f, 0.45f, 0.49f);

	// A buttress at the far corner, and the roof beacon. Burn orange for the beacon, the
	// same reading the pad's mast light gets: a light, not a hazard.
	padQuad(VAB_FAR_S, -VAB_BURY, VAB_FAR_S + 2.2f, 7.0f,
	        0.16f, 0.17f, 0.19f);
	padQuad(VAB_FAR_S + 20.0f, VAB_HIGH_H, VAB_FAR_S + 21.0f, VAB_HIGH_H + 0.8f,
	        1.0f, 0.604f, 0.235f);
}

// ---------------------------------------------------------------------------
// DESTRUCTION (P17) — the fireball, DRAWN.
//
// A RAGGED DISC PER EXPLOSION, from the white atlas cell, in the SAME span as the craft. The
// atlas has no fire cell and adding one would be a second texture bind per frame, which is
// the one thing C19 does not allow; a ball of colour that grows and cools is what this
// palette can draw, and sim/explosion.c owns the growth and the cooling so both stay
// host-testable. Emitted AFTER the parts so it covers the wreckage rather than hiding behind
// it — submission order is the only depth this renderer has.
//
// IT WAS ONE QUAD FIRST, AND ONE QUAD LOOKED WRONG. Measured 2026-08-23 in
// scratchpad/p17k/t041: a flat orange RECTANGLE standing on the pad, which reads as a
// missing sprite rather than as an explosion — the exact failure mode a compiling,
// host-green change cannot show you. Two triangle fans fix it inside the same one-texture
// rule: an outer ring at the sampled colour with a per-segment bite taken out of its radius,
// so the edge is uneven the way fire is, and a hotter inner core at half the radius, so the
// ball has a centre instead of being a flat patch of one colour.
//
// The alpha comes out of explosionSample already faded; the vertex colour carries it and the
// blend mode the craft layer is already using does the rest. No additive pass, no second
// material. BOOM_SEGS is up with the vertex budget it feeds.

// The bite each segment takes out of the full radius. Fixed, not random: the same crash has
// to draw the same fireball every frame of its life, and a per-frame jitter would boil.
static const float s_boomBite[BOOM_SEGS] = {
	1.00f, 0.90f, 0.97f, 0.88f, 1.00f, 0.92f, 0.95f, 0.89f, 0.99f, 0.93f,
	0.96f, 0.88f, 1.00f, 0.91f,
};

static void boomEmit(void)
{
	for (int i = 0; i < EXPLOSION_MAX; i++) {
		wvec2 pos;
		float rm, cr, cg, cb, ca;
		if (!explosionSample(&s_boom, i, &pos, &rm, &cr, &cg, &cb, &ca))
			continue;

		const wvec2 d     = wvSub(pos, s_cam.pos);
		const vec2  local = v2((float)d.x, (float)d.y);
		const vec2  c     = cameraProject(&s_cam, local);
		const float r_px  = (float)((double)rm / s_cam.mpp);

		// Sub-pixel balls are skipped rather than drawn. Zoomed out to the map tiers a
		// twenty-metre fireball is a fraction of a pixel, and sixty vertices for something
		// the framebuffer cannot resolve is the exact cost C1 exists to refuse.
		if (r_px < 1.0f)
			continue;
		if (!viewportAccepts(c, r_px, APSIS_TOP_W, APSIS_TOP_H))
			continue;

		// One UV for every vertex, taken from the middle of the white cell. A fan has no
		// meaningful texture mapping and sampling the cell's exact corners is how a
		// neighbouring cell bleeds in at a mip boundary.
		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);
		const float uu = 0.5f * (u0 + u1), vv = 0.5f * (v0 + v1);

		const float cx = toScreenX(c.x), cy = toScreenY(c.y);

		// Outer ring, then core. The core is drawn second so it lands on top, and it is
		// pulled halfway to white-hot rather than given a colour of its own — one ramp in
		// sim/explosion.c stays the single source of what an explosion looks like.
		for (int pass = 0; pass < 2; pass++) {
			const float scale = (pass == 0) ? 1.0f : 0.5f;
			const float pr = (pass == 0) ? cr : 0.5f * (cr + 1.00f);
			const float pg = (pass == 0) ? cg : 0.5f * (cg + 0.98f);
			const float pb = (pass == 0) ? cb : 0.5f * (cb + 0.90f);

			// TWO_PI in this file is a double (it is shared with the orbital layer), so the
			// step is folded to a float ONCE here rather than promoting every angle.
			const float step = (float)(TWO_PI / (double)BOOM_SEGS);

			for (int j = 0; j < BOOM_SEGS; j++) {
				const int   k  = (j + 1) % BOOM_SEGS;
				const float a0 = (float)j * step;
				const float a1 = (float)k * step;
				const float e0 = r_px * scale * s_boomBite[j];
				const float e1 = r_px * scale * s_boomBite[k];

				// P24, wave 7 — WHOLE TRIANGLES ONLY, the same rule padPushQuad and
				// legPushQuad got in wave 6, applied here to a FAN rather than a quad: the
				// unit is three vertices, not six. Without it, a buffer with room for one or
				// two of the three lets push()'s per-vertex check pass those and drop the
				// rest, and a two-vertex triangle is not a thinner fireball, it is a torn
				// sliver of geometry pointing at the origin.
				//
				// Inert as the budget stands — BOOM_MAX_VERTS was re-checked this wave and
				// covers EXPLOSION_MAX fans exactly — so this is not a fix for a live fault.
				// It is here because "the budget is exactly right" is a property of today's
				// constants, and every other emitter in this file already refuses to trust
				// that. `return` rather than `break`: once the buffer is full nothing later
				// in either loop can fit either.
				if (s_used + 3 > MAX_VERTS)
					return;

				push(cx, cy, uu, vv, pr, pg, pb, ca);
				push(cx + e0 * cosf(a0), cy + e0 * sinf(a0), uu, vv, pr, pg, pb, ca);
				push(cx + e1 * cosf(a1), cy + e1 * sinf(a1), uu, vv, pr, pg, pb, ca);
			}
		}
	}
}

// ---------------------------------------------------------------------------
// SEPARATION (P20) — the decoupler puff, DRAWN.
//
// ONE TEXTURED QUAD PER BLOB, and deliberately NOT the two triangle fans a fireball gets.
// The reason is the atlas, not the budget: ATLAS_STAR is painted as a radial white falloff
// (gfx/atlas.c), so a single quad sampling it already IS a soft round blob with an edge that
// fades — which is exactly what a puff of gas looks like and is what boomEmit had to fake
// with a per-segment bite because ATLAS_WHITE is flat. Eight blobs at six vertices is 48 per
// event and 192 for a full pool, against 672 if these were fans; on a 268 MHz ARM11 with a
// 13.0 ms frame that difference is worth having for a picture that is also better.
//
// Emitted in the same span as everything else (C19, one draw call) and AFTER the parts, so
// the gas covers the seam it is leaving rather than hiding behind the stage. Submission order
// is the only depth this renderer has.
//
// The colour and the alpha arrive already faded from sim/sepfx.c. Nothing is decided here.
static void sepfxEmit(void)
{
	// One compare on almost every frame of almost every flight, because a separation is a
	// half-second event in a ten-minute launch.
	if (sepfxLive(&s_sepfx) == 0)
		return;

	// From the MIDDLE of the cell for the centre-of-blob taps and its corners for the quad,
	// the same rule the plume quads follow — sampling a neighbouring cell at a mip boundary is
	// how a white puff picks up a stripe of tank sprite.
	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_STAR, &u0, &v0, &u1, &v1);

	for (int i = 0; i < SEPFX_MAX; i++) {
		for (int k = 0; k < SEPFX_PUFFS; k++) {
			wvec2 pos;
			float rm, cr, cg, cb, ca;
			if (!sepfxSample(&s_sepfx, i, k, &pos, &rm, &cr, &cg, &cb, &ca))
				continue;

			const wvec2 d     = wvSub(pos, s_cam.pos);
			const vec2  local = v2((float)d.x, (float)d.y);
			const vec2  c     = cameraProject(&s_cam, local);
			const float r_px  = (float)((double)rm / s_cam.mpp);

			// Sub-pixel blobs are skipped, the same refusal boomEmit makes: from the map tiers
			// a 1.6 m puff is a small fraction of a pixel, and six vertices for something the
			// framebuffer cannot resolve is what C1 exists to reject.
			if (r_px < 1.0f)
				continue;
			if (!viewportAccepts(c, r_px, APSIS_TOP_W, APSIS_TOP_H))
				continue;

			// Axis-aligned on SCREEN rather than rotated with the craft. A blob of gas has no
			// orientation, so rotating it would cost two cameraProject calls to produce an
			// identical picture — and the one thing it would change is that a spinning craft
			// would make its own exhaust spin, which is wrong.
			const float cx = toScreenX(c.x), cy = toScreenY(c.y);
			const float e  = r_px;

			// P24, wave 7 — WHOLE QUADS ONLY. Same rule as padPushQuad and legPushQuad, for
			// the same reason: a partly-written quad is a torn sliver, not a smaller puff.
			// Inert against today's SEPFX_MAX_VERTS, which was re-checked this wave and is
			// exactly right; here so that a future retune of SEPFX_MAX or SEPFX_PUFFS cannot
			// turn a budget slip into corrupt geometry.
			if (s_used + 6 > MAX_VERTS)
				return;

			push(cx - e, cy - e, u0, v1, cr, cg, cb, ca);
			push(cx + e, cy - e, u1, v1, cr, cg, cb, ca);
			push(cx + e, cy + e, u1, v0, cr, cg, cb, ca);
			push(cx - e, cy - e, u0, v1, cr, cg, cb, ca);
			push(cx + e, cy + e, u1, v0, cr, cg, cb, ca);
			push(cx - e, cy + e, u0, v0, cr, cg, cb, ca);
		}
	}
}

// ---------------------------------------------------------------------------
// LEG DEPLOY (P14) — the landing gear, DRAWN.
//
// Until now a leg part was only its sprite: the SELECT+X chord flipped a bool the
// renderer never saw, so a "deployed" lander looked exactly like a packed one and
// MECH_LEG_REACH existed only inside the solver. This block gives every extended leg
// real geometry — two struts from its hull-bottom corners down to splayed feet, one pad
// under each foot — scaled by craftBodyLegFraction's animated fraction, so the gear is
// SEEN to run out over ~0.83 s (mechanics.h's cruise-plus-brake arithmetic) instead of
// teleporting between frames.
//
// ONE POSE CONTRACT, THREE CONSUMERS. The feet sit at
//
//     (+-MECH_LEG_SPREAD * half_w * f, hull bottom - MECH_LEG_REACH * f)
//
// part-local metres, with f the same fraction phys/craftbody.c slides its contact point
// by: at f == 1 the drawn pads sit exactly where the spring-damper pushes, and at any
// other f the contact depth matches what is on screen because BOTH come from the one
// fraction. The editor preview (scene/editor.c) derives the identical full-extension
// pose from the same two constants — the numbers live in mechanics.h precisely so the
// three cannot drift apart.
//
// WHY GEOMETRY AND NOT A SECOND SPRITE: the pose is CONTINUOUS in f, and sprites are
// not — an atlas frame per animation step would cost art, VRAM and a pop per step for
// less fidelity than six flat quads. Flat ATLAS_WHITE quads are also this file's proven
// idiom for untextured structure (the LAUNCHPAD block above), needing no new texture:
// BRANDING.md's greys exist as vertex colours already.
//
// COLOUR. Struts take Hull shade (#8A929E) and pads Hull dark (#3A4049): mechanism
// tones off the SAME ramp as the hull they hang from, dark enough to read against both
// sky and tank without becoming the hazard amber this palette reserves for things that
// separate or explode. NOT day-night multiplied, unlike the terrain below them — the
// part sprites beside them are unlit too, and gear that dimmed while its rocket did not
// would be the wrong kind of honest.
//
// CULL AND BUDGET. One viewportAccepts circle per leg, radius from its own reach and
// splay, rejects the whole pose before a single projection; LEG_DEPLOY_MAX_VERTS above
// carries the absolute ceiling of that in the buffer sum.
// ---------------------------------------------------------------------------

#define LEG_STRUT_T     0.06f   // strut half-thickness, metres
#define LEG_PAD_HALF_W  0.25f   // foot pad half-width, metres
#define LEG_PAD_HALF_T  0.06f   // foot pad half-thickness, metres

// Hull shade / Hull dark, BRANDING.md — see COLOUR above.
#define LEG_STRUT_R     0.541f
#define LEG_STRUT_G     0.573f
#define LEG_STRUT_B     0.620f
#define LEG_PAD_R       0.227f
#define LEG_PAD_G       0.251f
#define LEG_PAD_B       0.286f

// Craft-space metres to renderer screen pixels for body b's draw transform — the same
// floating-origin shape partdraw.c runs: subtract the camera ONCE in double, rotate the
// craft-space point by the body angle, project.
static void legProject(const vec2 *local, float rot, vec2 craft_pt,
                       float *sx, float *sy)
{
	const vec2 rel = v2Add(*local, v2Rot(craft_pt, rot));
	const vec2 c   = cameraProject(&s_cam, rel);
	*sx = toScreenX(c.x);
	*sy = toScreenY(c.y);
}

// Four projected corners out as one white-cell quad. Whole quads only: if the buffer
// cannot take all six vertices, it takes none, because three vertices of a strut is not
// a thinner strut but a rendering fault. Same rule partDrawBuild states with its own max.
static void legPushQuad(const float x[4], const float y[4],
                        float r, float g, float b)
{
	if (s_used + 6 > MAX_VERTS)
		return;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[1], y[1], u1, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);
	push(x[3], y[3], u0, v0, r, g, b, 1.0f);
}

// A bar of half-thickness t between two craft-space points — padBar's idea, rebuilt in
// craft space because the perpendicular belongs to the METRES the strut lives in, not to
// the pixels it lands on (projection is linear, so offsetting before projecting is the
// same quad either way — but only one of those orders survives a future camera change).
static void legBar(const vec2 *local, float rot,
                   vec2 a, vec2 b_, float t, float r, float g, float bl)
{
	const vec2  dvec = v2Sub(b_, a);
	const float len  = v2Len(dvec);
	if (!(len > 0.0f))
		return;   // a zero-length strut is a point, and no primitive draws points

	// The left-hand perpendicular of the strut axis, scaled to half-thickness: the
	// two offsets below are what turn a line into the quad a PICA200 can fill.
	const float inv = 1.0f / len;
	const vec2  n   = v2(-dvec.y * inv * t, dvec.x * inv * t);

	float x[4], y[4];
	legProject(local, rot, v2Add(a, n), &x[0], &y[0]);
	legProject(local, rot, v2Add(b_, n), &x[1], &y[1]);
	legProject(local, rot, v2Sub(b_, n), &x[2], &y[2]);
	legProject(local, rot, v2Sub(a, n), &x[3], &y[3]);
	legPushQuad(x, y, r, g, bl);
}

// An axis-aligned PART-LOCAL rectangle — a foot pad's shape — carried through the
// part's mount transform and projected. The corners go out BL, BR, TR, TL to match
// legPushQuad's triangle order.
static void legRect(const vec2 *local, float rot, vec2 o, float pr,
                    float px0, float py0, float px1, float py1,
                    float r, float g, float b)
{
	float x[4], y[4];
	legProject(local, rot, v2Add(o, v2Rot(v2(px0, py0), pr)), &x[0], &y[0]);
	legProject(local, rot, v2Add(o, v2Rot(v2(px1, py0), pr)), &x[1], &y[1]);
	legProject(local, rot, v2Add(o, v2Rot(v2(px1, py1), pr)), &x[2], &y[2]);
	legProject(local, rot, v2Add(o, v2Rot(v2(px0, py1), pr)), &x[3], &y[3]);
	legPushQuad(x, y, r, g, b);
}

// Every extended leg on body b, appended into the parts' span. Called from the parts
// loop in worldDraw, which has already gate-kept the body at MAP_LOD_FULL — gear is a
// detail of the hull it hangs from, exactly the argument the plume block makes.
static void legEmit(int b)
{
	const CraftBody *cb = &s_body[b];
	if (cb->leg_frac <= 0.0f)
		return;   // fully packed: zero geometry, zero projections, the parked-craft path

	const wvec2 d     = wvSub(s_bodyOrigin[b], s_cam.pos);
	const vec2  local = v2((float)d.x, (float)d.y);
	const float rot   = s_bodyRot[b];
	const float fr    = cb->leg_frac;

	for (int l = 0; l < cb->legs; l++) {
		const int   i  = cb->leg[l];
		const Part *p  = &s_parts.part[s_ship.part[i].part];
		const vec2  o  = s_ship.part[i].offset;
		const float pr = s_ship.part[i].rot;

		// The hinge line is the part's own hull BOTTOM EDGE — taken from the same hull
		// the physics welds with, bounding-boxed so any convex shape the art pipeline
		// ships still produces two corners and a centre line.
		float x0 = 0.0f, x1 = 0.0f, yb = 0.0f;
		for (int k = 0; k < p->hull_count; k++) {
			const vec2 h = partHullPoint(p, k, s_ship.part[i].flip);
			if (k == 0 || h.y < yb) yb = h.y;
			if (k == 0 || h.x < x0) x0 = h.x;
			if (k == 0 || h.x > x1) x1 = h.x;
		}
		const float bc     = 0.5f * (x0 + x1);
		const float spread = 0.5f * (x1 - x0) * MECH_LEG_SPREAD * fr;
		const float drop   = MECH_LEG_REACH * fr;

		// Pose, part-local metres: struts run corner-to-foot, pads sit centred ON the
		// foot so the contact depth is visibly the thing touching.
		const vec2 hinge_l = v2(x0, yb);
		const vec2 hinge_r = v2(x1, yb);
		const vec2 foot_l  = v2(bc - spread, yb - drop);
		const vec2 foot_r  = v2(bc + spread, yb - drop);

		// Whole-pose cull: one circle round everything this leg could emit, before any
		// vertex exists. hypot(splay, drop) covers the farthest corner from the pose
		// centre; the addenda cover pad and strut thickness past it. The test runs in
		// CAMERA pixels about the screen centre — exactly what partDrawBuild hands
		// viewportAccepts — not in the flipped screen space the quads below land in.
		const float r_m = sqrtf(spread * spread + drop * drop)
		                + LEG_PAD_HALF_W + LEG_PAD_HALF_T + LEG_STRUT_T;
		const vec2 ccentre = v2Add(o, v2Rot(v2(bc, yb - drop * 0.5f), pr));
		const vec2 ccam    = cameraProject(&s_cam,
		                                   v2Add(local, v2Rot(ccentre, rot)));
		if (!viewportAccepts(ccam, (float)((double)r_m / s_cam.mpp),
		                     APSIS_TOP_W, APSIS_TOP_H))
			continue;

		legBar(&local, rot, v2Add(o, v2Rot(hinge_l, pr)),
		       v2Add(o, v2Rot(foot_l, pr)),
		       LEG_STRUT_T, LEG_STRUT_R, LEG_STRUT_G, LEG_STRUT_B);
		legBar(&local, rot, v2Add(o, v2Rot(hinge_r, pr)),
		       v2Add(o, v2Rot(foot_r, pr)),
		       LEG_STRUT_T, LEG_STRUT_R, LEG_STRUT_G, LEG_STRUT_B);

		// Pads last, on top of their own struts: there is no depth buffer, so the
		// order IS the layering and each foot should read as one piece of hardware.
		legRect(&local, rot, o, pr,
		        foot_l.x - LEG_PAD_HALF_W, foot_l.y - LEG_PAD_HALF_T,
		        foot_l.x + LEG_PAD_HALF_W, foot_l.y + LEG_PAD_HALF_T,
		        LEG_PAD_R, LEG_PAD_G, LEG_PAD_B);
		legRect(&local, rot, o, pr,
		        foot_r.x - LEG_PAD_HALF_W, foot_r.y - LEG_PAD_HALF_T,
		        foot_r.x + LEG_PAD_HALF_W, foot_r.y + LEG_PAD_HALF_T,
		        LEG_PAD_R, LEG_PAD_G, LEG_PAD_B);
	}
}

// ---------------------------------------------------------------------------
// PARACHUTE CANOPY (P17) — the canopy, DRAWN, INFLATING, AND SWINGING.
//
// Steve asked that parachutes "actually function, deploy, have an animation, and wobble".
// The audit found the first two already true and the last two absent in a way that is
// worth being exact about: mechChuteDrag has always applied real drag at the right
// altitude and speed, and the drogue-then-full sequence has always been real — but NOTHING
// ANYWHERE DREW A CANOPY. A deployed chute and a packed one were the same canister sprite,
// so the only evidence a chute had opened was the craft slowing down.
//
// This block is the picture. sim/mechanics.c owns both animated quantities:
//   mechChuteInflation — 0 packed, 0.5 at drogue, 1 at full, walked over ~0.2 s
//   mechChuteSway      — the swing angle, a damped pendulum with a shedding term
// Both are host-tested there. The SWAY still does not feed back into the drag — the wobble
// is a drawing, not a force, and deliberately so. The INFLATION no longer belongs to this
// block at all: P18 made it the canopy's real size, so mechChuteArea squares the same
// number this code scales the sprite by. A canopy drawn half out is now braking like a
// canopy that is half out, and the drogue-to-full snatch is a ramp of about a tenth of a
// second in BOTH the picture and the physics instead of a 4x step in the force.
//
// A TORN canopy (P18, MECH_CHUTE_RIP_Q) needs nothing special here: its inflation eases to
// zero like any other, so the drawing collapses and goes away on its own.
//
// HUNG FROM THE VERTICAL, NOT FROM THE HULL. The canopy's "up" is the LOCAL vertical —
// the radial direction at the body's own position, turned into craft space — plus the
// sway angle, and not the part's own axis. A capsule swinging under its chute must have the canopy stay overhead
// while the capsule turns, and a canopy welded to the part axis would spin with a tumbling
// craft, which is the one thing that would make it read as a decal rather than as fabric.
//
// FOUR QUADS PER CHUTE, all through legPushQuad: two canopy panels split down the centre
// line so the two halves can take different tones and give the fabric a fold, and two
// rigging lines from the skirt corners down to the mount. CHUTE_MAX_VERTS above carries
// the ceiling.
// ---------------------------------------------------------------------------

#define CHUTE_LINE_M    3.4f   // riser length at full inflation, metres
#define CHUTE_HALF_W    2.4f   // canopy half-width at full inflation, metres
#define CHUTE_DEPTH_M   1.5f   // skirt to apex, metres
#define CHUTE_LINE_T    0.05f  // rigging line half-thickness, metres

// Burn orange and a bleached tint of it (BRANDING.md). Orange because this palette gives
// it to things that are BURNING or are meant to be found, and a canopy is the second;
// hazard amber stays reserved for things that separate or explode, which now literally
// includes the fireball two blocks up.
#define CHUTE_LIT_R  1.000f
#define CHUTE_LIT_G  0.780f
#define CHUTE_LIT_B  0.560f
#define CHUTE_SHD_R  1.000f
#define CHUTE_SHD_G  0.604f
#define CHUTE_SHD_B  0.235f

// Every open canopy on body b, appended into the parts' span for the same one-draw-call
// reason legEmit is.
static void chuteEmit(int b)
{
	const CraftBody *cb = &s_body[b];

	const float f = mechChuteInflation(&cb->chute_state);
	if (!(f > 0.0f))
		return;   // packed: zero geometry, zero projections — the ascent path pays nothing

	const wvec2 d     = wvSub(s_bodyOrigin[b], s_cam.pos);
	const vec2  local = v2((float)d.x, (float)d.y);
	const float rot   = s_bodyRot[b];

	// The hang direction in CRAFT space: the LOCAL VERTICAL, turned into the body's frame,
	// then swung. `up` is the riser axis and `side` is the skirt axis, perpendicular by
	// construction because side is up turned a quarter-turn the way cameraRight is.
	//
	// MEASURED, NOT ASSUMED. The first cut of this block took "up" to be planet-frame
	// (0, 1) and rotated only by -rot, which is the local vertical at exactly ONE longitude
	// and nowhere else. scratchpad/p17t/t044 and t046 are what that looks like: the canopy
	// hangs off the SIDE of the rocket at pod height like a flag, because the pad sits near
	// theta = 0 where planet +y points along the ground, not up it. The vertical here is the
	// RADIAL direction at the body's own position — the same direction cameraUp projects to
	// screen up — so the canopy is overhead wherever on the planet the craft comes down.
	const float vert = (float)wvAngle(s_bodyOrigin[b]);
	const float ang  = vert - rot + mechChuteSway(&cb->chute_state);
	const vec2  up   = v2(cosf(ang), sinf(ang));
	const vec2  side = v2(up.y, -up.x);

	const float line = CHUTE_LINE_M  * f;
	const float hw   = CHUTE_HALF_W  * f;
	const float dep  = CHUTE_DEPTH_M * f;

	for (int k = 0; k < cb->chutes; k++) {
		const int   i  = cb->chute[k];
		const Part *p  = &s_parts.part[s_ship.part[i].part];
		const vec2  o  = s_ship.part[i].offset;
		const float pr = s_ship.part[i].rot;

		// The mount is the TOP of the canister's own hull — the same hull the physics
		// welds with, bounding-boxed, exactly as legEmit takes the bottom of one.
		float yt = 0.0f, x0 = 0.0f, x1 = 0.0f;
		for (int h = 0; h < p->hull_count; h++) {
			const vec2 v = partHullPoint(p, h, s_ship.part[i].flip);
			if (h == 0 || v.y > yt) yt = v.y;
			if (h == 0 || v.x < x0) x0 = v.x;
			if (h == 0 || v.x > x1) x1 = v.x;
		}
		const vec2 anchor = v2Add(o, v2Rot(v2(0.5f * (x0 + x1), yt), pr));

		// Whole-canopy cull before a single vertex exists, radius from the pose itself:
		// the farthest point from the anchor is a skirt corner or the apex, and
		// line + depth + half-width covers both with room for the line thickness.
		const float r_m    = line + dep + hw + CHUTE_LINE_T;
		const vec2  ccentre = v2Add(anchor, v2Scale(up, line * 0.5f));
		const vec2  ccam    = cameraProject(&s_cam,
		                                    v2Add(local, v2Rot(ccentre, rot)));
		if (!viewportAccepts(ccam, (float)((double)r_m / s_cam.mpp),
		                     APSIS_TOP_W, APSIS_TOP_H))
			continue;

		// The skirt, then the crown. The crown is drawn narrower than the skirt so the
		// silhouette is a dome rather than a box: a real canopy is widest at its mouth.
		const vec2 skirt_c = v2Add(anchor,  v2Scale(up, line));
		const vec2 crown_c = v2Add(skirt_c, v2Scale(up, dep));
		const vec2 skirt_l = v2Sub(skirt_c, v2Scale(side, hw));
		const vec2 skirt_r = v2Add(skirt_c, v2Scale(side, hw));
		const vec2 crown_l = v2Sub(crown_c, v2Scale(side, hw * 0.55f));
		const vec2 crown_r = v2Add(crown_c, v2Scale(side, hw * 0.55f));

		// Lines first, so the fabric covers where they meet it — the layering IS the
		// submission order here, the same rule the leg pads above rely on.
		legBar(&local, rot, anchor, skirt_l, CHUTE_LINE_T,
		       LEG_STRUT_R, LEG_STRUT_G, LEG_STRUT_B);
		legBar(&local, rot, anchor, skirt_r, CHUTE_LINE_T,
		       LEG_STRUT_R, LEG_STRUT_G, LEG_STRUT_B);

		// Two panels, split on the centre line, BL-BR-TR-TL to match legPushQuad's
		// triangle order. The left half takes the shaded tone: the fold has to fall on
		// one side or the canopy is a flat orange blob.
		{
			float x[4], y[4];
			legProject(&local, rot, skirt_l, &x[0], &y[0]);
			legProject(&local, rot, skirt_c, &x[1], &y[1]);
			legProject(&local, rot, crown_c, &x[2], &y[2]);
			legProject(&local, rot, crown_l, &x[3], &y[3]);
			legPushQuad(x, y, CHUTE_SHD_R, CHUTE_SHD_G, CHUTE_SHD_B);

			legProject(&local, rot, skirt_c, &x[0], &y[0]);
			legProject(&local, rot, skirt_r, &x[1], &y[1]);
			legProject(&local, rot, crown_r, &x[2], &y[2]);
			legProject(&local, rot, crown_c, &x[3], &y[3]);
			legPushQuad(x, y, CHUTE_LIT_R, CHUTE_LIT_G, CHUTE_LIT_B);
		}
	}
}

// ---------------------------------------------------------------------------
// EVA (P23) - DRAWING THE ASTRONAUT.
//
// A thirteen-quad figure in the SAME (s, h) frame the launchpad uses: arc offset s in metres
// screen-right of the astronaut's own longitude, height h in metres above the local terrain.
// It is seated per corner off terrainRadiusAt for the reason the pad is - the ground has
// noise and crater rims in it, and a figure standing on a chord across them sinks into every
// dip and floats over every ridge.
//
// WHY IT IS BUILT FROM PARTS AND NOT DRAWN AS A BLOB. steve's brief for this whole run is
// "make it look like a game that's been on the Apple App Store", and the specific complaint
// that opened it was that the models were triangles. At flight zoom this figure is about
// eight pixels tall and the blob would have done; at the zoom a player actually uses to look
// at it - four taps of L, which is where they WILL look, because a new thing on screen is a
// thing you zoom in on - the difference between a suit with a backpack and visor and a white
// smear is the whole difference between a character and a placeholder.
//
// THE LEGS SWING, AND THAT IS THE POINT. A figure that slid along the ground would read as a
// bug in the walk rather than as a character. sim/eva.h advances the stride by DISTANCE, so
// the swing below is driven by where the astronaut is, not by how long they have been there:
// stop the stick and the legs stop mid-step instead of marching on the spot.
//
// FACING flips the sign of every s. One multiply, applied at the projection, so there is no
// mirrored copy of the geometry to keep in step with the original.
//
// BUDGET AND ACCOUNTING. Thirteen quads, 78 vertices, only while the hatch is open - every
// other frame in the project's life costs one bool test. The quads land in the CRAFT span
// (layer 6), so this is still one draw call, and the shoelace area is banked into s_evaPx and
// added to that layer's pixel charge rather than being quietly absent from it.
// ---------------------------------------------------------------------------

#define EVA_CULL_R_M   2.4f    // bounding circle round the whole figure, metres

// Suit white, hard shade for the pack and boots, teal visor. Straight off BRANDING.md's
// palette rather than picked by eye: Star for the suit, Hull shade for the hardware, Orbit
// for the glass. The suit is knocked down from pure Star so the helmet's crown highlight has
// somewhere brighter to go.
#define EVA_SUIT_R  0.82f
#define EVA_SUIT_G  0.86f
#define EVA_SUIT_B  0.94f
#define EVA_HARD_R  0.541f
#define EVA_HARD_G  0.573f
#define EVA_HARD_B  0.620f
#define EVA_VISOR_R 0.247f
#define EVA_VISOR_G 0.816f
#define EVA_VISOR_B 0.788f
// BRANDING.md Hazard #F0B429, spelled out here rather than borrowed: the HAZARD_* names
// belong to scene/flighthud.c UI palette and this is a world-space model, not a widget.
#define EVA_CHEST_R 0.941f
#define EVA_CHEST_G 0.706f
#define EVA_CHEST_B 0.161f

static float    s_evaLight = 1.0f;
static unsigned s_evaPx;

// An astronaut-frame point in CAMERA pixels — origin at the screen CENTRE, +y up, which is
// exactly what cameraProject returns and exactly what viewportAccepts is documented to take
// (sim/viewport.h). `facing` is folded in here, which is what makes one set of geometry face
// both ways.
//
// 2026-09-07. THIS IS SPLIT OUT OF evaProject BECAUSE THE CULL WAS READING THE WRONG FRAME.
// evaEmit's bounding-circle test used to call evaProject, which returns RENDER pixels — the
// camera-space value already shifted by toScreenX/toScreenY, i.e. +200 in x and +120 in y.
// viewportAccepts then compared a screen-space centre against a centre-origin window, so the
// accept band was shifted half a screen: a figure more than `EVA_CULL_R_M / mpp` pixels to
// the right of dead centre was culled outright, and at the landed zoom that radius is about
// thirteen pixels while EVA_EXIT_M puts the astronaut about twenty-six out.
//
// MEASURED, and this is the whole reason it was found: on the pad, pressing SELECT+B put
// `EVA - SELECT+B TO BOARD` on the HUD footer and changed NOTHING on the top screen — a
// whole-screen pixel diff across the exit frame came back with 295 differing pixels, all of
// them inside the FPS counter. Two taps of L (about 4.5x in) brought the astronaut straight
// into view, because zooming in grows `EVA_CULL_R_M / mpp` until the shifted band happens to
// reach them. The figure was never broken; the cull was throwing all thirteen quads away
// before a single vertex existed.
//
// gfx/plumedraw.c is the reference caller: it hands viewportAccepts the raw cameraProject
// result and never touches toScreenX/toScreenY. This does the same.
static vec2 evaProjectCam(float sm, float h)
{
	const float  fs = sm * s_eva.facing;
	const double th = s_eva.theta - (double)fs / PRIMARY_R;
	const double r  = terrainRadiusAt(&s_terrain, th) + (double)h;
	const vec2  rel = v2((float)(r * cos(th) - s_cam.pos.x),
	                     (float)(r * sin(th) - s_cam.pos.y));
	return cameraProject(&s_cam, rel);
}

// The same point in RENDER pixels, which is the frame push() wants. Every quad below goes
// through here; only the cull uses the camera-space form above.
static void evaProject(float sm, float h, float *sx, float *sy)
{
	const vec2 c = evaProjectCam(sm, h);
	*sx = toScreenX(c.x);
	*sy = toScreenY(c.y);
}

static void evaPushQuad(const float x[4], const float y[4], float cr, float cg, float cb)
{
	// P24, wave 6 — WHOLE QUADS ONLY, the same guard legPushQuad and (as of this pass)
	// padPushQuad take: three vertices of a limb is not a thinner limb, it is a torn
	// sliver, and push()'s own per-vertex check cannot tell the difference between "no room
	// for any of this quad" and "room for some of it".
	if (s_used + 6 > MAX_VERTS)
		return;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float r = cr * s_evaLight;
	const float g = cg * s_evaLight;
	const float b = cb * s_evaLight;

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[1], y[1], u1, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);

	push(x[0], y[0], u0, v1, r, g, b, 1.0f);
	push(x[2], y[2], u1, v0, r, g, b, 1.0f);
	push(x[3], y[3], u0, v0, r, g, b, 1.0f);

	const float area = 0.5f * fabsf((x[0] - x[1]) * (y[2] - y[1])
	                                + (x[2] - x[1]) * (y[0] - y[1]));
	// P24, wave 6 — SAME NaN-UNSAFE COMPARISON padPushQuad HAD. `area < 0.0f` is false for a
	// NaN, so a NaN sailed through and reached `(unsigned)NaN` — undefined behaviour. Spelled
	// the way sim/sepfx.c's clampf and sim/plume.c's clamp01 already do it: test for the value
	// being kept, so a NaN fails and falls to zero instead of being cast.
	s_evaPx += (unsigned)(!(area > 0.0f) ? 0.0f : area);
}

// An axis-aligned rectangle in the astronaut's frame.
static void evaQuad(float s0, float h0, float s1, float h1, float cr, float cg, float cb)
{
	float x[4], y[4];
	evaProject(s0, h0, &x[0], &y[0]);
	evaProject(s1, h0, &x[1], &y[1]);
	evaProject(s1, h1, &x[2], &y[2]);
	evaProject(s0, h1, &x[3], &y[3]);
	evaPushQuad(x, y, cr, cg, cb);
}

// A limb: a bar of half-thickness t from (s0,h0) to (s1,h1). Same construction as padBar, and
// for the same reason - the PICA200 has no line primitive, so a limb is a quad.
static void evaBar(float s0, float h0, float s1, float h1, float t,
                   float cr, float cg, float cb)
{
	const float ds  = s1 - s0;
	const float dh  = h1 - h0;
	const float len = sqrtf(ds * ds + dh * dh);
	// P24, wave 7 — WAS `len <= 0.0f`, FALSE FOR NaN. Third of the three bar functions;
	// see padBar for why all three were wrong and legBar was not. This one matters more
	// than padBar's copy did, because unlike padBar's compile-time literals, evaBar's four
	// callers derive their arguments from `s_eva.step` — a live animation phase, driven by
	// the walk cycle and by the astronaut's physics state, not by constants. A non-finite
	// step anywhere upstream would arrive here and paint the astronaut out of existence
	// with no error, in the one part of the game where the player is directly steering.
	if (!(len > 0.0f))
		return;

	const float ns = -dh / len * t;
	const float nh =  ds / len * t;

	float x[4], y[4];
	evaProject(s0 + ns, h0 + nh, &x[0], &y[0]);
	evaProject(s1 + ns, h1 + nh, &x[1], &y[1]);
	evaProject(s1 - ns, h1 - nh, &x[2], &y[2]);
	evaProject(s0 - ns, h0 - nh, &x[3], &y[3]);
	evaPushQuad(x, y, cr, cg, cb);
}

static void evaEmit(void)
{
	if (!s_eva.on)
		return;

	// C1, whole-figure edition: one circle round everything this can draw, tested before a
	// single vertex exists. An astronaut left standing on the far side of the planet while
	// the player flies a second craft costs two trig calls and a compare.
	//
	// evaProjectCam and NOT evaProject: viewportAccepts wants CAMERA pixels, and evaProject's
	// toScreenX/toScreenY shift used to be handed to it here. See the comment block above
	// evaProjectCam for what that cost and how it was measured.
	if (!viewportAccepts(evaProjectCam(0.0f, EVA_HEIGHT_M * 0.5f),
	                     (float)((double)EVA_CULL_R_M / s_cam.mpp),
	                     APSIS_TOP_W, APSIS_TOP_H))
		return;

	// The figure goes down with its ground, exactly as the pad does - a suit that glowed
	// white on the night side would be the one thing on screen ignoring the terminator.
	s_evaLight = dayNightLightAtAngle(&s_day, s_eva.theta);

	const float H = EVA_HEIGHT_M;

	// The stride, as a sine of the walk phase. The two legs are half a cycle apart, which is
	// what walking is; the amplitude is a sixth of the body height, which is a stride of
	// about 60 cm on a 1.9 m figure and matches EVA_STRIDE_M's 1.1 m per full cycle closely
	// enough that the boots do not visibly skate.
	const float ph    = s_eva.step * 6.28318531f;
	const float swing = 0.17f * H;

	// SPLAY, added to the swing rather than folded into it. Without it the two legs sit at
	// exactly the same s while the astronaut is standing still, which is what a side view of
	// a person at rest genuinely looks like - and which MEASURED, in scratchpad/p23eva's
	// t098, reads as a pedestal rather than as a pair of legs. A braced stance is the pose
	// this figure spends most of its life in, so it is the pose worth being legible.
	//
	// 0.075 and not 0.055: at four taps of zoom the whole astronaut is about seventeen pixels
	// tall, so 0.055H put the two leg centres two pixels apart and the boots re-merged them.
	// The number is set by the pixel it has to survive, not by anatomy.
	const float splay = 0.075f * H;
	const float legA  =  splay + sinf(ph) * swing;
	const float legB  = -splay - sinf(ph) * swing;

	// Hips at 0.44H, shoulders at 0.72H, helmet from 0.76H to the crown.
	const float hip = 0.44f * H;
	const float sho = 0.72f * H;

	// -- the far leg and far arm first, so the near ones draw over them ---------------
	// No depth buffer (gfx/screen.h), so submission order IS the depth, and a figure whose
	// far limb painted over its near one would look inside out at every stride.
	evaBar(0.0f, hip, legB, 0.0f, 0.055f * H,
	       EVA_SUIT_R * 0.72f, EVA_SUIT_G * 0.72f, EVA_SUIT_B * 0.72f);
	evaQuad(legB - 0.075f * H, 0.0f, legB + 0.085f * H, 0.06f * H,
	        EVA_HARD_R * 0.72f, EVA_HARD_G * 0.72f, EVA_HARD_B * 0.72f);
	// The far arm swings OPPOSITE its own leg, which is what an arm does, and hangs from a
	// shoulder set back at -0.03H so it clears the torso instead of being buried in it.
	// MEASURED: in scratchpad/p23eva both arms started at s = 0, inside a torso spanning
	// -0.12H..0.12H, and were therefore invisible in every frame of that run.
	evaBar(-0.03f * H, sho, -0.03f * H - legB * 0.85f, hip + 0.04f * H, 0.048f * H,
	       EVA_SUIT_R * 0.66f, EVA_SUIT_G * 0.66f, EVA_SUIT_B * 0.66f);

	// -- the life-support pack, BEHIND the torso ---------------------------------------
	// Behind means at negative s, because facing is +1 = forwards = screen-right and
	// evaProject has already folded the sign in. This is the silhouette detail that makes
	// the figure read as a spacesuit rather than as a person in white overalls.
	evaQuad(-0.26f * H, hip + 0.04f * H, -0.10f * H, sho + 0.06f * H,
	        EVA_HARD_R, EVA_HARD_G, EVA_HARD_B);
	evaQuad(-0.24f * H, sho + 0.02f * H, -0.14f * H, sho + 0.10f * H,
	        EVA_HARD_R * 0.78f, EVA_HARD_G * 0.78f, EVA_HARD_B * 0.78f);

	// -- the torso ---------------------------------------------------------------------
	evaQuad(-0.12f * H, hip, 0.12f * H, sho + 0.04f * H,
	        EVA_SUIT_R, EVA_SUIT_G, EVA_SUIT_B);
	// The chest control unit: one small hazard-amber block, and it is here to be seen at
	// eight pixels tall. At flight zoom the whole figure is a white tick with one warm
	// pixel in it, and that pixel is what stops it reading as a speck of terrain noise.
	evaQuad(-0.04f * H, hip + 0.14f * H, 0.08f * H, hip + 0.22f * H,
	        EVA_CHEST_R, EVA_CHEST_G, EVA_CHEST_B);

	// -- the helmet --------------------------------------------------------------------
	evaQuad(-0.15f * H, sho + 0.04f * H, 0.15f * H, H,
	        EVA_SUIT_R, EVA_SUIT_G, EVA_SUIT_B);
	// The visor, inset on the FACING side. Teal, and the one saturated colour on the
	// figure - it is also the only thing that says which way the astronaut is looking.
	evaQuad(0.01f * H, sho + 0.10f * H, 0.15f * H, H - 0.05f * H,
	        EVA_VISOR_R, EVA_VISOR_G, EVA_VISOR_B);
	// A highlight along the crown, so the helmet reads as round rather than as a box.
	evaQuad(-0.15f * H, H - 0.035f * H, 0.10f * H, H,
	        0.95f, 0.97f, 1.0f);

	// -- the near leg and near arm ------------------------------------------------------
	evaBar(0.0f, hip, legA, 0.0f, 0.06f * H, EVA_SUIT_R, EVA_SUIT_G, EVA_SUIT_B);
	evaQuad(legA - 0.08f * H, 0.0f, legA + 0.09f * H, 0.065f * H,
	        EVA_HARD_R, EVA_HARD_G, EVA_HARD_B);
	// The near arm, one shade down from the torso it crosses. Same colour would have made an
	// arm swung forward across the chest disappear into it, which is the same invisibility
	// the far arm had for a different reason.
	evaBar(0.03f * H, sho, 0.03f * H - legA * 0.85f, hip + 0.04f * H, 0.052f * H,
	       EVA_SUIT_R * 0.88f, EVA_SUIT_G * 0.88f, EVA_SUIT_B * 0.88f);
}

void worldDraw(void)
{
	C3D_BindProgram(screenShader());

	C3D_AttrInfo *attr = C3D_GetAttrInfo();
	vertexDeclareAttrs(attr);

	C3D_BufInfo *buf = C3D_GetBufInfo();
	BufInfo_Init(buf);
	BufInfo_Add(buf, s_vbo, sizeof(Vertex), 3, 0x210);

	atlasBind();

	C3D_TexEnv *env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

	C3D_Mtx proj;
	Mtx_OrthoTilt(&proj, 0.0f, (float)APSIS_TOP_W, 0.0f, (float)APSIS_TOP_H,
	              0.0f, 1.0f, true);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_locProjection, &proj);

	s_used = 0;

	// -- layer 1: the star field ------------------------------------------------
	// Drawn OPAQUE and first, so it replaces the screen clear rather than costing a
	// blend on top of it — the reason 3.5 settled on one layer instead of two.
	//
	// The scroll is fed (arc travelled, radius) rather than the raw planet-frame
	// position, because the camera is always upright: screen-right is along the ground
	// and screen-up is altitude, so those are the two distances the sky should answer
	// to. It is also exactly what tests/test_starfield.c measures the parallax against.
	// The near sprites' own fill, banked during emission and charged with MET_LAYER_STARS
	// below — a few hundred pixels that would otherwise hide inside the screen charge.
	unsigned starSpritePx = 0;

	const unsigned starFirst = s_used;
	{
		StarVertex sv[STAR_MAX_VERTS];
		const int n = starfieldBuild(wv(s_arc, cameraRadius(&s_cam)),
		                             APSIS_TOP_W, APSIS_TOP_H, sv, STAR_MAX_VERTS, NULL);

		float au0, av0, au1, av1;
		atlasStarTileUV(&au0, &av0, &au1, &av1);

		for (int i = 0; i < n; i++) {
			// Tile-relative UV lerped into the atlas rectangle. A lerp rather than a
			// scale-and-offset because atlasStarTileUV's v runs the other way: the
			// tile's bottom row is v = 1 in the atlas. Getting that backwards flips the
			// sky, which on a random star field is invisible — so it is written as the
			// one form that cannot be wrong either way.
			const float u = au0 + sv[i].u * (au1 - au0);
			const float v = av0 + sv[i].v * (av1 - av0);
			push(sv[i].x, sv[i].y, u, v, 1.0f, 1.0f, 1.0f, 1.0f);
		}

		// STARFIELD (P9). The near depth layer, appended to the SAME span as the tiled
		// field: one bind, one draw call, no gap in submission order for anything to
		// draw between the two depths. Each sprite samples ATLAS_STAR — the small bright
		// point cell text.h's glyphs were already sharing the atlas with — tinted toward
		// blue-white and scaled by its brightness, so the brightest sprite is also the
		// most opaque and the eye reads depth without being told which layer is which.
		//
		// The drift itself is sim/starfield.c's business; what matters here is that
		// every returned sprite is ON screen by construction, so this loop spends all of
		// NEARSTAR_MAX_VERTS on every flight frame. The corner/UV pairing below is the
		// exact one plumedraw uses for cells (v1 on the bottom row), because a point
		// sprite is the one place a flipped cell would be invisible until it mattered.
		NearStar ns[STAR_NEAR_COUNT];
		const int nn = starfieldNearBuild(wv(s_arc, cameraRadius(&s_cam)),
		                                  APSIS_TOP_W, APSIS_TOP_H,
		                                  ns, STAR_NEAR_COUNT);

		float cu0, cv0, cu1, cv1;
		atlasCellUV(ATLAS_STAR, &cu0, &cv0, &cu1, &cv1);

		for (int i = 0; i < nn; i++) {
			const float b  = ns[i].brightness;
			const float x0 = ns[i].x - ns[i].radius, x1 = ns[i].x + ns[i].radius;
			const float y0 = ns[i].y - ns[i].radius, y1 = ns[i].y + ns[i].radius;

			push(x0, y0, cu0, cv1, 0.85f * b, 0.90f * b, b, b);
			push(x1, y0, cu1, cv1, 0.85f * b, 0.90f * b, b, b);
			push(x1, y1, cu1, cv0, 0.85f * b, 0.90f * b, b, b);
			push(x0, y0, cu0, cv1, 0.85f * b, 0.90f * b, b, b);
			push(x1, y1, cu1, cv0, 0.85f * b, 0.90f * b, b, b);
			push(x0, y1, cu0, cv0, 0.85f * b, 0.90f * b, b, b);

			// The sprite's fill charge: its bounding square, the same conservative
			// convention the parts accounting uses. Twelve 6 px sprites bound it under
			// ~450 px — real numbers against the screen charge beside it.
			starSpritePx += (unsigned)(4.0f * ns[i].radius * ns[i].radius);
		}
	}
	const unsigned starCount = s_used - starFirst;

	// -- the frame's terrain, built before the atmosphere needs its ground radius --
	terrainCacheBeginFrame(s_cache);

	TerrainView view;
	terrainViewInit(&view, s_cam.pos, s_cam.mpp, APSIS_TOP_W, APSIS_TOP_H);
	terrainBuildStrip(s_cache, &view, s_strip, MAX_RUNGS, &s_info);

	// The LOWEST surface radius on screen, which is what atmosphere.h asks for and why
	// C11 clips anything at all close to the ground. Falls back to the reference radius
	// when the strip is empty.
	//
	// The terminator (3.7) rides along in this same pass. It needs the surface point's
	// direction, which is the world position over its magnitude — and the magnitude is
	// the sqrt this loop was already computing. Done here it costs one dot product and
	// one divide per rung; done in the draw loop below it would cost a second sqrt.
	double ground_r = PRIMARY_R;
	for (int i = 0; i < s_info.points; i++) {
		const double wx = s_cam.pos.x + (double)s_strip[i].surface.x;
		const double wy = s_cam.pos.y + (double)s_strip[i].surface.y;
		const double gr = sqrt(wx * wx + wy * wy);

		if (i == 0 || gr < ground_r)
			ground_r = gr;

		// gr is only zero if a surface point IS the planet centre, which terrain.h's
		// height bounds rule out. The branch is a compare against a NaN colour.
		s_light[i] = (gr > 0.0)
			? dayNightLightFromCos(&s_day,
			                       (wx * s_day.sun_x + wy * s_day.sun_y) / gr)
			: s_day.ambient;
	}

	// -- layer 2: the atmosphere band -------------------------------------------
	const unsigned atmoFirst = s_used;
	double band_px = 0.0;
	{
		AtmoVertex band[4];
		AtmoBandInfo binfo;
		const int nb = atmosphereBuildBand(&s_atmo, cameraRadius(&s_cam), ground_r,
		                                   s_cam.mpp, APSIS_TOP_W, APSIS_TOP_H,
		                                   band, &binfo);
		if (nb == 4) {
			band_px = binfo.band_px;

			float cu0, cv0, cu1, cv1;
			atlasCellUV(ATLAS_ATMO, &cu0, &cv0, &cu1, &cv1);

			const float r = (float)s_atmo.colour[0] / 255.0f;
			const float g = (float)s_atmo.colour[1] / 255.0f;
			const float b = (float)s_atmo.colour[2] / 255.0f;

			// The band's own vertices are SCREEN-ALIGNED metres, so they go through
			// cameraProjectAligned and are not rotated. Putting them through
			// cameraProject instead would tilt the haze off the horizon the moment the
			// camera moved off its start angle — and would look correct at the start.
			// Each corner gets the light of the LONGITUDE it sits over. The sky has to
			// go dark with the ground under it — a lit blue haze over a night-side
			// landscape reads as a bug, not as evening.
			//
			// Longitude, not position. The first version of this took the corner's
			// actual planet-frame point, through the camera's basis, and it is wrong at
			// wide zoom in a way the first emulator run showed plainly: at 12,000 m/px
			// the band is clipped to the screen, so its bottom corners sit 1,440 km
			// BELOW the camera — a million metres past the planet centre and out the
			// far side, where the sun direction is reversed. The band stayed bright
			// blue under a night-side planet.
			//
			// Only the horizontal offset carries any meaning here, and it is converted
			// the same way cameraPan converts a pan: arc / radius, negated because
			// screen-right is DECREASING theta (see camera.h). Clamped to a quarter
			// turn, which bounds the sample to the hemisphere in front of the camera
			// however far the band has been stretched.
			const double cam_th = cameraAngle(&s_cam);
			const double cam_r  = cameraRadius(&s_cam);

			float px[4], py[4], pu[4], pv[4], pl[4];
			for (int i = 0; i < 4; i++) {
				const vec2 s = cameraProjectAligned(&s_cam, band[i].pos);
				px[i] = toScreenX(s.x);
				py[i] = toScreenY(s.y);
				pu[i] = cu0 + band[i].u * (cu1 - cu0);
				pv[i] = cv0 + band[i].v * (cv1 - cv0);

				double dth = -(double)band[i].pos.x / cam_r;
				if (dth >  M_PI * 0.5) dth =  M_PI * 0.5;
				if (dth < -M_PI * 0.5) dth = -M_PI * 0.5;

				pl[i] = dayNightLightAtAngle(&s_day, cam_th + dth);
			}

			// Strip order out of atmosphereBuildBand is BL, BR, TL, TR — emitted here
			// as two explicit triangles so every layer in this scene is GPU_TRIANGLES
			// and the draw calls cannot be told apart by primitive type.
			const int tri[6] = { 0, 1, 3, 0, 3, 2 };
			for (int i = 0; i < 6; i++) {
				const int k = tri[i];
				push(px[k], py[k], pu[k], pv[k],
				     r * pl[k], g * pl[k], b * pl[k], 1.0f);
			}
		}
	}
	const unsigned atmoCount = s_used - atmoFirst;

	// -- layer 3: the ground ------------------------------------------------------
	// Two vertices per rung as one triangle strip: the surface point and the skirt
	// point below it. The skirt is what fills the ground rather than outlining it, and
	// zoomed out it collapses to a fan from the planet's centre — see terrain_view.h.
	const unsigned terrFirst = s_used;
	{
		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

		for (int i = 0; i < s_info.points; i++) {
			const vec2 su = cameraProject(&s_cam, s_strip[i].surface);
			const vec2 in = cameraProject(&s_cam, s_strip[i].inner);

			// One light per RUNG, from the surface point, applied to both its vertices.
			// The skirt point is not lit on its own account: zoomed out the skirt is a
			// fan converging on the planet's CENTRE, which has no longitude, so a
			// per-vertex evaluation would shade the fill by a direction that means
			// nothing. See the note at the bottom of sim/daynight.h.
			const float k = s_light[i];

			push(toScreenX(su.x), toScreenY(su.y), u0, v1,
			     0.42f * k, 0.38f * k, 0.34f * k, 1.0f);
			push(toScreenX(in.x), toScreenY(in.y), u0, v0,
			     0.14f * k, 0.12f * k, 0.11f * k, 1.0f);
		}
	}
	const unsigned terrCount = s_used - terrFirst;

	// -- layer 3b: the launchpad (LAUNCHPAD (P3)) ---------------------------------
	// Immediately after the ground it stands on and before anything that can move:
	// scenery sits under scenery's movers. padEmit culls itself against the
	// viewport first, so a frame flown away from the pad adds zero here.
	const unsigned padFirst = s_used;
	s_padPx = 0;   // VAB (P17): once per frame, for BOTH emitters — see padEmit
	padEmit();
	vabEmit();
	const unsigned padCount = s_used - padFirst;

	// -- layer 4: the map (6.3, C13 + the SOI rings) ---------------------------------
	// Above the terrain and below the trajectory. A body drawn here is one this layer has
	// decided is too small for the terrain system to be worth waking up: the arc chunker,
	// the angular LOD and the horizon cull are all skipped, and skipping them IS C13.
	const unsigned mapFirst = s_used;
	{
		const int n = mapDrawBuild(&s_system, s_simTime, s_primary,
		                           &s_cam, APSIS_TOP_W, APSIS_TOP_H,
		                           &s_mapPolicy, &s_mapStyle,
		                           &s_vbo[s_used], (int)(MAX_VERTS - s_used), &s_mapStats);
		s_used += (unsigned)n;
	}
	const unsigned mapCount = s_used - mapFirst;

	// -- layer 5: the trajectory (6.2, C9) ------------------------------------------
	// ABOVE the ground and BELOW the craft. There is no depth buffer, so this ordering is
	// the whole of the layering decision: over the terrain because a line hidden behind the
	// planet is useless, under the parts because a 3 px cyan line painted across the rocket
	// looks like a rendering fault.
	const unsigned trajFirst = s_used;
	// P22 — the options screen's TRAJECTORY switch. Gated at the DRAW and not at the
	// solve, deliberately: sampleTrajectory also feeds the Ap/Pe readouts and the
	// manoeuvre node maths, so skipping the solve would turn a view setting into a
	// gameplay one. This drops the line layer's fill cost and nothing else.
	if (!s_trajOk || !configTrajectory()) {
		s_trajEmit = 0;
		s_trajCull = 0;
	} else {
		const int n = trajDrawBuild(s_traj, s_trajPts, &s_cam,
		                            APSIS_TOP_W, APSIS_TOP_H, &s_trajStyle,
		                            &s_vbo[s_used], (int)(MAX_VERTS - s_used),
		                            &s_trajEmit, &s_trajCull);
		s_used += (unsigned)n;
	}

	// 6.5. The planned orbit, in the SAME contiguous run as the current one so the two
	// conics cost one draw call between them rather than two — the same argument C19 makes
	// for the parts. Emitted AFTER, so where they overlap the planned line is the one on
	// top: it is the thing the player is currently editing, and the one they are looking at.
	if (!s_nodeOk || !configTrajectory()) {
		s_nodeEmit = 0;
		s_nodeCull = 0;
	} else {
		const int n = trajDrawBuild(s_nodeTraj, s_nodePts, &s_cam,
		                            APSIS_TOP_W, APSIS_TOP_H, &s_nodeStyle,
		                            &s_vbo[s_used], (int)(MAX_VERTS - s_used),
		                            &s_nodeEmit, &s_nodeCull);
		s_used += (unsigned)n;
	}

	// TRAJECTORY MARKERS (P8): Ap/Pe rings and the SOI hand-off, in the SAME span so
	// they are counted — and overdraw-charged — with the trajectory layer they annotate.
	// The geometry comes from s_curOrbit, which sampleTrajectory already derived and put
	// through all three of its guards; a frame with no drawable conic has no markers,
	// which is exactly right rather than a second opinion about what is drawable.
	//
	// Warp needs no gate of its own: the line itself is drawn at every warp level (it
	// is analytic on both sides of the rails seam), so its markers travel with it.
	s_mkScr.ap_label[0]  = '\0';
	s_mkScr.pe_label[0]  = '\0';
	// P22. The SOI initial was NOT cleared here, which only ever mattered on the frames
	// where the marker build is skipped — rare enough to have gone unnoticed, and now
	// reachable every frame the TRAJECTORY setting is off. Left unset it would keep the
	// last hand-off letter and the font pass would keep drawing it at a stale position.
	s_mkScr.soi_initial[0] = '\0';
	if (s_curOrbitOk && s_trajOk && configTrajectory()) {
		trajMarkers(&s_curOrbit, orbitTrueAnomalyAt(&s_curOrbit, s_simTime),
		            s_system.bodies[s_primary].soi, &s_mk);

		// WHO is beyond the boundary: an exit hands the craft to its primary's parent,
		// an entry (8.2's one-frame overshoot, seen from just outside) brings it back to
		// the primary it already names. sim/trajectory.c owns WHERE; the System owns WHO.
		char tgt = ' ';
		if (s_mk.soi != TRAJ_SOI_NONE) {
			const int other = (s_mk.soi == TRAJ_SOI_EXIT)
			                  ? s_system.bodies[s_primary].parent : s_primary;
			if (other >= 0 && other < s_system.count)
				tgt = s_system.bodies[other].name[0];
		}

		const BodyDef *mkPrim = bodiesGet(s_primary);
		const int n = trajMarkerBuild(&s_mk, &s_cam,
		                              mkPrim ? mkPrim->radius : PRIMARY_R, tgt,
		                              APSIS_TOP_W, APSIS_TOP_H,
		                              &s_vbo[s_used], (int)(MAX_VERTS - s_used),
		                              &s_mkScr, NULL);
		s_used += (unsigned)n;
	}
	const unsigned trajCount = s_used - trajFirst;

	// -- layer 6: the craft (C19, and 6.3's C2/C3 collapse) --------------------------
	// Every part of the craft in ONE contiguous run of the buffer and ONE draw call,
	// which is the whole of C19 and the reason the art lives in the shared atlas.
	const unsigned partFirst = s_used;
	{
		// 6.3. THE HIGHEST-VALUE CULL IN THE PROJECT, by PLAN.md's own note on C2. Each
		// body's tier is decided once, here, from its bounding DIAMETER in pixels, and the
		// plume loop, the part loop and the proxy loop below all read that one decision.
		//
		// The flown body is PINNED — C3 promotes a thing that must stay visible to a
		// fixed-size icon rather than dropping it — and debris is not. So a tumbling
		// booster really does vanish once it is under a pixel, while the rocket the player
		// is flying never can, however far out they zoom.
		//
		// The radius is turned into pixels by hand rather than through cameraProject, for
		// the same reason buildDebris does it: a radius has no direction, and projecting it
		// would let the camera's rotation move it.
		s_lodCount[0] = s_lodCount[1] = s_lodCount[2] = s_lodCount[3] = 0;
		for (int b = 0; b < s_bodyCount; b++) {
			const double d_px = mapProjectedPx(
				2.0 * (double)craftGroupRadius(&s_ship, s_body[b].group), s_cam.mpp);
			s_bodyLod[b] = mapLod(d_px, &s_mapPolicy, b == s_active);
			s_lodCount[s_bodyLod[b]]++;
		}

		// PLUMES FIRST, then the parts, into ONE contiguous run submitted with ONE
		// C3D_DrawArrays. There is no depth buffer (gfx/screen.h), so submission order
		// is the layering: building the flame first is what puts the engine bell over
		// the top of it instead of the flame washing across the bell. Both use the same
		// atlas, so merging them costs nothing and keeps 4.6 inside C19's one batch.
		//
		// 5.2. TWO LOOPS OVER THE BODIES, NOT ONE. Every body's plumes go down before any
		// body's parts, because the layering is global — a booster falling behind the craft
		// must not have its flame painted over the craft's engine bell. Each body has its
		// own transform, its own throttle and its own ambient density, and each contributes a
		// contiguous run, so the whole scene is still ONE draw call: C19 survives staging.

			// 8.4. THE GLOW GOES DOWN FIRST, before the plumes and before the parts. Same rule,
		// same reason: no depth buffer, so submission order is the layering, and a bow shock
		// painted over the top of the rocket would hide the thing it is happening to. It
		// shares the run and the atlas cell, so C19 is still one draw call for the whole
		// craft layer.
		//
		// Velocity comes from the body's centre-of-mass state, the same pair the heat itself
		// was computed from — a glow aligned to a velocity the heat did not come from is the
		// one way this could look wrong without being wrong.
		//
		// KNOWN AND ACCEPTED: for a body on rails that is FROZEN velocity, the one it had when
		// the conic took over, because railsEval is not called here. It does not matter in
		// practice — rails begin above the atmosphere, so a body up there is only cooling, and
		// HEAT_COOL's twenty-second time constant puts the glow below the visible threshold
		// inside about a minute of clock time, long before the frozen heading has drifted far
		// from the real one. Calling railsEval per glowing body to fix a case that fades out
		// on its own was not worth the conic solve.
		s_heatVerts = 0;
		s_heatPx    = 0;
		for (int b = 0; b < s_bodyCount; b++) {
			if (s_bodyLod[b] != MAP_LOD_FULL)
				continue;
			const float glow = heatingGlow(&s_heatPolicy, &s_heat[b]);
			if (!(glow > 0.0f))
				continue;   // the common case, and it costs one compare
			const float radius = craftGroupRadius(&s_ship, s_body[b].group);
			wvec2 com, vel;
			craftBodyComState(&s_body[b], &com, &vel);
			const int n = heatDrawBuild(glow, radius,
			                            v2((float)vel.x, (float)vel.y),
			                            s_bodyOrigin[b],
			                            &s_cam, APSIS_TOP_W, APSIS_TOP_H,
			                            &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			s_used      += (unsigned)n;
			s_heatVerts += n;

			// The overdraw charge, accumulated HERE rather than re-derived after the submit,
			// so it is exact rather than merely close: `n` is 6 or 0, so a body the viewport
			// rejected contributes nothing — which is precisely the known imprecision the
			// parts accounting further down still carries. The side in metres is the same
			// expression heatdraw.c sizes the quad with, doubled from half-size to full.
			if (n > 0) {
				const double side = 2.0 * (double)radius
				                    * ((double)HEATDRAW_SIZE_MIN + (double)glow
				                       * ((double)HEATDRAW_SIZE_MAX
				                          - (double)HEATDRAW_SIZE_MIN))
				                    / s_cam.mpp;
				s_heatPx += (unsigned)(side * side);
			}
		}

		// PLASMA (P9). The shock stack, built immediately after each frame's fireballs
		// and before any plume: submission order is still the layering (no depth buffer,
		// gfx/screen.h), so the nose arc draws OVER its own fireball core and the rocket
		// still draws over everything — which is the order the physics implies. Offsets,
		// alphas and the ignition latch all come from sim/heating.h; this loop only feeds
		// it bodies.
		//
		// GATED BY configParticles() exactly like the plumes below, and for the same
		// reason plus one of its own: the stack is pure fill with no information in it,
		// so a player who bought back fill rate by turning particles off must not still
		// be paying for three blended quads. A gated or cold body emits nothing and the
		// counters read zero, which is the truth about the frame.
		for (int b = 0; b < s_bodyCount; b++) {
			if (s_bodyLod[b] != MAP_LOD_FULL)
				continue;
			const float glow = heatingGlow(&s_heatPolicy, &s_heat[b]);
			if (!(glow > 0.0f))
				continue;   // the common case costs one compare
			if (!configParticles())
				continue;
			wvec2 com, vel;
			craftBodyComState(&s_body[b], &com, &vel);
			const float radius = craftGroupRadius(&s_ship, s_body[b].group);
			const int n = plasmaDrawBuild(glow, radius,
			                              v2((float)vel.x, (float)vel.y),
			                              s_bodyOrigin[b],
			                              &s_cam, APSIS_TOP_W, APSIS_TOP_H,
			                              &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			s_used      += (unsigned)n;
			s_heatVerts += n;

			// The overdraw charge, filed with the glow's own under MET_LAYER_HEAT because
			// that is where a reader auditing reentry fill will look. Each emitted quad
			// repeats the sizing expression both builders share, doubled from half-size
			// to full; n is a multiple of 6 or zero, so the divide below is exact and a
			// body the viewport rejected contributes nothing — the same precision the
			// fireball's charge above insists on.
			if (n > 0) {
				const double side = 2.0 * (double)radius
				                    * ((double)HEATDRAW_SIZE_MIN + (double)glow
				                       * ((double)HEATDRAW_SIZE_MAX
				                          - (double)HEATDRAW_SIZE_MIN))
				                    / s_cam.mpp;
				s_heatPx += (unsigned)((double)n / 6.0 * side * side);
			}
		}

		s_plumeVerts = 0;
		for (int b = 0; b < s_bodyCount; b++) {
			// No plume on a body that is not being drawn as parts. A flame is a detail of
			// the engine bell it comes out of; without the bell it is a stray orange smear,
			// and at map zoom it would be a smear several times the size of the rocket.
			if (s_bodyLod[b] != MAP_LOD_FULL)
				continue;
			if (s_plumeLen[b] <= 0)
				continue;
			// 14.x. The particles switch. config.txt's plumes line is the one graphics
			// toggle that buys back real fill rate, and the gate sits HERE rather than
			// inside gfx/plumedraw.c because plumedraw is geometry with no opinions —
			// the editor may yet want it for preview flames. A gated body emits nothing
			// and s_plumeVerts reads zero, which is the truth about the frame.
			if (!configParticles())
				continue;
			const int n = plumeDrawBuild(&s_plume[s_plumeFirst[b]], s_plumeLen[b],
			                             craftBodyThrottle(&s_body[b]),
			                             craftBodyDensity(&s_body[b]),
			                             // P20's flicker clock. The SIM time, not a frame
			                             // counter: under time warp a frame is up to
			                             // 100,000 s, and a flame driven by frames would
			                             // breathe at the same rate at every warp level
			                             // while everything around it stood still. Warped
			                             // to a standstill is the honest picture, because
			                             // warp is only reachable with the engines off.
			                             //
			                             // Wrapped into a 1024 s window before the narrowing:
			                             // s_simTime is a double that reaches millions of
			                             // seconds in a long flight, and at 1e6 a float has
			                             // about 0.06 s of resolution — which would alias a
			                             // 29 Hz sine into a stutter and eventually freeze
			                             // the flame outright. The wrap costs one fmod a
			                             // frame and its only artefact is a few-percent size
			                             // step once every seventeen minutes.
			                             (float)fmod(s_simTime, 1024.0),
			                             s_bodyOrigin[b], s_bodyRot[b],
			                             &s_cam, APSIS_TOP_W, APSIS_TOP_H,
			                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			s_used       += (unsigned)n;
			s_plumeVerts += n;
		}

		for (int b = 0; b < s_bodyCount; b++) {
			if (s_bodyLod[b] != MAP_LOD_FULL)
				continue;
			if (s_craftLen[b] <= 0)
				continue;
			const int n = partDrawBuild(&s_craft[s_craftFirst[b]], s_craftLen[b],
			                            s_bodyOrigin[b], s_bodyRot[b],
			                            &s_cam, APSIS_TOP_W, APSIS_TOP_H,
			                            &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			s_used += (unsigned)n;

			// LEG DEPLOY (P14): drawn gear rides the SAME span as the sprites it
			// hangs from — one texture, one draw call, C19 untouched. The loop's own
			// MAP_LOD_FULL gate above already did the body-level cull; legEmit culls
			// per leg from here.
			legEmit(b);

			// PARACHUTE CANOPY (P17): same span, same argument. After the legs so a
			// canopy overlaps gear rather than the other way round — the chute is above
			// the craft and the gear is below it, so on the rare frame both are on
			// screen at once the canopy is the nearer thing.
			chuteEmit(b);
		}

		// The proxies, IN THE SAME RUN as the parts. They come from the same atlas cell, so
		// splitting them into their own layer would cost a second draw call to save nothing
		// — C19 stays one batch for the whole craft layer whatever tier each body is at.
		for (int b = 0; b < s_bodyCount; b++) {
			if (s_bodyLod[b] == MAP_LOD_FULL || s_bodyLod[b] == MAP_LOD_NONE)
				continue;
			const wvec2 d     = wvSub(s_bodyOrigin[b], s_cam.pos);
			const vec2  local = v2((float)d.x, (float)d.y);
			const vec2  c     = cameraProject(&s_cam, local);
			const float d_px  = (float)mapProjectedPx(
				2.0 * (double)craftGroupRadius(&s_ship, s_body[b].group), s_cam.mpp);
			// Off-screen proxies are still rejected. C2 collapses the geometry; it does not
			// exempt it from C1, and a dot half a screen away costs six vertices for nothing.
			if (!viewportAccepts(c, MAP_DOT_PX, APSIS_TOP_W, APSIS_TOP_H))
				continue;
			const vec2 scr = v2((float)APSIS_TOP_W * 0.5f + c.x,
			                    (float)APSIS_TOP_H * 0.5f + c.y);
			s_used += (unsigned)mapDrawCraftProxy(scr, d_px, s_bodyLod[b], &s_mapStyle,
			                                      &s_vbo[s_used], (int)(MAX_VERTS - s_used));
		}
	}

	// DESTRUCTION (P17): the fireballs, LAST in the craft span so they cover the wreckage.
	// Same atlas cell as everything above them, so this is still one draw call (C19).
	boomEmit();

	// SEPARATION (P20): the decoupler puff, beside the fireballs and for the same reason —
	// it has to cover the seam it is leaving, and this is the last thing in the craft span.
	// Gated by configParticles() exactly like the plumes are: it is scenery, and the options
	// screen's particle switch is what a player turns off to buy back frame time.
	if (configParticles())
		sepfxEmit();

	// EVA (P23): the astronaut, last of all in the craft span so they stand IN FRONT of the
	// rocket they climbed out of rather than behind it. Not gated on configParticles - a
	// character is not scenery, and a player who turned the plumes off to buy frame time has
	// not asked to become invisible.
	s_evaPx = 0;
	evaEmit();

	const unsigned partCount = s_used - partFirst;

	// -- submit -------------------------------------------------------------------
	if (starCount) {
		C3D_DrawArrays(GPU_TRIANGLES, starFirst, starCount);
		// STARFIELD (P9): `starCount` is now the tiled field's <=36 vertices PLUS up to
		// NEARSTAR_MAX_VERTS of near sprites, so the old "36 verts/frame" claim reads
		// here as at most 108 for the span. The pixel charge likewise carries the
		// sprites' own bounding squares banked during emission rather than letting a few
		// hundred pixels hide inside the screen charge — an overdraw meter that rounds
		// the sky's cost down to zero lies by omission.
		metricsCountDrawLayer(MET_LAYER_STARS, starCount,
		                      APSIS_TOP_W * APSIS_TOP_H + starSpritePx);
	}
	if (atmoCount) {
		C3D_DrawArrays(GPU_TRIANGLES, atmoFirst, atmoCount);
		// The BAND's pixel count, not the screen's. C11 exists so that this number is
		// smaller than a full screen; reporting a full screen here would hide the exact
		// thing the overdraw meter is being asked to show.
		metricsCountDrawLayer(MET_LAYER_ATMO, atmoCount,
		                      (unsigned)(band_px * (double)APSIS_TOP_W));
	}
	if (terrCount) {
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, terrFirst, terrCount);
		metricsCountDrawLayer(MET_LAYER_TERRAIN, terrCount,
		                      (unsigned)(APSIS_TOP_W * APSIS_TOP_H / 2));
	}
	if (padCount) {
		C3D_DrawArrays(GPU_TRIANGLES, padFirst, padCount);
		// Filed under TERRAIN because it is the ground's own furniture; the pixel
		// charge is the quads' shoelace area banked during emission, not a screen
		// — the same honesty MET_LAYER_ATMO's band-width charge insists on.
		metricsCountDrawLayer(MET_LAYER_TERRAIN, padCount, s_padPx);
	}
	if (mapCount) {
		C3D_DrawArrays(GPU_TRIANGLES, mapFirst, mapCount);
		// Rings are one pixel wide and dots are two pixels square, so the honest fill charge
		// is the ring segments' own area plus four pixels a dot — NOT a screen. Charging a
		// screen here would bury the exact saving C13 exists to make visible.
		metricsCountDrawLayer(MET_LAYER_MAP, mapCount,
		                      (unsigned)(s_mapStats.ring_segs * 32 * 2
		                                 + s_mapStats.bodies_dot * 4));
	}
	if (trajCount) {
		C3D_DrawArrays(GPU_TRIANGLES, trajFirst, trajCount);
		// The line's own fill: each emitted segment is a quad `half_w * 2` px wide, and its
		// length is bounded by the screen diagonal because anything longer has been clipped
		// away by the time it reaches the rasteriser. Charging the emitted count rather than
		// the sampled count is the point — an honest meter has to show C9 working.
		metricsCountDrawLayer(MET_LAYER_TRAJ, trajCount,
		                      (unsigned)((float)s_trajEmit * s_trajStyle.half_w
		                                 * 2.0f * 32.0f));
	}
	if (partCount) {
		C3D_DrawArrays(GPU_TRIANGLES, partFirst, partCount);

		// The parts' own screen area, so the overdraw meter reports what they actually
		// cost. Charging them a full screen would drown the number C12 and C1 exist to
		// keep small. One quad's area is (w/mpp * h/mpp); summing per part is cheap and
		// honest, and at map zoom it correctly reports almost nothing.
		//
		// KNOWN IMPRECISION, left in deliberately at 4.7: this sums EVERY part and every
		// visible plume, including any that partDrawBuild's new viewport reject threw
		// away. So while a craft is straddling the screen edge the meter over-charges the
		// half that is off it. Getting it exact needs partDrawBuild to report which parts
		// survived — an out-param array on the draw path's hot loop, to make a debug
		// counter tidier. Not worth it: the whole-craft case, which is the one that
		// matters, is already exact — a craft entirely off screen emits nothing and is
		// charged nothing — and the error is bounded by one craft's own area, which C12/C1
		// hold to a couple of hundred px² anyway.
		//
		// 6.3 NOTE: that "emits nothing" used to be provable from `partCount == 0`, because
		// the parts were the only thing in this layer. They are not any more — a collapsed
		// body still emits its proxy quad — so the exactness now rests on the per-body,
		// per-tier accounting below rather than on the layer's total being zero.
		//
		// 6.3. PER BODY, and per tier. The first version of this loop walked every part in
		// s_craft regardless, which was right while every body was drawn in full and became
		// wrong the moment C2 started collapsing them: a body at MAP_LOD_DOT draws four
		// pixels and was still being charged for six full-size sprites. The A/B run that
		// found it is the one that makes the point — with the collapse on and off, the
		// vertex column moved 36 -> 6 and the `pixels` column did not move at all, which is
		// the overdraw meter reporting a saving it had not noticed.
		unsigned px = 0;
		for (int b = 0; b < s_bodyCount; b++) {
			if (s_bodyLod[b] == MAP_LOD_NONE)
				continue;
			if (s_bodyLod[b] != MAP_LOD_FULL) {
				// One proxy quad: the tier's own size, not the craft's.
				const double q = (s_bodyLod[b] == MAP_LOD_DOT)
					? (double)MAP_DOT_PX
					: mapProjectedPx(2.0 * (double)craftGroupRadius(&s_ship,
					                                                s_body[b].group),
					                 s_cam.mpp);
				px += (unsigned)(q * q);
				continue;
			}
			for (int i = 0; i < s_craftLen[b]; i++) {
				float w_m, h_m;
				atlasSpriteSize(s_craft[s_craftFirst[b] + i].sprite, &w_m, &h_m);
				const double w_px = (double)w_m / s_cam.mpp;
				const double h_px = (double)h_m / s_cam.mpp;
				px += (unsigned)(w_px * h_px);
			}
		}

		// The plumes are charged too, and they are the expensive ones: every texel of
		// ATLAS_PLUME is alpha-blended rather than replaced (gfx/atlas.c), and a vacuum
		// flame is four nozzle widths long. Leaving them out would make the overdraw
		// meter under-report exactly the thing C12 exists to bound.
		//
		// 5.2. Per body, because the shape of a flame depends on that body's own throttle
		// and its own ambient density — a booster dropped at altitude has a wide vacuum
		// plume while the stage above it is still throttled down.
		//
		// 9.3. Kept in its OWN accumulator rather than folded into `px`. The three things
		// submitted in this one draw — sprites, flames and glow — have wildly different fill
		// costs, and a single number for all three cannot answer 9.3's question ("which layer
		// is the overdraw?"). The draw call is still one call; only the pixel attribution is
		// split.
		unsigned plumePx = 0;
		if (s_plumeVerts > 0) {
			for (int b = 0; b < s_bodyCount; b++) {
				// 6.3. Same gate as the plume DRAW loop. Without it a collapsed body would
				// be charged for a flame that was never emitted.
				if (s_bodyLod[b] != MAP_LOD_FULL)
					continue;
				const float th  = craftBodyThrottle(&s_body[b]);
				const float rho = craftBodyDensity(&s_body[b]);
				for (int i = 0; i < s_plumeLen[b]; i++) {
					const PlumeShape sh =
						plumeShape(s_plume[s_plumeFirst[b] + i].nozzle, th, rho);
					if (!sh.visible)
						continue;
					plumePx += (unsigned)(((double)sh.width  / s_cam.mpp) *
					                      ((double)sh.length / s_cam.mpp));
				}
			}
		}

		// 8.4. And the glow, which is the single biggest alpha-blended quad in the scene on any
		// frame it exists at all — up to 2.2 craft radii each way, so several times the rocket's
		// own footprint. Already summed EXACTLY by the loop that emitted it, which is why it is
		// reported as-is rather than re-derived: that loop knows which bodies the viewport
		// rejected and this one would not.
		//
		// The vertex count goes to PARTS because it is one submission and splitting it would
		// mean inventing a per-layer vertex split the draw path does not have. The PIXELS,
		// which are what 9.3 is auditing, are exact per layer.
		// EVA (P23)'s twelve quads carry their own exact shoelace area, banked as they were
		// pushed, rather than hiding inside the craft-footprint estimate `px` is built from -
		// the figure is not part of any craft's bounding box and would otherwise be free.
		metricsCountDrawLayer(MET_LAYER_PARTS, partCount, px + s_evaPx);
		metricsCountDrawLayer(MET_LAYER_PLUMES, 0, plumePx);
		metricsCountDrawLayer(MET_LAYER_HEAT, 0, s_heatPx);
	}

	// 10.7. THE TUTORIAL LINE, last and on its own texture.
	//
	// LAST because the font is a SECOND texture and every bind splits the submission: put it
	// anywhere else and the atlas would have to be re-bound afterwards, turning one bind into
	// three. Last also means it lands on top of everything, which is what a prompt wants —
	// there is no depth buffer here, so submission order IS the layering.
	//
	// It costs nothing at all once the player has flown: tutorialText returns NULL at
	// TUT_DONE, so a veteran's frame does not bind the font sheet, does not build a vertex
	// and does not issue the call.
	{
		// 12.3. The pause menu REPLACES the tutorial line rather than sharing the screen
		// with it. Both are prompts, both are drawn in the same font, and a first-launch
		// player who opens the menu would otherwise be reading two of them at once.
		// The metrics overlay (below) suppresses it for the same reason: it lives in
		// exactly this slot while it is on.
		const char *tut = (s_paused || configMetrics()) ? NULL : tutorialText(&s_tut);

		// 1.0.1. THE BACKING PANEL, and it goes out BEFORE the font is bound.
		//
		// The atlas is still the bound texture at this point — textBind is the next thing
		// that happens — so this quad rides the existing bind and costs one draw call and
		// nothing else. It is sized from textWidth rather than from TUT_TEXT_MAX so that a
		// short prompt does not get a panel three times its length. See TUT_PANEL_PAD_X
		// for the contrast measurement that makes this necessary at all.
		if (tut) {
			const unsigned panelFirst = s_used;

			float pu0, pv0, pu1, pv1;
			atlasCellUV(ATLAS_WHITE, &pu0, &pv0, &pu1, &pv1);

			const float px0 = TUT_TEXT_X - TUT_PANEL_PAD_X;
			const float px1 = TUT_TEXT_X + textWidth(tut, (float)TUT_TEXT_SCALE)
			                  + TUT_PANEL_PAD_X;

			// gfx/text.c does this same flip once per line: y is measured DOWN from the
			// top of the screen for layout, and the GPU wants it up. A rect's top edge is
			// therefore the larger GPU y.
			const float py1 = (float)APSIS_TOP_H - (TUT_TEXT_Y - TUT_PANEL_PAD_Y);
			const float py0 = (float)APSIS_TOP_H
			                  - (TUT_TEXT_Y + (float)textHeight((float)TUT_TEXT_SCALE)
			                     + TUT_PANEL_PAD_Y);

			// VOID, BRANDING.md, at TUT_PANEL_ALPHA so the sky still shows through enough
			// to read as an overlay rather than a hole cut in the world.
			push(px0, py0, pu0, pv0, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);
			push(px1, py0, pu1, pv0, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);
			push(px1, py1, pu1, pv1, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);
			push(px0, py0, pu0, pv0, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);
			push(px1, py1, pu1, pv1, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);
			push(px0, py1, pu0, pv1, 0.024f, 0.039f, 0.078f, TUT_PANEL_ALPHA);

			const unsigned panelCount = s_used - panelFirst;
			if (panelCount) {
				C3D_DrawArrays(GPU_TRIANGLES, panelFirst, panelCount);
				metricsCountDrawLayer(MET_LAYER_UI, panelCount,
				                      (unsigned)((px1 - px0) * (py1 - py0)));
			}
		}

		const unsigned tutFirst = s_used;
		unsigned       cells    = 0;   // glyph cells drawn, weighted by each line's scale

		if (tut) {
			// Shadow FIRST, text over it — painter's algorithm, see TUT_SHADOW_DX.
			s_used += (unsigned)textDraw(tut,
			                             TUT_TEXT_X + TUT_SHADOW_DX,
			                             TUT_TEXT_Y + TUT_SHADOW_DY,
			                             TUT_TEXT_SCALE, APSIS_TOP_H,
			                             0.024f, 0.039f, 0.078f, 0.70f,   // VOID, BRANDING.md
			                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			s_used += (unsigned)textDraw(tut, TUT_TEXT_X, TUT_TEXT_Y,
			                             TUT_TEXT_SCALE, APSIS_TOP_H,
			                             0.910f, 0.941f, 1.000f, 1.0f,    // STAR, BRANDING.md
			                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			cells += ((s_used - tutFirst) / 6)
			         * (unsigned)(TUT_TEXT_SCALE * TUT_TEXT_SCALE);
		}

		// 14.x. THE METRICS OVERLAY. Two lines in the tutorial's slot, top-left, when
		// config.txt's metrics switch is on — the readout of debug/metrics.c without
		// claiming the bottom-screen console for it. It draws whether or not the game
		// is paused so flipping METRICS in the pause menu shows its effect behind the
		// menu immediately.
		//
		// The figures are the latched window means (see metrics.h) rather than a
		// per-frame reading: a number that changes every frame cannot be read and its
		// own drawing would be part of what it reports. Both lines ride THIS span, so
		// they cost no extra font bind — one more reason to draw them here and not as
		// their own pass after the submit below.
		if (configMetrics()) {
			char met[2][32];

			snprintf(met[0], sizeof met[0],
			         "FPS %5.2f  FRAME %5.2fMS", (double)metricsFps(),
			         (double)metricsFrameMs());
			snprintf(met[1], sizeof met[1],
			         "WORK %5.2fMS", (double)metricsWorkMs());

			for (int i = 0; i < 2; i++) {
				const float my = TUT_TEXT_Y + MET_LINE_STEP * (float)i;
				// Shadow first, text over it — the tutorial pass above, verbatim,
				// including its colours: STAR on VOID (BRANDING.md).
				s_used += (unsigned)textDraw(met[i],
				                             TUT_TEXT_X + TUT_SHADOW_DX,
				                             my + TUT_SHADOW_DY,
				                             TUT_TEXT_SCALE, APSIS_TOP_H,
				                             0.024f, 0.039f, 0.078f, 0.70f,
				                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
				s_used += (unsigned)textDraw(met[i], TUT_TEXT_X, my,
				                             TUT_TEXT_SCALE, APSIS_TOP_H,
				                             0.910f, 0.941f, 1.000f, 1.0f,
				                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
				cells += ((s_used - tutFirst) / 6)
				         * (unsigned)(TUT_TEXT_SCALE * TUT_TEXT_SCALE);
			}
		}

		// TRAJECTORY MARKERS (P8). The labels for the rings the trajectory layer just
		// built, riding THIS font span so they cost no extra bind — text.h's one rule
		// about mixing textures. Suppressed with the tutorial line's own triggers
		// (pause menu, metrics overlay), which own this corner of the screen when up.
		//
		// trajdraw.c already decided visibility per marker; a label is drawn only when
		// its ring is on screen, because a caption floating where no ring explains it
		// reads as a bug rather than as information.
		if (!s_paused && !configMetrics()) {
			// P24, wave 7 — THE FLAG IS THE GATE, which is what the comment above and
			// gfx/trajdraw.h:76-79 both already said: "the `*_on` flags say whether the
			// ring survived the screen test, and a label is drawn only when its own flag
			// says so." This loop was gating on an EMPTY-STRING test instead, and the two
			// are not the same question. `soi_initial` is written at trajdraw.c:177 from
			// the target's initial, three lines BEFORE any culling happens, so it is
			// non-empty whenever there is a target at all — on screen or not. The SOI
			// caption was therefore drawn every frame it had a target, anchored to
			// `soi_px`, which for a culled marker is a projection nothing checked: a
			// letter parked against a screen edge with no ring under it, which is exactly
			// the "reads as a bug rather than as information" case the comment above
			// exists to prevent.
			//
			// The string test stays as well. It is not redundant — a marker can be on
			// screen and still have no text (trajdraw.c:190,196 write "" for an apsis
			// that does not exist on an open orbit), and drawing an empty string is
			// wasted work rather than a wrong picture. Both conditions have to hold.
			struct {
				const char *text;
				vec2        px;
				bool        on;
				float       cr, cg, cb;
			} const labels[3] = {
				{ s_mkScr.ap_label,  s_mkScr.ap_px,  s_mkScr.ap_on,
				  0.247f, 0.816f, 0.788f },                       // Orbit, BRANDING.md
				{ s_mkScr.pe_label,  s_mkScr.pe_px,  s_mkScr.pe_on,
				  0.247f, 0.816f, 0.788f },
				{ s_mkScr.soi_initial, s_mkScr.soi_px, s_mkScr.soi_on,
				  1.0f,   0.604f, 0.235f },                       // Burn, BRANDING.md
			};

			for (int i = 0; i < 3; i++) {
				if (!labels[i].on || !labels[i].text[0])
					continue;

				// text.h measures y DOWN from the top; the marker pixels are GPU-space
				// (+y UP from the bottom). One flip, then nudge right of the ring and
				// half a line down so the text centres on it.
				const float lx = labels[i].px.x + TRAJ_MARKER_RING_PX + 3.0f;
				const float ly = (float)APSIS_TOP_H - labels[i].px.y
				                 - 0.5f * (float)textHeight((float)TUT_TEXT_SCALE);

				s_used += (unsigned)textDraw(labels[i].text,
				                             lx + TUT_SHADOW_DX,
				                             ly + TUT_SHADOW_DY,
				                             TUT_TEXT_SCALE, APSIS_TOP_H,
				                             0.024f, 0.039f, 0.078f, 0.70f,
				                             &s_vbo[s_used],
				                             (int)(MAX_VERTS - s_used));
				s_used += (unsigned)textDraw(labels[i].text, lx, ly,
				                             TUT_TEXT_SCALE, APSIS_TOP_H,
				                             labels[i].cr, labels[i].cg,
				                             labels[i].cb, 1.0f,
				                             &s_vbo[s_used],
				                             (int)(MAX_VERTS - s_used));
			cells += ((s_used - tutFirst) / 6)
			         * (unsigned)(TUT_TEXT_SCALE * TUT_TEXT_SCALE);
			}
		}

		// 12.3. THE PAUSE MENU. Centred, shadowed the same way and for the same measured
		// reason: a near-white glyph on the daytime sky has almost no edge, and the menu can
		// be opened at any altitude, over any terrain, in daylight or in shadow.
		//
		// The selected row is STAR and the others are SHADE — the same pair scene/title.c
		// uses. There is no selection bar behind it here: the bar in title.c is drawn from
		// the ATLAS sheet, and one here would split this single font span into three draws
		// for a highlight the colour already carries.
		if (s_paused) {
			PauseLine line[PAUSE_LINES];
			int       nline = 0;

			// P24, wave 6 — `snd` LIVES OUT HERE, beside the array that stores a pointer to
			// it. It used to be declared inside the `if (s_pauseOpts)` block below, which
			// closes long before the draw loop at the bottom of this block reads
			// `line[i].s` — so the settings row was drawn through a pointer into a scope
			// that had already ended. Nothing crashed and nothing looked wrong, because the
			// compiler had no reason to reuse those forty bytes for anything else in
			// between; the next unrelated local added to this function is what would have
			// turned it into garbage glyphs on one row of the pause menu, and the change
			// that broke it would have looked completely innocent.
			char snd[40];

			line[nline].s     = "PAUSED";
			line[nline].y     = PAUSE_TITLE_Y;
			line[nline].scale = PAUSE_TITLE_SCALE;
			line[nline].r     = 0.247f;   // ORBIT, BRANDING.md
			line[nline].g     = 0.816f;
			line[nline].b     = 0.788f;
			nline++;

			for (int i = 0; i < PAUSE_COUNT; i++) {
				const bool on = (i == s_pauseSel);
				line[nline].s     = s_pauseRow[i];
				line[nline].y     = PAUSE_TOP_Y + PAUSE_STEP_Y * (float)i;
				line[nline].scale = PAUSE_SCALE;
				line[nline].r     = on ? 0.910f : 0.541f;   // STAR / SHADE, BRANDING.md
				line[nline].g     = on ? 0.941f : 0.573f;
				line[nline].b     = on ? 1.000f : 0.620f;
				nline++;
			}

			// 13.x. The settings row, under the menu while it is open. The volume as a
			// count out of ten — a bar would need the atlas sheet, and this span is one
			// font bind on purpose (see the note above).
			if (s_pauseOpts) {
				snprintf(snd, sizeof snd, "SOUND %d OF 10   LEFT/RIGHT",
				         (int)(configVolume() * 10.0f + 0.5f));
				line[nline].s     = snd;
				line[nline].y     = PAUSE_TOP_Y + PAUSE_STEP_Y * (float)PAUSE_COUNT;
				line[nline].scale = PAUSE_HINT_SCALE;
				line[nline].r     = 0.247f;   // ORBIT
				line[nline].g     = 0.816f;
				line[nline].b     = 0.788f;
				nline++;
			}

			// The confirmation says what the write RETURNED, not that it was attempted. A
			// save that failed on a full or absent SD card and a save that worked look
			// identical from the menu, and the failing one is the one worth seeing.
			line[nline].y     = PAUSE_HINT_Y;
			line[nline].scale = PAUSE_HINT_SCALE;
			if (s_savedFlash > 0) {
				line[nline].s = s_savedOk ? "SAVED" : "SAVE FAILED";
				line[nline].r = s_savedOk ? 0.247f : 1.000f;
				line[nline].g = s_savedOk ? 0.816f : 0.400f;
				line[nline].b = s_savedOk ? 0.788f : 0.400f;
			} else {
				line[nline].s = "UP/DOWN CHOOSE  A SELECT  B RESUME";
				line[nline].r = 0.541f;
				line[nline].g = 0.573f;
				line[nline].b = 0.620f;
			}
			nline++;

			for (int i = 0; i < nline; i++) {
				const float x = ((float)APSIS_TOP_W -
				                 textWidth(line[i].s, line[i].scale)) * 0.5f;
				const unsigned first = s_used;
				s_used += (unsigned)textDraw(line[i].s,
				                             x + TUT_SHADOW_DX, line[i].y + TUT_SHADOW_DY,
				                             line[i].scale, APSIS_TOP_H,
				                             0.024f, 0.039f, 0.078f, 0.80f,   // VOID
				                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
				s_used += (unsigned)textDraw(line[i].s, x, line[i].y,
				                             line[i].scale, APSIS_TOP_H,
				                             line[i].r, line[i].g, line[i].b, 1.0f,
				                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
				cells += ((s_used - first) / 6)
				         * (unsigned)(line[i].scale * line[i].scale);
			}
		}

		const unsigned n = s_used - tutFirst;
		if (n > 0) {
			textBind();
			C3D_DrawArrays(GPU_TRIANGLES, tutFirst, n);
			// Glyphs are 5x7 in a 6x8 cell; the honest fill is the cells, not a screen.
			metricsCountDrawLayer(MET_LAYER_PARTS, n, cells * (FONT_CELL_W * FONT_CELL_H));
		}
	}

	// -- the BOTTOM screen: the flight HUD (P20) ---------------------------------
	//
	// steve's brief: "I want the bottom screen to monitor the fuel, the electricity."
	// scene/flighthud.h holds the layout and the whole argument for why this replaced the
	// telemetry console; here there is only the plumbing, and it is the same two-pass shape
	// scene/title.c's bottom half uses — atlas quads, then a font bind and the glyphs.
	//
	// Guarded by screenBottom() as well as screenDrawOnBottom(), because a measurement build
	// launched straight into flight from a boot chord never went through the title and so
	// never had a bottom target created. Drawing to a NULL target is a crash, and "the
	// harness has no HUD" is the correct outcome for that path.
	if (screenBottom() && screenDrawOnBottom()) {
		C3D_Mtx bproj;
		Mtx_OrthoTilt(&bproj, 0.0f, (float)APSIS_BOT_W, 0.0f, (float)APSIS_BOT_H,
		              0.0f, 1.0f, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_locProjection, &bproj);

		atlasBind();
		const unsigned hudFirst = s_used;
		s_used += (unsigned)flightHudPanels(&s_hud, &s_vbo[s_used],
		                                    (int)(MAX_VERTS - s_used));
		const unsigned hudCount = s_used - hudFirst;
		if (hudCount > 0) {
			C3D_DrawArrays(GPU_TRIANGLES, hudFirst, hudCount);
			// The panel layer covers the screen once and then some; charging it the screen
			// is the honest floor, the same way the star field is charged.
			metricsCountDrawLayer(MET_LAYER_PARTS, hudCount,
			                      APSIS_BOT_W * APSIS_BOT_H);
		}

		unsigned hudCells = 0;
		const unsigned hudTextFirst = s_used;
		s_used += (unsigned)flightHudText(&s_hud, &s_vbo[s_used],
		                                  (int)(MAX_VERTS - s_used), &hudCells);
		const unsigned hudTextCount = s_used - hudTextFirst;
		if (hudTextCount > 0) {
			textBind();
			C3D_DrawArrays(GPU_TRIANGLES, hudTextFirst, hudTextCount);
			metricsCountDrawLayer(MET_LAYER_PARTS, hudTextCount,
			                      hudCells * (FONT_CELL_W * FONT_CELL_H));
		}
	}

#ifdef APSIS_WORLDSAVE_PROBE
	// 8.6. Save the world, read it back, put it back into the scene, and print the difference.
	//
	// THREE round trips, in the order the shipping code performs them, each one reported
	// separately so that a failure names which of the three broke rather than "the save is
	// wrong":
	//
	//   ser   THE FORMAT. A is captured off the live scene, written to text, parsed back into
	//         B, and A and B are compared with memcmp. Both are memset to zero by
	//         worldSaveClear before being filled, so every padding byte is zero in both and
	//         the memcmp means what it looks like it means. `ser_same` is 1 or it is broken.
	//
	//   sd    THE SD CARD. The same snapshot out through worldStoreSave and back in through
	//         worldStoreLoad, timed. 7.4c measured a craft file at about 50 ms and that number
	//         is the whole reason 8.6 saves off-frame rather than on a button - a figure
	//         inherited from a different file, of a different size, is an assumption, and this
	//         column is what turns it into a measurement.
	//
	//   apply THE SCENE. applyWorld rebuilds every body from B, and C is captured straight back
	//         out of the rebuilt scene. THIS ONE IS NOT BIT-EXACT AND MUST NOT BE ASSERTED AS
	//         SUCH: craftBodySetPrimary replants the physics frame and Box2D hands the transform
	//         back through floats, so the position returns within metres rather than within
	//         bits. The row carries the worst actual error in metres and m/s, and the discrete
	//         state - tallies, mission log, rails, landing, fuel slots - separately, because
	//         THAT half has no excuse to be approximate.
	//
	// Everything is malloc'd rather than static: three WorldSaves and a Craft are about 28 KB,
	// which is most of the main thread's 32 KB stack and is .bss this shipping build should not
	// carry for a probe.
	if (!s_wsProbeDone && ++s_wsProbeFrame >= WSP_FRAME) {
		s_wsProbeDone = true;
		mkdir("sdmc:/apsis", 0777);
		FILE *lg = fopen("sdmc:/apsis/worldsaveprobe.csv", "w");
		if (lg) {
			fprintf(lg, "what,value\n");

			WorldSave *A = malloc(sizeof *A);
			WorldSave *B = malloc(sizeof *B);
			WorldSave *C = malloc(sizeof *C);
			Craft     *K = malloc(sizeof *K);
			char      *X = malloc(WORLDSAVE_MAX_BYTES);

			if (!A || !B || !C || !K || !X) {
				fprintf(lg, "alloc,failed\n");
			} else {
				const double k = CPU_TICKS_PER_MSEC;
				WorldSaveError we;

				const u64 t0 = svcGetSystemTick();
				captureWorld(A);
				const u64 t1 = svcGetSystemTick();
				const int n  = worldSaveWrite(A, &s_ship, X, WORLDSAVE_MAX_BYTES);
				const u64 t2 = svcGetSystemTick();
				const bool parsed = (n > 0) &&
				                    worldSaveParse(B, K, &s_parts, X, (size_t)n, &we);
				const u64 t3 = svcGetSystemTick();

				fprintf(lg, "frame,%u\n", s_wsProbeFrame);
				fprintf(lg, "sim_time,%.3f\n", A->sim_time);
				fprintf(lg, "primary,%d\n", A->primary);
				fprintf(lg, "bodies,%d\n", A->body_count);
				fprintf(lg, "parts,%d\n", s_ship.count);
				fprintf(lg, "fuel0,%.3f\n",
				        (A->body_count > 0 && A->body[0].fuel_count > 0)
				            ? (double)A->body[0].fuel[0] : -1.0);
				fprintf(lg, "bytes,%d\n", n);
				fprintf(lg, "max_bytes,%d\n", (int)WORLDSAVE_MAX_BYTES);
				fprintf(lg, "capture_ms,%.3f\n", (double)(t1 - t0) / k);
				fprintf(lg, "write_ms,%.3f\n",   (double)(t2 - t1) / k);
				fprintf(lg, "parse_ms,%.3f\n",   (double)(t3 - t2) / k);
				fprintf(lg, "parsed,%d\n", parsed ? 1 : 0);
				if (!parsed)
					fprintf(lg, "parse_err,line %d %s\n", we.line, we.msg);
				fprintf(lg, "ser_same,%d\n",
				        parsed ? (memcmp(A, B, sizeof *A) == 0 ? 1 : 0) : -1);
				fprintf(lg, "ser_craft_parts,%d\n", parsed ? K->count : -1);

				// -- the SD card ------------------------------------------------------------
				const u64 t4 = svcGetSystemTick();
				const bool wrote = worldStoreSave(A, &s_ship);
				const u64 t5 = svcGetSystemTick();
				const bool readb = wrote && worldStoreLoad(B, K, &s_parts);
				const u64 t6 = svcGetSystemTick();
				fprintf(lg, "sd_save_ms,%.3f\n", (double)(t5 - t4) / k);
				fprintf(lg, "sd_load_ms,%.3f\n", (double)(t6 - t5) / k);
				fprintf(lg, "sd_wrote,%d\n", wrote ? 1 : 0);
				fprintf(lg, "sd_read,%d\n", readb ? 1 : 0);
				fprintf(lg, "sd_same,%d\n",
				        readb ? (memcmp(A, B, sizeof *A) == 0 ? 1 : 0) : -1);

				// -- the scene --------------------------------------------------------------
				// The craft the snapshot was taken with has to be in place before applyWorld,
				// exactly as worldInit puts it there: worldStoreLoad parsed it into K.
				if (readb) {
					s_ship = *K;
					const u64 t7 = svcGetSystemTick();
					const bool applied = applyWorld(B);
					const u64 t8 = svcGetSystemTick();
					fprintf(lg, "apply_ms,%.3f\n", (double)(t8 - t7) / k);
					fprintf(lg, "applied,%d\n", applied ? 1 : 0);

					if (applied) {
						captureWorld(C);

						// The discrete half. No tolerance is allowed here - a tally, a
						// mission flag or a rails switch that came back different is a bug
						// and not a rounding error.
						int disc = (C->primary == A->primary) &&
						           (C->active == A->active) &&
						           (C->body_count == A->body_count) &&
						           (C->body_seq == A->body_seq) &&
						           (C->warp_level == A->warp_level) &&
						           (C->sim_time == A->sim_time) &&
						           (memcmp(&C->mission, &A->mission, sizeof C->mission) == 0) &&
						           (memcmp(&C->node, &A->node, sizeof C->node) == 0) &&
						           (C->captures == A->captures) &&
						           (C->releases == A->releases) &&
						           (C->touchdowns == A->touchdowns) &&
						           (C->liftoffs == A->liftoffs) &&
						           (C->burnups == A->burnups) &&
						           (C->soi_enters == A->soi_enters) &&
						           (C->soi_exits == A->soi_exits) &&
						           (C->despawns == A->despawns) &&
						           (C->switches == A->switches) &&
						           (C->breaks_gone == A->breaks_gone);

						double dr = 0.0, dv = 0.0, drot = 0.0, dfuel = 0.0;
						for (int b = 0; b < A->body_count && b < C->body_count; b++) {
							const WorldSaveBody *a = &A->body[b];
							const WorldSaveBody *c = &C->body[b];
							disc = disc && (a->group == c->group) && (a->age == c->age) &&
							       (a->rails.on == c->rails.on) &&
							       (a->landed.landed == c->landed.landed) &&
							       (a->fuel_count == c->fuel_count);

							const double ex = fabs(a->com.x - c->com.x);
							const double ey = fabs(a->com.y - c->com.y);
							const double vx = fabs(a->vel.x - c->vel.x);
							const double vy = fabs(a->vel.y - c->vel.y);
							if (ex > dr) dr = ex;
							if (ey > dr) dr = ey;
							if (vx > dv) dv = vx;
							if (vy > dv) dv = vy;
							const double er = fabs((double)a->rot - (double)c->rot);
							if (er > drot) drot = er;
							for (int i = 0; i < a->fuel_count && i < c->fuel_count; i++) {
								const double ef = fabs((double)a->fuel[i] - (double)c->fuel[i]);
								if (ef > dfuel) dfuel = ef;
							}
						}

						fprintf(lg, "apply_discrete_same,%d\n", disc ? 1 : 0);
						fprintf(lg, "apply_max_dpos_m,%.6f\n", dr);
						fprintf(lg, "apply_max_dvel_ms,%.6f\n", dv);
						fprintf(lg, "apply_max_drot_rad,%.6f\n", drot);
						fprintf(lg, "apply_max_dfuel_kg,%.6f\n", dfuel);
						fprintf(lg, "apply_craft_parts,%d\n", s_ship.count);
						fprintf(lg, "apply_bodies,%d\n", s_bodyCount);
						fprintf(lg, "apply_altitude_m,%.1f\n",
						        (s_bodyCount > 0)
						            ? (double)craftBodyAltitude(&s_body[0]) : -1.0);
						fprintf(lg, "apply_mu,%.0f\n",
						        (s_bodyCount > 0) ? craftBodyMu(&s_body[0]) : -1.0);
					}
				}

				free(A); free(B); free(C); free(K); free(X);
			}
			fclose(lg);
		}
	}
#endif

#ifdef APSIS_MAP_PROBE
	// One row per frame. `craft_v` is the WHOLE craft layer — parts, plumes and proxies —
	// because that is the number C2 is claimed to collapse, and reporting only the parts
	// would let a proxy that costs more than the sprite it replaced hide inside the total.
	// `s_mapProbeDone` is not a tidiness flag, it is the fix for a bug this probe had on its
	// first run. The close at the bottom sets s_mapProbeLog back to NULL, so on the very next
	// frame this block reopened the file — with "w", which TRUNCATES — and reset the frame
	// counter to 0. The sweep then ran a second time with the zoom already clamped at the far
	// limit (then the flat MPP_FAR constant, which 8.2d replaced with a per-body one),
	// and what landed on the SD card was 1181 identical rows at mpp 12000 with the real ramp
	// erased underneath them. The give-away was a `ramp` column reading 2398 on the row
	// labelled frame 0: the counter that does not reset, on the row that had.
	if (!s_mapProbeLog && !s_mapProbeDone) {
		mkdir("sdmc:/apsis", 0777);
		s_mapProbeLog = fopen("sdmc:/apsis/mapprobe.csv", "w");
		if (s_mapProbeLog) {
			fprintf(s_mapProbeLog,
			        // 8.1 added the six `bod_*`/`ring_*` columns. `full,quad,dot,none`
			        // are the CRAFT LOD tallies and always have been; the map layer's own
			        // per-body verdicts were invisible in this file, which is exactly the
			        // thing 8.1 needed to be able to see go from one body to eight.
			        "frame,ramp,mpp,d_px,lod,craft_v,plume_v,map_v,traj_v,"
			        "full,quad,dot,none,map_dots,map_rings,"
			        // 9.1 added `bod_dot_culled`. Without it the dot clip could not be shown
			        // to fire: `bod_dot` is the tier tally and is incremented BEFORE
			        // mapDiscVisible runs, so comparing it against anything in this file was a
			        // check that could not go red.
			        "bod_full,bod_quad,bod_dot,bod_none,ring_drawn,ring_culled,ring_segs,"
			        "bod_dot_culled\n");
			s_mapProbeFrame = 0;
		}
	}
	if (s_mapProbeLog && s_mapProbeFrame >= 0 && s_mapProbeFrame <= MAP_PROBE_FRAMES) {
		const double d_px = mapProjectedPx(
			2.0 * (double)craftGroupRadius(&s_ship, s_body[s_active].group), s_cam.mpp);
		fprintf(s_mapProbeLog,
		        "%d,%d,%.6f,%.4f,%d,%u,%d,%u,%u,%d,%d,%d,%d,%d,%d,"
		        "%d,%d,%d,%d,%d,%d,%d,%d\n",
		        s_mapProbeFrame, s_mapProbeRamp, s_cam.mpp, d_px, (int)s_bodyLod[s_active],
		        partCount, s_plumeVerts, mapCount, trajCount,
		        s_lodCount[0], s_lodCount[1], s_lodCount[2], s_lodCount[3],
		        s_mapStats.bodies_dot, s_mapStats.rings_drawn,
		        s_mapStats.bodies_full, s_mapStats.bodies_quad, s_mapStats.bodies_dot,
		        s_mapStats.bodies_none, s_mapStats.rings_drawn, s_mapStats.rings_culled,
		        s_mapStats.ring_segs, s_mapStats.bodies_dot_culled);
		s_mapProbeFrame++;
		if (s_mapProbeFrame == MAP_PROBE_FRAMES + 1) {
			fflush(s_mapProbeLog);
			fclose(s_mapProbeLog);
			s_mapProbeLog  = NULL;
			s_mapProbeDone = true;
		}
	}
#endif

#ifdef APSIS_WARP_PROBE
	// One row per frame, and NEVER closed: unlike the 6.3 sweep this probe has no end — it
	// holds at the top rung for as long as the run lasts, so there is no "done" frame to
	// close on and therefore no chance of the reopen-and-truncate bug that sweep had. The
	// flush is per row instead, which costs nothing that matters at 60 rows a second and
	// means a run killed at the emulator still leaves every row it wrote.
	//
	// `rails` and `alt` are here so a row can be trusted: if the craft ever came off rails
	// the level would have been forced to 0 and the whole comparison would be 1x against 1x
	// without saying so. `simt` is the proof the clock is actually being warped — it must
	// climb 1666x faster on the top rung than on the bottom one, and that is the only
	// evidence that "no difference in frame time" means "the warp is free" rather than "the
	// warp is not happening".
	if (!s_warpProbeLog) {
		mkdir("sdmc:/apsis", 0777);
		s_warpProbeLog = fopen("sdmc:/apsis/warpprobe.csv", "w");
		if (s_warpProbeLog) {
			fprintf(s_warpProbeLog,
			        "frame,level,max,rate,simt,alt,rails,craft_v,traj_v,map_v\n");
			s_warpProbeFrame = 0;
		}
	}
	if (s_warpProbeLog && !s_warpProbeDone) {
		wvec2 rp;
		railsEval(&s_rails[s_active], s_simTime, &rp, NULL, NULL);
		fprintf(s_warpProbeLog, "%d,%d,%d,%.0f,%.3f,%.0f,%d,%u,%u,%u\n",
		        s_warpProbeFrame, s_warpLevel, s_warpMax, worldWarpRate(),
		        s_simTime, wvLen(rp) - PRIMARY_R, s_rails[s_active].on ? 1 : 0,
		        partCount, trajCount, mapCount);
		fflush(s_warpProbeLog);
		s_warpProbeFrame++;
	}
#endif

#ifdef APSIS_MISSION_PROBE
	// One row per frame, flushed per row and never closed — 6.4's shape, for 6.4's reason:
	// the run has no defined end, so there is no "done" frame to close on.
	//
	// `alt` and `rails` are the INPUT to the decision and `cap` is the event, so a score that
	// moved without a capture — or a capture that scored nothing, which is what the two red
	// checks look like — is visible as such rather than having to be inferred from a
	// screenshot. `flags` is the same four characters the HUD prints, so the log and the
	// picture can be checked against each other rather than each being believed on its own.
	if (!s_missionProbeLog) {
		mkdir("sdmc:/apsis", 0777);
		s_missionProbeLog = fopen("sdmc:/apsis/missionprobe.csv", "w");
		if (s_missionProbeLog) {
			fprintf(s_missionProbeLog,
			        "frame,simt,alt,rails,cap,primary,flags,score,ent,exi\n");
			s_missionProbeFrame = 0;
		}
	}
	if (s_missionProbeLog) {
		char mf[MISSION_FLAG_COUNT + 1];
		missionFlagString(&s_mission, s_primary, mf);
		const CraftBody *mb = activeBody();
		const bool onRails  = (s_active >= 0 && s_active < s_bodyCount && s_rails[s_active].on);
		fprintf(s_missionProbeLog, "%d,%.3f,%.0f,%d,%d,%s,%s,%d,%d,%d\n",
		        s_missionProbeFrame, s_simTime,
		        (mb && !onRails) ? (double)craftBodyAltitude(mb) : 0.0,
		        onRails ? 1 : 0, s_captures, worldPrimaryName(), mf,
		        missionScore(&s_mission), s_soiEnters, s_soiExits);
		fflush(s_missionProbeLog);
		s_missionProbeFrame++;
	}
#endif

#ifdef APSIS_HEAT_PROBE
	// One row per frame, flushed per row and never closed — 6.4's shape, for 6.4's reason:
	// the run has no defined end (it finishes when the craft hits the ground or comes apart,
	// and the harness is killed some seconds later), so there is no "done" frame to close on.
	//
	// The columns are the whole 8.4 claim, in order of what they prove:
	//   alt, spd, rho, drag  — the INPUT. heating.h's gain is `into_craft * drag * speed /
	//                          (mass * skin_c)`, so a temperature that rises without these
	//                          rising with it would be the model heating from nothing.
	//   tempK, peakK         — the OUTPUT, per frame. This is the curve.
	//   glow                 — heatingGlow's 0..1 ramp, i.e. what the drawing is scaled by.
	//   hv                   — heat vertices this frame: 6 when the glow was drawn, 0 when it
	//                          was culled. The cull made visible, exactly as `s_plumeVerts` is.
	//   burn, brk            — burn-ups and cumulative joint breaks, so a run that ended in a
	//                          break-up says which of the two killed the craft.
	//   nb                   — bodies alive, because a burn-up is supposed to SPLIT the craft
	//                          and this is the number that has to climb when it does.
	if (!s_heatProbeLog) {
		mkdir("sdmc:/apsis", 0777);
		s_heatProbeLog = fopen("sdmc:/apsis/heatprobe.csv", "w");
		if (s_heatProbeLog) {
			fprintf(s_heatProbeLog,
			        "frame,simt,alt,spd,rho,drag,tempK,peakK,glow,hv,burn,brk,nb\n");
			s_heatProbeFrame = 0;
		}
	}
	if (s_heatProbeLog) {
		const CraftBody *hb = activeBody();
		wvec2 hr, hv2;
		if (hb)
			craftBodyComState(hb, &hr, &hv2);
		else
			hr = hv2 = wv(0.0, 0.0);
		const float hg = (s_active >= 0 && s_active < s_bodyCount)
		                 ? heatingGlow(&s_heatPolicy, &s_heat[s_active]) : 0.0f;
		fprintf(s_heatProbeLog, "%d,%.3f,%.0f,%.1f,%.6f,%.0f,%.1f,%.1f,%.4f,%d,%d,%d,%d\n",
		        s_heatProbeFrame, s_simTime,
		        hb ? (wvLen(hr) - PRIMARY_R) : 0.0, hb ? wvLen(hv2) : 0.0,
		        hb ? (double)craftBodyRho(hb) : 0.0, hb ? (double)craftBodyDrag(hb) : 0.0,
		        (double)worldCraftHeatK(), (double)worldCraftHeatPeak(), (double)hg,
		        s_heatVerts, s_burnups, worldBreakTotal(), s_bodyCount);
		fflush(s_heatProbeLog);
		s_heatProbeFrame++;
	}
#endif

#ifdef APSIS_SOI_PROBE
	// One row per frame, flushed per row and never closed — the 6.4 probe's shape, and for
	// the same reason: this run has no defined end, so there is no "done" frame to close on
	// and therefore no way to reproduce the reopen-and-truncate bug the 6.3 sweep had.
	//
	// `prim`, `ent` and `ext` are the transition itself: `prim` steps from 3 (Earth) to 4
	// (the Moon) on exactly one row, `ent` steps 0 -> 1 on the same row, and every row after
	// it repeats the new values. `dpos`/`dvel` hold the last measured discontinuity and stay
	// at it, so the value survives however the run is killed. `alt` is measured against
	// whatever the primary now is, which is what makes it fall discontinuously on the
	// transition row — 17 Mm above Earth is 3 Mm above the Moon, and that jump is the
	// readout being correct rather than the craft moving.
	if (!s_soiProbeLog) {
		mkdir("sdmc:/apsis", 0777);
		s_soiProbeLog = fopen("sdmc:/apsis/soiprobe.csv", "w");
		if (s_soiProbeLog) {
			fprintf(s_soiProbeLog,
			        "frame,simt,level,rails,prim,ent,ext,alt,dpos,dvel,last,t_last,ref\n");
			s_soiProbeFrame = 0;
		}
	}
	if (s_soiProbeLog) {
		wvec2 rp;
		if (s_rails[s_active].on)
			railsEval(&s_rails[s_active], s_simTime, &rp, NULL, NULL);
		else
			craftBodyComState(&s_body[s_active], &rp, NULL);

		fprintf(s_soiProbeLog, "%d,%.3f,%d,%d,%d,%d,%d,%.1f,%.6f,%.6f,%d,%.3f,%d\n",
		        s_soiProbeFrame, s_simTime, s_warpLevel, s_rails[s_active].on ? 1 : 0,
		        s_primary, s_soiEnters, s_soiExits, wvLen(rp) - PRIMARY_R,
		        s_soiProbeDPos, s_soiProbeDVel, s_soiProbeLast, s_soiProbeT,
		        s_soiProbeRefused);
		fflush(s_soiProbeLog);
		s_soiProbeFrame++;
	}
#endif

#ifdef APSIS_NODE_PROBE
	// The row carries the answer AND the check side by side. `ap`/`pe` are what sim/node
	// predicted through orbitApoapsis; `exp_ap`/`exp_pe` are the closed form, computed here
	// from the injection constants alone — vis-viva for the energy, r*v for the angular
	// momentum, and e from the two of them. It shares no code with sim/node.c, which is the
	// only reason it is worth logging: two routes to the same number, and a disagreement
	// means one of them is wrong rather than both being the same mistake twice.
	//
	// The closed form is only valid because the injection is CIRCULAR and the burn is purely
	// prograde, which makes the burn point the new periapsis. `cur_ap`/`cur_pe` are logged so
	// that assumption is visible in the data instead of being taken on trust: if they ever
	// differ from each other, the expected columns on that row mean nothing.
	//
	// `!s_nodeProbeDone` in the OPEN guard, not just the write guard. Without it the frame
	// after the ladder finishes finds a NULL handle, reopens the file with "w", truncates
	// everything the run just measured and then writes nothing — which is exactly the bug
	// the 6.3 sweep had, and it reproduced here first time: a completed 960-frame run left a
	// zero-byte CSV. The failure is silent and looks identical to "the probe never ran".
	if (!s_nodeProbeLog && !s_nodeProbeDone) {
		mkdir("sdmc:/apsis", 0777);
		s_nodeProbeLog = fopen("sdmc:/apsis/nodeprobe.csv", "w");
		if (s_nodeProbeLog) {
			fprintf(s_nodeProbeLog,
			        "frame,rung,dv,eta,ok,ap,pe,exp_ap,exp_pe,cur_ap,cur_pe,"
			        "pts,emit,cull,traj_v\n");
			s_nodeProbeFrame = 0;
		}
	}
	if (s_nodeProbeLog && !s_nodeProbeDone) {
		int rung = s_nodeProbeFrame / NODE_PROBE_HOLD;
		if (rung >= NODE_PROBE_RUNGS) rung = NODE_PROBE_RUNGS - 1;

		const double r0  = PRIMARY_R + WARP_PROBE_ALT;
		const double v1  = WARP_PROBE_VFRAC * sqrt(WORLD_MU / r0) + s_nodeProbeDv[rung];
		const double eng = 0.5 * v1 * v1 - WORLD_MU / r0;
		const double h1  = r0 * v1;
		const double a1  = -WORLD_MU / (2.0 * eng);
		double e2 = 1.0 + 2.0 * eng * h1 * h1 / (WORLD_MU * WORLD_MU);
		const double e1 = (e2 > 0.0) ? sqrt(e2) : 0.0;

		fprintf(s_nodeProbeLog,
		        "%d,%d,%.0f,%.1f,%d,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%d,%d,%d,%u\n",
		        s_nodeProbeFrame, rung, s_nodeProbeDv[rung], worldNodeEta(),
		        (s_node.active && s_nodeOk) ? 1 : (s_node.active ? 0 : -1),
		        worldNodeApoapsis(), worldNodePeriapsis(),
		        (eng < 0.0) ? a1 * (1.0 + e1) : 0.0,
		        (eng < 0.0) ? a1 * (1.0 - e1) : 0.0,
		        s_curOrbitOk ? orbitApoapsis(&s_curOrbit)  : 0.0,
		        s_curOrbitOk ? orbitPeriapsis(&s_curOrbit) : 0.0,
		        s_nodePts, s_nodeEmit, s_nodeCull, trajCount);
		fflush(s_nodeProbeLog);
		s_nodeProbeFrame++;
		if (s_nodeProbeFrame >= NODE_PROBE_HOLD * NODE_PROBE_RUNGS) {
			fclose(s_nodeProbeLog);
			s_nodeProbeLog  = NULL;
			s_nodeProbeDone = true;
		}
	}
#endif
}

void worldExit(void)
{
	// 10.7. The first-flight marker, written ON THE WAY OUT and not on the frame the last
	// tutorial step clears.
	//
	// MEASURED, and this is why it moved: with the fopen/fputs/fclose inline in worldUpdate,
	// the completion frame cost 58.961 ms of work against a 13.0 ms budget (frames.csv frame
	// 1870 of the 10.3/10.7 run — the two frames either side of it were 1.560 ms). One SD
	// write is nearly four dropped frames, and it landed exactly as the player was watching
	// their first rocket climb. Out here the same write happens while the scene is already
	// being torn down and nothing is being drawn, so it costs the player nothing.
	//
	// THE TRADE: a console powered off mid-flight never reaches worldExit, so that player
	// gets the tutorial again next time. That is the right way round — repeating a five-step
	// prompt is a smaller harm than a visible stall, and 8.6's world save already takes the
	// same "on clean exit" position.
	if (tutorialDone(&s_tut) && !s_tutMarked) {
		mkdir("sdmc:/apsis", 0777);
		FILE *f = fopen(FLOWN_PATH, "w");
		if (f) {
			fputs("1\n", f);
			fclose(f);
		}
		// Set even if the write failed: a card that is full or absent should cost the player
		// a repeated tutorial next boot, never a retry loop or a crash on this one.
		s_tutMarked = true;
	}

#ifdef APSIS_C14_PROBE
	// 9.1. The C14 price tag, written once, on the way out — the totals are meaningless
	// until the run is over and writing them per frame would be the probe measuring itself.
	{
		mkdir("sdmc:/apsis", 0777);
		FILE *lg = fopen("sdmc:/apsis/c14.csv", "w");
		if (lg) {
			const double k  = CPU_TICKS_PER_MSEC;
			const double fr = (s_c14StepFrames > 0) ? (double)s_c14StepFrames : 1.0;

			fprintf(lg, "what,value\n");
			fprintf(lg, "step_frames,%llu\n", (unsigned long long)s_c14StepFrames);
			fprintf(lg, "max_bodies,%d\n", s_c14MaxBodies);
			fprintf(lg, "other_steps,%llu\n", (unsigned long long)s_c14OtherSteps);
			fprintf(lg, "other_steps_per_frame,%.4f\n", (double)s_c14OtherSteps / fr);
			fprintf(lg, "active_ms_total,%.4f\n", (double)s_c14ActiveTicks / k);
			fprintf(lg, "other_ms_total,%.4f\n", (double)s_c14OtherTicks / k);
			// The two numbers the ledger entry will actually quote: what an inactive body
			// costs the mean frame, and what it cost the worst one.
			fprintf(lg, "active_ms_per_frame,%.6f\n", (double)s_c14ActiveTicks / k / fr);
			fprintf(lg, "other_ms_per_frame,%.6f\n", (double)s_c14OtherTicks / k / fr);
			fprintf(lg, "other_ms_worst_frame,%.6f\n", (double)s_c14WorstOther / k);
			fclose(lg);
		}
	}
#endif

#if WORLD_PERSIST
	// 8.6. The world goes to the SD card HERE, and this is the only place it does.
	//
	// After the last frame has been presented, for the reason worldInit's load is before the
	// first one: 7.4c measured a save at about 50 ms (mkdir 24.4 + fopen 33.4 + fwrite 0.1 +
	// fclose 16.7, scene/craftstore.h). Three frames' worth. There is no frame here for it to
	// hitch, and there is no button in the flight scene left to bind it to - A, B, X, Y, L, R,
	// L+R, SELECT, the D-pad and the touch screen are all taken.
	//
	// THE COST OF THAT CHOICE, stated rather than hidden: a console powered off, or a crash,
	// without pressing START never reaches this line and loses the session.
	//
	// Before the teardown below, which is the point: captureWorld reads the live bodies.
	captureWorld(&s_save);
	worldStoreSave(&s_save, &s_ship);
#endif

	for (int b = 0; b < s_bodyCount; b++)
		craftBodyExit(&s_body[b]);
	s_bodyCount = 0;
	s_active    = 0;

	free(s_strip);
	s_strip = NULL;
	free(s_cache);
	s_cache = NULL;

	if (s_vbo) {
		linearFree(s_vbo);
		s_vbo = NULL;
	}
	textExit();
	atlasExit();
}

double   worldAltitudeM(void)      { return cameraRadius(&s_cam) - PRIMARY_R; }
double   worldMetresPerPixel(void) { return s_cam.mpp; }
int      worldTerrainVertices(void){ return s_info.vertices; }
int      worldTerrainLevel(void)   { return s_info.level; }
unsigned worldChunksGeneratedThisFrame(void) { return s_cache ? s_cache->gen_frame : 0u; }

// -- the craft, for the 4.3 debug overlay -------------------------------------------
// Reported rather than asserted: these are the numbers that say whether the body Box2D
// built is the rocket sim/craft.h described, and whether the C17 window is holding it up.
// A disagreement between the two masses means one of them is describing a different rocket.
// 5.2. Every one of these now reports the ACTIVE body, not "the craft" — there is no
// longer one of those. `s_ship` is still the whole design, so the two analytic figures
// below deliberately keep covering all parts including jettisoned ones; the Box2D-side
// figures next to them cover only the stage being flown. A mass readout that fell by four
// tonnes at separation while the analytic one did not is the pair working, not a bug.
int worldCraftParts(void) { return s_ship.count; }

float worldCraftAnalyticMass(void) { return craftWetMass(&s_ship); }

float worldCraftBodyMass(void)
{
	const CraftBody *b = activeBody();
	if (!b) return 0.0f;
	float m = 0.0f;
	craftBodyMass(b, &m, NULL, NULL, NULL);
	return m;
}

float worldCraftAnalyticCoMY(void) { return craftCentreOfMass(&s_ship).y; }

float worldCraftBodyCoMY(void)
{
	const CraftBody *b = activeBody();
	if (!b) return 0.0f;
	float y = 0.0f;
	craftBodyMass(b, NULL, NULL, &y, NULL);
	return y;
}

float worldCraftInertia(void)
{
	const CraftBody *b = activeBody();
	if (!b) return 0.0f;
	float i = 0.0f;
	craftBodyMass(b, NULL, NULL, NULL, &i);
	return i;
}

float worldCraftClearance(void)
{
	const CraftBody *b = activeBody();
	return b ? craftBodyGroundClearance(b) : 0.0f;
}

bool worldCraftAwake(void)
{
	const CraftBody *b = activeBody();
	return b ? craftBodyAwake(b) : false;
}

// Points the solver ACTUALLY has, not points the window last computed: 4.4 removes the
// chain from the world above CRAFTBODY_GROUND_SUSPEND_Y, and a readout that kept showing 48
// while there was no ground body would be the one place that hid it.
int worldCraftGroundPoints(void)
{
	const CraftBody *b = activeBody();
	return (b && b->ground) ? b->win.count : 0;
}

int worldCraftGroundRebuilds(void)
{
	const CraftBody *b = activeBody();
	return b ? b->rebuilds : 0;
}

// 7.4b. See scene/world.h — the pair that says the save loaded and that its staging links
// came with it.
bool worldShipFromSave(void) { return s_shipFromSave; }
int  worldStagePresses(void) { return s_stagePresses; }

// 5.2. How many bodies exist, and which welded group the active one is. Together they are
// the staging readout: `bodies 2  grp 1` after one separation says a stage really did leave
// and that the camera stayed with the part that is still burning.
int worldBodyCount(void) { return s_bodyCount; }

// 6.6. Which slot is flown, and how many times that has changed. The index is 0-based here
// and shown 1-based on the HUD, because the readout is `2/3` — a position in a list the
// player is stepping through, not an array subscript.
int worldActiveIndex(void) { return s_active; }

// 5.3. Every join this craft has shed, over every body it has been cut into. Summed rather
// than read off the active body because a booster that shakes itself apart after separation
// is exactly the case a per-body counter on the flown stage would hide.
//
// 5.4 added `s_breaksGone`, and it is not bookkeeping for its own sake: a sum over LIVE bodies
// alone goes DOWN when one of them is despawned, so the moment C16 deleted a piece of wreckage
// the readout would un-count the break that created it. A counter that can fall is worse than
// no counter, because the number it shows is right up until the frame it is not.
int worldBreakTotal(void)
{
	int n = s_breaksGone;
	for (int b = 0; b < s_bodyCount; b++)
		n += craftBodyBreakTotal(&s_body[b]);
	return n;
}

// 5.4. How many bodies C16 has deleted since the scene loaded — evictions and expiries
// together. On the readout beside `bodies` because the two only make sense as a pair: `bodies`
// stops climbing once the budget is reached, and without this there is nothing to say whether
// that is the cap doing its job or staging having quietly stopped working.
int worldDespawns(void) { return s_despawns; }

int worldCraftGroup(void)
{
	const CraftBody *b = activeBody();
	return b ? b->group : -1;
}

// 4.4. Everything the flight readout needs. All of it is what HAPPENED on the last step —
// thrust is zero on dry tanks at full throttle, because that is what the rocket did.
float worldCraftThrottle(void)  { const CraftBody *b = activeBody(); return b ? craftBodyThrottle(b)      : 0.0f; }
float worldCraftFuel(void)      { const CraftBody *b = activeBody(); return b ? craftBodyFuelFraction(b)  : 0.0f; }
float worldCraftThrust(void)    { const CraftBody *b = activeBody(); return b ? craftBodyThrust(b)        : 0.0f; }
float worldCraftDensity(void)   { const CraftBody *b = activeBody(); return b ? craftBodyDensity(b)       : 0.0f; }
float worldCraftMassNow(void)   { const CraftBody *b = activeBody(); return b ? craftBodyMassNow(b)       : 0.0f; }
// 6.1. Altitude and vertical speed come from whichever of the two simulations is running.
//
// Reading Box2D unconditionally would freeze both readouts the moment the craft went on
// rails — the body is not being stepped, so its transform and its velocity are exactly the
// ones it had when it left, and the HUD would show a rocket hanging motionless at 50 km
// while the conic carried it round the planet. It also happens to be the instrument 6.1's
// verify needs: these two numbers running continuously across the boundary IS "no visible
// position or velocity discontinuity".
float worldCraftAltitude(void)
{
	const CraftBody *b = activeBody();
	if (!b)
		return 0.0f;
	if (!s_rails[s_active].on)
		return craftBodyAltitude(b);

	wvec2 r;
	railsEval(&s_rails[s_active], s_simTime, &r, NULL, NULL);
	return (float)(wvLen(r) - PRIMARY_R);
}

float worldCraftVSpeed(void)
{
	const CraftBody *b = activeBody();
	if (!b)
		return 0.0f;
	if (!s_rails[s_active].on)
		return craftBodyVerticalSpeed(b);

	// The RADIAL component — the rate the radius is changing. Box2D's answer is the physics
	// frame's +y velocity, which is the same thing to within the 0.18 degrees the re-anchor
	// threshold allows (see craftBodyVerticalSpeed), so the two agree across the seam.
	wvec2 r, v;
	railsEval(&s_rails[s_active], s_simTime, &r, &v, NULL);
	return (float)wvDot(wvNorm(r), v);
}

// 6.1. Is the flown craft on rails, and how many times has anything crossed the boundary?
//
// The counters are on the HUD because a scene where the transition fires once is right and
// one where it fires every few frames is the chatter the hysteresis exists to prevent —
// and those two are indistinguishable from the rocket, which coasts identically either way.
bool worldCraftOnRails(void) { return s_bodyCount > 0 && s_rails[s_active].on; }
int  worldRailsCaptures(void) { return s_captures; }
int  worldRailsReleases(void) { return s_releases; }

// 6.1. Seconds of simulated flight. 6.4 multiplies the rate this advances at; it is still
// the integral of the frames that have been simulated, just not of the seconds they took.
double worldSimTime(void) { return s_simTime; }

// 6.4. The level, the ceiling and the multiplier. All three on the HUD, because level alone
// cannot tell a player who pressed SELECT and saw nothing happen whether the button is dead
// or the ceiling is where they already are.
int    worldWarpLevel(void) { return s_warpLevel; }
int    worldWarpMax(void)   { return s_warpMax; }
double worldWarpRate(void)  { return warpRate(s_warpLevel); }

int worldTrajPoints(void)   { return s_trajPts; }
int worldTrajEmitted(void)  { return s_trajEmit; }
int worldTrajCulled(void)   { return s_trajCull; }

// 6.5. The manoeuvre node, for the readout. `worldNodeOk` is deliberately separate from
// `worldNodeActive`: a node can exist and still have no drawable conic (a burn big enough to
// cancel the orbit), and a readout that could not tell those two apart would report "no node"
// for a node the player had just placed.
bool   worldNodeActive(void) { return s_node.active; }
bool   worldNodeOk(void)     { return s_nodeOk; }
double worldNodeDeltaV(void) { return nodeDeltaV(&s_node); }
double worldNodeDvPro(void)  { return s_node.dv_pro; }
double worldNodeDvNorm(void) { return s_node.dv_norm; }
double worldNodeEta(void)    { return nodeTimeUntil(&s_node, s_simTime); }
int    worldNodeEmitted(void){ return s_nodeEmit; }

// The planned orbit's shape, for the readout and for the probe. Zero when there is no
// planned orbit, which is distinguishable from a real value by worldNodeOk.
double worldNodeApoapsis(void)  { return s_nodeOk ? orbitApoapsis(&s_nodeOrbit)  : 0.0; }
// 8.5. The two things the HUD has room for. The MissionLog itself is deliberately NOT
// exposed: main.c would then need sim/mission.h, and the only caller that will legitimately
// want the whole struct is 8.6's save, which lives on this side of the wall anyway.
int worldMissionScore(void) { return missionScore(&s_mission); }
int worldMissionMax(void)   { return BODIES_COUNT * MISSION_FLAG_COUNT; }

void worldMissionFlags(char *out, int cap)
{
	if (!out || cap <= 0)
		return;
	char s[MISSION_FLAG_COUNT + 1];
	missionFlagString(&s_mission, s_primary, s);
	int i = 0;
	for (; i < MISSION_FLAG_COUNT && i < cap - 1; i++)
		out[i] = s[i];
	out[i] = '\0';
}

double worldNodePeriapsis(void) { return s_nodeOk ? orbitPeriapsis(&s_nodeOrbit) : 0.0; }

int worldCraftLodCount(int tier)
{
	return (tier >= 0 && tier < 4) ? s_lodCount[tier] : 0;
}

int worldMapBodyDots(void)   { return s_mapStats.bodies_dot; }
int worldMapRingsDrawn(void) { return s_mapStats.rings_drawn; }

// 8.2. The name comes off the System rather than the BodyDef table, because the System is
// what `s_primary` actually indexes — the two agree by construction (bodiesBuild copies the
// name across) and reading the one that is indexed cannot go stale.
const char *worldPrimaryName(void)
{
	return (s_primary >= 0 && s_primary < s_system.count)
	       ? s_system.bodies[s_primary].name : "?";
}

int worldSoiEnters(void) { return s_soiEnters; }
int worldSoiExits(void)  { return s_soiExits; }

// 8.3. The flown craft only — the counters below are world-wide, this one is not. A HUD that
// said "landed" because a piece of debris three kilometres away had settled would be worse
// than no readout at all.
bool worldCraftLanded(void)
{
	return s_active >= 0 && s_active < s_bodyCount && s_landed[s_active].landed;
}

int worldTouchdowns(void) { return s_touchdowns; }
int worldLiftoffs(void)   { return s_liftoffs; }

#ifdef APSIS_RAILS_PROBE
// 6.1 PROBE. The last transition, measured at the seam. See the note by s_probePolicy.
float worldRailsProbeDPos(void)  { return s_probeDPos; }
float worldRailsProbeDVel(void)  { return s_probeDVel; }
float worldRailsProbeAlt(void)   { return s_probeAlt; }
int   worldRailsProbeDir(void)   { return s_probeDir; }
int   worldRailsProbeRefused(void) { return s_probeRefused; }
#endif
int   worldCraftReanchors(void) { const CraftBody *b = activeBody(); return b ? craftBodyReanchors(b)     : 0; }

// 4.5.
float worldCraftDrag(void)      { const CraftBody *b = activeBody(); return b ? craftBodyDrag(b) : 0.0f; }
float worldCraftGee(void)       { const CraftBody *b = activeBody(); return b ? craftBodyGee(b)  : 0.0f; }
float worldCraftRho(void)       { const CraftBody *b = activeBody(); return b ? craftBodyRho(b)  : 0.0f; }

// 5.5. Attitude, and deliberately BOTH halves of it — what was asked for and what the craft
// could actually do about it. `steer` is the command, `gimbal` the deflection the engines
// were really given (zero on a fixed engine however hard the pad is held), and `rcs open of
// blocks` the nozzles that fired against the blocks the group owns. A rocket that will not
// turn reads its reason straight off the line: no gimbal and no open nozzles is a craft with
// nothing to steer with, and `0 of 1` with RCS on is a demand its layout cannot help with.
//
// Degrees, not radians, on the screen only — data/parts.txt quotes the range in degrees and
// nobody reads 0.0873 as five. The conversion happens here and nowhere else.
float worldCraftSteer(void)     { const CraftBody *b = activeBody(); return b ? craftBodySteer(b)     : 0.0f; }
int   worldCraftRcsOpen(void)   { const CraftBody *b = activeBody(); return b ? craftBodyRcsOpen(b)   : 0; }
int   worldCraftRcsBlocks(void) { const CraftBody *b = activeBody(); return b ? craftBodyRcsBlocks(b) : 0; }
bool  worldCraftRcsOn(void)     { const CraftBody *b = activeBody(); return b ? craftBodyRcsOn(b)     : false; }

float worldCraftGimbalDeg(void)
{
	const CraftBody *b = activeBody();
	return b ? craftBodyGimbal(b) * 180.0f / 3.14159265358979323846f : 0.0f;
}

// Degrees per second, positive counter-clockwise. The number the player is trying to null.
float worldCraftSpinDeg(void)
{
	const CraftBody *b = activeBody();
	return b ? craftBodyAngularRate(b) * 180.0f / 3.14159265358979323846f : 0.0f;
}

// 4.6. Six per engine that survived BOTH culls, against the number of engines the craft
// actually has. The pair is the instrument: `0 of 1` at idle and `6 of 1` at throttle is
// C12's threshold cull working, and `0 of 1` with the throttle up is the off-screen one.
int worldPlumeVerts(void)   { return s_plumeVerts; }
int worldPlumeSources(void) { return s_plumeCount; }

// 8.4. The heat, in kelvin ABOVE AMBIENT (sim/heating.h) — so a craft on the pad reads 0 and
// there is no ambient table to explain on the HUD. `worldCraftHeatPeak` never decays, which is
// what makes it the number worth reporting after an entry: the live temperature has already
// started falling by the time the player looks.
float worldCraftHeatK(void)
{
	return (s_active >= 0 && s_active < s_bodyCount) ? s_heat[s_active].temp : 0.0f;
}

float worldCraftHeatPeak(void)
{
	return (s_active >= 0 && s_active < s_bodyCount) ? s_heat[s_active].peak : 0.0f;
}

bool worldCraftGlowing(void)
{
	return (s_active >= 0 && s_active < s_bodyCount) && s_heat[s_active].glowing;
}

int worldBurnups(void)   { return s_burnups; }
int worldHeatVerts(void) { return s_heatVerts; }

// Thrust-to-weight against the gravity the solver is ACTUALLY working against at the
// craft's current radius, not against a fixed surface figure. They agree on the pad and
// diverge with altitude, which is the correct behaviour and the reason this reads `gee`
// rather than CRAFTBODY_G. Falls back to the surface value before the first substep has
// run, when `gee` is still zero and dividing by it would give an infinity.
float worldCraftTWR(void)
{
	const float m = worldCraftMassNow();
	const float g = worldCraftGee() > 0.0f ? worldCraftGee() : CRAFTBODY_G;
	return (m > 0.0f) ? worldCraftThrust() / (m * g) : 0.0f;
}

// Read from the camera's own position rather than from s_light, so it is meaningful on
// the very first frame — before worldDraw has ever run and filled the strip.
float worldSunLight(void)
{
	return dayNightLightAtPoint(&s_day, s_cam.pos.x, s_cam.pos.y);
}
