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
#include "scene/config.h"
#include "scene/worldstore.h"
#include "gfx/partdraw.h"
#include "sim/camera.h"
#include "sim/craft.h"
#include "sim/mechanics.h"   // LEG PREVIEW (P14): MECH_LEG_REACH / MECH_LEG_SPREAD
#include "sim/placement.h"
#include "sim/part.h"
#include "sim/stagelist.h"
#include "sim/canvasmap.h"
#include "sim/uilayout.h"
#include "sim/vec2.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Layout constants.
//
// THE PART BROWSER — the TOP screen.
//
// The 7.2 layout put the build canvas on top and a palette drawer on the bottom,
// which meant the player manipulated the rocket through a pane of glass: the craft
// was drawn above the stylus, on a screen the stylus could not reach. 13.x swaps
// them. The BOTTOM screen is now the canvas, full time and WYSIWYG — what the
// stylus touches is what moves — and the TOP screen is the part browser:
//
//   * a slim CATEGORY RAIL down the left edge, one entry per category any part
//     declares (`category` in data/parts.txt), and
//   * a GRID of the open category's parts filling the rest of the screen.
//
// Only the bottom screen is touch-sensitive, so the browser is button-driven:
// UP/DOWN walk the rail, A opens the highlighted category, UP/DOWN/LEFT/RIGHT
// then move the cursor across the grid, A picks the part up for placement, and
// B goes back to the rail. Picking a part arms it exactly as tapping a palette
// cell always did — from there placement is the stylus's job, on the other screen.
//
// The rail is 68 px wide, which fits "COMMAND" at scale 1 with padding (7 glyphs,
// 42 px) and leaves 312 px for the grid: exactly four 66 px cells at an 8 px gap
// ((312 - 8) / 74 = 4), so the cell geometry the drawer spent 7.x pinning carries
// over unchanged — only the screen it lives on moved. H22 in HARDWARE-TESTS.md is
// whether 66 px is still a comfortable target; on the top screen it is no longer
// a stylus target at all, which retires the question rather than answering it.
// ---------------------------------------------------------------------------

#define RAIL_X         4.0f
#define RAIL_W        68.0f
#define RAIL_Y         8.0f      // top of the first entry, top-origin like the touch layout
#define RAIL_ENTRY_H  28.0f
#define RAIL_GAP       6.0f

#define GRID_X   (RAIL_X + RAIL_W + 8.0f)
#define GRID_Y   8.0f
#define GRID_W   ((float)APSIS_TOP_W - GRID_X - 8.0f)
#define GRID_H   ((float)APSIS_TOP_H - GRID_Y * 2.0f)
#define GRID_CELL 66.0f
#define GRID_GAP  8.0f
#define GRID_BORDER 2.0f
#define GRID_ICON_PAD 8.0f

// GESTURES (P4) — the label band under each grid cell's icon.
//
// The icon keeps the top GRID_CELL - LABEL_BAND_H of the cell (uiDrawSprite centres
// within whatever rect it is given, so shrinking the rect shrinks and re-centres the
// art without a new layout rule), and the bottom band carries up to two lines of
// scale-1 text: the part LABEL, then — only if it fits — its size as "2X4".
//
// THE TRUNCATION RULE, stated because it is a rule and not an accident: a label is
// cut at the last WHOLE glyph that fits inside the cell with LABEL_TEXT_PAD on each
// side, and nothing marks the cut. No ellipsis glyph exists to mark it with — the
// font sheet is ASCII 32..126 and "…" is not in it — and spending three dots' width
// of the budget on decoration would truncate one character earlier for no
// information. Truncation touches the DRAWN string only; saves and the craft model
// always see the full id.
//
// At scale 1 the font advances 6 px per glyph, so 58 usable px hold 9 glyphs —
// exactly HALF TANK, which is why the cell is 66 px. DOCKING PORT (12) cuts to
// DOCKING P; ugly at the ninth glyph, honest, and documented rather than hidden.
//
// The SIZE line is omitted entirely unless both dimensions are whole metres AND the
// text fits: KESTREL is 2.0 x 1.5 m and "2X1.5" is a lie about node pitch, while a
// truncated size would be two wrong numbers instead of none.
#define LABEL_BAND_H   24.0f    // two 12 px font lines, floor to ceiling
#define LABEL_TEXT_PAD  4.0f

// The categories the rail knows, in display order. A category with no parts does not
// appear; a part whose category is not listed here falls back to UTILITY (the parser's
// default too), so data can never name a rail entry this file cannot draw.
static const struct { const char *id; const char *label; } CATS[] = {
	{ "command", "COMMAND" },
	{ "tanks",   "TANKS"   },
	{ "engines", "ENGINES" },
	{ "utility", "UTILITY" },
};
#define CATS_COUNT ((int)(sizeof CATS / sizeof CATS[0]))
#define CAT_MAX    CATS_COUNT

// The canvas — now the BOTTOM screen, full time. 12 pixels per metre puts a 26 m x 20 m
// build area on the 320 px screen, which holds the two-stage stack the flight scene
// already flies with room around it.
#define CANVAS_PPM      12.0f
#define CANVAS_GRID_M    2.0f
#define CANVAS_LINE      1.0f    // grid line thickness, pixels
#define CANVAS_AXIS      2.0f    // the two through-origin lines are drawn heavier
#define CANVAS_GROUND_Y 24.0f    // the regolith band's top edge, pixels from the bottom

// LAUNCHPAD/VAB (P3): the interior backdrop's girder columns, in absolute canvas
// pixels. Fixed numbers, deliberately NOT derived from the screen size — the interior
// is furniture, and furniture that reflows with the display is furniture nobody drew.
#define VAB_GIRDER_COUNT 5
#define VAB_GIRDER_X0   40.0f
#define VAB_GIRDER_STEP 64.0f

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
// which is upwards. The whole bottom screen is touchable again now that the palette has
// moved to the top one, so the reachable band is back to everything the 7.1 layout had:
// -4.0 m below the datum and +14 m above it.
#define CANVAS_ORIGIN_Y 48.0f

// ---------------------------------------------------------------------------
// GESTURES (P4) — zoom and pan on the build canvas.
//
// THE HONEST PART FIRST: two-finger pinch is IMPOSSIBLE on this hardware. The 3DS
// touch panel is resistive and reports ONE point — libctru's touchPosition has a
// single px/py, and two fingers on the glass average to one midpoint somewhere
// between them (sim/camera.h's Phase 3.6 note says the same for the flight scene).
// Any "pinch" here would be faked from one finger plus imagination, so it is not
// built. What IS built, deliberately boring:
//
//   * ZOOM — a two-button cluster on the canvas' bottom-right edge (+ above −),
//     touch only. One tap is one step of √2 in or out, clamped to
//     CANVAS_PPM_MIN..CANVAS_PPM_MAX pixels per metre. A ratio per step rather
//     than a fixed step because the same argument camera.c makes for its exp()
//     zoom applies at editor scale too: equal RATIOS feel equal, equal steps pile
//     up at one end of the range. Three taps from CANVAS_PPM reach either clamp.
//   * PAN — pen-down on empty canvas with NO part armed (s_selPart < 0) drags the
//     view instead of doing nothing. Content follows the finger. A tap is a pan of
//     zero pixels and changes nothing; an armed part still places exactly as
//     before; grabbing a placed part still moves the part, never the view.
//
// ZOOM ANCHORS THE DATUM, not the screen centre: s_viewX/s_viewY do not move when
// s_cam.mpp does. The datum is where the root part lives, and a rocket grows
// upward from its root — scaling about anything else slides the build out from
// under itself, which reads as a bug even though it is only a centre. Pan exists
// precisely so the player can bring far parts back.
//
// PAN CLAMPS SO THE DATUM CANNOT LEAVE THE SCREEN: the view origin is held inside
// a ZOOM_PAN_MARGIN border on every side. A datum pinned on-screen guarantees the
// root is always findable, which is the one thing a build editor must never lose;
// anything stricter would put an arbitrary fence around a big build.
//
// WHO OWNS WHAT: s_cam.mpp stays the single source of truth for scale (partDrawBuild
// divides by it), and s_viewX/s_viewY are where craft (0,0) currently sits in GPU
// pixels. s_cam.pos NEVER MOVES after init — see the GESTURES note in editorInit
// for why that is load-bearing, not lazy.
// ---------------------------------------------------------------------------

#define CANVAS_PPM_MIN   6.0f    // widest: the whole 26 m build area fits twice over
#define CANVAS_PPM_MAX  24.0f    // closest: a 0.5 m decoupler is 12 px of stylus target
#define CANVAS_ZOOM_STEP 1.4142135623730951f   // √2 — equal-ratio steps, see above

#define ZOOM_BTN_SIZE   26.0f
#define ZOOM_BTN_MARGIN  6.0f    // clear of the screen's right edge...
#define ZOOM_BTN_GAP      6.0f   // ...and of the ground band below
#define ZOOM_BTN_GLYPH   6.0f    // half-length of the +/− bars
#define ZOOM_BTN_GLYPH_T 1.0f    // half-thickness of them

// LAUNCH (P15). The button that flies what is on the canvas, top-right of the bottom
// screen — the one corner nothing else claims (zoom cluster owns bottom-right above
// the ground band, staging panel the left gutter, toast bar the other corner).
//
// It is a REQUEST, not a scene switch: main.c owns the loop and no scene may tear the
// shader/atlas down mid-frame (scene/editor.h), so tapping LAUNCH does what L always
// did — craftStoreBeginSave, worker, toast — and only when the save COMPLETES does
// s_wantLaunch rise for main.c to hand control to the world. That order is load-bearing:
// worldInit loads sdmc craft.txt fresh (world.c), so launching before the worker finished
// would fly the PREVIOUS build; and the save's own 13.1 semantics (world.sav deleted on
// save) are exactly "fly the rocket I am looking at". An empty canvas is NOT an
// error: it saves header-only, which reads back as no save, so LAUNCH flies the
// demo stack the world scene has always shown with an empty card. Only a genuinely
// busy worker (save/load already running) refuses, with the amber toast.
#define LAUNCH_W      78.0f
#define LAUNCH_H      28.0f
#define LAUNCH_MARGIN  6.0f

// How far inside the screen the DATUM may be pushed while panning. 16 px is a
// thumb-width of the datum still visibly on-screen at any zoom.
#define ZOOM_PAN_MARGIN 16.0f

// ---------------------------------------------------------------------------
// 7.3 — the staging panel
//
// It rides the BOTTOM screen's left edge as an overlay now. On the 7.2 layout it lived in
// the top screen's left gutter because that was the one strip the stylus provably could
// not reach; with the canvas ON the touch screen there is no gutter, so the panel pays
// rent instead: a tap on a row selects it (which is how the D-pad used to walk the rows,
// and the D-pad has a browser to drive now), and A still toggles the link of whichever
// row is selected. The panel is drawn AFTER the craft, so a part dragged past it slides
// under it rather than over it — the rows losing their own pixels behind a carried part
// would be worse than the part being briefly obscured.
//
// Rows are drawn BOTTOM-UP: row 0 — the first to fire — sits at the bottom, under the rows
// that follow it, the same way the stage it separates sits at the bottom of the rocket. A
// list that ran the other way would have the panel and the craft disagreeing about which end
// is the business end.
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
// RE-COUNTED for 13.x, because the screens swapped. The same sum at the current caps:
// browser rail 4 x (6 background + 24 outline) = 120, browser grid 8 visible cells x
// (6 background + 24 outline + 6 icon) = 288, canvas grid ~180, 160 x 6 parts, staging
// 192, selection and ghost 30, toast 6 = 1,856 — and LAUNCHPAD/VAB (P3) adds the 11
// flat backdrop quads = 66 vertices drawn behind the grid, for **1,922**. 2048 still
// clears it. The browser
// span and the canvas span share this one buffer even though they land on different
// screens: the bottom-screen run is appended after the top-screen run within a single
// frame, so it is the TOTAL that has to fit, not the larger of the two.
//
// RE-COUNTED AGAIN for GESTURES (P4), because three terms grew:
//
//   * The browser grid's true worst case is 16 visible cells, not 8 — a 224 px panel
//     with a 74 px stride catches parts of four rows at the edges (uiPaletteVisible's
//     half-open range), and GESTURES adds a 6-vertex label PLATE to every cell, so a
//     cell costs 42 now: 16 x 42 = **672**.
//   * The zoom cluster adds 2 x (6 background + up to 12 glyph bars) = **36**.
//   * The canvas grid is walked from the LIVE view origin now, and at CANVAS_PPM_MIN
//     a 320 px screen crosses ~28 verticals and ~19 horizontals: **~300**, not ~180.
//
// The rest stands: rail 120, backdrop 66, 160 x 6 parts 960, staging 192, selection +
// ghost 30, toast 6. Total **2,382** — over what 2048 can hold, so the budget moves to
// the next power of two. 4096 vertices is 80 KB of linear memory, which the heap this
// scene allocates from does not notice.
//
// 12.3 adds one more term below, kept SEPARATE from MAX_VERTS_ATLAS above rather than
// folded in — see the comment on CONFIRM_MAX_VERTS for why.
//
// LEG PREVIEW (P14) RE-COUNTS THE SUM once more: every placed leg part now emits its
// deployed-pose ghost beside the packed sprite — two struts and two foot pads, four
// quads, six vertices each, the same shape the flight scene draws (LEG DEPLOY block in
// scene/world.c) — so the worst case grows by CRAFT_PART_MAX x 24 = 3,840 for a craft
// that is nothing but legs. 2,382 + 3,840 = **6,222**, over what 4096 holds, so the
// budget moves to the next power of two: 8192 vertices is 160 KB of linear memory,
// which the heap this scene allocates from still does not notice. A craft of all legs
// is absurd; a budget that silently assumes it never happens is worse.
#define MAX_VERTS_ATLAS 8192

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

