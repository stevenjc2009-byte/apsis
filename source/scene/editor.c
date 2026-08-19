#include "scene/editor.h"

#include <3ds.h>
#include <citro3d.h>

#include "audio/audio.h"
#include "debug/metrics.h"
#include "gfx/atlas.h"
#include "gfx/screen.h"
#include "gfx/text.h"
#include "gfx/uidraw.h"
#include "gfx/vertex.h"
#include "parts_txt.h"
#include "scene/craftstore.h"
#include "gfx/partdraw.h"
#include "sim/camera.h"
#include "sim/craft.h"
#include "sim/placement.h"
#include "sim/part.h"
#include "sim/stagelist.h"
#include "sim/uilayout.h"
#include "sim/vec2.h"
#include "sprite_shbin.h"

// ---------------------------------------------------------------------------
// Layout constants.
//
// The palette is a DRAWER along the top of the bottom screen: a 24 px header strip, then
// one row of cells. 66 px cells with an 8 px gap give four columns on a 320 px screen —
// uiPaletteCols derives that, it is not typed here, and tests/test_uilayout.c asserts the
// derivation.
//
// IT USED TO BE THE WHOLE SCREEN, AND THAT IS THE BUG 7.2 FOUND.
//
// 7.1 had the palette filling everything below the header, three columns wide, because 7.1
// had nothing else to put on the bottom screen. 7.2 does: the bottom screen is also the
// only surface the stylus can touch, so it is also the surface a part is positioned on.
// With the palette covering it, uiPaletteHit — which is tested first, and has to be, or a
// tap on a cell would drop a part instead of choosing one — swallowed every tap that landed
// on a cell. The measured symptom, from scratchpad/shots72g/t028_none.png: a tap at
// (160,93) meant for the top of the stack selected palette cell 1 instead and placed
// nothing, and the same run's tap at (160,120) only worked because it landed on the empty
// fourth column of row 1, where there is no cell to hit.
//
// One row across the top leaves touch y 106..239 as build surface, which is 134 px of the
// canvas, and puts the palette where a hand holding the console is not resting.
//
// Four columns rather than three costs cell size: 66 px is about 7.6 mm on a 3.0-inch
// resistive panel, down from 72 px / 8.3 mm. It buys the whole part set being visible
// without scrolling, which matters more here because nothing drives the scroll offset until
// PLAN.md 7.5 ("palette virtual scrolling") — a fifth part in a three-column single row
// would be unreachable. H22 in HARDWARE-TESTS.md is whether 66 px is still a comfortable
// stylus target on the real panel.
// ---------------------------------------------------------------------------

#define PAL_HEADER_H  24.0f
#define PAL_CELL      66.0f
#define PAL_GAP        8.0f
#define PAL_BORDER     2.0f
#define PAL_ICON_PAD   8.0f

// The drawer's total height: the header, plus one row of cells with a gap above and below.
#define PAL_PANEL_H   (PAL_CELL + PAL_GAP * 2.0f)
#define PAL_DRAWER_H  (PAL_HEADER_H + PAL_PANEL_H)

// The canvas. 12 pixels per metre puts a 33 m x 20 m build area on the top screen, which
// holds the two-stage stack the flight scene already flies with room around it.
#define CANVAS_PPM      12.0f
#define CANVAS_GRID_M    2.0f
#define CANVAS_LINE      1.0f    // grid line thickness, pixels
#define CANVAS_AXIS      2.0f    // the two through-origin lines are drawn heavier
#define CANVAS_GROUND_Y 24.0f    // the regolith band's top edge, pixels from the bottom

// THE BUILD DATUM — craft-space (0,0) — and why it is NOT the ground line.
//
// It was, for the first 7.2 device run, and that run is what found the problem: the root
// part goes to craft (0,0) by definition (sim/craft.h), so with the datum on the ground a
// 4 m tank was drawn half buried in the regolith, and — the part that actually mattered —
// EVERY point below the datum mapped to a touch y past 239. An engine belongs at about
// -2.75 m under a tank root, which came out at touch y 249. The one join every rocket has
// was physically untouchable.
//
// The number is chosen to keep 48 px (4 m) of REACHABLE canvas below the datum — an engine
// and a decoupler — and to give everything left over to the part of the rocket that grows,
// which is upwards. It was 72 while the whole bottom screen was touchable. The palette
// drawer now takes touch y 0..PAL_DRAWER_H, so the reachable band is touch y
// PAL_DRAWER_H..239, i.e. canvas pixels 0..(240 - PAL_DRAWER_H) counting from the bottom;
// putting the datum 48 px above the bottom of that band is what the original 72 was doing
// for the taller band, restated for the shorter one. Screenshot of the symptom the datum
// exists for at all: scratchpad/shots72a/t018_none.png.
//
// At 48 the reachable build range is -4.0 m to +7.2 m about the root. A stack taller than
// that needs the canvas to pan, which PLAN.md does not ask for in 7.2 and which is not
// added here.
#define CANVAS_ORIGIN_Y 48.0f

// ---------------------------------------------------------------------------
// 7.3 — the staging panel
//
// It lives in the TOP screen's LEFT GUTTER, canvas x 0..CANVAS_INSET_X, and that is not an
// aesthetic choice: touch x 0..319 maps to canvas x 40..359 (see CANVAS_INSET_X), so those
// forty pixels are the one strip of the canvas the stylus provably cannot reach. Putting the
// panel there costs no build surface at all, and a panel that cannot be touched is a panel
// that cannot swallow a placement tap — which is exactly the bug 7.2 found when the palette
// covered the bottom screen.
//
// Rows are drawn BOTTOM-UP: row 0 — the first to fire — sits at the bottom, under the rows
// that follow it, the same way the stage it separates sits at the bottom of the rocket. A
// list that ran the other way would have the panel and the craft disagreeing about which end
// is the business end.
//
// Selection and the link toggle are on the D-PAD and A. Those are the keys the editor still
// has: X is rotate, Y is mirror and B is cancel (7.2), and the stylus cannot reach the panel
// by construction, which is the price of the gutter.
// ---------------------------------------------------------------------------

#define STAGE_PANEL_X   2.0f
#define STAGE_PANEL_W  36.0f     // 2..38, inside the 40 px gutter with a margin either side
#define STAGE_ROW_H    24.0f
#define STAGE_ROW_GAP   4.0f     // the gap a link bar bridges
#define STAGE_PANEL_Y  28.0f     // bottom of row 0, just clear of the ground band

// (240 - 28 - 4) / 28 = 7.43, so seven rows fit above the ground band. A craft with more
// separations than that keeps every one of them — stageListBuild does not drop rows — it
// just cannot show them all, which is stated here rather than silently true.
#define STAGE_ROWS_MAX 7

// Header 6 + panel 6 + 4 cells x (6 background + 24 outline + 6 icon) = 156 for the
// palette; the canvas grid is 17 verticals + 10 horizontals + a ground line at 6 each.
// 7.2 adds the placed parts (6 each), a selection outline (24) and a ghost (6), so the
// worst frame is 180 + 156 + 96 parts x 6 + 30 = 942. 7.3's staging panel adds at most
// STAGE_ROWS_MAX rows x (6 background + 6 icon + 6 count bar + 6 link bar) plus one
// 24-vertex outline on the selected row = 7 x 24 + 24 = 192, for 1134. 2048 is still the
// next power of two over that and is 40 KB of linear memory.
//
// 7.6 RE-COUNTED IT, because the stress test raised CRAFT_PART_MAX from 96 to 160 and this
// buffer is sized off the part count. The same sum at the new cap: 180 grid + 156 palette +
// 160 x 6 parts + 30 selection and ghost + 192 staging + 6 for 7.4's toast bar = **1,524**.
// 2048 still clears it, with 524 vertices of headroom, so the raise did not need a bigger
// buffer — which is the only reason it is a comment here and not a change. Note the palette
// and the parts share this one buffer even though they end up on different screens: the
// bottom-screen run is appended after the top-screen run within a single frame, so it is the
// TOTAL that has to fit, not the larger of the two.
//
// 12.3 adds one more term below, kept SEPARATE from the 2048 above rather than folded in —
// see the comment on CONFIRM_MAX_VERTS for why.
#define MAX_VERTS_ATLAS 2048