// Centred on the BOTTOM screen (both are 240 tall) because that is where the craft being
// asked about lives — the part browser is on the top screen and has nothing to do with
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

// THE BROWSER'S LABELS — a second font term for the same reason the confirm prompt has
// one: the rail's category names come from the font texture, not the atlas. No shadow
// pass: STAR white on the VOID the target is cleared to is about 18:1, so the labels are
// legible without paying double vertices for it. CAT_MAX entries of up to 16 glyphs each,
// one run per entry.
//
// GESTURES (P4) adds the grid cells to the same span (same texture, same rule): up to
// GRID_CELLS_VISIBLE_MAX cells x (a 9-glyph truncated label — see LABEL_BAND_H for why
// nine — plus a size line that cannot exceed 8) glyph runs. The budget assumes every
// cell draws both lines at full length; a real frame usually draws less.
#define GRID_CELLS_VISIBLE_MAX 16
#define BROWSER_TEXT_MAX   (((CAT_MAX * 16) + \
                             (GRID_CELLS_VISIBLE_MAX * (9 + 8))) * 6)

#define MAX_VERTS (MAX_VERTS_ATLAS + CONFIRM_MAX_VERTS + BROWSER_TEXT_MAX)

// ---------------------------------------------------------------------------
// 7.2 — the stylus, restated for 13.x
//
// The canvas and the touch surface are the SAME SCREEN now, which is the whole point of
// the swap: what the stylus touches is what moves, and the mapping is the identity — one
// touch pixel is one canvas pixel, nothing scaled, nothing inset. The 7.2 layout needed a
// 40 px inset because the craft was drawn on the 400 px screen while the stylus ranged
// over the 320 px one; that mismatch, and the pane-of-glass feel it forced, is gone.
// ---------------------------------------------------------------------------

// How near a node pair has to be, in METRES, before a drop snaps to it. 0.6 m is 7 px at
// CANVAS_PPM, a little under half a palette cell's icon - close enough that a snap is
// clearly the join the player was aiming at, far enough that a resistive panel's jitter
// does not lose it.
//
// GESTURES (P4): deliberately still METRIC at every zoom. In pixel terms the radius
// shrinks to ~3.6 px at CANVAS_PPM_MIN and grows past the screen at CANVAS_PPM_MAX,
// but a snap that reached further in CRAFT terms when zoomed out would place joins
// the player never aimed at — the radius is a statement about rockets, not about
// screens, so zoom does not amend it.
#define SNAP_RADIUS_M 0.6f

// One press of X turns the part 15 degrees. Twenty-four presses is a full turn, and the
// three angles that matter — 90, 180, 270 — are all reachable exactly.
#define ROT_STEP_RAD 0.261799388f

static int             s_locProjection;

static Vertex  *s_vbo;
static unsigned s_used;

static PartTable s_parts;

// Resolved ONCE at init, exactly as world.c does it: atlasSpriteIndex is a strcmp over
// the manifest and has no business in a frame.
static int s_paletteSprite[PART_TABLE_MAX];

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

// The part the player last picked in the browser grid, kept after the drag ends so a
// second drag from empty space still knows what to place. -1 for none.
static int s_selPart = -1;

// The placed part the player last touched, for rotate and mirror. -1 for none.
static int s_selSlot = -1;

// ---- GESTURES (P4) state ----------------------------------------------------------------

// Where craft (0,0) currently sits on the bottom screen, in GPU pixels (bottom-left
// origin). The home view is the datum's old fixed spot; at those values every mapping
// below is bit-for-bit the pre-P4 arithmetic (pinned by tests/test_canvasmap.c), which
// is what keeps placement behaviour byte-compatible until the player actually zooms
// or pans.
static float s_viewX = APSIS_BOT_W * 0.5f;
static float s_viewY = CANVAS_ORIGIN_Y;

// A live pan gesture. Grabbed-onset touch pixels and the view they were holding, so
// the view follows the DELTA rather than accumulating per-frame rounding — a slow
// drag across two hundred frames must not drift two hundred roundings.
static bool  s_panDrag;
static float s_panGrabX, s_panGrabY;
static float s_panFromX, s_panFromY;

// ---- the part browser's state ----------------------------------------------------------

// The category tables, built once at init from what the parsed table actually contains.
// s_catOf maps a table index to a rail row; s_catParts is the inverse — the table indices
// of one category, in file order, which is also draw order.
static int s_catCount;                          // categories with at least one part
static int s_catRow[CAT_MAX];                   // rail row -> index into CATS
static int s_catOf[PART_TABLE_MAX];             // table index -> rail row
static int s_catParts[CAT_MAX][PART_TABLE_MAX]; // rail row -> table indices
static int s_catPartCount[CAT_MAX];

// Where the player is in the browser. s_gridOpen false is the rail; true is the open
// category's grid. s_gridSel indexes the OPEN category's list, and s_scroll scrolls it.
static int  s_catSel;
static bool s_gridOpen;
static int  s_gridSel;

// The grid as a uiPaletteLayout, so every scroll/cull/hit promise tests/test_uilayout.c
// already pins applies to it unchanged.
static UiPaletteLayout s_grid;
static float           s_scroll;

// Moves s_scroll so the cursor's cell is on the grid. The cell rect is taken at scroll 0
// — panel-space, where the layout puts it — and the scroll is clamped so the cell's top
// is not above the panel's top nor its bottom below the panel's bottom. A cell that
// already fits moves nothing.
static void gridReveal(void)
{
	const int n = s_catPartCount[s_catSel];
	UiRect r;
	if (!s_gridOpen || s_gridSel < 0 || s_gridSel >= n ||
	    !uiPaletteItemRect(&s_grid, n, s_gridSel, 0.0f, &r))
		return;

	const float panel_top    = s_grid.y;
	const float panel_bottom = s_grid.y + s_grid.h;
	const float min_scroll   = r.y + r.h - panel_bottom;   // keep the bottom on the grid
	const float max_scroll   = r.y - panel_top;            // keep the top on the grid
	s_scroll = uiPaletteScrollClamp(&s_grid, n,
	                                s_scroll < min_scroll ? min_scroll
	                                : (s_scroll > max_scroll ? max_scroll : s_scroll));
}

// ---------------------------------------------------------------------------
// C20 (7.5) — what the bottom screen is a function of
//
// gfx/screen.h holds the mechanism and the two-frames-per-change argument. This is the
// scene's half of the contract: the exhaustive list of state the CANVAS span reads, so
// that "nothing on the bottom screen changed" is a comparison of values rather than a
// guess. It is written as a struct and compared as a whole deliberately — adding a thing
// to the canvas means adding a field here, and a field that is never assigned shows up as
// a canvas that stops updating, which is a visible bug rather than a silent one.
//
// The canvas is where the interaction lives now, so during a drag almost nothing skips:
// the ghost moves every frame the pen does. That is correct, not a regression — the skip
// exists for the IDLE editor, where nothing below moves for minutes at a time.
//
// What is deliberately NOT here: everything on the TOP screen. The browser changes when
// the D-pad says so and is otherwise static, but it redraws every frame regardless — its
// span is a couple of hundred vertices, and giving the top target a skip of its own would
// mean teaching gfx/screen.c a second dirty flag for one cheap span.
typedef struct {
	int   craftCount;
	int   selSlot;
	int   selPart;
	int   stageRow;
	int   toast;
	int   toastKind;
	bool  penDown;
	int   dragPart;
	int   dragSlot;
	bool  haveSnap;
	float ghostX, ghostY;
	float snapX, snapY;
	// GESTURES (P4): the view is canvas state now. A zoom or a pan changes every pixel
	// of the grid, so it has to be in this list or an idle-looking editor would keep
	// showing the old view for free.
	float viewX, viewY;
	float zoomMpp;
} CanvasState;

static CanvasState canvasState(void);   // defined below, once the toast state exists

// Seeded with values the real state cannot hold, so the first update always marks dirty
// and the first frame always draws, without a separate "have we drawn yet" flag.
static CanvasState s_canvasDrawn = {
	-1, -1, -1, -1, -1, -1, false, -1, -1, false, 0.0f, 0.0f, 0.0f, 0.0f,
	-1.0f, -1.0f, -1.0f
};

// Placed-part sprites that actually generated geometry on the last drawn frame. The other
// half of 7.5 — "only what is visible generates geometry" — checkable from outside.
static int s_palCellsDrawn;

// A fixed camera over the build area, so the placed parts go through the SAME batcher the
// flight scene uses (gfx/partdraw.h, whose header names the build editor as one of the
// three callers it exists for). It never pans and never zooms — it is set once at init so
// that craft-space (0,0) lands on the canvas origin and one metre is CANVAS_PPM pixels.
//
// GESTURES (P4) AMENDED THE SECOND SENTENCE, and the first is now the whole point:
// s_cam.pos NEVER MOVES after init. sim/camera.h's cameraUp() is the RADIAL direction of
// pos — a camera at (5, 6) looks up a 40-degree slope, not straight up — which is exactly
// right for orbiting a planet and exactly wrong for a build canvas: panning by moving pos
// would TILT the rocket as it slid. So zoom writes s_cam.mpp only, pan lives in
// s_viewX/s_viewY, and partDrawBuild's `origin` argument carries the view offset instead
// (canvasDrawOrigin below). With pos pinned to the +y axis, up stays (0,1) and right stays
// (1,0) for the life of the scene.
static Camera s_cam;

// Live scale, in pixels per metre, derived from the one authoritative value: s_cam.mpp
// (metres per pixel) is what partDrawBuild divides by, so this exists so no call site can
// spell 1/mpp slightly differently from another.
static float canvasPpm(void)
{
	return (float)(1.0 / s_cam.mpp);
}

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

// The C20 comparison, defined here because it reads the toast state above. See the
// CanvasState block for what each field is and why the list is exhaustive.
static CanvasState canvasState(void)
{
	CanvasState s;
	s.craftCount = s_craft.count;
	s.selSlot    = s_selSlot;
	s.selPart    = s_selPart;
	s.stageRow   = s_stageRow;
	s.toast      = s_toast;
	s.toastKind  = (int)s_toastKind;
	s.penDown    = s_penDown;
	s.dragPart   = s_dragPart;
	s.dragSlot   = s_dragSlot;
	s.haveSnap   = s_haveSnap;
	s.ghostX     = s_ghost.x;
	s.ghostY     = s_ghost.y;
	s.snapX      = s_snap.offset.x;
	s.snapY      = s_snap.offset.y;
	s.viewX      = s_viewX;
	s.viewY      = s_viewY;
	s.zoomMpp    = (float)s_cam.mpp;
	return s;
}

// 12.3 — THE OVERWRITE CONFIRMATION.
//
// L used to save straight over sdmc:/apsis/craft.txt on the press, no matter what was already// in the slot — fine for the FIRST save, where there is nothing to lose, and silently wrong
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

// ---------------------------------------------------------------------------
// 13.x — THE SELECT MENU.
//
// SELECT opens a small menu over the canvas: RESUME, SOUND, METRICS, QUIT TO TITLE.
// It is the editor's way back to the title without reaching for START's meaning
// ("leave, and close the CSV"), and its way to the same settings flight's pause
// menu carries — scene/config.c is shared, so a change here IS a change there.
//
// While it is open the pad belongs to the menu: nothing reaches the canvas, the drag
// state freezes exactly as it was, and the bottom screen draws the panel instead of
// the canvas span. QUIT is a request like world.c's s_wantExit — main.c owns the
// loop, so the scene raises a flag and main.c breaks on it at the top of the next
// frame.
// ---------------------------------------------------------------------------
static bool s_menuOpen;
static int  s_menuSel;
static bool s_wantTitle;

// LAUNCH (P15) state. s_launchPending spans the save-worker window (tap → CRAFTSTORE_OK);
// only completion promotes it to the request main.c reads. A failed save drops it —
// flying a stale craft because SD hiccuped would be worse than not flying.
static bool s_wantLaunch;
static bool s_launchPending;

#define SELMENU_COUNT 4
#define SELMENU_X     60.0f
#define SELMENU_W    200.0f
#define SELMENU_H     40.0f
// Four rows instead of three: TOP moved up from 40, STEP down from 64 and H
// from 44 so the stack still fits APSIS_BOT_H with margin (20 + 54*3 + 40 =
// 222) AND leaves every readout its gap: the volume line sits 2 px under the
// SOUND row and the metrics line 4 px under the last, and both clear the next
// button's two-pixel outline. The touch hitboxes are these same numbers.
#define SELMENU_TOP   20.0f
#define SELMENU_STEP  54.0f

static const char *const s_selMenuRow[SELMENU_COUNT] = {
	"RESUME",
	"SOUND",
	"METRICS",
	"QUIT TO TITLE",
};

// Text scales for the menu's rows and its volume readout — the same sizes the title's
// buttons use, so the two menus read as the same control.
#define MENU_SCALE 2.0f
#define HINT_SCALE 1.0f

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
// Init
// ---------------------------------------------------------------------------

bool editorInit(void)
{
	// LAUNCH (P15): statics outlive the scene — a title→build return inside one
	// process re-enters here with the last flight's flags still set, and a stale
	// s_wantLaunch would re-launch the moment main.c looked at it.
	s_wantLaunch    = false;
	s_launchPending = false;

	// 1.0.1. The shader belongs to screen.c and outlives every scene — see screenShader
	// in gfx/screen.h for the Old 3DS crash that came of each scene owning its own.
	s_locProjection =
		shaderInstanceGetUniformLocation(screenShader()->vertexShader, "projection");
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

	// THE BROWSER IS THE PART TABLE, grouped by category. The rail shows only categories
	// that have parts, in CATS order; each part is filed under exactly one. A part whose
	// category names nothing in CATS falls back to UTILITY — the same fallback the parser
	// applies — so an unlisted id can only ever move a part between two existing rows,
	// never lose it between the table and the browser.
	s_catCount = 0;
	for (int k = 0; k < CATS_COUNT; k++) {
		int n = 0;
		for (int i = 0; i < s_parts.count; i++)
			if (strcmp(s_parts.part[i].category, CATS[k].id) == 0)
				n++;
		if (n > 0)
			s_catRow[s_catCount++] = k;
	}

	for (int i = 0; i < s_parts.count; i++) {
		s_paletteSprite[i] = atlasSpriteIndex(s_parts.part[i].sprite);
		if (s_paletteSprite[i] < 0)
			return false;   // the manifest is stale — re-run tools/gen_atlas.py

		int row = -1;
		for (int u = 0; u < s_catCount && row < 0; u++)
			if (strcmp(s_parts.part[i].category, CATS[s_catRow[u]].id) == 0)
				row = u;
		if (row < 0)
			for (int u = 0; u < s_catCount; u++)
				if (strcmp(CATS[s_catRow[u]].id, "utility") == 0)
					row = u;
		if (row < 0)
			return false;   // an unknown category and no UTILITY row to fall back to

		s_catOf[i] = row;
		s_catParts[row][s_catPartCount[row]++] = i;
	}

	craftInit(&s_craft, &s_parts);

	// The fixed build camera. Its position is chosen so that craft-space (0,0) projects
	// onto the canvas origin — the point where the ground line meets the vertical axis —
	// rather than onto the middle of the screen, which is where partDrawBuild puts the
	// camera's own position. Half the screen height minus the ground datum, converted to
	// metres, is exactly that offset.
	//
	// GESTURES (P4): "fixed" now means POSITION-fixed, not zoom-fixed — see the s_cam
	// block above for why pos must never move (cameraUp tilts with it) and where pan went
	// instead. The clamps open from their old degenerate value to the P4 range; the +/−
	// cluster steps between them and nothing else may write s_cam.mpp.
	s_cam.pos     = wv(0.0, (double)canvasCamPosY((float)APSIS_BOT_H,
	                         CANVAS_PPM, CANVAS_ORIGIN_Y));
	s_cam.mpp     = 1.0 / (double)CANVAS_PPM;
	s_cam.mpp_min = 1.0 / (double)CANVAS_PPM_MAX;   // closest: most px per metre
	s_cam.mpp_max = 1.0 / (double)CANVAS_PPM_MIN;   // widest: fewest px per metre
	s_cam.r_min   = 0.0;
	s_cam.r_max   = 1.0e9;
	s_cam.floor_fn        = NULL;
	s_cam.floor_ctx       = NULL;
	s_cam.floor_clearance = 0.0;
	s_cam.screen_w = APSIS_BOT_W;
	s_cam.screen_h = APSIS_BOT_H;

	s_grid.x      = GRID_X;
	s_grid.y      = GRID_Y;
	s_grid.w      = GRID_W;
	s_grid.h      = GRID_H;
	s_grid.cell_w = GRID_CELL;
	s_grid.cell_h = GRID_CELL;
	s_grid.gap    = GRID_GAP;
	s_scroll      = 0.0f;
	s_catSel      = 0;
	s_gridOpen    = false;
	s_gridSel     = 0;

	// LAST, because it takes the console away. Everything above it can still fail with a
	// printf visible behind it; nothing below it can.
	if (!screenInitBottomTarget())
		return false;

	return true;
}

int editorCategoryCount(void) { return s_catCount; }
int editorCanvasVerts(void)  { return s_canvasVerts; }
int editorBrowserVerts(void) { return s_paletteVerts; }
int editorPartCount(void)    { return s_craft.count; }
int editorPlacedVerts(void)  { return s_placedVerts; }
int editorGhostVerts(void)   { return s_ghostVerts; }
int editorSelectedSlot(void) { return s_selSlot; }

int editorStageCount(void)   { return s_stages.count; }
int editorStageRow(void)     { return s_stageRow; }
int editorStageVerts(void)   { return s_stageVerts; }
int editorStagePresses(void) { return stageListActivationCount(&s_stages); }

int editorToastVerts(void)   { return s_toastVerts; }

int      editorCanvasCells(void) { return s_palCellsDrawn; }
unsigned editorCanvasSkips(void) { return screenBottomSkips(); }

bool editorWantsTitle(void) { return s_wantTitle; }

// LAUNCH (P15): read by main.c after editorExit, same contract as editorWantsTitle —
// a request, not an exit. True only once the save that guarantees worldInit loads
// THIS craft has completed.
bool editorWantsLaunch(void) { return s_wantLaunch; }

// ---------------------------------------------------------------------------
// Input — 7.2
// ---------------------------------------------------------------------------

static void dragEnd(void)
{
	s_dragPart = -1;
	s_dragSlot = -1;
	s_haveSnap = false;
	s_panDrag  = false;   // GESTURES (P4): B and R cancel a pan the same as a drag
}

// Which staging row the pen is on, or -1. The rows live in GPU space (origin bottom
// left, see drawStages) and the touch panel reports top-left, so the row's band is
// flipped here once rather than the panel being asked to reach.
static int stageRowHit(float tx, float ty)
{
	if (s_stages.count <= 0)
		return -1;

	const int rows = (s_stages.count < STAGE_ROWS_MAX) ? s_stages.count : STAGE_ROWS_MAX;
	const float gy = (float)APSIS_BOT_H - ty;   // touch y -> GPU y

	for (int k = 0; k < rows; k++) {
		const float y0 = STAGE_PANEL_Y + (float)k * (STAGE_ROW_H + STAGE_ROW_GAP);
		if (gy >= y0 && gy <= y0 + STAGE_ROW_H &&
		    tx >= STAGE_PANEL_X && tx <= STAGE_PANEL_X + STAGE_PANEL_W)
			return k;
	}
	return -1;
}

// ---------------------------------------------------------------------------
// GESTURES (P4) — zoom and pan plumbing.
// ---------------------------------------------------------------------------

// The view origin is clamped so the DATUM can never leave the screen (the GESTURES
// banner gives the reasoning). Runs after every pan delta and every zoom step, because
// a zoom changes how many pixels a metre is and can push an in-bounds datum out of
// bounds by itself. The bottom bound clears the regolith band as well as the screen
// edge: the grid's horizontals stop at the band's top edge, so a datum parked inside
// the band would sit on screen while its own axis line was culled — on paper findable,
// in practice invisible.
static void clampCanvasView(void)
{
	if (s_viewX < ZOOM_PAN_MARGIN)                       s_viewX = ZOOM_PAN_MARGIN;
	if (s_viewX > APSIS_BOT_W - ZOOM_PAN_MARGIN)         s_viewX = APSIS_BOT_W - ZOOM_PAN_MARGIN;
	if (s_viewY < CANVAS_GROUND_Y + ZOOM_PAN_MARGIN)     s_viewY = CANVAS_GROUND_Y + ZOOM_PAN_MARGIN;
	if (s_viewY > APSIS_BOT_H - ZOOM_PAN_MARGIN)         s_viewY = APSIS_BOT_H - ZOOM_PAN_MARGIN;
}

// One tap of the +/− cluster: √2 toward or away from the craft. dir > 0 zooms IN
// (more pixels per metre). s_cam.mpp_min/max are the clamps camera.c already defined
// the meaning of, so this mirrors cameraSetZoomRange's clamp rather than inventing a
// second one. The VIEW ORIGIN does not move here: zoom anchors the datum (banner).
// Returns whether anything changed, so the caller can keep its tick honest.
static bool editorZoomStep(int dir)
{
	const double before = s_cam.mpp;
	double mpp = (dir > 0) ? before / (double)CANVAS_ZOOM_STEP
	                       : before * (double)CANVAS_ZOOM_STEP;

	if (mpp < s_cam.mpp_min) mpp = s_cam.mpp_min;
	if (mpp > s_cam.mpp_max) mpp = s_cam.mpp_max;

	if (mpp == before)
		return false;   // already at the clamp end

	s_cam.mpp = mpp;
	clampCanvasView();
	return true;
}

// Which zoom button the pen is on: +1 for the plus, -1 for the minus, 0 for neither.
// GPU-space rects flipped into touch space once, exactly as stageRowHit does above,
// because both live in draw code's frame but get touched in the panel's frame.
static int zoomButtonHit(float tx, float ty)
{
	const float gx = tx;
	const float gy = (float)APSIS_BOT_H - ty;

	const float x1 = (float)APSIS_BOT_W - ZOOM_BTN_MARGIN;
	const float x0 = x1 - ZOOM_BTN_SIZE;

	// Minus sits just above the ground band; plus stacks on top of it. GPU y grows
	// upward, so "above" is the LARGER y band.
	const float minus_y0 = CANVAS_GROUND_Y + ZOOM_BTN_GAP;
	const float minus_y1 = minus_y0 + ZOOM_BTN_SIZE;
	const float plus_y0  = minus_y1 + ZOOM_BTN_GAP;
	const float plus_y1  = plus_y0 + ZOOM_BTN_SIZE;

	if (gx < x0 || gx > x1)
		return 0;
	if (gy >= plus_y0 && gy <= plus_y1)
		return 1;
	if (gy >= minus_y0 && gy <= minus_y1)
		return -1;
	return 0;
}