// 12.3 — THE OVERWRITE CONFIRMATION PROMPT.
//
// A SEPARATE budget term, not added to the sum MAX_VERTS_ATLAS already covers, because it is
// drawn from a DIFFERENT texture: the part atlas everything above this point comes from
// (gfx/atlas.h) versus the 10.5 bitmap font (gfx/text.h) world.c's tutorial line and pause
// menu already use for the same reason. A different texture means a different bind and a
// different C3D_DrawArrays call — see drawConfirmPrompt and the extra draw call in
// editorDraw — so it is also, honestly, a different span of the buffer, and giving it its
// own name here is what lets a reader work out why editorDraw ends with a second draw call
// instead of having to find drawConfirmPrompt first.
//
// Two lines — the question and the L/B hint — each drawn TWICE, a 1px shadow pass and then
// the text over it, the same painter's-algorithm reason as world.c's TUT_SHADOW_DX: there is
// no depth buffer, so the shadow has to be submitted first or it would sit on top. 28 glyphs
// is comfortably over both lines' actual length (23 and 21) with room to spare, matching
// world.c's TUT_TEXT_MAX / PAUSE_TEXT_MAX.
#define CONFIRM_TEXT_MAX   28
#define CONFIRM_MAX_VERTS  (CONFIRM_TEXT_MAX * 6 * 2 * 2)

// Centred on the TOP screen (APSIS_TOP_H is 240) because that is where the craft being
// asked about lives — the palette drawer is on the bottom screen and has nothing to do with
// the question. The question is drawn at scale 2 and the hint at scale 1, the same weighting
// world.c's pause menu gives its title/rows versus its own hint line, so the eye finds the
// question first. Block height at those scales is 16 + an 8 px gap + 8 = 32 px; centred on
// 240 puts the top of it at (240 - 32) / 2 = 104, and the hint follows 24 px below that.
#define CONFIRM_Q_SCALE     2
#define CONFIRM_HINT_SCALE  1
#define CONFIRM_Q_Y         104.0f
#define CONFIRM_HINT_Y      128.0f

// A ONE-PIXEL DARK SHADOW, down and right — same offset and same reason as world.c's
// TUT_SHADOW_DX: the glyph cell is 6x8 and two pixels closes the gaps inside letters like E
// and R at this size, turning a legibility fix into a legibility problem.
#define CONFIRM_SHADOW_DX   1.0f
#define CONFIRM_SHADOW_DY   1.0f

#define MAX_VERTS (MAX_VERTS_ATLAS + CONFIRM_MAX_VERTS)

// ---------------------------------------------------------------------------
// 7.2 — the stylus, and the one thing about it that had to be decided
//
// PLAN.md fixes the layout: "Bottom-screen part palette and top-screen build canvas". The
// 3DS touch screen IS the bottom screen, so the surface the player can touch is not the
// surface the rocket is drawn on, and a drag has to be mapped from one to the other.
//
// While a drag is in progress the bottom screen doubles as the positioning surface: the
// stylus position maps 1:1 in PIXELS onto the canvas, inset by (400-320)/2 = 40 px so the
// mapping is centred and undistorted. One touch pixel is one canvas pixel; nothing is
// scaled, so a drag never feels faster in one axis than the other, and the 40 px strips at
// the canvas edges are simply out of reach — they are grid, not build area.
//
// This is a UX decision that PLAN.md does not make, and it is flagged for steve rather
// than buried: the alternative is putting the canvas on the bottom screen and the palette
// on the top, which is what a phone build of SFS effectively does, but that contradicts
// the plan's own sentence.
// ---------------------------------------------------------------------------

#define CANVAS_INSET_X ((float)(APSIS_TOP_W - APSIS_BOT_W) * 0.5f)   // 40 px

// How near a node pair has to be, in METRES, before a drop snaps to it. 0.6 m is 7 px at
// CANVAS_PPM, a little under half a palette cell's icon — close enough that a snap is
// clearly the join the player was aiming at, far enough that a resistive panel's jitter
// does not lose it.
#define SNAP_RADIUS_M 0.6f

// One press of X turns the part 15 degrees. Twenty-four presses is a full turn, and the
// three angles that matter — 90, 180, 270 — are all reachable exactly.
#define ROT_STEP_RAD 0.261799388f

static DVLB_s         *s_dvlb;
static shaderProgram_s s_program;
static int             s_locProjection;

static Vertex  *s_vbo;
static unsigned s_used;

static PartTable s_parts;

// Resolved ONCE at init, exactly as world.c does it: atlasSpriteIndex is a strcmp over
// the manifest and has no business in a frame.
static int s_paletteSprite[PART_TABLE_MAX];

static UiPaletteLayout s_pal;
static float           s_scroll;

static int s_canvasVerts;
static int s_paletteVerts;


// ---- 7.2 editing state -----------------------------------------------------------------

static Craft s_craft;

// Sprite per PART TABLE entry, resolved once at init and reused for both the palette icon
// and the part as drawn on the canvas. The palette array above is indexed the same way, so
// this is that array — named once, used twice.
#define slotSprite(slot) s_paletteSprite[s_craft.part[(slot)].part]

// What the stylus is currently doing. Exactly one of these is true while the pen is down:
// dragging a NEW part out of the palette (drag_part >= 0), or dragging a part that is
// already on the craft (drag_slot >= 0).
static bool  s_penDown;
static int   s_dragPart = -1;    // palette index of the part being placed
static int   s_dragSlot = -1;    // slot being moved
static vec2  s_ghost;            // the dragged part's centre, CRAFT space
static float s_ghostRot;         // radians

// The join the current ghost would snap to, and whether there is one. Recomputed every
// frame the pen is down, because the answer changes as the stylus moves and because
// editorFindSnap over four parts and a handful of nodes is a few hundred float operations
// — cheaper than caching it and being wrong for a frame.
static EditorSnap s_snap;
static bool       s_haveSnap;

// The part the player last picked in the palette, kept after the drag ends so a second
// drag from empty space still knows what to place. -1 for none.
static int s_selPart = -1;

// The placed part the player last touched, for rotate and mirror. -1 for none.
static int s_selSlot = -1;

// ---------------------------------------------------------------------------
// C20 (7.5) — what the bottom screen is a function of
//
// gfx/screen.h holds the mechanism and the two-frames-per-change argument. This is the
// scene's half of the contract: the exhaustive list of state drawPalette reads, so that
// "nothing on the bottom screen changed" is a comparison of three values rather than a
// guess. It is written as a struct and compared as a whole deliberately — adding a fourth
// thing to the palette means adding a field here, and a field that is never assigned shows
// up as a palette that stops updating, which is a visible bug rather than a silent one.
//
// The three:
//   * s_parts.count — the number of cells. Fixed after init today (the palette IS the part
//     table, in file order), and in here anyway because it is what uiPaletteVisible is asked
//     about, not because it is expected to move.
//   * s_scroll      — which cells are visible. This is the virtual-scrolling half of 7.5.
//   * s_selPart     — which cell wears the amber frame. The only thing a player can change
//     on this screen, and the reason the skip is not simply "draw it once at init".
//
// What is deliberately NOT here: everything on the TOP screen. The craft, the ghost, the
// stage panel and the toast all change constantly and none of them is drawn on the bottom
// target, so a dirty test that included them would never skip a frame.
typedef struct {
	int   count;
	float scroll;
	int   sel;
} PaletteState;

static PaletteState paletteState(void)
{
	PaletteState s;
	s.count  = s_parts.count;
	s.scroll = s_scroll;
	s.sel    = s_selPart;
	return s;
}

// Seeded with values the real state cannot hold — a negative count and a scroll below the
// clamp's floor of zero — so the first update always marks dirty and the first frame always
// draws, without a separate "have we drawn yet" flag to keep in step.
static PaletteState s_palDrawn = { -1, -1.0f, -2 };

// Cells that actually generated geometry on the last drawn frame. The other half of 7.5 —
// "only visible palette entries generate geometry" is uiPaletteVisible's range, and this is
// that range as the draw loop really used it, so the claim is checkable from outside the
// scene rather than only readable in the loop.
static int s_palCellsDrawn;

// A fixed camera over the build area, so the placed parts go through the SAME batcher the
// flight scene uses (gfx/partdraw.h, whose header names the build editor as one of the
// three callers it exists for). It never pans and never zooms — it is set once at init so
// that craft-space (0,0) lands on the canvas origin and one metre is CANVAS_PPM pixels.
static Camera s_cam;

// 7.2 counters, for the same reason 7.1's exist: there is no console in this scene, so
// anything worth asserting has to be reachable from outside it.
static int s_placedVerts;
static int s_ghostVerts;

// ---- 7.3 staging state -----------------------------------------------------------------