// LAUNCH (P15): pen inside the button's touch-space rect? The rect is DEFINED in
// touch space (top-left origin, like the SELECT menu rows) because it is placed from
// the screen corner, not relative to canvas geometry — no flip needed here, unlike
// the zoom buttons above.
static bool launchButtonHit(float tx, float ty)
{
	const float x1 = (float)APSIS_BOT_W - LAUNCH_MARGIN;
	const float x0 = x1 - LAUNCH_W;
	const float y0 = LAUNCH_MARGIN;
	const float y1 = y0 + LAUNCH_H;
	return tx >= x0 && tx <= x1 && ty >= y0 && ty <= y1;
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

// One frame of the SELECT menu, in place of every canvas interaction. Touch taps the
// buttons; the D-pad and A drive them for a hand already holding the console.
static void selMenuUpdate(u32 down)
{
	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);
	if (step) {
		s_menuSel = (s_menuSel + step + SELMENU_COUNT) % SELMENU_COUNT;
		audioPlay(AUDIO_SND_UI_TICK);
	}

	// The sound row: LEFT/RIGHT step the master volume by a tenth while it is selected.
	if (s_menuSel == 1) {
		const int vol = ((down & (KEY_RIGHT | KEY_CSTICK_RIGHT | KEY_CPAD_RIGHT)) ? 1 : 0) -
		                ((down & (KEY_LEFT  | KEY_CSTICK_LEFT  | KEY_CPAD_LEFT))  ? 1 : 0);
		if (vol != 0) {
			configSetVolume(configVolume() + 0.1f * (float)vol);
			audioPlay(AUDIO_SND_UI_TICK);
		}
	}

	// B resumes — same rule as flight's pause menu and the title's panel.
	if (down & KEY_B) {
		s_menuOpen = false;
		return;
	}

	// Touch. A tap on a row is select-and-commit; the SOUND row's left/right halves
	// step the volume down/up instead of committing anything.
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		const float fx = (float)tp.px;
		const float fy = (float)tp.py;
		if (tp.px != 0 && tp.py != 0 && fx < (float)APSIS_BOT_W && fy < (float)APSIS_BOT_H) {
			for (int i = 0; i < SELMENU_COUNT; i++) {
				const float y0 = SELMENU_TOP + SELMENU_STEP * (float)i;
				if (fy >= y0 && fy <= y0 + SELMENU_H &&
				    fx >= SELMENU_X && fx <= SELMENU_X + SELMENU_W) {
					s_menuSel = i;
					if (i == 1) {
						configSetVolume(configVolume() +
						                ((fx < SELMENU_X + SELMENU_W * 0.5f) ? -0.1f : 0.1f));
						audioPlay(AUDIO_SND_UI_TICK);
					} else {
						down |= KEY_A;   // fall through to the A handler below
					}
					break;
				}
			}
		}
	}

	if (!(down & KEY_A))
		return;

	switch (s_menuSel) {
	case 0:
		s_menuOpen = false;
		break;
	case 2:
		// METRICS flips config.txt's overlay switch — flight's pause menu row does
		// exactly the same thing, so the two scenes agree on what "metrics on" means.
		configSetMetrics(!configMetrics());
		break;
	case 3:
		s_wantTitle = true;   // a request; main.c breaks on it next frame
		break;
	default:
		break;
	}
	audioPlay(AUDIO_SND_UI_OK);
}