// The sequence, derived from the craft rather than stored (sim/stagelist.h). It is rebuilt
// when the craft CHANGES and not every frame: stageListBuild is O(parts x stages) with an
// inSubtree walk inside, which is 96 x 16 x 96 chain steps in the worst case the editor can
// build — cheap once, not cheap sixty times a second for a panel that only changes when
// something is placed, moved or linked.
static StageList s_stages;
static bool      s_stagesDirty = true;

// The row the D-pad is on, or -1 for none. It is an index into s_stages, so it is clamped
// against the rebuilt list rather than trusted across a change to the craft.
static int s_stageRow = -1;

static int s_stageVerts;

static void stagesChanged(void) { s_stagesDirty = true; }

// 7.4b — the save slot.
//
// L writes the craft to sdmc:/apsis/craft.txt, R reads it back. Both were free in this scene
// (the shoulders zoom in world.c but the editor's canvas does not zoom), and putting them on
// the shoulders rather than on X or Y keeps every destructive key off the hand that is holding
// the stylus.
//
// R REPLACES THE CRAFT ON SCREEN. That is the whole point of a load and it is also the one way
// the player can lose work here, which is why the confirmation below exists at all: this scene
// has no text (scene/editor.h), so a save that silently failed on a full card would look
// exactly like a save that worked.
// ~1.5 s at 59.83 Hz. It was 45 frames first; the device run that was supposed to photograph
// it came back with nothing, because 0.75 s is shorter than the gap between the harness
// pressing a key and taking its screenshot. That is a test artefact, but the fix is the right
// one anyway — a confirmation the player can miss by glancing away is a confirmation that does
// not confirm, and this one is the only feedback a save gives. Still short enough to be gone
// before the next part is dragged.
//
// 7.4c made it three states rather than two. The write no longer finishes on the frame the key
// was pressed — it is on a worker thread now, because doing it inline cost 75 ms (scene/
// craftstore.h has the measurement and the reasoning) — so there is a window, a few frames wide,
// where the honest thing to show is "working", and the bar holds that colour for as long as the
// worker takes rather than for a fixed count. Only once it resolves does the countdown start.
#define TOAST_FRAMES 90
#define TOAST_W      28.0f
#define TOAST_H       6.0f

typedef enum { TOAST_BUSY = 0, TOAST_OK, TOAST_FAIL } ToastKind;

static int       s_toast;       // frames left; ignored while s_toastKind is TOAST_BUSY
static ToastKind s_toastKind;   // what it is reporting
static int       s_toastVerts;

// Which operation the live worker is running. craftStorePoll does not say, and only a LOAD
// changed the craft — rebuilding the stage list after a save would be a wasted pass over every
// part for a craft that did not move.
static bool s_ioLoading;

static void toastBusy(void)
{
	s_toast     = TOAST_FRAMES;
	s_toastKind = TOAST_BUSY;
}

static void toast(bool ok)
{
	s_toast     = TOAST_FRAMES;
	s_toastKind = ok ? TOAST_OK : TOAST_FAIL;
}

// 12.3 — THE OVERWRITE CONFIRMATION.
//
// L used to save straight over sdmc:/apsis/craft.txt on the press, no matter what was already
// in the slot — fine for the FIRST save, where there is nothing to lose, and silently wrong
// for every one after it: a player who dragged L instead of R, or who meant to load and hit
// the wrong shoulder, would find out their previous rocket was gone only by noticing it was
// gone, which is not a warning, it is a post-mortem.
//
// Armed on the first L press when craftStoreExists() says the slot is occupied. The second L
// press — while armed — is what actually calls craftStoreBeginSave; KEY_B clears the arm
// without saving. Neither key does anything to s_dragPart, s_dragSlot or s_selSlot: arming is
// a flag on the save path, not a mode, so a part half-way through being dragged stays exactly
// where the player left it whichever way the confirmation resolves.
static bool s_saveConfirmArmed;

// The save itself, unchanged from what a bare L press has always done (7.4c) — arming only
// decides WHEN this runs, never how.
static void doSave(void)
{
	if (craftStoreBeginSave(&s_craft)) {
		s_ioLoading = false;
		toastBusy();
	} else {
		toast(false);   // never started, so no completion is coming — report it now
	}
}

// Rebuild if the craft has changed since the last one, and put the selection somewhere that
// still exists. Called from both update and draw, because the tint in drawParts reads
// stage_of and a frame that drew from a stale list would colour the wrong parts.
static void stagesSync(void)
{
	if (s_stagesDirty) {
		stageListBuild(&s_craft, &s_stages);
		s_stagesDirty = false;
	}
	if (s_stageRow >= s_stages.count)
		s_stageRow = s_stages.count - 1;   // -1 when the craft is empty, which is "none"
}

// A DIAGNOSTIC PROBE LIVED HERE, and the note is kept because the next scene without a
// console will want it. It recorded what the last pen-up actually saw — outcome code, the
// ghost's craft position on the release frame, the last raw touch sample — and drew them
// into the canvas as a colour swatch, a marker square and three pixel-length bars, because
// the editor has no text output and the stylus bug it was hunting could not be reproduced
// on the host. It is what turned "placement silently fails" into the measured fact that
// hidTouchRead returned px=162 py=0 while KEY_TOUCH was still held (see the torn-sample
// comment in editorUpdate). Removed once shots72i proved place / rotate / mirror / move on
// device; the vault log for 7.2 has the screenshots and the full elimination chain.

// ---------------------------------------------------------------------------
// Vertex emission
// ---------------------------------------------------------------------------

static inline void push(float x, float y, float u, float v, u32 col)
{
	if (s_used >= MAX_VERTS)
		return;
	Vertex *o = &s_vbo[s_used++];
	o->x = x;  o->y = y;
	o->u = u;  o->v = v;
	o->colour = col;
}

// An axis-aligned filled rectangle in GPU space (origin bottom left). The canvas works
// directly in GPU space rather than going through gfx/uidraw.h, because uidraw's whole
// job is the top-left-origin flip the touch layout needs and the canvas has no touch
// layout — running canvas geometry through it would mean flipping twice to get back
// where it started.
static void fill(float x0, float y0, float x1, float y1,
                 float r, float g, float b, float a)
{
	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);
	const u32 col = vertexPackRGBA(r, g, b, a);

	push(x0, y0, u0, v0, col);
	push(x1, y0, u1, v0, col);
	push(x1, y1, u1, v1, col);

	push(x0, y0, u0, v0, col);
	push(x1, y1, u1, v1, col);
	push(x0, y1, u0, v1, col);
}

// Advance past what a gfx/uidraw.h call just wrote. Those functions take an output
// pointer and a limit so they stay independent of this scene's allocation, which means
// something has to move the cursor afterwards; this is that, in one place, so a caller
// cannot write six vertices and forget four of them.
static void emit(int wrote) { s_used += (unsigned)wrote; }

// ---------------------------------------------------------------------------
// The two coordinate mappings, written as an exact pair
// ---------------------------------------------------------------------------

// Bottom-screen touch pixel -> craft space metres. See the 7.2 block above for why this
// is 1:1 in pixels with a 40 px inset and not a scale.
//
// The touch panel's y grows DOWNWARDS (sim/uilayout.h says why that convention is kept)
// and the canvas's grows upwards, so the flip happens here, once, at the boundary.
static vec2 touchToCraft(float tx, float ty)
{
	const float cx = tx + CANVAS_INSET_X;               // canvas pixels, left origin
	const float cy = (float)APSIS_TOP_H - ty;           // canvas pixels, BOTTOM origin
	return v2((cx - (float)APSIS_TOP_W * 0.5f) / CANVAS_PPM,
	          (cy - CANVAS_ORIGIN_Y) / CANVAS_PPM);
}

// Craft metres -> the canvas's own GPU space, origin bottom left. The exact inverse of
// the line above, and it has to stay exact: this is what puts the selection box around
// the part rather than next to it.
//
// It also has to agree with what partDrawBuild does with s_cam, which is a different
// piece of arithmetic reaching the same place. editorInit sets the camera so it does —
// craft (0,0) lands on (APSIS_TOP_W/2, CANVAS_ORIGIN_Y) both ways.
static void craftToScreen(vec2 m, float *sx, float *sy)
{
	*sx = (float)APSIS_TOP_W * 0.5f + m.x * CANVAS_PPM;
	*sy = CANVAS_ORIGIN_Y + m.y * CANVAS_PPM;
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

bool editorInit(void)
{
	s_dvlb = DVLB_ParseFile((u32 *)sprite_shbin, sprite_shbin_size);
	if (!s_dvlb)
		return false;

	shaderProgramInit(&s_program);
	shaderProgramSetVsh(&s_program, &s_dvlb->DVLE[0]);
	s_locProjection =
		shaderInstanceGetUniformLocation(s_program.vertexShader, "projection");
	if (s_locProjection < 0)
		return false;

	if (!atlasInit())
		return false;

	// 12.3. The font is a second texture and a second bind (gfx/text.h) — one extra draw
	// call on the frames the overwrite confirmation is up, same as world.c's tutorial line
	// and pause menu, and none on every other frame.
	if (!textInit())
		return false;

	s_vbo = linearAlloc(MAX_VERTS * sizeof(Vertex));
	if (!s_vbo)
		return false;

	// The same bytes the flight scene parses, from the same bin2s blob. bin2s does not
	// null-terminate, which is why partTableParse takes a length.
	PartParseError err;
	if (!partTableParse(&s_parts, (const char *)parts_txt, parts_txt_size, &err))
		return false;

	// THE PALETTE IS THE PART TABLE, in file order. No curated list and no categories:
	// there are four parts, a filter over four things is not a feature, and a hand-kept
	// list would be a second place to remember when a fifth part is added.
	for (int i = 0; i < s_parts.count; i++) {
		s_paletteSprite[i] = atlasSpriteIndex(s_parts.part[i].sprite);
		if (s_paletteSprite[i] < 0)
			return false;   // the manifest is stale — re-run tools/gen_atlas.py
	}

	craftInit(&s_craft, &s_parts);

	// The fixed build camera. Its position is chosen so that craft-space (0,0) projects
	// onto the canvas origin — the point where the ground line meets the vertical axis —
	// rather than onto the middle of the screen, which is where partDrawBuild puts the
	// camera's own position. Half the screen height minus the ground datum, converted to
	// metres, is exactly that offset.
	s_cam.pos     = wv(0.0, (double)((float)APSIS_TOP_H * 0.5f - CANVAS_ORIGIN_Y) /
	                       (double)CANVAS_PPM);
	s_cam.mpp     = 1.0 / (double)CANVAS_PPM;
	s_cam.mpp_min = s_cam.mpp;
	s_cam.mpp_max = s_cam.mpp;
	s_cam.r_min   = 0.0;
	s_cam.r_max   = 1.0e9;
	s_cam.floor_fn        = NULL;
	s_cam.floor_ctx       = NULL;
	s_cam.floor_clearance = 0.0;
	s_cam.screen_w = APSIS_TOP_W;
	s_cam.screen_h = APSIS_TOP_H;

	s_pal.x      = 0.0f;
	s_pal.y      = PAL_HEADER_H;
	s_pal.w      = (float)APSIS_BOT_W;
	s_pal.h      = PAL_PANEL_H;      // one row; the rest of the screen is build surface
	s_pal.cell_w = PAL_CELL;
	s_pal.cell_h = PAL_CELL;
	s_pal.gap    = PAL_GAP;
	s_scroll     = 0.0f;

	// LAST, because it takes the console away. Everything above it can still fail with a
	// printf visible behind it; nothing below it can.
	if (!screenInitBottomTarget())
		return false;

	return true;
}

int editorPaletteCount(void) { return s_parts.count; }
int editorCanvasVerts(void)  { return s_canvasVerts; }
int editorPaletteVerts(void) { return s_paletteVerts; }
int editorPartCount(void)    { return s_craft.count; }
int editorPlacedVerts(void)  { return s_placedVerts; }
int editorGhostVerts(void)   { return s_ghostVerts; }
int editorSelectedSlot(void) { return s_selSlot; }

int editorStageCount(void)   { return s_stages.count; }
int editorStageRow(void)     { return s_stageRow; }
int editorStageVerts(void)   { return s_stageVerts; }
int editorStagePresses(void) { return stageListActivationCount(&s_stages); }

int editorToastVerts(void)   { return s_toastVerts; }

int      editorPaletteCells(void) { return s_palCellsDrawn; }
unsigned editorPaletteSkips(void) { return screenBottomSkips(); }

// ---------------------------------------------------------------------------
// Input — 7.2
// ---------------------------------------------------------------------------

static void dragEnd(void)
{
	s_dragPart = -1;
	s_dragSlot = -1;
	s_haveSnap = false;
}

// Which join the ghost would take, recomputed from scratch every frame the pen moves.
//
// From scratch and not cached: the answer changes with the stylus, and editorFindSnap
// over four parts and a handful of nodes each is a few hundred float operations — well
// under what caching it and being one frame stale would cost in feel.
static void recomputeSnap(void)
{
	if (s_dragPart >= 0) {
		// An empty craft has no joins, and the first part is the root by definition, so
		// there is nothing to search and nothing to miss. See the release handler.
		s_haveSnap = (s_craft.count > 0) &&
		             editorFindSnap(&s_craft, s_parts.part[s_dragPart].id,
		                            s_ghost, s_ghostRot, SNAP_RADIUS_M, &s_snap);
	} else if (s_dragSlot >= 0) {
		s_haveSnap = editorFindSnapFor(&s_craft, s_dragSlot, s_ghost, s_ghostRot,
		                               SNAP_RADIUS_M, &s_snap);
	} else {
		s_haveSnap = false;
	}
}

void editorUpdate(float dt)
{
	(void)dt;

	const u32 down = hidKeysDown();
	const u32 held = hidKeysHeld();
	const u32 up   = hidKeysUp();

	touchPosition tp;
	hidTouchRead(&tp);

	// THE TORN RELEASE SAMPLE, and why the pen position is filtered before it is used.
	//
	// 7.2's first device run placed the root and then refused to place anything else. The
	// model was not at fault — tests/test_placement.c reproduces that exact drop point and
	// editorPlace accepts its own snap. A diagnostic probe drawn into the canvas (swatch =
	// last pen-up outcome, marker = the ghost on the release frame, bars = the last raw touch
	// sample) came back RED with the marker pinned to the top edge of the canvas: on the last
	// frame KEY_TOUCH was still held, hidTouchRead returned px=162 py=0 — the x the player was
	// actually at, and a zeroed y. touchToCraft turned that into (0.17, 14.0) metres, roughly
	// ten metres above where the pen was, so editorFindSnap found nothing within
	// SNAP_RADIUS_M, s_haveSnap went false, and the release had no snap left to place.
	//
	// Zero is libctru's "no touch" value, written when the panel entry stops being valid, and
	// it can land in the sample one frame before KEY_TOUCH clears. So a sample with a zeroed
	// axis is treated as the panel already letting go rather than as a position: the ghost and
	// the snap simply hold whatever they had, which is where the player last really was.
	//
	// The cost is the outermost row and column of the touch panel (x == 0 or y == 0) not
	// moving the ghost. That is one pixel at each edge of a 320x240 panel, and the canvas is
	// inset 40 px from the top screen's width anyway, so nothing placeable lives there.
	const bool tvalid = (tp.px != 0 && tp.py != 0 &&
	                     tp.px < APSIS_BOT_W && tp.py < APSIS_BOT_H);
	const float tx = (float)tp.px;
	const float ty = (float)tp.py;

	// A press whose very first sample is torn is dropped rather than acted on: the grab is
	// decided once and only once, so deciding it from a zeroed axis would pick the wrong
	// palette cell or the wrong slot for the whole gesture. s_penDown stays false, so the
	// held and release frames that follow do nothing either.
	if ((down & KEY_TOUCH) && tvalid) {
		// WHAT THE PEN GRABBED, decided once on the press and not re-decided while it is
		// down. A drag that could change its mind halfway is a drag that changes its mind
		// when the resistive panel jitters across a cell boundary.
		s_penDown = true;

		const int cell = uiPaletteHit(&s_pal, s_parts.count, s_scroll, tx, ty);
		if (cell >= 0) {
			s_dragPart = cell;
			s_selPart  = cell;
			s_dragSlot = -1;
			s_ghostRot = 0.0f;
			// 10.6. The tick is the SELECTION sound, so it belongs to the frame the pen
			// grabbed a cell and not to the release — the player is told what they picked up
			// at the moment they pick it up, which is also the only moment the panel can
			// confirm a resistive tap actually landed on a cell.
			audioPlay(AUDIO_SND_UI_TICK);
		} else {
			const int slot = editorHitTest(&s_craft, touchToCraft(tx, ty));
			if (slot > 0) {
				// Slot 0 is excluded on purpose: the root IS craft space's origin, so
				// "moving" it would move every other part relative to nothing. It can
				// still be selected, rotated and mirrored — those all act on the craft.
				s_dragSlot = slot;
				s_selSlot  = slot;
				s_dragPart = -1;
				s_ghostRot = s_craft.part[slot].rot;
				audioPlay(AUDIO_SND_UI_TICK);
			} else if (slot == 0) {
				s_selSlot = 0;
				audioPlay(AUDIO_SND_UI_TICK);
			} else if (s_selPart >= 0) {
				// Empty space with a palette part already chosen: place another one.
				// This is what makes building a stack a series of taps rather than a
				// return trip to the palette for every part.
				s_dragPart = s_selPart;
				s_dragSlot = -1;
				s_ghostRot = 0.0f;
			}
		}

		s_ghost = touchToCraft(tx, ty);
		recomputeSnap();
	} else if (s_penDown && (held & KEY_TOUCH)) {
		// A torn sample holds the ghost and the snap where they were. See tvalid above.
		if (tvalid) {
			s_ghost = touchToCraft(tx, ty);
			recomputeSnap();
		}
	} else if (up & KEY_TOUCH) {
		// hidTouchRead reports 0,0 on the frame the pen leaves the panel, so the release
		// uses the ghost and the snap from the last frame it was down — which is the
		// position the player was looking at when they lifted it.
		if (s_dragPart >= 0) {
			if (s_craft.count == 0) {
				// The first part becomes the root and defines craft space, so it goes to
				// the origin rather than to where the pen let go (sim/craft.h). The
				// ghost is drawn there for the whole drag, so this is not a surprise.
				if (craftSetRoot(&s_craft, s_parts.part[s_dragPart].id) == 0) {
					s_selSlot = 0;
					stagesChanged();
					// 10.6. The confirm is the COMMIT sound: it fires only where the craft
					// actually changed. A drop that snapped to nothing is silent, which is
					// the honest answer — nothing was built — and it is also the clearest
					// signal the editor has that a placement was refused.
					audioPlay(AUDIO_SND_UI_OK);
				}
			} else if (s_haveSnap) {
				const int slot = editorPlace(&s_craft, s_parts.part[s_dragPart].id,
				                             &s_snap, s_ghostRot);
				if (slot >= 0) {
					s_selSlot = slot;
					stagesChanged();   // a decoupler placed anywhere reorders the sequence
					audioPlay(AUDIO_SND_UI_OK);
				}
			} else {
			}
			// No snap and a non-empty craft: nothing is placed. sim/placement.h states why
			// there is no free placement — a part attached to nothing falls off on the pad.
		} else if (s_dragSlot >= 0 && s_haveSnap) {
			// A move RE-PARENTS, so it can change which decoupler is deepest and therefore
			// the whole fire order — not just where a part is drawn.
			editorMove(&s_craft, s_dragSlot, &s_snap, s_ghostRot);
			stagesChanged();
			audioPlay(AUDIO_SND_UI_OK);
		}

		dragEnd();
		s_penDown = false;
	}

	// X turns things. The ghost while a drag is in progress, otherwise the selected part
	// and everything hanging off it — one key, because it is one intent, and the ghost or
	// the selection box shows which of the two is about to move.
	if (down & KEY_X) {
		if (s_dragPart >= 0 || s_dragSlot >= 0) {
			s_ghostRot += ROT_STEP_RAD;
			recomputeSnap();   // the snap depends on the angle: a turned part's nodes move
		} else if (s_selSlot >= 0) {
			editorRotate(&s_craft, s_selSlot, ROT_STEP_RAD);
		}
		audioPlay(AUDIO_SND_UI_TICK);
	}

	// Y mirrors the selection about the CRAFT's vertical axis, which is what a player
	// means when they mirror a side booster (sim/placement.h).
	if ((down & KEY_Y) && s_selSlot >= 0) {
		editorMirror(&s_craft, s_selSlot);
		audioPlay(AUDIO_SND_UI_OK);
	}

	// B abandons the drag and clears the selection. It does NOT undo a placement that has
	// already happened — 7.2 has no undo, deliberately, and a cancel that sometimes undoes
	// would be worse than one that never does.
	//
	// 12.3: it also disarms the overwrite confirmation, if one is up. B already means
	// "cancel whatever is pending" everywhere else in this scene, so a second L press no
	// longer landing on an armed confirmation is exactly what pressing it should do — no
	// new key, no new behaviour, just one more thing the existing cancel key cancels.
	if (down & KEY_B) {
		dragEnd();
		s_penDown = false;
		s_selSlot = -1;
		s_saveConfirmArmed = false;
	}

	// 7.3. The staging panel. The list has to be current BEFORE the keys are read, because
	// both of them index into it — a press acting on the row numbering from before the part
	// that was just placed would link the wrong decoupler.
	stagesSync();

	// The D-pad walks the rows. UP goes to a LATER stage because the panel is drawn
	// bottom-up (see the 7.3 block above), so up on the pad is up on the screen, and up on
	// the screen is further along the rocket — one direction for all three.
	if ((down & KEY_DUP) && s_stages.count > 0) {
		s_stageRow = (s_stageRow < 0) ? 0
		                              : (s_stageRow + 1 < s_stages.count ? s_stageRow + 1
		                                                                 : s_stages.count - 1);
		audioPlay(AUDIO_SND_UI_TICK);
	}
	if ((down & KEY_DDOWN) && s_stages.count > 0) {
		s_stageRow = (s_stageRow <= 0) ? 0 : s_stageRow - 1;
		audioPlay(AUDIO_SND_UI_TICK);
	}

	// A merges the selected row into the press before it, or splits it back out. The row's
	// own flag is read from the list and written to the decoupler, which is the only place
	// it lives (sim/stagelist.h) — the panel holds no copy to fall out of step.
	//
	// stageListSetLink refuses row 0, the final row and anything out of range, and refusing
	// changes nothing, so this needs no guard of its own; the rebuild is skipped on a refusal
	// so a press that did nothing costs nothing.
	if ((down & KEY_A) && s_stageRow >= 0) {
		if (stageListSetLink(&s_craft, &s_stages, s_stageRow, !s_stages.linked[s_stageRow])) {
			stagesChanged();
			stagesSync();
			audioPlay(AUDIO_SND_UI_OK);
		}
	}

	// 7.4b. Save and load.
	//
	// A load throws away everything the editor is holding about the old craft — a selection and
	// a half-finished drag both index into a part array that is about to be a different rocket,
	// and a stale s_selSlot would draw a selection box round whatever part happens to land in
	// that slot. Cleared at PRESS time and not at completion, because the moment R is accepted
	// the craft on screen is already provisional; leaving a live drag running against parts that
	// are about to be replaced is the failure this avoids.
	//
	// 7.4c: both keys are refused while an operation is in flight. One buffer, one worker — and
	// a player mashing L is otherwise a second craftFileWrite into a buffer the thread is reading.
	// The refusal is silent on purpose: the busy bar is already up and saying so, and flashing it
	// amber would report a failure that did not happen.
	//
	// 12.3: L no longer saves straight over an occupied slot. craftStoreExists is the same
	// cheap open-and-close check the toast bar's comment above already assumes the player can
	// afford on a keypress, so there is nothing to cache — it is asked fresh every time the arm
	// state is false, which is every press except the confirming one. An EMPTY slot still saves
	// on the first press, exactly as before this phase: there is nothing on the card to lose, so
	// asking would just be a confirmation nobody needed.
	if ((down & KEY_L) && !craftStoreBusy()) {
		if (s_saveConfirmArmed) {
			// The second press. Confirmed, so disarm and do the save the first press would
			// have done outright before 12.3.
			s_saveConfirmArmed = false;
			doSave();
		} else if (craftStoreExists()) {
			// The first press over an existing file. Arm rather than save, and say so — the
			// bar draws nothing on its own; drawConfirmPrompt is what makes s_saveConfirmArmed
			// visible, in editorDraw below.
			s_saveConfirmArmed = true;
			audioPlay(AUDIO_SND_UI_TICK);
		} else {
			doSave();
		}
	}

	if ((down & KEY_R) && !craftStoreBusy()) {
		dragEnd();
		s_penDown  = false;
		s_selSlot  = -1;
		s_selPart  = -1;
		s_stageRow = -1;
		if (craftStoreBeginLoad()) {
			s_ioLoading = true;
			toastBusy();
		} else {
			toast(false);
		}
	}

	// The worker is reaped here, and a load's parse happens inside this call — which is why the
	// stage rebuild is after it and not before.
	{
		const CraftStoreResult r = craftStorePoll(&s_craft, &s_parts);
		if (r != CRAFTSTORE_IDLE) {
			if (s_ioLoading) {
				stagesChanged();
				stagesSync();
			}
			toast(r == CRAFTSTORE_OK);
			// On COMPLETION and not on the keypress, because that is when the player finds
			// out whether it worked — the press only starts a worker. Nothing is played on a
			// failure: BRANDING.md allows the UI two sounds and neither of them means "no",
			// and the amber bar already says so without inventing a third.
			if (r == CRAFTSTORE_OK)
				audioPlay(AUDIO_SND_UI_OK);
		}
	}

	// Held, not counted down, while the worker is still going: the bar has to outlast the
	// operation, and the operation has no fixed length.
	if (s_toast > 0 && s_toastKind != TOAST_BUSY)
		s_toast--;

	// Kept clamped for the same reason as at 7.1: it is the one piece of palette state,
	// and 7.5 is what starts moving it.
	s_scroll = uiPaletteScrollClamp(&s_pal, s_parts.count, s_scroll);

	// C20. LAST in the update, after every key and every touch has been acted on, because
	// this is a comparison against what was last DRAWN and a mark made before s_selPart moved
	// would be a mark for the wrong state. Nothing below this line may change the palette.
	{
		const PaletteState now = paletteState();
		if (now.count != s_palDrawn.count || now.scroll != s_palDrawn.scroll ||
		    now.sel != s_palDrawn.sel)
			screenMarkBottomDirty();
	}
}

// ---------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------

static void setProjection(int w, int h)
{
	C3D_Mtx proj;
	Mtx_OrthoTilt(&proj, 0.0f, (float)w, 0.0f, (float)h, 0.0f, 1.0f, true);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_locProjection, &proj);
}