void editorUpdate(float dt)
{
	(void)dt;

	const u32 down = hidKeysDown();
	const u32 held = hidKeysHeld();
	const u32 up   = hidKeysUp();

	// THE SELECT MENU owns the pad while it is open. Nothing below this early return
	// runs: no key reaches the craft, no touch reaches the canvas, and the C20 comparison
	// is skipped in favour of marking dirty every frame — the panel is what draws now.
	if (s_menuOpen) {
		selMenuUpdate(down);
		screenMarkBottomDirty();
		return;
	}

	// SELECT opens it. Toggling closed happens inside selMenuUpdate (B or RESUME), so
	// SELECT only ever opens from here — one key, one direction, no double-fire.
	if (down & KEY_SELECT) {
		s_menuOpen  = true;
		s_menuSel   = 0;
		screenMarkBottomDirty();
		audioPlay(AUDIO_SND_UI_TICK);
		return;
	}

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
	// actually at, and a zeroed y. canvasTouchToCraft turned that into (0.17, 14.0) metres, roughly
	// ten metres above where the pen was, so editorFindSnap found nothing within
	// SNAP_RADIUS_M, s_haveSnap went false, and the release had no snap left to place.
	//
	// Zero is libctru's "no touch" value, written when the panel entry stops being valid, and
	// it can land in the sample one frame before KEY_TOUCH clears. So a sample with a zeroed
	// axis is treated as the panel already letting go rather than as a position: the ghost and
	// the snap simply hold whatever they had, which is where the player last really was.
	//
	// The cost is the outermost row and column of the touch panel (x == 0 or y == 0) not
	// moving the ghost. That is one pixel at each edge of a 320x240 panel, and one pixel
	// of canvas is a twentieth of the smallest part — nothing placeable lives there.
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

		const int row = stageRowHit(tx, ty);
		if (row >= 0) {
			// The staging panel. A tap selects the row; A (or a second tap) still does
			// nothing to the craft from here — linking stays on A, one key, one intent.
			s_stageRow = row;
			audioPlay(AUDIO_SND_UI_TICK);
		} else if (launchButtonHit(tx, ty)) {
			// LAUNCH (P15): canvas chrome, answered before anything the craft owns —
			// the same priority tier as the staging rows and the zoom cluster, for the
			// same reason: a control must answer even when a part could sit under it.
			//
			// It is L's save path verbatim — begin the worker now, and only its
			// COMPLETION (in the poll block below) raises s_wantLaunch, because
			// worldInit reads the file back from SD: launching on press would fly the
			// previous build. AN EMPTY CANVAS IS NOT AN ERROR: it saves header-only,
			// which craftStoreLoad reads back as "no save" — so the world scene does
			// what it has always done with no craft on the card and flies the demo
			// stack. The button never dead-ends. Only a genuinely busy worker (save/
			// load already running) refuses, with the amber toast.
			audioPlay(AUDIO_SND_UI_TICK);
			if (craftStoreBusy()) {
				toast(false);
			} else if (craftStoreBeginSave(&s_craft)) {
				s_ioLoading = false;
				toastBusy();
				s_launchPending = true;
			} else {
				toast(false);
			}
		} else {
			// GESTURES (P4): the zoom cluster is canvas CHROME, checked before anything
			// the craft owns — the same priority the staging panel's rows get above, for
			// the same reason: UI that can be covered by a dragged part still has to
			// answer when it is tapped.
			const int zb = zoomButtonHit(tx, ty);
			if (zb != 0) {
				editorZoomStep(zb);   // silent at a clamp end — see editorZoomStep
				audioPlay(AUDIO_SND_UI_TICK);
			} else {
				float mx, my;
				canvasTouchToCraftAt((float)APSIS_BOT_H, canvasPpm(), s_viewX, s_viewY,
				                     tx, ty, &mx, &my);
				const int slot = editorHitTest(&s_craft, v2(mx, my));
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
					// Empty space with a browser part already picked: place THAT one, where
					// the pen goes down. One pick places one part — the pick is spent on
					// release — so a stray tap never spawns anything until a part has been
					// deliberately chosen in the browser.
					s_dragPart = s_selPart;
					s_dragSlot = -1;
					s_ghostRot = 0.0f;
				} else {
					// GESTURES (P4). Empty space and NOTHING armed: before this phase
					// the branch did not exist — the pen simply did nothing here — so
					// pan takes exactly this slot and no other. Every armed-part and
					// placed-part path above is untouched, which is what keeps placement
					// byte-compatible at any zoom: a gesture either grabs a part or
					// moves the view, never both.
					//
					// A bare tap lands here too and pans by zero pixels; that is the
					// honest reading of "a tap on empty space does nothing".
					s_panDrag  = true;
					s_panGrabX = tx;      s_panGrabY = ty;
					s_panFromX = s_viewX; s_panFromY = s_viewY;
				}
			}
		}

		canvasTouchToCraftAt((float)APSIS_BOT_H, canvasPpm(), s_viewX, s_viewY,
		                     tx, ty, &s_ghost.x, &s_ghost.y);
		recomputeSnap();
	} else if (s_penDown && (held & KEY_TOUCH)) {
		// A torn sample holds the ghost and the snap where they were. See tvalid above.
		if (!tvalid) {
			// hold everything exactly as it was
		} else if (s_panDrag) {
			// Content follows the finger. Touch x grows right like GPU x, but touch y
			// grows DOWN while GPU y grows UP — so only the y delta flips sign. The view
			// is recomputed from the GRAB frame each time, not accumulated, so no amount
			// of panel jitter can drift the datum away from where the finger says.
			s_viewX = s_panFromX + (tx - s_panGrabX);
			s_viewY = s_panFromY - (ty - s_panGrabY);
			clampCanvasView();
		} else if (s_dragPart >= 0 || s_dragSlot >= 0) {
			canvasTouchToCraftAt((float)APSIS_BOT_H, canvasPpm(), s_viewX, s_viewY,
			                     tx, ty, &s_ghost.x, &s_ghost.y);
			recomputeSnap();
		}
	} else if (up & KEY_TOUCH) {
		// hidTouchRead reports 0,0 on the frame the pen leaves the panel, so the release
		// uses the ghost and the snap from the last frame it was down — which is the
		// position the player was looking at when they lifted it.
		if (s_dragPart >= 0) {
			if (s_craft.count == 0) {
				// The first part becomes the root, and it goes WHERE THE PEN LET GO.
				// It used to be pinned to the numeric origin "because the root defines
				// craft space" — true, but nothing in the model reads part[0]'s offset
				// as zero: every consumer walks the stored offsets, so a root at (5,3)
				// is exactly as sound as one at (0,0). Pinning it read as a bug on the
				// touch canvas: a tap anywhere put a tank somewhere else (13.x device
				// run), which is the one thing a build editor must never do.
				if (craftSetRoot(&s_craft, s_parts.part[s_dragPart].id) == 0) {
					s_craft.part[0].offset = s_ghost;
					s_craft.part[0].rot    = s_ghostRot;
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
					s_selPart = -1;   // ONE PICK, ONE PART: the pick is spent
					stagesChanged();   // a decoupler placed anywhere reorders the sequence
					audioPlay(AUDIO_SND_UI_OK);
				}
			} else {
				// FREE PLACEMENT. No node pair in range: the part goes where the pen
				// let go, as its own island. sim/placement.h says what that means at
				// flight; here it means a drop away from the rocket is a part placed,
				// not a part lost.
				const int slot = editorPlaceFree(&s_craft, s_parts.part[s_dragPart].id,
				                                 s_ghost, s_ghostRot);
				if (slot >= 0) {
					s_selSlot = slot;
					s_selPart = -1;   // one pick, one part
					stagesChanged();
					audioPlay(AUDIO_SND_UI_OK);
				}
				// A refusal (the island cap) places nothing, which is the same honest
				// silence a snap-less drop has always had.
			}
		} else if (s_dragSlot >= 0 && s_haveSnap) {
			// A move RE-PARENTS, so it can change which decoupler is deepest and therefore
			// the whole fire order — not just where a part is drawn.
			editorMove(&s_craft, s_dragSlot, &s_snap, s_ghostRot);
			stagesChanged();
			audioPlay(AUDIO_SND_UI_OK);
		} else if (s_dragSlot >= 0) {
			// FREE DETACH. Dropped with no join in reach: the piece leaves the rocket and
			// becomes its own island. The root is refused by the model — it defines craft
			// space — and a refusal changes nothing, so this stays quiet like every other
			// refused drop.
			if (editorDetach(&s_craft, s_dragSlot, s_ghost) > 0) {
				stagesChanged();   // what the staging panel shows may have changed too
				audioPlay(AUDIO_SND_UI_OK);
			}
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
		s_gridOpen = false;   // and back out of the grid to the rail, if it was open
	}

	// 7.3. The staging panel. The list has to be current BEFORE the keys are read, because
	// both of them index into it — a press acting on the row numbering from before the part
	// that was just placed would link the wrong decoupler.
	stagesSync();

	// THE PART BROWSER owns the D-pad. Rail mode: UP/DOWN walk the categories, A opens
	// one. Grid mode: the cursor moves by rows and columns of the real layout, clamped to
	// the category's part count, and A picks the part up for placement. LEFT on the
	// leftmost column goes BACK to the rail — the grid sits to the rail's right, so left
	// means "out of the grid" exactly when there is no cell to the cursor's left. B also
	// backs out from anywhere. The rail wraps (a list that stops at its end makes the
	// player press twice to get back); the grid clamps, because a cursor that fell off
	// the end of a row onto nothing is a cursor a player cannot see.
	if ((down & (KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT)) && s_catCount > 0) {
		if (!s_gridOpen) {
			const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
			                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);
			if (step != 0) {
				s_catSel = (s_catSel + step + s_catCount) % s_catCount;
				audioPlay(AUDIO_SND_UI_TICK);
			}
			if (down & KEY_DLEFT)  s_catSel = (s_catSel + s_catCount - 1) % s_catCount;
			if (down & KEY_DRIGHT) s_catSel = (s_catSel + 1) % s_catCount;
		} else {
			const int n    = s_catPartCount[s_catSel];
			const int cols = uiPaletteCols(&s_grid);
			int sel        = s_gridSel;

			// LEFT on the leftmost column goes BACK to the rail — the grid hangs off
			// the rail's right side, so left is "out of the grid" exactly when the
			// cursor has no cell to its left. The cursor keeps its row for when the
			// category is reopened (s_gridSel is re-clamped there).
			if ((down & KEY_DLEFT) && (s_gridSel % cols) == 0 && n > 0) {
				s_gridOpen = false;
				audioPlay(AUDIO_SND_UI_TICK);
			} else {
				if (down & KEY_DLEFT)  sel -= 1;
				if (down & KEY_DRIGHT) sel += 1;
				if (down & KEY_DUP)    sel -= cols;
				if (down & KEY_DDOWN)  sel += cols;
				if (sel < 0)     sel = 0;
				if (sel > n - 1) sel = n - 1;
				if (sel != s_gridSel) {
					s_gridSel = sel;
					gridReveal();
					audioPlay(AUDIO_SND_UI_TICK);
				}
			}
		}
	}

	// A in the browser: open the highlighted category, or pick up the highlighted part.
	// When a stage row is selected, A belongs to the staging link instead (its own block),
	// and B clears that selection to give A back to the browser. One key, one owner.
	if ((down & KEY_A) && s_stageRow < 0 && s_catCount > 0) {
		if (!s_gridOpen) {
			s_gridOpen = true;
			s_gridSel  = 0;
			s_scroll   = 0.0f;
			audioPlay(AUDIO_SND_UI_TICK);
		} else {
			const int n = s_catPartCount[s_catSel];
			if (n > 0) {
				s_selPart = s_catParts[s_catSel][s_gridSel];
				audioPlay(AUDIO_SND_UI_TICK);
			}
		}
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
			if (r != CRAFTSTORE_OK)
				s_launchPending = false;   // LAUNCH (P15): a failed save never flies
			// On COMPLETION and not on the keypress, because that is when the player finds
			// out whether it worked — the press only starts a worker. Nothing is played on a
			// failure: BRANDING.md allows the UI two sounds and neither of them means "no",
			// and the amber bar already says so without inventing a third.
			if (r == CRAFTSTORE_OK) {
				audioPlay(AUDIO_SND_UI_OK);

				// 13.1. A SAVED CRAFT SUPERSEDES THE SAVED FLIGHT.
				//
				// scene/world.c's worldInit restores sdmc:/apsis/world.sav FIRST and only falls
				// back to buildFreshWorld when that fails — and buildFreshWorld is the only code
				// in the game that ever reads the file this editor has just written. So once a
				// world save existed, FLY resumed the old rocket and nothing built here could
				// launch again, ever. worldExit writes that file on EVERY exit from flight, so
				// one flight was enough to close the door for good. Measured in Azahar on 1.0.2:
				// a six-part world.sav on the card and a two-part craft.txt beside it, and FLY
				// flew the six (scratchpad/bug_sav1/t016_none_top.png).
				//
				// Deleting the world here is what “I have built a new rocket” means. It is on the
				// SAVE and not on every edit because saving is the one moment the player has said
				// the design is finished — a half-finished drag must not throw away a mission. A
				// LOAD must not do it either, which is what s_ioLoading is for: R pulls the saved
				// design back in without claiming to replace anything.
				//
				// THE COST, stated rather than hidden: a flight in progress is discarded the
				// moment a new craft is saved. steve chose that over a fifth title-screen row on
				// 2026-08-19.
				if (!s_ioLoading)
					worldStoreDelete();

				// LAUNCH (P15): the save this button started is now ON THE CARD, and
				// 13.1 above has cleared any stale flight — this is the earliest frame
				// on which worldInit is guaranteed to load the craft that is on screen.
				// Raise the request; main.c breaks the scene at the top of the next
				// frame, exactly as it does for QUIT TO TITLE.
				if (s_launchPending && !s_ioLoading) {
					s_launchPending = false;
					s_wantLaunch    = true;
				}
			}
		}
	}

	// Held, not counted down, while the worker is still going: the bar has to outlast the
	// operation, and the operation has no fixed length.
	if (s_toast > 0 && s_toastKind != TOAST_BUSY)
		s_toast--;

	// Kept clamped for the same reason as at 7.1: it is the one piece of browser state
	// that moves on its own, and the grid's own clamp is what keeps it honest when a
	// category change leaves it past the end.
	s_scroll = uiPaletteScrollClamp(&s_grid, s_catPartCount[s_catSel], s_scroll);

	// C20. LAST in the update, after every key and every touch has been acted on, because
	// this is a comparison against what was last DRAWN and a mark made before any of it
	// moved would be a mark for the wrong state. Nothing below this line may change the
	// canvas. Compared field by field rather than memcmp'd: the struct has padding, and
	// padding bytes are nobody's promise.
	{
		const CanvasState now = canvasState();
		if (now.craftCount != s_canvasDrawn.craftCount ||
		    now.selSlot    != s_canvasDrawn.selSlot ||
		    now.selPart    != s_canvasDrawn.selPart ||
		    now.stageRow   != s_canvasDrawn.stageRow ||
		    now.toast      != s_canvasDrawn.toast ||
		    now.toastKind  != s_canvasDrawn.toastKind ||
		    now.penDown    != s_canvasDrawn.penDown ||
		    now.dragPart   != s_canvasDrawn.dragPart ||
		    now.dragSlot   != s_canvasDrawn.dragSlot ||
		    now.haveSnap   != s_canvasDrawn.haveSnap ||
		    now.ghostX     != s_canvasDrawn.ghostX ||
		    now.ghostY     != s_canvasDrawn.ghostY ||
		    now.snapX      != s_canvasDrawn.snapX ||
		    now.snapY      != s_canvasDrawn.snapY ||
		    now.viewX      != s_canvasDrawn.viewX ||
		    now.viewY      != s_canvasDrawn.viewY ||
		    now.zoomMpp    != s_canvasDrawn.zoomMpp)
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
	const float w   = (float)APSIS_BOT_W;
	const float h   = (float)APSIS_BOT_H;
	const float ppm = canvasPpm();

	// GESTURES (P4): the grid hangs off the LIVE view origin, not the home one — it is
	// the scale of the craft's world, so it pans and zooms with the craft. Everything
	// below this point that LOOKS like furniture (the VAB interior, the ground band)
	// deliberately does not: it is decor of the building, fixed to the glass.
	const float vx = s_viewX;
	const float vy = s_viewY;

	const float step = CANVAS_GRID_M * ppm;

	// ---------------------------------------------------------------------------
	// LAUNCHPAD/VAB (P3) — the interior the canvas hangs in.
	//
	// Until now the build canvas was bare VOID with a grid on it: a diagram, not a
	// place. FIRST in drawCanvas — so painter's order puts everything after it on
	// top — this block draws the hangar the builder stands inside: one wall wash
	// lifting the black, a dado rail splitting the wall into two tones, five
	// vertical girders at fixed pixel columns, one roof chord, and a roof that
	// loses light in three stepped bands toward the top edge.
	//
	// Everything here is a flat ATLAS_WHITE quad through fill() at a fixed pixel
	// position. No new texture — the part atlas carries part art, and BRANDING.md's
	// greys exist as vertex colours already; no animation, no allocation, and no
	// state, which is why none of it appears in CanvasState above: a value that
	// cannot change cannot make the C20 comparison wrong.
	//
	// THE LEGIBILITY CONTRACT: the grid stays the loudest thing on the screen.
	// Every quad below is Hull-family grey at alpha <= 0.16, roughly a tenth of
	// the grid ink that draws over it, and the vignette steps run back toward
	// VOID — darkening only, never lightening — so a grid line near the roof has
	// MORE contrast against its backdrop than one at the floor, not less.
	//
	// Eleven quads, sixty-six vertices; MAX_VERTS_ATLAS's accounting above carries
	// them (1,856 -> 1,922 of 2,048).
	// ---------------------------------------------------------------------------

	// The wall wash — one plane lifted off pure black, full canvas width, from
	// the ground band's top edge up.
	fill(0.0f, CANVAS_GROUND_Y, w, h, 0.227f, 0.251f, 0.286f, 0.12f);

	// The dado: a two-pixel rail across the wall. The cheapest credible
	// architecture four vertices can buy, and what makes the wash read as a WALL
	// with panels rather than as a fog.
	fill(0.0f, 138.0f, w, 140.0f, 0.541f, 0.573f, 0.620f, 0.16f);

	// The girders. Fixed columns (VAB_GIRDER_X0/STEP), not derived from the grid
	// pitch: they are structure of the BUILDING, not scale of the CANVAS, and
	// tying them to CANVAS_GRID_M would make architecture move when the grid
	// resolution next changes. They start at the ground band so nothing pokes
	// down into the regolith drawn over the bottom edge.
	for (int g = 0; g < VAB_GIRDER_COUNT; g++) {
		const float gx = VAB_GIRDER_X0 + (float)g * VAB_GIRDER_STEP;
		fill(gx - 1.5f, CANVAS_GROUND_Y, gx + 1.5f, h, 0.541f, 0.573f, 0.620f, 0.10f);
	}

	// One roof chord — the bottom member of a truss the vignette above mostly
	// eats. Enough to say "there is a roof" without drawing one.
	fill(0.0f, 214.0f, w, 216.0f, 0.541f, 0.573f, 0.620f, 0.08f);

	// The vignette, in three steps rather than a ramp. The PICA200 interpolates
	// linearly across each quad, so a smooth fade would band anyway; three
	// discrete plates read as intention where eight banded ones would read as a
	// rendering fault. VOID itself is the tint, so this can only darken.
	fill(0.0f, 150.0f, w, 190.0f, 0.024f, 0.039f, 0.078f, 0.28f);
	fill(0.0f, 190.0f, w, 218.0f, 0.024f, 0.039f, 0.078f, 0.48f);
	fill(0.0f, 218.0f, w, h,     0.024f, 0.039f, 0.078f, 0.68f);

	// Verticals, walked outwards from the datum in both directions so the line ON the
	// datum is drawn exactly once and lands exactly on it — starting from the left edge
	// and stepping across would put the axis wherever the accumulated error left it.
	// GESTURES (P4): the walk bounds come from floorf() on BOTH sides now, because a
	// panned datum is no longer w/2 and the two sides are no longer mirror images.
	// Lines outside the screen (plus one axis-width of margin) are culled below, so at
	// the default view this visits a few more indices than 13.x did but DRAWS the same
	// lines.
	for (int i = (int)floorf((0.0f - vx) / step) - 1;
	     i <= (int)floorf((w - vx) / step) + 1; i++) {
		const float x = vx + (float)i * step;
		if (x < -CANVAS_AXIS || x > w + CANVAS_AXIS)
			continue;
		const float t = (i == 0) ? CANVAS_AXIS : CANVAS_LINE;
		const float a = (i == 0) ? 0.45f : 0.16f;
		fill(x - t * 0.5f, 0.0f, x + t * 0.5f, h, 0.247f, 0.816f, 0.788f, a);
	}

	// Horizontals, walked both ways from the datum for the same reason the verticals
	// are: the datum's own line has to land exactly on the datum. They stop at the
	// ground band, because a grid drawn under the ground would be offering build space
	// that is not there — the ground band stays screen-fixed even when the grid pans
	// under it, so the cull is against the SCREEN band, not a world band.
	for (int i = (int)floorf((CANVAS_GROUND_Y - vy) / step) - 1;
	     i <= (int)floorf((h - vy) / step) + 1; i++) {
		const float y = vy + (float)i * step;
		if (y < CANVAS_GROUND_Y || y > h + CANVAS_AXIS)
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
// ---------------------------------------------------------------------------
// GESTURES (P4) — where partDrawBuild's `origin` argument has to point so that
// craft (0,0) lands on the LIVE view origin (s_viewX, s_viewY).
//
// partDrawBuild projects (origin − cam->pos) about the screen centre, dividing by
// s_cam.mpp. Solving for origin with pos PINNED at its init value gives exactly two
// terms: the view offset from screen centre converted to metres, plus pos.y to undo
// the datum offset baked into pos at init. At the home view both terms are exactly
// zero and this returns wv(0, 0) — the value every pre-P4 call site passed as a
// literal — which is the whole byte-compatibility argument for placements.
//
// Pan goes through HERE instead of through cam->pos because cameraUp() tilts with
// pos; see the s_cam block in editorInit.
static wvec2 canvasDrawOrigin(void)
{
	return wv(((double)s_viewX - (double)APSIS_BOT_W * 0.5) * s_cam.mpp,
	          s_cam.pos.y + ((double)s_viewY - (double)APSIS_BOT_H * 0.5) * s_cam.mpp);
}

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

	// origin: the view offset canvasDrawOrigin() computes — the editor's craft is not
	// in the world, it IS craft space, and the camera must not tilt with a pan (see
	// the s_cam block). editorInit places the camera so craft (0,0) is the datum.
	// GESTURES (P4): the origin carries the pan; s_cam.mpp carries the zoom.
	s_placedVerts = partDrawBuild(ps, s_craft.count, canvasDrawOrigin(), 0.0f,
	                              &s_cam, APSIS_BOT_W, APSIS_BOT_H,
	                              &s_vbo[s_used], (int)(MAX_VERTS - s_used));
	emit(s_placedVerts);
}

// ---------------------------------------------------------------------------
// LEG PREVIEW (P14) — what the gear WILL look like, drawn beside what it IS.
//
// A packed legs_small sprite says nothing about what the part is FOR: its whole working
// geometry hangs BELOW itself, and none of it exists in the atlas cell. The flight
// scene draws deployed gear as flat ATLAS_WHITE geometry (the LEG DEPLOY block in
// scene/world.c) scaled by the live animation fraction; this block draws THE SAME POSE
// at f = 1 — full extension — ghosted at 35% alpha under every PLACED leg part, so the
// builder can see where the feet will reach before committing to the mount.
//
// ONE POSE, TWO SCENES. The feet sit at
//
//     (+-MECH_LEG_SPREAD * half_w, hull bottom - MECH_LEG_REACH)
//
// part-local metres — exactly the f == 1 case of the flight emitter, from the same two
// constants in sim/mechanics.h and the same hull bbox scan. If the two ever disagree
// about where a foot lands, one of them has stopped describing the gear.
//
// WHY 35%: the same alpha drawParts already uses for a part being carried. The pose is
// a PROMISE, not hardware — full opacity would read as geometry welded to the rocket,
// and invisible-but-there would be no preview at all.
//
// UNLIT AND UNANIMATED on purpose: nothing is flying in here, so there is no fraction
// to animate and no day-night to answer to — the parts beside it are drawn at their own
// colours with no lighting either.
// ---------------------------------------------------------------------------

#define LEG_PREVIEW_ALPHA 0.35f

// Strut half-thickness and pad half-sizes, metres — the SAME values the flight emitter
// uses (LEG_STRUT_T / LEG_PAD_* in scene/world.c), because a preview that draws the
// gear a different shape than flight will is a lie about hardware.
#define LEG_PREVIEW_STRUT_T   0.06f
#define LEG_PREVIEW_PAD_HALF  0.25f
#define LEG_PREVIEW_PAD_HALF_T 0.06f

// Hull shade / Hull dark, BRANDING.md — the SAME mechanism tones the flight emitter
// uses (LEG_STRUT_* / LEG_PAD_* in scene/world.c); kept as literals here because the
// ghost legitimately may diverge from the flight look without touching the sim.
#define LEG_PREVIEW_STRUT_R 0.541f
#define LEG_PREVIEW_STRUT_G 0.573f
#define LEG_PREVIEW_STRUT_B 0.620f
#define LEG_PREVIEW_PAD_R   0.227f
#define LEG_PREVIEW_PAD_G   0.251f
#define LEG_PREVIEW_PAD_B   0.286f

static void legPreviewQuad(const float x[4], const float y[4], u32 col)
{
	if (s_used + 6 > MAX_VERTS_ATLAS)
		return;   // whole quads only — half a strut is a fault, not a thinner strut

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	push(x[0], y[0], u0, v1, col);
	push(x[1], y[1], u1, v1, col);
	push(x[2], y[2], u1, v0, col);

	push(x[0], y[0], u0, v1, col);
	push(x[2], y[2], u1, v0, col);
	push(x[3], y[3], u0, v0, col);
}

// A bar of half-thickness t between two PART-LOCAL points, carried through the mount
// transform and the canvas mapping. Offsetting in metres BEFORE mapping is exact —
// canvasCraftToScreenAt is linear — and keeps the thickness in the units the strut
// lives in, so the preview matches flight at every zoom.
static void legPreviewBar(vec2 o, float pr, vec2 a, vec2 b_, float t, u32 col)
{
	const vec2  a_c  = v2Add(o, v2Rot(a, pr));
	const vec2  b_c  = v2Add(o, v2Rot(b_, pr));
	const vec2  dvec = v2Sub(b_c, a_c);
	const float len  = v2Len(dvec);
	if (!(len > 0.0f))
		return;

	const float ppm = canvasPpm();
	const float inv = 1.0f / len;
	const vec2  n   = v2(-dvec.y * inv * t * ppm, dvec.x * inv * t * ppm);

	float x[4], y[4];
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, a_c.x, a_c.y, &x[0], &y[0]);
	x[0] += n.x;  y[0] += n.y;
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, b_c.x, b_c.y, &x[1], &y[1]);
	x[1] += n.x;  y[1] += n.y;
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, b_c.x, b_c.y, &x[2], &y[2]);
	x[2] -= n.x;  y[2] -= n.y;
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, a_c.x, a_c.y, &x[3], &y[3]);
	x[3] -= n.x;  y[3] -= n.y;
	legPreviewQuad(x, y, col);
}