// The build canvas: a metre grid with the two axes through the build datum drawn heavier,
// and the ground band at the bottom.
//
// A grid rather than an empty field because a build area with no scale is a build area
// where a player cannot tell a 1 m part from a 3 m one, and the parts are about to be
// placed by dragging. The axes are picked out because the datum is where the root part
// goes and everything else hangs off it.
static void drawCanvas(void)
{
	const float w  = (float)APSIS_TOP_W;
	const float h  = (float)APSIS_TOP_H;
	const float ox = w * 0.5f;
	const float oy = CANVAS_ORIGIN_Y;

	const float step = CANVAS_GRID_M * CANVAS_PPM;

	// Verticals, walked outwards from the origin in both directions so the line ON the
	// origin is drawn exactly once and lands exactly on it — starting from the left edge
	// and stepping across would put the axis wherever the accumulated error left it.
	for (int i = -(int)(ox / step) - 1; i <= (int)(ox / step) + 1; i++) {
		const float x = ox + (float)i * step;
		if (x < -CANVAS_AXIS || x > w + CANVAS_AXIS)
			continue;
		const float t = (i == 0) ? CANVAS_AXIS : CANVAS_LINE;
		const float a = (i == 0) ? 0.45f : 0.16f;
		fill(x - t * 0.5f, 0.0f, x + t * 0.5f, h, 0.247f, 0.816f, 0.788f, a);
	}

	// Horizontals, now walked BOTH WAYS from the datum for the same reason the verticals
	// are: the datum's own line has to land exactly on the datum. They stop at the ground
	// band, because a grid drawn under the ground would be offering build space that is
	// not there.
	for (int i = -(int)((oy - CANVAS_GROUND_Y) / step) - 1;
	     oy + (float)i * step <= h; i++) {
		const float y = oy + (float)i * step;
		if (y < CANVAS_GROUND_Y)
			continue;
		const float t = (i == 0) ? CANVAS_AXIS : CANVAS_LINE;
		const float a = (i == 0) ? 0.45f : 0.16f;
		fill(0.0f, y - t * 0.5f, w, y + t * 0.5f, 0.247f, 0.816f, 0.788f, a);
	}

	// The ground. Solid, regolith-coloured, from the bottom edge up to its own line.
	fill(0.0f, 0.0f, w, CANVAS_GROUND_Y, 0.784f, 0.725f, 0.627f, 0.55f);
}

// The craft, through the SAME batcher the flight scene uses. Six vertices a part, one
// contiguous run, appended straight after the grid so the parts land on top of it.
//
// Parts being dragged are drawn at reduced alpha rather than skipped. Skipping them would
// make a branch vanish the instant it was picked up, which reads as a deletion; leaving
// them solid would mean the same part appearing twice at full strength. Faded is the one
// reading that says "this is where it is now, and the ghost is where it is going".
// 7.6. FILE-SCOPE, not a local in drawParts. At 32 bytes a slot this array was 3,072 bytes
// when CRAFT_PART_MAX was 96, which a 32 KB main thread absorbed without noticing; the raise
// to 160 for the 150-part stress test makes it 5,120, and the scene it sits in already nests
// several frames deep by the time it is reached. A stack overflow on a 3DS is not a crash with
// a message — it is a silent overwrite of whatever was below it — so the array moved rather
// than the budget being argued about. It is only ever written and read inside drawParts, which
// runs once a frame on the main thread, so making it static changes nothing about its lifetime
// that matters.
static PartSprite s_drawSprites[CRAFT_PART_MAX];

static void drawParts(void)
{
	if (s_craft.count <= 0)
		return;

	PartSprite *const ps = s_drawSprites;
	for (int i = 0; i < s_craft.count; i++) {
		const bool moving = (s_dragSlot >= 0) && editorInSubtree(&s_craft, s_dragSlot, i);

		// 7.3. With a stage row selected, everything that does NOT leave with it is knocked
		// back. This is the answer to the only question the panel is really asked — "which
		// bit of my rocket is that row?" — and it is drawn on the rocket rather than in the
		// panel because the rocket is the thing the player is looking at. Dimming the others
		// rather than highlighting the stage keeps the selected parts their own colours, so a
		// tank still reads as a tank.
		const bool dim = (s_stageRow >= 0) && (s_stages.stage_of[i] != (signed char)s_stageRow);

		ps[i].sprite = slotSprite(i);
		ps[i].offset = s_craft.part[i].offset;
		ps[i].rot    = s_craft.part[i].rot;
		ps[i].r = ps[i].g = ps[i].b = dim ? 0.45f : 1.0f;
		ps[i].a = moving ? 0.35f : 1.0f;
	}

	// origin (0,0) and rot 0: the editor's craft is not in the world, it IS craft space.
	// editorInit places the camera so that lands on the canvas origin.
	s_placedVerts = partDrawBuild(ps, s_craft.count, wv(0.0, 0.0), 0.0f,
	                              &s_cam, APSIS_TOP_W, APSIS_TOP_H,
	                              &s_vbo[s_used], (int)(MAX_VERTS - s_used));
	emit(s_placedVerts);
}

// A box round the selected part. Four bars and not a frame primitive, for the same reason
// the grid is bars: the PICA200 has no line primitive at all (gfx/screen.h).
//
// The box is the axis-aligned bounds of the part's ROTATED HULL, not of its sprite, so a
// part turned 15 degrees gets a box that actually contains it — and so the box comes from
// the same hull the physics and the hit test use.
static void drawSelection(void)
{
	if (s_selSlot < 0 || s_selSlot >= s_craft.count)
		return;

	const Part *p = &s_parts.part[s_craft.part[s_selSlot].part];
	if (p->hull_count < 3)
		return;

	const vec2  o = s_craft.part[s_selSlot].offset;
	const float r = s_craft.part[s_selSlot].rot;

	float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
	for (int k = 0; k < p->hull_count; k++) {
		float sx, sy;
		craftToScreen(v2Add(o, v2Rot(p->hull[k], r)), &sx, &sy);
		if (k == 0) {
			x0 = x1 = sx;
			y0 = y1 = sy;
			continue;
		}
		if (sx < x0) x0 = sx;
		if (sy < y0) y0 = sy;
		if (sx > x1) x1 = sx;
		if (sy > y1) y1 = sy;
	}

	const float t = 2.0f;
	fill(x0 - t, y0 - t, x1 + t, y0,     0.941f, 0.706f, 0.161f, 0.9f);
	fill(x0 - t, y1,     x1 + t, y1 + t, 0.941f, 0.706f, 0.161f, 0.9f);
	fill(x0 - t, y0,     x0,     y1,     0.941f, 0.706f, 0.161f, 0.9f);
	fill(x1,     y0,     x1 + t, y1,     0.941f, 0.706f, 0.161f, 0.9f);
}