// An axis-aligned PART-LOCAL rectangle through the mount transform — the pads' shape.
static void legPreviewRect(vec2 o, float pr,
                           float px0, float py0, float px1, float py1, u32 col)
{
	const float ppm = canvasPpm();
	const vec2 c0 = v2Add(o, v2Rot(v2(px0, py0), pr));
	const vec2 c1 = v2Add(o, v2Rot(v2(px1, py0), pr));
	const vec2 c2 = v2Add(o, v2Rot(v2(px1, py1), pr));
	const vec2 c3 = v2Add(o, v2Rot(v2(px0, py1), pr));

	float x[4], y[4];
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, c0.x, c0.y, &x[0], &y[0]);
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, c1.x, c1.y, &x[1], &y[1]);
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, c2.x, c2.y, &x[2], &y[2]);
	canvasCraftToScreenAt(ppm, s_viewX, s_viewY, c3.x, c3.y, &x[3], &y[3]);
	legPreviewQuad(x, y, col);
}

static void drawLegPreviews(void)
{
	const u32 strut_col = vertexPackRGBA(LEG_PREVIEW_STRUT_R, LEG_PREVIEW_STRUT_G,
	                                     LEG_PREVIEW_STRUT_B, LEG_PREVIEW_ALPHA);
	const u32 pad_col   = vertexPackRGBA(LEG_PREVIEW_PAD_R, LEG_PREVIEW_PAD_G,
	                                     LEG_PREVIEW_PAD_B, LEG_PREVIEW_ALPHA);

	for (int i = 0; i < s_craft.count; i++) {
		const Part *p = &s_parts.part[s_craft.part[i].part];
		if (!partIsLeg(p))
			continue;

		const vec2  o  = s_craft.part[i].offset;
		const float pr = s_craft.part[i].rot;

		// The hinge line: the part's hull bottom edge, bounding-boxed exactly as the
		// flight emitter boxes it.
		float x0 = 0.0f, x1 = 0.0f, yb = 0.0f;
		for (int k = 0; k < p->hull_count; k++) {
			const vec2 h = p->hull[k];
			if (k == 0 || h.y < yb) yb = h.y;
			if (k == 0 || h.x < x0) x0 = h.x;
			if (k == 0 || h.x > x1) x1 = h.x;
		}
		const float bc     = 0.5f * (x0 + x1);
		const float spread = 0.5f * (x1 - x0) * MECH_LEG_SPREAD;

		const vec2 hinge_l = v2(x0, yb);
		const vec2 hinge_r = v2(x1, yb);
		const vec2 foot_l  = v2(bc - spread, yb - MECH_LEG_REACH);
		const vec2 foot_r  = v2(bc + spread, yb - MECH_LEG_REACH);

		legPreviewBar(o, pr, hinge_l, foot_l,
		              LEG_PREVIEW_STRUT_T, strut_col);
		legPreviewBar(o, pr, hinge_r, foot_r,
		              LEG_PREVIEW_STRUT_T, strut_col);

		legPreviewRect(o, pr,
		               foot_l.x - LEG_PREVIEW_PAD_HALF, foot_l.y - LEG_PREVIEW_PAD_HALF_T,
		               foot_l.x + LEG_PREVIEW_PAD_HALF, foot_l.y + LEG_PREVIEW_PAD_HALF_T,
		               pad_col);
		legPreviewRect(o, pr,
		               foot_r.x - LEG_PREVIEW_PAD_HALF, foot_r.y - LEG_PREVIEW_PAD_HALF_T,
		               foot_r.x + LEG_PREVIEW_PAD_HALF, foot_r.y + LEG_PREVIEW_PAD_HALF_T,
		               pad_col);
	}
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
		const vec2 corner = v2Add(o, v2Rot(p->hull[k], r));
		float sx, sy;
		// GESTURES (P4): the box goes through the LIVE view mapping, so it stays glued
		// to the part at every zoom and every pan — the same mapping the touch handler
		// inverts to find the part under the pen.
		canvasCraftToScreenAt(canvasPpm(), s_viewX, s_viewY,
		                      corner.x, corner.y, &sx, &sy);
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
	const int h = APSIS_BOT_H;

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

// ---------------------------------------------------------------------------
// GESTURES (P4) — the zoom cluster, bottom-right of the canvas: + above −, each a
// flat SHADE plate with a glyph made of two (or one) ATLAS_WHITE bars.
//
// Drawn AFTER the craft and BEFORE the ghost, exactly where drawStages sits in the
// order: canvas chrome that a dragged part slides UNDER rather than over — a part
// briefly hidden by its own UI outranks UI that hides under a part being aimed.
// Shapes, not text glyphs: "+" and "−" are bars through fill(), which keeps them in
// the ATLAS span and costs no font bind; the minus is the plus's horizontal bar
// alone, so the pair reads as one control with two states.
//
// A button at its clamp end draws its glyph DIMMED rather than disappearing: a
// control that vanishes teaches nothing, while a greyed one says "this ends here".
// ---------------------------------------------------------------------------
static void drawZoomControls(void)
{
	const float bx1 = (float)APSIS_BOT_W - ZOOM_BTN_MARGIN;
	const float bx0 = bx1 - ZOOM_BTN_SIZE;
	const float cx  = (bx0 + bx1) * 0.5f;

	// Minus sits just above the ground band; plus stacks on top of it (GPU y up).
	const float my0 = CANVAS_GROUND_Y + ZOOM_BTN_GAP;
	const float my1 = my0 + ZOOM_BTN_SIZE;
	const float py0 = my1 + ZOOM_BTN_GAP;
	const float py1 = py0 + ZOOM_BTN_SIZE;

	// Clamp states, read once: plus is dead at the closest zoom (smallest mpp), minus
	// at the widest. The epsilon is one step's worth of double rounding — mpp only
	// ever arrives here already clamped, so exact compares would also do.
	const bool plus_dead  = (s_cam.mpp <= s_cam.mpp_min);
	const bool minus_dead = (s_cam.mpp >= s_cam.mpp_max);

	fill(bx0, my0, bx1, my1, 0.227f, 0.251f, 0.286f, 0.85f);
	fill(cx - ZOOM_BTN_GLYPH, (my0 + my1) * 0.5f - ZOOM_BTN_GLYPH_T,
	     cx + ZOOM_BTN_GLYPH, (my0 + my1) * 0.5f + ZOOM_BTN_GLYPH_T,
	     1.0f, 1.0f, 1.0f, minus_dead ? 0.30f : 0.95f);

	fill(bx0, py0, bx1, py1, 0.227f, 0.251f, 0.286f, 0.85f);
	fill(cx - ZOOM_BTN_GLYPH, (py0 + py1) * 0.5f - ZOOM_BTN_GLYPH_T,
	     cx + ZOOM_BTN_GLYPH, (py0 + py1) * 0.5f + ZOOM_BTN_GLYPH_T,
	     1.0f, 1.0f, 1.0f, plus_dead ? 0.30f : 0.95f);
	fill(cx - ZOOM_BTN_GLYPH_T, (py0 + py1) * 0.5f - ZOOM_BTN_GLYPH,
	     cx + ZOOM_BTN_GLYPH_T, (py0 + py1) * 0.5f + ZOOM_BTN_GLYPH,
	     1.0f, 1.0f, 1.0f, plus_dead ? 0.30f : 0.95f);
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

	const float x1 = (float)APSIS_BOT_W - 4.0f;
	const float y1 = (float)APSIS_BOT_H - 4.0f;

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
		const float x = ((float)APSIS_BOT_W - textWidth(s_line[i], scale[i])) * 0.5f;

		// Shadow FIRST, text over it — painter's algorithm, there is no depth buffer.
		emit(textDraw(s_line[i], x + CONFIRM_SHADOW_DX, y[i] + CONFIRM_SHADOW_DY,
		             scale[i], APSIS_BOT_H,
		             0.024f, 0.039f, 0.078f, 0.80f,   // VOID, BRANDING.md
		             &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		emit(textDraw(s_line[i], x, y[i], scale[i], APSIS_BOT_H,
		             r[i], g[i], b[i], 1.0f,
		             &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}
}

// ---------------------------------------------------------------------------
// LAUNCH (P15) drawing.
//
// The PANEL goes in the atlas-bound chrome span like every other button-sized
// control (uiDrawRect, touch-space rect, same fill/outline pairing as the
// SELECT menu rows so all of this scene's tap targets read as one family).
// The LABEL is font geometry — a second texture — so it rides its OWN span with
// its own textBind, exactly as the overwrite confirmation above does; see that
// function's note for why one bind per contiguous run is a rule and not a taste.
// ---------------------------------------------------------------------------
static void drawLaunchButton(void)
{
	UiRect r;
	r.x = (float)APSIS_BOT_W - LAUNCH_MARGIN - LAUNCH_W;
	r.y = LAUNCH_MARGIN;
	r.w = LAUNCH_W;
	r.h = LAUNCH_H;

	emit(uiDrawRect(&r, APSIS_BOT_H, 0.024f, 0.039f, 0.078f, 0.94f,
	                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	emit(uiDrawOutline(&r, 2.0f, APSIS_BOT_H,
	                   0.541f, 0.573f, 0.620f, 1.0f,
	                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
}

// The label half — called from its own textBind'd span in editorDraw.
static void drawLaunchLabel(void)
{
	static const char *const label = "LAUNCH";
	const float scale = 1.0f;

	// Centred INSIDE the button rect: centre x is BOT_W - MARGIN - W/2, and the y
	// band uses the same centring rule as the SELECT menu's rows ((row.h - glyph
	// height) / 2 below the row top).
	const float cx  = (float)APSIS_BOT_W - LAUNCH_MARGIN - LAUNCH_W * 0.5f;
	const float ty  = LAUNCH_MARGIN + (LAUNCH_H - textHeight(scale)) * 0.5f;

	s_used += textDraw(label, cx - textWidth(label, scale) * 0.5f, ty,
	                   scale, APSIS_BOT_H,
	                   0.910f, 0.941f, 1.000f, 1.0f,
	                   &s_vbo[s_used], (int)(MAX_VERTS - s_used));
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

	// EVERY drop lands somewhere now — snapped, free, or first-part-at-the-pen — so the
	// ghost always follows the pen and always reads as "will place". The old amber
	// "letting go does nothing" case is gone with the origin pinning that caused it.
	PartSprite g;
	g.sprite = sprite;
	g.offset = s_haveSnap ? s_snap.offset : s_ghost;
	g.rot    = s_ghostRot;
	g.r = 0.247f;
	g.g = 0.816f;
	g.b = 0.788f;
	g.a = 0.75f;

	s_ghostVerts = partDrawBuild(&g, 1, canvasDrawOrigin(), 0.0f, &s_cam,
	                             APSIS_BOT_W, APSIS_BOT_H,
	                             &s_vbo[s_used], (int)(MAX_VERTS - s_used));
	emit(s_ghostVerts);
}

// The part browser: the category rail down the left edge and the open category's grid
// filling the rest of the TOP screen. Shapes only — the labels are a font span of their
// own, drawn by drawBrowserLabels below, for the same texture-bind reason the overwrite
// confirmation is its own span.
//
// Only the cells uiPaletteVisible reports are touched. With five parts in three
// categories that is all of them and the loop looks pointless — it is not. It is the
// shape 7.5 needed ("only visible entries generate geometry"), kept because a category
// with more parts than rows is exactly the situation it exists for.
static void drawBrowser(void)
{
	const int h = APSIS_TOP_H;

	// The rail. The highlighted entry is brighter; when the grid is closed it wears the
	// amber frame instead, so there is always exactly one thing on this screen that says
	// where the D-pad is.
	for (int u = 0; u < s_catCount; u++) {
		UiRect r = { RAIL_X, RAIL_Y + (float)u * (RAIL_ENTRY_H + RAIL_GAP),
		             RAIL_W, RAIL_ENTRY_H };
		const bool sel = (u == s_catSel);

		emit(uiDrawRect(&r, h, 0.227f, 0.251f, 0.286f, sel ? 1.0f : 0.6f,
		                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		if (sel && !s_gridOpen)
			emit(uiDrawOutline(&r, GRID_BORDER * 2.0f, h,
			                   0.941f, 0.706f, 0.161f, 1.0f,
			                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}

	// A single accent bar across the top. It is the one thing on this screen that says
	// which way up it is before any part has been drawn, which matters on a screenshot
	// of an empty grid.
	const UiRect rule = { 0.0f, 0.0f, (float)APSIS_TOP_W, 2.0f };
	emit(uiDrawRect(&rule, h, 0.247f, 0.816f, 0.788f, 1.0f,
	                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

	if (!s_gridOpen)
		return;

	const int n = s_catPartCount[s_catSel];
	int first = 0, last = 0;
	s_palCellsDrawn = uiPaletteVisible(&s_grid, n, s_scroll, &first, &last);

	for (int i = first; i < last; i++) {
		UiRect cell;
		if (!uiPaletteItemRect(&s_grid, n, i, s_scroll, &cell))
			continue;

		const int table_i = s_catParts[s_catSel][i];

		// Two frames a cell can wear: hazard amber means THIS is what a tap on the
		// canvas will place (the picked part), orbit cyan means the cursor is on it.
		// Amber wins — what will be placed outranks where the cursor happens to sit.
		const bool chosen = (table_i == s_selPart);
		const bool cursor = (i == s_gridSel);

		emit(uiDrawRect(&cell, h, 0.227f, 0.251f, 0.286f, 0.85f,
		                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		emit(uiDrawOutline(&cell, chosen ? GRID_BORDER * 2.0f : GRID_BORDER, h,
		                   chosen ? 0.941f : (cursor ? 0.247f : 0.541f),
		                   chosen ? 0.706f : (cursor ? 0.816f : 0.573f),
		                   chosen ? 0.161f : (cursor ? 0.788f : 0.620f), 1.0f,
		                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));

		// GESTURES (P4): the icon keeps the TOP of the cell — uiDrawSprite centres in
		// whatever rect it is handed, so shrinking the rect re-centres the art without
		// a new layout rule — and the bottom LABEL_BAND_H pixels become a VOID plate
		// for the text drawn over them by drawBrowserLabels. The plate lives HERE, in
		// the atlas span, because the text itself needs the font bind; a backing quad
		// is the only way the two spans can agree on where the label sits.
		const UiRect icon = { cell.x, cell.y, cell.w, cell.h - LABEL_BAND_H };
		emit(uiDrawSprite(&icon, GRID_ICON_PAD, s_paletteSprite[table_i], h,
		                  1.0f, 1.0f, 1.0f, 1.0f,
		                  &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		const UiRect band = { cell.x, cell.y + cell.h - LABEL_BAND_H,
		                      cell.w, LABEL_BAND_H };
		emit(uiDrawRect(&band, h, 0.024f, 0.039f, 0.078f, 0.82f,
		                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}
}

// The rail's labels, in their own span: the font is a different texture from the atlas
// everything else on this screen comes from, so one bind has to cover one contiguous run
// (the same rule the overwrite confirmation's span follows). STAR white on the VOID the
// target clears to needs no shadow pass — see BROWSER_TEXT_MAX.
//
// GESTURES (P4): the open grid's cells join the same span. Each visible cell draws its
// part LABEL — uppercased into a local buffer, because every string this scene draws is
// caps and "HALF TANK" is what the cell promises — truncated to whole glyphs that fit
// (the rule lives on LABEL_BAND_H), then its SIZE as a second line in SHADE grey, only
// when both dimensions are whole metres AND the text fits.
static void drawBrowserLabels(void)
{
	for (int u = 0; u < s_catCount; u++) {
		const char *label = CATS[s_catRow[u]].label;
		const float y = RAIL_Y + (float)u * (RAIL_ENTRY_H + RAIL_GAP) +
		                (RAIL_ENTRY_H - 8.0f) * 0.5f;
		const float x = RAIL_X + (RAIL_W - textWidth(label, 1)) * 0.5f;
		emit(textDraw(label, x, y, 1, APSIS_TOP_H,
		              1.0f, 1.0f, 1.0f, 1.0f,
		              &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
	}

	if (!s_gridOpen)
		return;

	// The same visibility walk drawBrowser does — same layout, same scroll, so the two
	// passes cannot disagree about which cells exist on screen.
	const int n = s_catPartCount[s_catSel];
	int first = 0, last = 0;
	uiPaletteVisible(&s_grid, n, s_scroll, &first, &last);

	for (int i = first; i < last; i++) {
		UiRect cell;
		if (!uiPaletteItemRect(&s_grid, n, i, s_scroll, &cell))
			continue;

		const Part *p = &s_parts.part[s_catParts[s_catSel][i]];

		// Uppercase copy by hand rather than toupper(): three lines, no locale, and no
		// <ctype.h> for exactly one fold. PART_LABEL_MAX bounds the loop, so a table
		// without its NUL cannot run past the buffer.
		char name[PART_LABEL_MAX];
		int len = 0;
		for (; len < PART_LABEL_MAX - 1 && p->label[len] != '\0'; len++) {
			const char c = p->label[len];
			name[len] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
		}
		name[len] = '\0';

		// THE TRUNCATION RULE: cut at the last whole glyph that fits, mark nothing.
		// See LABEL_BAND_H for why there is no ellipsis and why that is stated here
		// instead of apologised for.
		const float budget = cell.w - LABEL_TEXT_PAD * 2.0f;
		while (len > 0 && textWidth(name, 1) > budget)
			name[--len] = '\0';

		if (len > 0) {
			const float lx = cell.x + (cell.w - textWidth(name, 1)) * 0.5f;
			emit(textDraw(name, lx, cell.y + cell.h - LABEL_BAND_H,
			              1, APSIS_TOP_H, 1.0f, 1.0f, 1.0f, 1.0f,
			              &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
		}

		// The size line: "2X4" from width x height, ONLY when both are whole metres —
		// KESTREL is 2.0 x 1.5 and rounding it would print a node pitch the part does
		// not have. Omitted too when it would not fit; one wrong number is worse than
		// none, and a truncated one is wrong twice.
		float wi = 0.0f, hi = 0.0f;
		if (modff(p->width, &wi) == 0.0f && modff(p->height, &hi) == 0.0f) {
			char sz[12];
			snprintf(sz, sizeof sz, "%.0fX%.0f", (double)p->width, (double)p->height);
			if (textWidth(sz, 1) <= budget) {
				const float sx = cell.x + (cell.w - textWidth(sz, 1)) * 0.5f;
				emit(textDraw(sz, sx, cell.y + cell.h - textHeight(1),
				              1, APSIS_TOP_H, 0.541f, 0.573f, 0.620f, 1.0f,
				              &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
			}
		}
	}
}

void editorDraw(void)
{
	C3D_BindProgram(screenShader());

	C3D_AttrInfo *attr = C3D_GetAttrInfo();
	vertexDeclareAttrs(attr);

	C3D_BufInfo *buf = C3D_GetBufInfo();
	BufInfo_Init(buf);
	BufInfo_Add(buf, s_vbo, sizeof(Vertex), 3, 0x210);

	// TexEnv FIRST, then the atlas bind — title.c's order. The other way around, the
	// TEV state initialises with the atlas already on unit 0 and the font spans later
	// sample the wrong texture's texels: the rail labels came out as horizontal stripes
	// (13.x device run). One bind-order swap, both screens' text fixed.
	C3D_TexEnv *env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

	atlasBind();

	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

	// Off for the same reason as everywhere else in this project: a 2D game has no back
	// faces, so culling can only ever delete something that was meant to be drawn. It
	// silently removed the entire trajectory in 6.2.
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

	s_used = 0;

	// -- top screen: the part browser ----------------------------------------------
	// ONE vertex buffer, two render targets. The buffer is bound once above and both
	// draws index into it; only the projection and the target change between them. The
	// alternative — a buffer per screen — would be a second allocation and a second
	// place to get the bounds check wrong, to save nothing.
	screenDrawOnTop();
	setProjection(APSIS_TOP_W, APSIS_TOP_H);

	const unsigned browserFirst = s_used;
	drawBrowser();
	const unsigned browserCount = s_used - browserFirst;

	C3D_DrawArrays(GPU_TRIANGLES, browserFirst, browserCount);
	metricsCountDraw(browserCount, APSIS_TOP_W * APSIS_TOP_H);

	// The rail's labels — their own span, their own bind, for the reason
	// BROWSER_TEXT_MAX's comment gives: the font is a different texture from the atlas
	// the span above just drew from. Then the atlas is bound back, because the canvas
	// below reads sprites and ATLAS_WHITE off it.
	if (browserCount > 0) {
		const unsigned labelFirst = s_used;
		drawBrowserLabels();
		const unsigned labelCount = s_used - labelFirst;
		if (labelCount > 0) {
			textBind();
			C3D_DrawArrays(GPU_TRIANGLES, labelFirst, labelCount);
			metricsCountDraw(labelCount, APSIS_TOP_W * APSIS_TOP_H);
			atlasBind();
		}
	}

	s_paletteVerts = (int)browserCount;

	// -- bottom screen: the build canvas --------------------------------------------
	//
	// C20 (7.5), re-keyed. On a frame where nothing the canvas is drawn from has moved —
	// an idle editor, which is most of them — everything below is skipped: no vertices,
	// no draw call, no pixels counted, and — decided one level up, in screenBeginFrame —
	// the target is not even cleared. The picture keeps whatever it had.
	//
	// s_canvasVerts goes to ZERO on such a frame rather than holding its last value. It
	// is documented as "vertices emitted on the last frame" and a skipped frame emitted
	// none; leaving it at 1,500 would be the counter denying that the skip happened.
	if (screenDrawOnBottom()) {
		setProjection(APSIS_BOT_W, APSIS_BOT_H);

		// 13.x. THE SELECT MENU draws instead of the canvas while it is open. The canvas
		// keeps the picture it had — the menu panel is near-opaque over it, which is all
		// the "paused" reading this scene needs.
		if (s_menuOpen) {
			const unsigned mFirst = s_used;
			for (int i = 0; i < SELMENU_COUNT; i++) {
				UiRect r = { SELMENU_X, SELMENU_TOP + SELMENU_STEP * (float)i,
				             SELMENU_W, SELMENU_H };
				emit(uiDrawRect(&r, APSIS_BOT_H, 0.024f, 0.039f, 0.078f, 0.94f,
				                &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
				emit(uiDrawOutline(&r, 2.0f, APSIS_BOT_H,
				                   i == s_menuSel ? 0.941f : 0.541f,
				                   i == s_menuSel ? 0.706f : 0.573f,
				                   i == s_menuSel ? 0.161f : 0.620f, 1.0f,
				                   &s_vbo[s_used], (int)(MAX_VERTS - s_used)));
			}
			const unsigned mCount = s_used - mFirst;
			C3D_DrawArrays(GPU_TRIANGLES, mFirst, mCount);
			metricsCountDraw(mCount, APSIS_BOT_W * APSIS_BOT_H);

			const unsigned mf = s_used;
			for (int i = 0; i < SELMENU_COUNT; i++) {
				s_used += textDraw(s_selMenuRow[i],
				                   ((float)APSIS_BOT_W -
				                    textWidth(s_selMenuRow[i], MENU_SCALE)) * 0.5f,
				                   SELMENU_TOP + SELMENU_STEP * (float)i +
				                       (SELMENU_H - textHeight(MENU_SCALE)) * 0.5f,
				                   MENU_SCALE, APSIS_BOT_H,
				                   i == s_menuSel ? 0.910f : 0.541f,
				                   i == s_menuSel ? 0.941f : 0.573f,
				                   i == s_menuSel ? 1.000f : 0.620f, 1.0f,
				                   &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			}
			char pct[16];
			snprintf(pct, sizeof pct, "%d%%", (int)(configVolume() * 100.0f + 0.5f));
			s_used += textDraw(pct,
			                   ((float)APSIS_BOT_W - textWidth(pct, HINT_SCALE)) * 0.5f,
			                   SELMENU_TOP + SELMENU_STEP * 1 + SELMENU_H + 2.0f,
			                   HINT_SCALE, APSIS_BOT_H,
			                   0.247f, 0.816f, 0.788f, 1.0f,
			                   &s_vbo[s_used], (int)(MAX_VERTS - s_used));

			// 14.x. The metrics readout, under its own row the way the volume
			// percentage sits under SOUND — one compact line of the same windowed
			// means flight's overlay shows. It redraws live because a frame with the
			// menu open marks the bottom screen dirty every update.
			if (configMetrics()) {
				char met[32];
				snprintf(met, sizeof met, "FPS %.1f  WORK %.1fMS",
				         (double)metricsFps(), (double)metricsWorkMs());
				s_used += textDraw(met,
				                   ((float)APSIS_BOT_W - textWidth(met, HINT_SCALE)) * 0.5f,
				                   SELMENU_TOP + SELMENU_STEP * (SELMENU_COUNT - 1)
				                       + SELMENU_H + 4.0f,
				                   HINT_SCALE, APSIS_BOT_H,
				                   0.247f, 0.816f, 0.788f, 1.0f,
				                   &s_vbo[s_used], (int)(MAX_VERTS - s_used));
			}
			const unsigned mfc = s_used - mf;
			if (mfc > 0) {
				textBind();
				C3D_DrawArrays(GPU_TRIANGLES, mf, mfc);
				metricsCountDraw(mfc, APSIS_BOT_W * APSIS_BOT_H);
			}

			s_canvasVerts = 0;
			return;
		}

		s_placedVerts = 0;
		s_ghostVerts  = 0;

		// The tint in drawParts reads s_stages.stage_of, so the list has to be current
		// before any of this. It costs nothing on a frame where the craft has not changed.
		stagesSync();

		// Order IS layer order — there is no depth buffer (gfx/screen.h). Grid, then the
		// craft on top of it, then the selection box on top of that, then the ghost last so
		// it is never hidden by the thing it is about to attach to.
		//
		// The staging panel goes after the craft and before the ghost: a part dragged out
		// to the left edge CAN cross under it, and the panel losing its own rows behind a
		// carried part would be worse than the part being briefly obscured by a panel that
		// never moves.
		const unsigned canvasFirst = s_used;
		drawCanvas();
		drawParts();
		// LEG PREVIEW (P14): deployed-pose ghosts ride the SAME span and bind as the
		// placed parts they annotate — drawn after them, so a ghost overlaps its own
		// sprite's bottom edge instead of sliding under it.
		drawLegPreviews();
		const unsigned stageFirst = s_used;
		drawStages();
		s_stageVerts = (int)(s_used - stageFirst);
		// GESTURES (P4): canvas chrome after the craft — a dragged part slides under
		// it, exactly as under the staging panel above.
		drawZoomControls();
		drawLaunchButton();   // LAUNCH (P15): panel + outline, atlas span like the zooms
		drawSelection();
		drawGhost();
		const unsigned toastFirst = s_used;
		drawToast();
		s_toastVerts = (int)(s_used - toastFirst);
		const unsigned canvasCount = s_used - canvasFirst;

		C3D_DrawArrays(GPU_TRIANGLES, canvasFirst, canvasCount);
		metricsCountDraw(canvasCount, APSIS_BOT_W * APSIS_BOT_H);

		// 12.3. THE OVERWRITE CONFIRMATION — its own span, its own bind, its own draw call,
		// for the reason CONFIRM_MAX_VERTS's comment gives: the font is a different texture
		// from the atlas the span above this just drew from. Still the bottom screen — the
		// craft being asked about lives here now.
		//
		// Nothing is emitted and nothing is drawn while s_saveConfirmArmed is false — nothing
		// above this in the frame has anything to do with s_saveConfirmArmed, so an unarmed
		// frame costs exactly what it cost before 12.3.
		if (s_saveConfirmArmed) {
			const unsigned confirmFirst = s_used;
			drawConfirmPrompt();
			const unsigned confirmCount = s_used - confirmFirst;
			if (confirmCount > 0) {
				textBind();
				C3D_DrawArrays(GPU_TRIANGLES, confirmFirst, confirmCount);
				metricsCountDraw(confirmCount, APSIS_BOT_W * APSIS_BOT_H);
			}
		}

		s_canvasVerts = (int)canvasCount;

		// LAUNCH (P15): the button's LABEL is font geometry — a different texture
		// from the atlas span above — so it draws as its own one-bind run, same rule
		// as the overwrite confirmation below.
		{
			const unsigned lf = s_used;
			drawLaunchLabel();
			const unsigned lc = s_used - lf;
			if (lc > 0) {
				textBind();
				C3D_DrawArrays(GPU_TRIANGLES, lf, lc);
				metricsCountDraw(lc, APSIS_BOT_W * APSIS_BOT_H);
			}
		}

		// Recorded only where the drawing really happened, so a frame that was owed a
		// redraw and somehow did not get one cannot mark itself clean.
		s_canvasDrawn = canvasState();
	} else {
		s_canvasVerts = 0;
	}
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
}