// The stage sequence, down the left gutter. See the 7.3 block at the top for why it is
// there and why row 0 is at the bottom.
//
// A row shows three things, and none of them is text — this scene has no glyphs at all
// (scene/editor.h), so everything has to be a shape:
//
//   * the sprite of the part that BEGINS the stage. For a firing row that is the decoupler,
//     for the final row it is the craft's root. Both come out of the same rule — the lowest
//     slot index in the row — because a part is always attached to one that already exists
//     (sim/craft.h), so a decoupler is always a lower index than everything hanging off it.
//   * a bar along the bottom whose length is the row's share of the parts, so the big stage
//     and the little one are told apart at a glance.
//   * a link bar bridging the gap DOWN to the row before, drawn only when the two go on the
//     same press. Rows that fire together are therefore joined into one visible block, which
//     is the entire thing the panel is configuring.
//
// The selected row gets a hazard-amber frame, matching the selection box on the canvas, and
// the parts that leave with it stay bright while everything else is knocked back (drawParts).
static void drawStages(void)
{
	const int h = APSIS_TOP_H;

	if (s_stages.count <= 0)
		return;

	// The bar lengths are relative to the biggest row rather than to the part count, so a
	// two-part craft still produces a readable bar instead of two invisible pixels.
	int biggest = 1;
	for (int k = 0; k < s_stages.count; k++)
		if (s_stages.part_count[k] > biggest)
			biggest = s_stages.part_count[k];

	const int rows = (s_stages.count < STAGE_ROWS_MAX) ? s_stages.count : STAGE_ROWS_MAX;

	for (int k = 0; k < rows; k++) {
		const float y0 = STAGE_PANEL_Y + (float)k * (STAGE_ROW_H + STAGE_ROW_GAP);
		const float y1 = y0 + STAGE_ROW_H;

		// uidraw works in the touch layout's top-left origin and flips (gfx/uidraw.h), so a
		// row's rect has to be handed over the other way up. fill() below is GPU space and
		// does not, which is why the two are not the same numbers.
		const UiRect row = { STAGE_PANEL_X, (float)h - y1, STAGE_PANEL_W, STAGE_ROW_H };

		emit(uiDrawRect(&row, h, 0.227f, 0.251f, 0.286f, 0.85f,
		                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

		// The part that begins the stage: the lowest slot in it. See the header comment.
		int lead = -1;
		for (int i = 0; i < s_craft.count; i++) {
			if (s_stages.stage_of[i] == (signed char)k) {
				lead = i;
				break;
			}
		}
		if (lead >= 0) {
			const UiRect icon = { STAGE_PANEL_X, (float)h - y1,
			                      STAGE_PANEL_W, STAGE_ROW_H - 5.0f };
			emit(uiDrawSprite(&icon, 4.0f, slotSprite(lead), h,
			                  1.0f, 1.0f, 1.0f, 1.0f,
			                  &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		}

		// The part-count bar, in GPU space along the bottom of the row.
		const float frac = (float)s_stages.part_count[k] / (float)biggest;
		fill(STAGE_PANEL_X + 2.0f, y0 + 1.0f,
		     STAGE_PANEL_X + 2.0f + frac * (STAGE_PANEL_W - 4.0f), y0 + 4.0f,
		     0.541f, 0.573f, 0.620f, 1.0f);

		// The link down to the row before. Orbit cyan, because amber is what the selection
		// is and two amber things in a 36 px column would be one thing.
		if (s_stages.linked[k])
			fill(STAGE_PANEL_X + STAGE_PANEL_W * 0.5f - 2.0f, y0 - STAGE_ROW_GAP,
			     STAGE_PANEL_X + STAGE_PANEL_W * 0.5f + 2.0f, y0,
			     0.247f, 0.816f, 0.788f, 1.0f);

		if (k == s_stageRow)
			emit(uiDrawOutline(&row, 2.0f, h, 0.941f, 0.706f, 0.161f, 1.0f,
			                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}
}

// 7.4b — what the last L or R press actually did.
//
// A bar, not a word: this scene has no glyphs at all (scene/editor.h), so the only vocabulary
// available is position and colour. It reuses the pair the ghost already established — orbit
// cyan for "that worked", hazard amber for "it did not" — so the meaning is learned once and
// applies in both places.
//
// Top-right of the top screen, which is the one corner of the canvas nothing else uses: the
// staging panel is in the left gutter, the ground band is at the bottom, and a craft grows
// upward from the origin at CANVAS_ORIGIN_Y. It can still be overlapped by a very tall rocket,
// and that is the right trade — the bar is gone in three quarters of a second and the rocket
// is not.
static void drawToast(void)
{
	if (s_toast <= 0) return;

	const float x1 = (float)APSIS_TOP_W - 4.0f;
	const float y1 = (float)APSIS_TOP_H - 4.0f;

	// 7.4c's third colour is Hull shade, the neutral grey the staging panel's part-count bars
	// already use. Deliberately not a third signal colour: "working" is not an outcome, and the
	// bar going grey then cyan reads as one event resolving rather than two things happening.
	float r = 0.541f, g = 0.573f, b = 0.620f;
	if (s_toastKind == TOAST_OK) {
		r = 0.247f; g = 0.816f; b = 0.788f;
	} else if (s_toastKind == TOAST_FAIL) {
		r = 0.941f; g = 0.706f; b = 0.161f;
	}
	fill(x1 - TOAST_W, y1 - TOAST_H, x1, y1, r, g, b, 1.0f);
}

// 12.3 — THE OVERWRITE CONFIRMATION, drawn while s_saveConfirmArmed is true.
//
// The FIRST thing in this scene to use gfx/text.h (scene/editor.h's "no console" note is
// about the libctru console, not this — a bitmap glyph run is not a console, it is geometry
// from a second texture, the same distinction world.c's tutorial line and pause menu draw
// on). Two lines, centred on the top screen and each drawn twice — a shadow pass, then the
// text over it — for the reason CONFIRM_SHADOW_DX gives: the canvas grid sits behind this
// prompt and a near-white glyph on it has almost no edge without one.
//
// Called from editorDraw in its OWN span, after the atlas span and before the bottom screen,
// because the font is a different texture from the atlas everything else on this screen comes
// from (CONFIRM_MAX_VERTS's comment has the full reasoning) — one bind, one contiguous run,
// one draw call, same rule gfx/text.h states for every caller.
static void drawConfirmPrompt(void)
{
	static const char *const s_line[2] = {
		"OVERWRITE SAVED CRAFT?",
		"L CONFIRM   B CANCEL",
	};
	const float scale[2] = { (float)CONFIRM_Q_SCALE, (float)CONFIRM_HINT_SCALE };
	const float y[2]     = { CONFIRM_Q_Y, CONFIRM_HINT_Y };

	// The question is HAZARD amber — it is asking for a decision — and the hint is SHADE,
	// the same pairing PAUSE_HINT and PAUSE_TITLE use in world.c for the same two jobs.
	const float r[2] = { 0.941f, 0.541f };
	const float g[2] = { 0.706f, 0.573f };
	const float b[2] = { 0.161f, 0.620f };

	for (int i = 0; i < 2; i++) {
		const float x = ((float)APSIS_TOP_W - textWidth(s_line[i], scale[i])) * 0.5f;

		// Shadow FIRST, text over it — painter's algorithm, there is no depth buffer.
		emit(textDraw(s_line[i], x + CONFIRM_SHADOW_DX, y[i] + CONFIRM_SHADOW_DY,
		             scale[i], APSIS_TOP_H,
		             0.024f, 0.039f, 0.078f, 0.80f,   // VOID, BRANDING.md
		             &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		emit(textDraw(s_line[i], x, y[i], scale[i], APSIS_TOP_H,
		             r[i], g[i], b[i], 1.0f,
		             &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}
}

// The part under the pen, drawn where it would LAND rather than where the pen is.
//
// The jump to the snapped position is the feedback — it is the only thing on screen that
// answers "will this attach, and to what". sim/placement.h's `dist` and SNAP_RADIUS_M above
// exist to keep that jump small enough to read as a snap.
//
// The tint carries the other half of the answer: orbit cyan means letting go places the
// part, hazard amber means letting go does nothing. Colour rather than a symbol because
// the ghost is under the player's own hand on a 3.5-inch screen.
static void drawGhost(void)
{
	int sprite = -1;
	if (s_dragPart >= 0)
		sprite = s_paletteSprite[s_dragPart];
	else if (s_dragSlot >= 0)
		sprite = slotSprite(s_dragSlot);
	if (sprite < 0)
		return;

	// The first part is the root and goes to the origin whatever the pen says, so the
	// ghost has to say so too — otherwise the one placement that ignores the drag is also
	// the one the player has no warning about.
	const bool root_place = (s_dragPart >= 0) && (s_craft.count == 0);
	const bool will_place = root_place || s_haveSnap;

	PartSprite g;
	g.sprite = sprite;
	g.offset = root_place ? v2(0.0f, 0.0f) : (s_haveSnap ? s_snap.offset : s_ghost);
	g.rot    = root_place ? 0.0f : s_ghostRot;
	g.r = will_place ? 0.247f : 0.941f;
	g.g = will_place ? 0.816f : 0.706f;
	g.b = will_place ? 0.788f : 0.161f;
	g.a = 0.75f;

	s_ghostVerts = partDrawBuild(&g, 1, wv(0.0, 0.0), 0.0f, &s_cam,
	                             APSIS_TOP_W, APSIS_TOP_H,
	                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
	emit(s_ghostVerts);
}

// The palette: a header strip, the panel behind the cells, and one framed cell per part
// with the part's own sprite fitted into it.
//
// Only the cells uiPaletteVisible reports are touched. With four parts that is all of
// them and the loop looks pointless — it is not. It is the shape 7.5 needs ("only
// visible palette entries generate geometry"), and writing it now means 7.5 is a
// measurement rather than a rewrite. A version that looped 0..count and culled inside
// would have already paid for the parts it culled.
static void drawPalette(void)
{
	const int h = APSIS_BOT_H;

	const UiRect header = { 0.0f, 0.0f, (float)APSIS_BOT_W, PAL_HEADER_H };
	emit(uiDrawRect(&header, h, 0.227f, 0.251f, 0.286f, 1.0f,
	                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

	// A single accent bar under the header. It is the one thing on this screen that says
	// which way up it is before any part has been drawn, which matters on a screenshot
	// of an empty palette.
	const UiRect rule = { 0.0f, PAL_HEADER_H - 2.0f, (float)APSIS_BOT_W, 2.0f };
	emit(uiDrawRect(&rule, h, 0.247f, 0.816f, 0.788f, 1.0f,
	                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

	// The drawer's bottom edge. Everything below this line is build surface — a tap there
	// positions a part instead of choosing one — and with the palette no longer covering the
	// screen there is otherwise nothing to say where one ends and the other begins.
	const UiRect edge = { 0.0f, PAL_DRAWER_H - 2.0f, (float)APSIS_BOT_W, 2.0f };
	emit(uiDrawRect(&edge, h, 0.247f, 0.816f, 0.788f, 1.0f,
	                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

	int first = 0, last = 0;
	s_palCellsDrawn = uiPaletteVisible(&s_pal, s_parts.count, s_scroll, &first, &last);

	for (int i = first; i < last; i++) {
		UiRect cell;
		if (!uiPaletteItemRect(&s_pal, s_parts.count, i, s_scroll, &cell))
			continue;

		// 7.2. The chosen cell's frame goes hazard amber. It is the only thing that says
		// what a tap on empty canvas is about to place, and the palette is the one place
		// the player can look for it without taking their hand off the canvas.
		const bool chosen = (i == s_selPart);

		emit(uiDrawRect(&cell, h, 0.227f, 0.251f, 0.286f, 0.85f,
		                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		emit(uiDrawOutline(&cell, chosen ? PAL_BORDER * 2.0f : PAL_BORDER, h,
		                   chosen ? 0.941f : 0.541f,
		                   chosen ? 0.706f : 0.573f,
		                   chosen ? 0.161f : 0.620f, 1.0f,
		                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		emit(uiDrawSprite(&cell, PAL_ICON_PAD, s_paletteSprite[i], h,
		                  1.0f, 1.0f, 1.0f, 1.0f,
		                  &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}
}

void editorDraw(void)
{
	C3D_BindProgram(&s_program);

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

	// Off for the same reason as everywhere else in this project: a 2D game has no back
	// faces, so culling can only ever delete something that was meant to be drawn. It
	// silently removed the entire trajectory in 6.2.
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

	s_used = 0;

	// -- top screen: the build canvas ---------------------------------------------
	// ONE vertex buffer, two render targets. The buffer is bound once above and both
	// draws index into it; only the projection and the target change between them. The
	// alternative — a buffer per screen — would be a second allocation and a second
	// place to get the bounds check wrong, to save nothing.
	screenDrawOnTop();
	setProjection(APSIS_TOP_W, APSIS_TOP_H);

	s_placedVerts = 0;
	s_ghostVerts  = 0;

	// The tint in drawParts reads s_stages.stage_of, so the list has to be current before
	// any of this. It costs nothing on a frame where the craft has not changed.
	stagesSync();

	// Order IS layer order — there is no depth buffer (gfx/screen.h). Grid, then the
	// craft on top of it, then the selection box on top of that, then the ghost last so
	// it is never hidden by the thing it is about to attach to.
	//
	// The staging panel goes after the craft and before the ghost: it lives in the gutter
	// the craft cannot reach, but a part dragged out to the left edge CAN cross it, and the
	// panel losing its own rows behind a part being carried past would be worse than the
	// part being briefly obscured by a panel that never moves.
	const unsigned canvasFirst = s_used;
	drawCanvas();
	drawParts();
	const unsigned stageFirst = s_used;
	drawStages();
	s_stageVerts = (int)(s_used - stageFirst);
	drawSelection();
	drawGhost();
	const unsigned toastFirst = s_used;
	drawToast();
	s_toastVerts = (int)(s_used - toastFirst);
	const unsigned canvasCount = s_used - canvasFirst;

	C3D_DrawArrays(GPU_TRIANGLES, canvasFirst, canvasCount);
	metricsCountDraw(canvasCount, APSIS_TOP_W * APSIS_TOP_H);

	// 12.3. THE OVERWRITE CONFIRMATION — its own span, its own bind, its own draw call, for
	// the reason CONFIRM_MAX_VERTS's comment gives: the font is a different texture from the
	// atlas the span above this just drew from. Still the top screen, still before the target
	// switches to the bottom one, so setProjection is not repeated.
	//
	// Nothing is emitted and nothing is drawn while s_saveConfirmArmed is false — nothing above
	// this in the frame has anything to do with s_saveConfirmArmed, so an unarmed frame costs
	// exactly what it cost before 12.3.
	if (s_saveConfirmArmed) {
		const unsigned confirmFirst = s_used;
		drawConfirmPrompt();
		const unsigned confirmCount = s_used - confirmFirst;
		if (confirmCount > 0) {
			textBind();
			C3D_DrawArrays(GPU_TRIANGLES, confirmFirst, confirmCount);
			metricsCountDraw(confirmCount, APSIS_TOP_W * APSIS_TOP_H);

			// Re-bind the atlas: the palette below reads sprites and ATLAS_WHITE off it, and
			// textBind above left unit 0 pointed at the font instead.
			atlasBind();
		}
	}

	// -- bottom screen: the palette -------------------------------------------------
	//
	// C20 (7.5). On a frame where nothing the palette is drawn from has moved, everything
	// below is skipped: no vertices are generated, no draw call is issued, no pixels are
	// counted, and — decided one level up, in screenBeginFrame — the target is not even
	// cleared. The panel keeps the picture it already has.
	//
	// s_paletteVerts goes to ZERO on such a frame rather than holding its last value. It is
	// documented as "vertices emitted on the last frame" and a skipped frame emitted none;
	// leaving it at 156 would be the counter denying that the skip happened, on the one
	// screen that has no console to contradict it.
	if (screenDrawOnBottom()) {
		setProjection(APSIS_BOT_W, APSIS_BOT_H);

		const unsigned palFirst = s_used;
		drawPalette();
		const unsigned palCount = s_used - palFirst;

		C3D_DrawArrays(GPU_TRIANGLES, palFirst, palCount);
		metricsCountDraw(palCount, APSIS_BOT_W * APSIS_BOT_H);

		s_paletteVerts = (int)palCount;

		// Recorded only where the drawing really happened, so a frame that was owed a redraw
		// and somehow did not get one cannot mark itself clean.
		s_palDrawn = paletteState();
	} else {
		s_paletteVerts = 0;
	}

	s_canvasVerts = (int)canvasCount;
}

void editorExit(void)
{
	// 7.4c. FIRST, before anything is torn down. The save worker is holding a FILE* and writing
	// out of a static in scene/craftstore.c; letting the process exit out from under it is how a
	// craft file ends up half-written, and it is exactly the case the player creates by pressing
	// L and then START. Bounded by the operation itself — ~50 ms, once, on the way out.
	craftStoreWait();

	if (s_vbo) {
		linearFree(s_vbo);
		s_vbo = NULL;
	}
	textExit();
	atlasExit();
	shaderProgramFree(&s_program);
	if (s_dvlb) {
		DVLB_Free(s_dvlb);
		s_dvlb = NULL;
	}
}
