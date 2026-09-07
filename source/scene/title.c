// APSIS — the title screen (Phase 10.3). See title.h.

#include "scene/title.h"

#include <3ds.h>
#include <citro3d.h>

#include "audio/audio.h"
#include "debug/metrics.h"
#include "gen/font_uv.h"
#include "gfx/atlas.h"
#include "gfx/screen.h"
#include "gfx/text.h"
#include "gfx/vertex.h"
#include "net/updater.h"
#include "scene/config.h"
#include "scene/slots.h"
#include "sim/version.h"

#include <stdio.h>
#include <string.h>


// Background stars, the wordmark, the subtitle, four menu rows and the hint line.
// Worst case is no longer the menu — it is the UPDATE PANEL, which replaces the menu
// text with a header, two version rows, up to three wrapped lines of message, a percent
// readout and a hint: about 190 glyphs at six vertices each, on top of the backdrop, the
// 96 stars and three panel rectangles. That is roughly 1,730, so 1,536 is no longer
// enough and 2,048 is, with room left over. At 20 bytes a vertex the whole buffer is
// 40 KB of linear memory, against the 2.46 MB the 9.4 audit measured for the game.
//
// ---------------------------------------------------------------------------------
// P24, wave 7 — 2,048 IS NOT ENOUGH, AND THE PARAGRAPH ABOVE IS WHY. Read to here.
//
// Every sentence above is about the TOP SCREEN. It was written when the menu was still
// drawn there. Since 13.x the menu moved to the bottom touch panel — titleDraw itself
// says so, in as many words: "The MENU TEXT IS NOT ON THIS SCREEN ANY MORE — see the
// bottom pass below". What nobody re-derived afterwards is that BOTH PASSES SPEND THIS
// SAME BUFFER. `s_used = 0` appears exactly ONCE in this file, at the top of titleDraw,
// before the top-screen pass; the bottom pass carries straight on from wherever the top
// pass finished. So the requirement is not max(top, bottom) — it is top PLUS bottom, and
// the budget above prices only one of them.
//
// The top screen's own worst case, counted by hand rather than estimated: backdrop 6,
// 96 stars 576, and up to six panel rectangles 36, so 618 vertices of quads. Its text is
// bounded, because every row is hard-capped at PANEL_MSG_COLS: header 16 glyphs
// ("UPDATE AVAILABLE", the longest panelStateLabel), INSTALLED 46, NEWEST 46, three
// message rows 3 x 46 = 138, hint 18 — 264 glyphs, 1,584 vertices. **2,202 for the top
// screen alone, before the bottom screen has drawn a single quad.**
//
// The bottom pass then adds one of four mutually exclusive views on top of that. The
// keyboard is the heaviest: 27 key cells as a rect and a letter each, plus the name box,
// the CREATE button and a hint — several hundred more.
//
// WHAT THAT COSTS THE PLAYER, and why it is not merely theoretical: textDraw is handed
// `MAX_VERTS - s_used` and CLIPS to it rather than overrunning, so there is no memory
// corruption — the text simply STOPS. The bottom pass draws LAST, so the budget runs out
// on the menu, on the touch panel, which is the only thing on that screen the player can
// press. Rows vanish with no error and nothing to suggest a cause. steve reported text
// clipping on the update screen; this is a mechanism that produces exactly that.
//
// Note the worst case is not exotic. A real FAILED panel — a curl_easy_strerror string
// wrapped over two or three rows, a GitHub tag in NEWEST — lands in the 1,500-2,300 range
// on its own, which is either side of the old ceiling depending on how long the error
// text happens to be. That is the worst kind of budget: one that holds for the messages
// you tested with and fails for the ones you did not.
//
// 4,096 = 80 KB of linear memory, still nothing against 2.46 MB, and it covers the summed
// worst case with roughly 1,000 vertices of headroom. Doubled rather than trimmed to a
// tight fit deliberately: the number above was tight-fitted once already, to a layout
// that then changed underneath it, and the failure was silent both times.
#define MAX_VERTS   4096

#define STAR_COUNT  96

// BRANDING.md's palette, as 0..1 floats. Only these, plus documented blends.
#define VOID_R      0.024f
#define VOID_G      0.039f
#define VOID_B      0.078f
#define HAZE_R      0.055f
#define HAZE_G      0.082f
#define HAZE_B      0.149f
#define STAR_R      0.910f
#define STAR_G      0.941f
#define STAR_B      1.000f
#define ORBIT_R     0.247f
#define ORBIT_G     0.816f
#define ORBIT_B     0.788f
#define SHADE_R     0.541f
#define SHADE_G     0.573f
#define SHADE_B     0.620f

// BRANDING.md's amber, used here only for a failed update — the one thing on this
// screen the player has to notice rather than read.
#define HAZARD_R    0.941f
#define HAZARD_G    0.706f
#define HAZARD_B    0.161f

// The three rows, in the order they are drawn and selected. The menu lives on the BOTTOM
// screen now — touch buttons, because that is the screen with the touch panel — and the
// TOP screen carries the name and the credit.
//
// PLAY goes to the VAB (the build editor) until the world-slot flow lands; FLY went away
// with the old menu and comes back as "open a saved world" when the slots do.
#define MENU_COUNT  3

// Layout. Pixels, top-left origin, +y DOWN — gfx/text.h's convention, which it shares
// with sim/uilayout and gfx/uidraw, so nothing on this screen needs a second frame of
// reference. The numbers are chosen against the 400x240 top screen and the 6x8 font
// cell: the wordmark at scale 3 is 5 glyphs * 18 px = 90 px wide, the subtitle at
// scale 1 is 24 * 6 = 144 px, and both are centred by measurement rather than by a
// hardcoded x, so a change to either string cannot silently go off-centre.
#define WORDMARK_Y     34.0f
#define WORDMARK_SCALE 3.0f
#define SUBTITLE_Y     70.0f
#define SUBTITLE_SCALE 1.0f

// THE CREDIT — who made this, on the screen where a title screen traditionally puts it.
// Two lines under the subtitle: the machine that wrote the game, and the person it was
// written for.
#define CREDIT_1_Y     92.0f
#define CREDIT_2_Y     106.0f
#define CREDIT_SCALE   1.0f

// The menu buttons, on the BOTTOM screen (320x240). Stacked and centred; wide enough
// that "OPTIONS" at scale 2 (7 glyphs * 12 = 84 px) sits inside with room for the
// selection bar's padding, tall enough (44 px) to be a comfortable touch target —
// the same reasoning that fixed the editor's cells at 66 px.
#define BTN_X      60.0f
#define BTN_W     200.0f
#define BTN_H      44.0f
#define BTN_TOP_Y  40.0f
#define BTN_STEP   64.0f
#define BTN_PAD_X  10.0f
#define BTN_PAD_Y  3.0f
#define BTN_HINT_Y 226.0f

// Text scales shared by the button labels and the hint lines on both screens.
#define MENU_SCALE     2.0f
#define HINT_SCALE     1.0f
#define HINT_Y       220.0f   // the update panel's hint line, top screen

// The selection bar. Full width of the text plus this much breathing room each side,
// so a 3-letter row and a 6-letter row look like the same control.
#define BAR_PAD_X      10.0f
#define BAR_PAD_Y      3.0f

// --- the update panel ------------------------------------------------------------
//
// A mode of this scene rather than a scene of its own — see title.h. It covers the menu
// but not the star field, so the screen still reads as the title screen with something
// open on it rather than as a different place.
// P22 — THE PANEL'S VERTICAL LAYOUT WAS OVERLAPPING ITSELF, and he reported it as text
// clipping. Three separate collisions, all of them visible in one screenshot:
//
//   * the header is drawn at scale 2, so it is 24 px tall, and the rule under it sat 26 px
//     below the panel's top — two pixels clear of a 24 px glyph that starts 8 px down. The
//     rule went through the letters.
//   * PANEL_ROW_STEP was 11, one pixel LESS than FONT_LINE_PX, so consecutive rows
//     overlapped by a pixel wherever a glyph used its full cell.
//   * the panel opens over the title's CREDIT lines, which are drawn in the same font pass
//     and therefore ON TOP of the panel body rather than under it.
//
// The numbers below fix the first two by measurement rather than by eye: the rule clears
// the header's cell height, and the step is FONT_LINE_PX + 1. The third is fixed where the
// credit is drawn, not here.
#define PANEL_X        26.0f
#define PANEL_Y        80.0f
#define PANEL_W        348.0f
#define PANEL_H        132.0f
#define PANEL_ALPHA    0.94f

#define PANEL_HEAD_Y   88.0f
#define PANEL_HEAD_SC  2.0f
#define PANEL_RULE_DY  36.0f    // header top is +8, header cell is 24, so 36 clears it
#define PANEL_ROW_Y    124.0f   // "INSTALLED" row
#define PANEL_ROW_STEP 13.0f    // FONT_LINE_PX is 12; 11 was an overlap, not a gap
#define PANEL_MSG_Y    158.0f
#define PANEL_ROW_SC   1.0f

// The message is one line from the updater and can be a curl error of any length, so it
// is wrapped rather than clipped. Three lines of 46 characters at scale 1 is 276 px of
// the panel's 348 — wide enough for every message in net/updater.c and for
// curl_easy_strerror's longest, and short enough that the wrap never touches the frame.
#define PANEL_MSG_COLS 46
#define PANEL_MSG_ROWS 3

#define PANEL_BAR_Y    200.0f
#define PANEL_BAR_H    6.0f
#define PANEL_BAR_INSET 14.0f

// P22 — the panel's two buttons, on the BOTTOM screen. One does whatever the current state
// makes A do; the other backs out. Sized and placed so a thumb resting on the console
// cannot reach either by accident, and so BACK is visibly the smaller, secondary one.
#define PBTN_X          40.0f
#define PBTN_W         240.0f
#define PBTN_ACT_Y      76.0f
#define PBTN_H          44.0f
#define PBTN_BACK_X    100.0f
#define PBTN_BACK_W    120.0f
#define PBTN_BACK_Y    148.0f
#define PBTN_BACK_H     36.0f

static const char *const s_menu[MENU_COUNT] = { "PLAY", "OPTIONS", "QUIT" };

// OPTIONS has no TitleChoice of its own: choosing it opens the panel here instead of
// handing control back to main.c, so its entry is TITLE_NONE and the row is special-
// cased in titleUpdate. PLAY goes to the VAB until world slots exist. TITLE_RELAUNCH is
// reached from inside the panel, not from a row.
static const TitleChoice s_menuChoice[MENU_COUNT] = {
	TITLE_BUILD, TITLE_NONE, TITLE_QUIT
};

#define MENU_ROW_OPTIONS 1

static int             s_locProjection;

static Vertex *s_vbo;
static int     s_used;

static int         s_sel;
static TitleChoice s_choice;

// True while the update panel is open. Cleared by titleInit, so re-entering the title
// after a flight always comes back to the menu.
static bool s_panel;

// ---------------------------------------------------------------------------
// 13.x — THE WORLD SCREENS
//
// PLAY opens the world list: four slots, each showing its name or EMPTY. An occupied
// slot opens (and becomes the slot every save reads and writes); an empty one opens the
// naming keyboard, and CREATE makes it and goes to the VAB. DELETE arms a delete pass —
// the next occupied slot tapped is erased, and the arm clears, so two worlds can never
// be lost to one mis-tap.
//
// The keyboard is uppercase-only because the font is (gfx/text.h), 26 letters plus
// backspace on a 7-column grid. Touch only; B backs out.
// ---------------------------------------------------------------------------
enum { VIEW_MENU = 0, VIEW_WORLDS, VIEW_KEYBOARD, VIEW_SETTINGS };
static int s_view = VIEW_MENU;

// ---------------------------------------------------------------------------
// P22 — THE SETTINGS SCREEN
//
// OPTIONS used to open the updater panel directly, with a volume slider bolted onto its
// bottom screen because there was nowhere else to put one. That is two unrelated things
// sharing a door. OPTIONS now opens a settings list, and the updater is one row on it —
// which is also what makes room for the settings he actually asked for.
//
// A VIEW of the title scene and not a scene of its own. A scene would have to be threaded
// through seven dispatch sites in main.c to gain nothing: this screen has no simulation,
// no camera and no lifetime beyond the menu it was opened from.
//
// EVERY ROW DOES SOMETHING. config.h's opening note is the rule — a switch wired to
// nothing is worse than no switch — so the list is short on purpose and each entry names a
// real call in scene/config.h that a running frame reads.
// ---------------------------------------------------------------------------
enum {
	SET_VOLUME = 0,
	SET_PARTICLES,
	SET_TRAJECTORY,
	SET_METRICS,
	SET_UPDATES,
	SET_COUNT,
};

static int s_setSel;

#define SET_ROW_X     16.0f
#define SET_ROW_W    288.0f
#define SET_ROW_H     34.0f
#define SET_ROW_TOP   20.0f
#define SET_ROW_STEP  40.0f
#define SET_LABEL_SC   2.0f

// The volume row's minus and plus, square plates at the right-hand end of it. Sized to the
// same 26 px the editor's zoom buttons settled on — the smallest square that is still an
// easy stylus target on a 240 px screen.
#define SET_STEP_BTN  26.0f
#define SET_STEP_GAP   6.0f

static const char *const s_setLabel[SET_COUNT] = {
	"VOLUME", "PARTICLES", "TRAJECTORY", "METRICS", "UPDATES",
};

// One line on the TOP screen saying what the highlighted row changes. A settings list
// whose entries are single words is a list of guesses; this is the part that makes it a
// settings screen.
static const char *const s_setHelp[SET_COUNT] = {
	"MASTER LEVEL FOR EVERY SOUND THE GAME MAKES",
	"ENGINE PLUMES, STAGING PUFFS AND REENTRY SPARKS",
	"THE PREDICTED ORBIT LINE AND ITS AP AND PE MARKS",
	"FRAME TIME AND DRAW COUNTS OVER THE FLIGHT VIEW",
	"ASK GITHUB FOR A NEWER BUILD AND INSTALL IT",
};

static int  s_slotEdit;       // the slot being named in VIEW_KEYBOARD
static char s_name[16];       // the name being typed; font has no lowercase
static bool s_deleteArmed;

#define SLOT_ROW_X    BTN_X
#define SLOT_ROW_W    BTN_W
#define SLOT_ROW_H    38.0f
#define SLOT_ROW_TOP  22.0f
#define SLOT_ROW_STEP 46.0f

#define KB_COLS     7
#define KB_CELL_W   42.0f
#define KB_CELL_H   34.0f
#define KB_TOP_Y    64.0f
#define KB_LEFT_X   10.0f

#define NAME_BOX_Y  12.0f
#define NAME_BOX_H  36.0f

// The star field is generated once, at init, from a fixed seed — same reasoning as
// scene/spike.c's: a title screen whose stars move between runs cannot be compared
// against its own screenshot.
static float s_starX[STAR_COUNT];
static float s_starY[STAR_COUNT];
static float s_starA[STAR_COUNT];

// ---------------------------------------------------------------------------
// Vertex emission
// ---------------------------------------------------------------------------

// Screen y, top-left/+y-down, converted to the GPU's bottom-left/+y-up. The same flip
// gfx/uidraw.c owns for rectangles; done here rather than imported because uidraw's
// entry points take UiRects and this file has none.
static inline float flipY(float y)
{
	return (float)APSIS_TOP_H - y;
}

static void push(float x, float y, float u, float v,
                 float r, float g, float b, float a)
{
	if (s_used >= MAX_VERTS)
		return;
	Vertex *o = &s_vbo[s_used++];
	o->x = x;
	o->y = y;
	o->u = u;
	o->v = v;
	o->colour = vertexPackRGBA(r, g, b, a);
}

// An axis-aligned rectangle in screen space, flat colour, sampled from the atlas's
// white cell so it goes out in the same texture bind as everything else on this layer.
//
// P24 — WHOLE-QUAD GUARD, not push()'s per-vertex one. push() only stops s_used from
// running past MAX_VERTS; it says nothing about WHERE inside a quad that happens. Six
// individual push() calls with no guard here meant a buffer that filled with three
// vertices of headroom left drew half a rectangle — a torn triangle where a button or a
// panel should be — instead of the rect simply not appearing. scene/world.c's emitters
// all check `s_used + 6 > MAX_VERTS` before writing a single vertex of a quad (see e.g.
// the PAD_MAX_VERTS budget block); this file's own MAX_VERTS margin is tighter than it
// looks once the update panel shows a long GitHub tag next to a wrapped three-line
// failure message (see the MAX_VERTS comment at the top of this file), so the case this
// guards against is not hypothetical.
static void pushRect(float x, float y, float w, float h,
                     float r, float g, float b, float a)
{
	if (s_used + 6 > MAX_VERTS)
		return;   // the whole rect is skipped rather than half of it drawn

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float x0 = x, x1 = x + w;
	const float y0 = flipY(y + h), y1 = flipY(y);

	push(x0, y0, u0, v0, r, g, b, a);
	push(x1, y0, u1, v0, r, g, b, a);
	push(x1, y1, u1, v1, r, g, b, a);

	push(x0, y0, u0, v0, r, g, b, a);
	push(x1, y1, u1, v1, r, g, b, a);
	push(x0, y1, u0, v1, r, g, b, a);
}

// P22 — a plate with a bevel, the same raised look gfx/uidraw.c's uiDrawButton gives the
// build screen, so a button is a button in both places. Written here against pushRect
// rather than imported, because uiDrawButton takes a UiRect and a vertex span and this
// file emits through its own cursor; the twenty lines are cheaper than the plumbing, and
// the ONE thing that has to agree between the two — which way the light comes from — is
// stated in both.
//
// Light along the top and left, dark along the bottom and right. `dim` darkens the fill
// for a row that is switched off or an action that is not available, which is the only
// state this screen needs beyond raised.
static void pushPlate(float x, float y, float w, float h,
                      float r, float g, float b, float a, float dim)
{
	const float f = 1.0f - dim;
	pushRect(x, y, w, h, r * f, g * f, b * f, a);

	const float lo = 0.10f;
	pushRect(x,           y,           w,     1.0f,      r * f + lo, g * f + lo, b * f + lo, a);
	pushRect(x,           y + 1.0f,    1.0f,  h - 2.0f,  r * f + lo, g * f + lo, b * f + lo, a);
	pushRect(x,           y + h - 1.0f, w,    1.0f,      r * f * 0.5f, g * f * 0.5f, b * f * 0.5f, a);
	pushRect(x + w - 1.0f, y + 1.0f,   1.0f,  h - 2.0f,  r * f * 0.5f, g * f * 0.5f, b * f * 0.5f, a);
}

// A vertical two-colour gradient over the whole screen, top to bottom. One quad, so
// it is 96,000 blended fragments — the 9.3 audit's single most expensive layer in
// every scene that has one. Drawn opaque (a = 1) rather than blended over the clear,
// because there is nothing under it worth compositing with.
static void pushBackdrop(void)
{
	// P24 — same whole-quad guard as pushRect, and for the same reason: this is six raw
	// push() calls, not a pushRect call, so it does not inherit pushRect's guard above and
	// needs its own. Reachable only if MAX_VERTS were ever exhausted before this runs —
	// today it is the FIRST thing drawn each frame, so s_used is always 0 here — but a
	// future reordering that drew anything before the backdrop would otherwise tear the
	// one quad every scene on this screen is drawn on top of.
	if (s_used + 6 > MAX_VERTS)
		return;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float w = (float)APSIS_TOP_W;
	const float h = (float)APSIS_TOP_H;

	// GPU space: y = h is the top of the screen.
	push(0.0f, 0.0f, u0, v0, HAZE_R, HAZE_G, HAZE_B, 1.0f);
	push(w,    0.0f, u1, v0, HAZE_R, HAZE_G, HAZE_B, 1.0f);
	push(w,    h,    u1, v1, VOID_R, VOID_G, VOID_B, 1.0f);

	push(0.0f, 0.0f, u0, v0, HAZE_R, HAZE_G, HAZE_B, 1.0f);
	push(w,    h,    u1, v1, VOID_R, VOID_G, VOID_B, 1.0f);
	push(0.0f, h,    u0, v1, VOID_R, VOID_G, VOID_B, 1.0f);
}

// ---------------------------------------------------------------------------
// Init / exit
// ---------------------------------------------------------------------------

bool titleInit(void)
{
	// 1.0.1. The shader belongs to screen.c and outlives every scene — see screenShader
	// in gfx/screen.h for the Old 3DS crash that came of each scene owning its own.
	s_locProjection =
		shaderInstanceGetUniformLocation(screenShader()->vertexShader, "projection");
	if (s_locProjection < 0)
		return false;

	if (!atlasInit())
		return false;

	// The font is a SECOND texture and a second bind — gfx/text.h says why, and says
	// the cost. On this screen it is one extra draw call for the entire menu.
	if (!textInit()) {
		// P24, wave 7 — DEFECT: this scene is documented (title.h) as "must leave
		// nothing behind" because main.c re-enters it every title/editor/world loop,
		// but this return left the atlas it had just acquired up. main.c currently
		// treats any scene-init failure as fatal and exits, so today this leak is
		// reclaimed by the process ending, with no observable symptom — fixed anyway
		// for the contract, unwinding only what THIS failure actually acquired.
		atlasExit();
		return false;
	}

	// The GPU reads vertices by physical address, so this must be linear memory.
	s_vbo = linearAlloc(MAX_VERTS * sizeof(Vertex));
	if (!s_vbo) {
		// P24, wave 7 — same contract, one step further in: unwind in the reverse of
		// the acquire order above (text, then atlas), same as titleExit already does.
		textExit();
		atlasExit();
		return false;
	}

	// 13.x. THE MENU LIVES ON THE BOTTOM SCREEN, so the title now takes the bottom
	// render target it deliberately refused in 10.3. Idempotent — after any visit to the
	// editor it is already up. The cost is the console: main.c's debug printout has no
	// framebuffer to sit on from here on, which the editor already accepted as the price
	// of its own UI.
	if (!screenInitBottomTarget()) {
		// P24, wave 7 — same contract again. screenInitBottomTarget owns no teardown
		// of its own here (it is gfx/screen.c's shared target, not this scene's — see
		// titleExit, which never tears it down either); what IS this scene's is the
		// vbo, the font and the atlas acquired just above, so those are what unwind.
		linearFree(s_vbo);
		s_vbo = NULL;
		textExit();
		atlasExit();
		return false;
	}

	unsigned seed = 0xA9515u;
	for (int i = 0; i < STAR_COUNT; i++) {
		seed = seed * 1103515245u + 12345u;
		s_starX[i] = (float)((seed >> 16) % APSIS_TOP_W);
		seed = seed * 1103515245u + 12345u;
		s_starY[i] = (float)((seed >> 16) % APSIS_TOP_H);
		seed = seed * 1103515245u + 12345u;
		s_starA[i] = 0.20f + (float)((seed >> 16) % 100) * 0.0060f;
	}

	s_sel    = 0;
	s_choice = TITLE_NONE;
	s_panel  = false;
	s_used   = 0;
	// P22. The view too, for the same reason s_panel is cleared: coming back to the title
	// after a flight must land on the menu, not on whichever screen was open when PLAY was
	// pressed. s_setSel goes with it so the help line matches the highlight.
	s_view   = VIEW_MENU;
	s_setSel = 0;

	// P24, wave 8. The worlds view's own state, completing what the two lines above start.
	//
	// STATED HONESTLY, BECAUSE THE OBVIOUS STORY IS WRONG. The tempting write-up is that
	// s_deleteArmed surviving here is a data-loss bug: the tap handler is
	// `if (s_deleteArmed && slotsExists(i)) { ...delete... }` with no second prompt, so an
	// arm that outlived a trip to the editor would delete a world on first touch. It is NOT
	// reachable. Every entry to the worlds view goes through PLAY on the menu, which clears
	// the flag on the way in, and titleInit's `s_view = VIEW_MENU` above guarantees a
	// re-entered title starts on the menu. Same for the other two: VIEW_KEYBOARD is only
	// entered from the empty-slot branch, which sets s_slotEdit and blanks s_name itself.
	//
	// So this is defence in depth, not a fix — three variables brought under the contract
	// title.h states for this scene ("must leave nothing behind", because main.c re-enters
	// it every title/editor/world loop) instead of relying on each entry path to remember.
	// The entry-side clears stay; they are the ones that are load-bearing today. What this
	// buys is that a NEW way into either view cannot silently inherit a previous visit's
	// confirmation latch, and that is worth three assignments in a function that already
	// does exactly this for s_view and s_setSel two lines up.
	s_deleteArmed = false;
	s_slotEdit    = 0;
	s_name[0]     = '\0';

	// 13.x. The settings and the worlds. Migration first, so a pre-slots rocket shows up
	// in slot 1 rather than vanishing behind the new layout; config second, so the
	// volume the player chose is what the mixer is running.
	slotsMigrateLegacy();
	configLoad();
	return true;
}

void titleExit(void)
{
	if (s_vbo) {
		linearFree(s_vbo);
		s_vbo = NULL;
	}
	textExit();
	atlasExit();
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------

// What A does on the panel, given where the updater has got to. Returns false when
// there is nothing for A to do — while the worker is busy, and when the updater could
// not start at all.
static bool panelActionAvailable(void)
{
	if (!updaterAvailable() || updaterBusy())
		return false;
	return true;
}

// P22 — the value shown on the right of a settings row. Returned into `out` rather than
// as a pointer, because the volume's is formatted and the rest are literals, and one
// caller reading one buffer beats a caller that has to know which kind each row is.
static void settingsValue(int row, char *out, size_t size)
{
	switch (row) {
	case SET_VOLUME:
		snprintf(out, size, "%d%%", (int)(configVolume() * 100.0f + 0.5f));
		break;
	case SET_PARTICLES:  snprintf(out, size, "%s", configParticles()  ? "ON" : "OFF"); break;
	case SET_TRAJECTORY: snprintf(out, size, "%s", configTrajectory() ? "ON" : "OFF"); break;
	case SET_METRICS:    snprintf(out, size, "%s", configMetrics()    ? "ON" : "OFF"); break;
	case SET_UPDATES:    snprintf(out, size, "%s", "OPEN");                            break;
	default:             out[0] = '\0';                                                break;
	}
}

// Act on the highlighted row. `dir` is -1, +1 or 0: the first two come from left/right and
// only the volume distinguishes them, the third from A. A toggle treats all three the same
// on purpose — pressing right on a switch that is already ON should not feel broken.
static void settingsActivate(int row, int dir)
{
	switch (row) {
	case SET_VOLUME:
		if (dir == 0)
			return;   // A on a slider has no obvious meaning; left and right do
		configSetVolume(configVolume() + 0.1f * (float)dir);
		audioPlay(AUDIO_SND_UI_TICK);
		return;

	case SET_PARTICLES:  configSetParticles(!configParticles());   break;
	case SET_TRAJECTORY: configSetTrajectory(!configTrajectory()); break;
	case SET_METRICS:    configSetMetrics(!configMetrics());       break;

	case SET_UPDATES:
		// Opening the panel starts the check, exactly as choosing OPTIONS used to:
		// the player asked the question by opening it.
		s_panel = true;
		updaterStartCheck();
		break;

	default:
		return;
	}
	audioPlay(AUDIO_SND_UI_OK);
}

// One frame of the settings list. Touch first, then the pad, so a stylus tap on a row that
// is not the highlighted one acts on the row it landed on rather than on the highlight.
static void settingsUpdate(u32 down, const touchPosition *tp, bool tvalid)
{
	if (down & KEY_B) {
		s_view = VIEW_MENU;
		audioPlay(AUDIO_SND_UI_OK);
		return;
	}

	if (tvalid && (down & KEY_TOUCH)) {
		const float fx = (float)tp->px;
		const float fy = (float)tp->py;
		for (int i = 0; i < SET_COUNT; i++) {
			const float y0 = SET_ROW_TOP + SET_ROW_STEP * (float)i;
			if (fy < y0 || fy > y0 + SET_ROW_H)
				continue;
			if (fx < SET_ROW_X || fx > SET_ROW_X + SET_ROW_W)
				continue;

			s_setSel = i;

			// The volume row carries its own minus and plus, so a tap inside either
			// plate is that plate's press and NOT a press on the row. Tested before
			// the row action for that reason; a tap anywhere else on the row does
			// nothing, because there is no sane single meaning for "tap a slider".
			if (i == SET_VOLUME) {
				const float px = SET_ROW_X + SET_ROW_W - 8.0f - SET_STEP_BTN;
				const float mx = px - SET_STEP_GAP - SET_STEP_BTN;
				if (fx >= px && fx <= px + SET_STEP_BTN)
					settingsActivate(SET_VOLUME, +1);
				else if (fx >= mx && fx <= mx + SET_STEP_BTN)
					settingsActivate(SET_VOLUME, -1);
				return;
			}

			settingsActivate(i, 0);
			return;
		}
		return;
	}

	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);
	if (step) {
		s_setSel = (s_setSel + step + SET_COUNT) % SET_COUNT;
		audioPlay(AUDIO_SND_UI_TICK);
		return;
	}

	const int dir = ((down & (KEY_RIGHT | KEY_CSTICK_RIGHT | KEY_CPAD_RIGHT)) ? 1 : 0) -
	                ((down & (KEY_LEFT  | KEY_CSTICK_LEFT  | KEY_CPAD_LEFT))  ? 1 : 0);
	if (dir) {
		settingsActivate(s_setSel, dir);
		return;
	}

	if (down & KEY_A)
		settingsActivate(s_setSel, 0);
}

// One frame of the update panel. Split out so titleUpdate reads as "menu, or panel"
// rather than as one function with two jobs interleaved.
static void panelUpdate(u32 down)
{
	const UpdateState state = updaterState();

	// THE TWO BUTTONS, on the bottom screen while the panel is open.
	//
	// This screen used to carry a volume slider, which was there because the updater had
	// taken the OPTIONS door and the volume had nowhere else to go. The volume now lives on
	// the settings list that opens this panel, and the space it leaves is what the panel
	// actually needed: something to press.
	//
	// He asked for a button that can be clicked to check, and that comes back and says
	// whether there is an update. The check was always on A; A is not discoverable on a
	// touch screen, and "A CHECK AGAIN" printed in grey at the bottom of the other screen is
	// not a button. This is the same action with a plate around it. Both routes feed the
	// same switch below, so there is exactly one description of what each state does.
	if ((down & KEY_TOUCH)) {
		touchPosition tp;
		hidTouchRead(&tp);
		const float fx = (float)tp.px;
		const float fy = (float)tp.py;
		if (tp.px != 0 && tp.py != 0 && fx < (float)APSIS_BOT_W && fy < (float)APSIS_BOT_H) {
			if (fx >= PBTN_X && fx <= PBTN_X + PBTN_W &&
			    fy >= PBTN_ACT_Y && fy <= PBTN_ACT_Y + PBTN_H) {
				if (panelActionAvailable())
					down |= KEY_A;   // fall through to the one A handler below
			} else if (fx >= PBTN_BACK_X && fx <= PBTN_BACK_X + PBTN_BACK_W &&
			           fy >= PBTN_BACK_Y && fy <= PBTN_BACK_Y + PBTN_BACK_H) {
				down |= KEY_B;       // and the one B handler
			}
		}
	}

	// B leaves — except while the worker owns the job. A download cancelled halfway
	// leaves a half-written title on the SD card that the player then has to find and
	// delete through Data Management, so the way out is simply not offered.
	if ((down & KEY_B) && !updaterBusy()) {
		s_panel = false;
		audioPlay(AUDIO_SND_UI_OK);
		return;
	}

	if (!(down & KEY_A) || !panelActionAvailable())
		return;

	switch (state) {
	case UPDATE_AVAILABLE:
		audioPlay(AUDIO_SND_UI_OK);
		updaterStartInstall();
		break;

	case UPDATE_DONE:
		// The install has already happened; this points the chainloader at it and asks
		// main.c to fall out of the loop. Nothing else may run after this — see
		// net/updater.h's updaterRelaunch.
		audioPlay(AUDIO_SND_UI_OK);
		updaterRelaunch();
		s_choice = TITLE_RELAUNCH;
		break;

	default:
		// IDLE, UP_TO_DATE and FAILED all mean "ask again". A failed check that the
		// player can simply retry is most of what goes wrong here — wifi that was not
		// up yet, an access point that wanted a login page.
		audioPlay(AUDIO_SND_UI_OK);
		updaterStartCheck();
		break;
	}
}

bool titleUpdatePanelOpen(void)
{
	return s_panel;
}

// One frame of the world list. `tp` is already validated by the caller.
static void worldsUpdate(u32 down, const touchPosition *tp)
{
	// B backs out to the menu, and disarms a delete on the way.
	if (down & KEY_B) {
		s_view = VIEW_MENU;
		s_deleteArmed = false;
		audioPlay(AUDIO_SND_UI_TICK);
		return;
	}

	if (!(down & KEY_TOUCH))
		return;

	const float fx = (float)tp->px;
	const float fy = (float)tp->py;

	for (int i = 0; i < SLOT_COUNT; i++) {
		const float y0 = SLOT_ROW_TOP + SLOT_ROW_STEP * (float)i;
		if (fy < y0 || fy > y0 + SLOT_ROW_H || fx < SLOT_ROW_X || fx > SLOT_ROW_X + SLOT_ROW_W)
			continue;

		if (s_deleteArmed && slotsExists(i)) {
			slotsDelete(i);
			s_deleteArmed = false;
			audioPlay(AUDIO_SND_UI_OK);
		} else if (slotsExists(i)) {
			slotsSetActive(i);
			s_choice = TITLE_BUILD;   // open the world's rocket in the VAB
			audioPlay(AUDIO_SND_UI_OK);
		} else {
			s_view     = VIEW_KEYBOARD;
			s_slotEdit = i;
			s_name[0]  = '\0';
			// P24, wave 7 — DEFECT: an arm from moments ago (PLAY -> DELETE) survived a
			// trip to the keyboard and back, because neither leaving for the keyboard nor
			// B-ing back out of it touched the flag — only PLAY-from-the-menu cleared it.
			// A player who tapped an EMPTY slot has moved on to naming a world, not
			// deleting one, so this is the transition that should end the arm: clearing
			// it HERE means every way back to the worlds view — B from the keyboard, or
			// CREATE going straight to the VAB — returns with delete disarmed, without
			// having to also touch each of those return paths individually.
			s_deleteArmed = false;
			audioPlay(AUDIO_SND_UI_TICK);
		}
		return;
	}

	// DELETE arms (or disarms) below the rows.
	const float dy = SLOT_ROW_TOP + SLOT_ROW_STEP * (float)SLOT_COUNT + 8.0f;
	if (fy >= dy && fy <= dy + BTN_H && fx >= SLOT_ROW_X && fx <= SLOT_ROW_X + 92.0f) {
		s_deleteArmed = !s_deleteArmed;
		audioPlay(AUDIO_SND_UI_TICK);
	}
}

// True if the tap landed on keyboard key `k`'s cell.
static bool kbHit(const touchPosition *tp, int k)
{
	const float x0 = KB_LEFT_X + (float)(k % KB_COLS) * KB_CELL_W;
	const float y0 = KB_TOP_Y + (float)(k / KB_COLS) * KB_CELL_H;
	const float fx = (float)tp->px;
	const float fy = (float)tp->py;
	return fx >= x0 && fx <= x0 + KB_CELL_W && fy >= y0 && fy <= y0 + KB_CELL_H;
}

// One frame of the naming keyboard. 26 letters at indices 0..25, backspace at 26.
static void keyboardUpdate(u32 down, const touchPosition *tp)
{
	// B backs out without keeping anything typed.
	if (down & KEY_B) {
		s_view = VIEW_WORLDS;
		audioPlay(AUDIO_SND_UI_TICK);
		return;
	}

	if (!(down & KEY_TOUCH))
		return;

	for (int k = 0; k <= 26; k++) {
		if (!kbHit(tp, k))
			continue;

		if (k == 26) {
			if (s_name[0] != '\0')
				s_name[strlen(s_name) - 1] = '\0';
			audioPlay(AUDIO_SND_UI_TICK);
			return;
		}

		const size_t n = strlen(s_name);
		if (n < sizeof s_name - 1) {
			s_name[n]     = (char)('A' + k);
			s_name[n + 1] = '\0';
			audioPlay(AUDIO_SND_UI_TICK);
		}
		return;
	}

	// CREATE, centred under the grid. An empty name is not a name; it does nothing
	// rather than inventing "WORLD 1" for a player who may not want it.
	const float cy = KB_TOP_Y + (float)((26 / KB_COLS) + 1) * KB_CELL_H + 10.0f;
	const float fy = (float)tp->py;
	const float fx = (float)tp->px;
	if (fy >= cy && fy <= cy + BTN_H &&
	    fx >= BTN_X && fx <= BTN_X + BTN_W && s_name[0] != '\0') {
		slotsCreate(s_slotEdit, s_name);
		slotsSetActive(s_slotEdit);
		s_choice = TITLE_BUILD;   // straight into the VAB with the new world
		audioPlay(AUDIO_SND_UI_OK);
	}
}

void titleUpdate(float dt)
{
	(void)dt;

	if (s_choice != TITLE_NONE)
		return;

	// Not const, for exactly one writer: a touch on a button feeds KEY_A back into the
	// handler below, so a tap is select-and-commit — what a button is.
	u32 down = hidKeysDown();

	// The bottom screen has no skip of its own here (C20 is the editor's optimisation,
	// keyed to state the editor owns), so every title frame owes the target a redraw.
	//
	// P22 — ABOVE the panel branch, not below it. It used to sit after the early return, so
	// with the update panel open the bottom screen was never marked dirty and kept whatever
	// frame it had when the panel opened. That was invisible while the panel's bottom screen
	// held a volume slider that only moved on touch; it is very visible now that it holds a
	// button whose label follows the updater's state — the first run showed the top screen
	// reading UP TO DATE over a bottom screen still reading PLEASE WAIT.
	screenMarkBottomDirty();

	if (s_panel) {
		panelUpdate(down);
		return;
	}

	// START is QUIT wherever you are standing. main.c's loop already treats START as
	// "leave this scene"; on the title there is nothing to leave to.
	if ((down & KEY_START) && s_view == VIEW_MENU) {
		s_choice = TITLE_QUIT;
		audioPlay(AUDIO_SND_UI_OK);
		return;
	}

	touchPosition tp;
	hidTouchRead(&tp);
	const bool tvalid = (tp.px != 0 && tp.py != 0 &&
	                     tp.px < APSIS_BOT_W && tp.py < APSIS_BOT_H);

	if (s_view == VIEW_WORLDS) {
		if (tvalid)
			worldsUpdate(down, &tp);
		else if (down & KEY_B)
			worldsUpdate(KEY_B, &tp);
		return;
	}
	if (s_view == VIEW_KEYBOARD) {
		if (tvalid)
			keyboardUpdate(down, &tp);
		else if (down & KEY_B)
			keyboardUpdate(KEY_B, &tp);
		return;
	}
	if (s_view == VIEW_SETTINGS) {
		settingsUpdate(down, &tp, tvalid);
		return;
	}

	// D-pad and circle pad both move the highlight. The circle pad is read through
	// hidKeysDown's KEY_C* aliases rather than the analogue position, so a held stick
	// steps once — a menu that scrolls at 60 rows a second is unusable, and that is
	// exactly what reading circlePosition here would produce.
	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);

	if (step) {
		// Wraps, because three buttons on a screen with no scrollbar read as a ring,
		// and a player holding down at QUIT expecting PLAY is not making a mistake.
		s_sel = (s_sel + step + MENU_COUNT) % MENU_COUNT;
		audioPlay(AUDIO_SND_UI_TICK);
	}

	// THE BUTTONS ARE TOUCHED. The bottom screen is the touch panel, so the menu reacts
	// to the stylus directly: a tap activates the button it landed on — select AND
	// commit in one press, which is what a button is. The D-pad and A remain for a hand
	// already holding the console, and because the desktop harness can drive buttons but
	// not a stylus (H20).
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		if (tp.px != 0 && tp.py != 0 && tp.px < APSIS_BOT_W && tp.py < APSIS_BOT_H) {
			const float fy = (float)tp.py;
			for (int i = 0; i < MENU_COUNT; i++) {
				const float y0 = BTN_TOP_Y + BTN_STEP * (float)i;
				if (fy >= y0 && fy <= y0 + BTN_H &&
				    (float)tp.px >= BTN_X && (float)tp.px <= BTN_X + BTN_W) {
					s_sel = i;
					down |= KEY_A;   // fall through to the A handler below
					break;
				}
			}
		}
	}

	if (down & KEY_A) {
		if (s_sel == MENU_ROW_OPTIONS) {
			// P22. OPTIONS opens the SETTINGS LIST now, not the updater. The updater
			// is one row on that list — it is a setting-shaped thing, but it is not
			// the only one, and it had no business owning the door.
			s_view   = VIEW_SETTINGS;
			s_setSel = 0;
		} else if (s_menuChoice[s_sel] == TITLE_BUILD) {
			// PLAY opens the world list, not the VAB directly: pick a world or name
			// a new one, and THAT is what the VAB opens.
			s_view = VIEW_WORLDS;
			s_deleteArmed = false;
		} else {
			s_choice = s_menuChoice[s_sel];
		}
		audioPlay(AUDIO_SND_UI_OK);
	}
}

TitleChoice titleChoice(void)
{
	return s_choice;
}

// ---------------------------------------------------------------------------
// The update panel's text
// ---------------------------------------------------------------------------

// One line of `text` starting at `from`, at most `cols` characters, broken on a space
// where there is one. Returns the index to start the next line at, which skips the space
// that was broken on so it does not open the following line. Returns `from` unchanged
// only when there is nothing left, which is what ends the caller's loop.
static size_t wrapLine(const char *text, size_t from, size_t cols,
                       char *out, size_t outSize)
{
	const size_t length = strlen(text);
	out[0] = '\0';

	if (from >= length)
		return from;

	size_t take = length - from;
	if (take > cols)
		take = cols;

	// Only look for a space when the line is actually being cut. A line that fits ends
	// at the end of the string and must not be shortened to the last space in it.
	if (from + take < length) {
		size_t brk = take;
		while (brk > 0 && text[from + brk] != ' ')
			brk--;
		if (brk > 0)
			take = brk;
	}

	if (take + 1 > outSize)
		take = outSize - 1;

	memcpy(out, text + from, take);
	out[take] = '\0';

	size_t next = from + take;
	while (text[next] == ' ')
		next++;
	return next;
}

// The short label above the message — what state the updater is in, in the player's
// words rather than the enum's.
static const char *panelStateLabel(UpdateState state)
{
	switch (state) {
	case UPDATE_IDLE:        return "READY";
	case UPDATE_CHECKING:    return "CHECKING";
	case UPDATE_UP_TO_DATE:  return "UP TO DATE";
	case UPDATE_AVAILABLE:   return "UPDATE AVAILABLE";
	case UPDATE_DOWNLOADING: return "DOWNLOADING";
	case UPDATE_INSTALLING:  return "INSTALLING";
	case UPDATE_DONE:        return "INSTALLED";
	case UPDATE_FAILED:      return "FAILED";
	}
	return "";
}

// P22 — what the panel's own button says. The SAME switch panelUpdate acts on, worded as
// an instruction rather than as a key hint, because the plate it is printed on is the
// thing being pressed. Kept next to panelHint so the two cannot describe different
// actions for the same state without it being obvious in the diff.
static const char *panelActionLabel(UpdateState state)
{
	if (!updaterAvailable())
		return "UNAVAILABLE";
	if (updaterBusy())
		return "PLEASE WAIT";

	switch (state) {
	case UPDATE_AVAILABLE: return "INSTALL NOW";
	case UPDATE_DONE:      return "RESTART NOW";
	default:               return "CHECK FOR UPDATE";
	}
}

// What the bottom line of the panel offers, which is the only thing telling the player
// that A does something different in each state.
static const char *panelHint(UpdateState state)
{
	if (!updaterAvailable())
		return "B BACK";
	if (updaterBusy())
		return "PLEASE WAIT";

	switch (state) {
	case UPDATE_AVAILABLE: return "A INSTALL   B BACK";
	case UPDATE_DONE:      return "A RESTART INTO THE NEW VERSION";
	default:               return "A CHECK AGAIN   B BACK";
	}
}

// ---------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------

void titleDraw(void)
{
	C3D_BindProgram(screenShader());

	C3D_AttrInfo *attr = C3D_GetAttrInfo();
	vertexDeclareAttrs(attr);

	C3D_BufInfo *buf = C3D_GetBufInfo();
	BufInfo_Init(buf);
	BufInfo_Add(buf, s_vbo, sizeof(Vertex), 3, 0x210);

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

	// P24, wave 7 — DEFECT: net/updater.c:47-57's contract is that the worker fills
	// s_msg/s_latest/s_assetUrl/s_progress BEFORE it moves s_state, and that the reader
	// takes s_state FIRST and only then touches the rest. This function used to honour
	// only half of that: it read updaterState() once for the header, then called
	// updaterProgress()/updaterMessage()/updaterLatestVersion()/updaterProgress() again
	// (four more independent reads) and updaterState() a THIRD time for the bottom-screen
	// button label — six separate looks at cross-thread state spread across one frame,
	// on the normal busy path that runs every frame a check or download is in flight. A
	// worker state change landing between any two of those reads could paint a header for
	// one state next to a message, a progress-bar width, a percentage, or a button label
	// for a different one.
	//
	// The fix: ONE snapshot, taken here before anything this frame reads updater state,
	// with the strings and the progress value copied out right after — so the progress
	// bar rect below, the panel text block on the top screen, and the action button on
	// the bottom screen all draw from the SAME instant instead of each rolling its own
	// dice. `state` at line ~1175 and the panelActionLabel() call near the bottom of this
	// function both now reuse `panelState` rather than calling updaterState() again.
	//
	// Said plainly, because this is easy to overclaim: this makes the panel
	// SELF-CONSISTENT within a frame — it can no longer contradict itself between its own
	// draw calls. It does NOT make the snapshot itself atomic. s_msg and s_latest are
	// plain, non-volatile char arrays with no lock; a copy that races a same-frame
	// setMessage()/setState() on the worker side can, in principle, still land on a
	// hybrid of the old and new text for one frame. That possibility existed before this
	// change and is unchanged by it — what changes is that every draw call THIS frame now
	// agrees with every other one.
	const UpdateState panelState    = updaterState();
	const int         panelProgress = updaterProgress();
	char panelMsg[192];
	char panelLatest[32];
	snprintf(panelMsg, sizeof(panelMsg), "%s", updaterMessage());
	snprintf(panelLatest, sizeof(panelLatest), "%s", updaterLatestVersion());

	// -- span 1: everything that samples the PART atlas -----------------------------
	const int atlasFirst = s_used;

	pushBackdrop();

	for (int i = 0; i < STAR_COUNT; i++)
		pushRect(s_starX[i], s_starY[i], 1.0f, 1.0f,
		         STAR_R, STAR_G, STAR_B, s_starA[i]);

	// P22 — the settings screen borrows the update panel's body so the two read as the same
	// kind of thing: the list is on the touch panel, and this is the sheet of paper it is
	// written on. Only drawn when the update panel is NOT open, because opening the updater
	// from the list replaces what the top screen is explaining.
	if (s_view == VIEW_SETTINGS && !s_panel) {
		pushRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H,
		         VOID_R, VOID_G, VOID_B, PANEL_ALPHA);
		pushRect(PANEL_X + PANEL_BAR_INSET, PANEL_Y + PANEL_RULE_DY,
		         PANEL_W - PANEL_BAR_INSET * 2.0f, 1.0f,
		         ORBIT_R, ORBIT_G, ORBIT_B, 0.55f);
	}

	if (s_panel) {
		// The panel body, near-opaque VOID so the stars behind it do not read through
		// the text. Not fully opaque: a hair of the star field showing through the
		// corners is what makes it look like a panel on this screen rather than a
		// screen of its own.
		pushRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H,
		         VOID_R, VOID_G, VOID_B, PANEL_ALPHA);

		// A one-pixel ORBIT rule under the header, which is all the separation two
		// rows of 8 px text need at this size. PANEL_RULE_DY, not a literal: at 26 it
		// was drawn THROUGH the scale-2 header.
		pushRect(PANEL_X + PANEL_BAR_INSET, PANEL_Y + PANEL_RULE_DY,
		         PANEL_W - PANEL_BAR_INSET * 2.0f, 1.0f,
		         ORBIT_R, ORBIT_G, ORBIT_B, 0.55f);

		// The progress bar, drawn only when the updater has a real percentage. A bar
		// invented from an unknown length would be a lie about how long this takes.
		//
		// P24, wave 7 — reuses this frame's `panelProgress` snapshot (see the comment by
		// its declaration above) instead of calling updaterProgress() again, so this
		// rect's width cannot disagree with the "N%" text drawn from the same value
		// later in the font span below.
		const int progress = panelProgress;
		if (progress >= 0) {
			const float bx = PANEL_X + PANEL_BAR_INSET;
			const float bw = PANEL_W - PANEL_BAR_INSET * 2.0f;
			const float pct = (progress > 100 ? 100.0f : (float)progress) * 0.01f;

			pushRect(bx, PANEL_BAR_Y, bw, PANEL_BAR_H,
			         SHADE_R, SHADE_G, SHADE_B, 0.30f);
			if (pct > 0.0f)
				pushRect(bx, PANEL_BAR_Y, bw * pct, PANEL_BAR_H,
				         ORBIT_R, ORBIT_G, ORBIT_B, 0.90f);
		}
	}
	// The MENU GEOMETRY IS NOT ON THIS SCREEN ANY MORE — the buttons live on the bottom
	// one, drawn in the bottom pass below. The top screen keeps the backdrop, the stars
	// and the update panel's body.

	const int atlasCount = s_used - atlasFirst;

	// -- span 2: everything that samples the FONT sheet -----------------------------
	//
	// One contiguous run, drawn after ONE textBind — gfx/text.h's contract. Splitting
	// it would cost a second bind for nothing.
	const int fontFirst = s_used;
	{
		const char *const title = "APSIS";
		const char *const sub   = "ORBITAL FLIGHT SIMULATOR";

		s_used += textDraw(title,
		                   ((float)APSIS_TOP_W - textWidth(title, WORDMARK_SCALE)) * 0.5f,
		                   WORDMARK_Y, WORDMARK_SCALE, APSIS_TOP_H,
		                   STAR_R, STAR_G, STAR_B, 1.0f,
		                   &s_vbo[s_used], MAX_VERTS - s_used);

		s_used += textDraw(sub,
		                   ((float)APSIS_TOP_W - textWidth(sub, SUBTITLE_SCALE)) * 0.5f,
		                   SUBTITLE_Y, SUBTITLE_SCALE, APSIS_TOP_H,
		                   ORBIT_R, ORBIT_G, ORBIT_B, 1.0f,
		                   &s_vbo[s_used], MAX_VERTS - s_used);

		// THE CREDIT. The machine that wrote the game, then the person it was written
		// for — the order a title card reads.
		//
		// NOT DRAWN WHILE A PANEL IS OPEN, which is what he reported as the update text
		// clipping. Both credit lines sit at y 92 and 106, inside the panel's 80..212
		// body — and the panel body is a RECT, drawn in the atlas span, while these are
		// FONT, drawn in the span after it. Near-opaque or not, the panel cannot cover
		// something that is painted on top of it, so the credit read straight through the
		// header and the rule. The fix is not more alpha; it is not drawing them.
		if (!s_panel && s_view != VIEW_SETTINGS) {
			const char *const credit1 = "CREATED BY CLAUDE";
			const char *const credit2 = "AND STEVE";
			s_used += textDraw(credit1,
			                   ((float)APSIS_TOP_W -
			                    textWidth(credit1, CREDIT_SCALE)) * 0.5f,
			                   CREDIT_1_Y, CREDIT_SCALE, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
			s_used += textDraw(credit2,
			                   ((float)APSIS_TOP_W -
			                    textWidth(credit2, CREDIT_SCALE)) * 0.5f,
			                   CREDIT_2_Y, CREDIT_SCALE, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}

		// P22 — the settings screen's own top-screen text: the heading, and one line
		// saying what the highlighted row does. Wrapped on the same PANEL_MSG_COLS as
		// the updater's message, using the same wrapLine, because the help strings are
		// written to fit one line and a longer one added later must not run off the
		// panel silently.
		if (s_view == VIEW_SETTINGS && !s_panel) {
			const char *const head = "SETTINGS";
			s_used += textDraw(head,
			                   ((float)APSIS_TOP_W -
			                    textWidth(head, PANEL_HEAD_SC)) * 0.5f,
			                   PANEL_HEAD_Y, PANEL_HEAD_SC, APSIS_TOP_H,
			                   ORBIT_R, ORBIT_G, ORBIT_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			const char *const label = s_setLabel[s_setSel];
			s_used += textDraw(label, PANEL_X + PANEL_BAR_INSET, PANEL_ROW_Y,
			                   PANEL_ROW_SC, APSIS_TOP_H,
			                   STAR_R, STAR_G, STAR_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			const char *const help = s_setHelp[s_setSel];
			size_t at = 0;
			for (int line = 0; line < PANEL_MSG_ROWS; line++) {
				char wrapped[PANEL_MSG_COLS + 1];
				const size_t next = wrapLine(help, at, PANEL_MSG_COLS,
				                             wrapped, sizeof(wrapped));
				if (next == at)
					break;
				at = next;
				s_used += textDraw(wrapped, PANEL_X + PANEL_BAR_INSET,
				                   PANEL_MSG_Y + (float)line * PANEL_ROW_STEP,
				                   PANEL_ROW_SC, APSIS_TOP_H,
				                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			const char *const shint = "A CHANGE   B BACK";
			s_used += textDraw(shint,
			                   ((float)APSIS_TOP_W -
			                    textWidth(shint, HINT_SCALE)) * 0.5f,
			                   HINT_Y, HINT_SCALE, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}

		if (s_panel) {
			// P24, wave 7 — reuses this frame's `panelState` snapshot rather than a
			// fresh updaterState() call; see the comment where it is taken, above.
			const UpdateState state = panelState;
			const bool failed = (state == UPDATE_FAILED);

			// Header. The state, not the word "UPDATE" — the player already knows
			// which panel they opened, and what they came to find out is the answer.
			const char *const head = panelStateLabel(state);
			s_used += textDraw(head,
			                   ((float)APSIS_TOP_W -
			                    textWidth(head, PANEL_HEAD_SC)) * 0.5f,
			                   PANEL_HEAD_Y, PANEL_HEAD_SC, APSIS_TOP_H,
			                   failed  ? HAZARD_R : ORBIT_R,
			                   failed  ? HAZARD_G : ORBIT_G,
			                   failed  ? HAZARD_B : ORBIT_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			// The two version rows. INSTALLED is always known; NEWEST only once a
			// check has come back, and a row reading "NEWEST" with nothing after it
			// would look like a bug rather than like a question not yet asked.
			char row[64];
			snprintf(row, sizeof(row), "INSTALLED  %s", APSIS_VERSION);
			// P24, wave 7 — DEFECT: textDraw has no clip rectangle, so a version string
			// long enough runs straight past the panel's right edge (roughly 44 chars
			// from this x) and off the 400 px screen entirely (roughly 49). APSIS_VERSION
			// is fixed and short, but updaterLatestVersion() below is a GitHub release
			// tag this program does not control.
			//
			// The message three rows down already solved exactly this by wrapping to
			// PANEL_MSG_COLS. Wrapping is wrong HERE, though: wrapLine breaks on the
			// first space that lets it hit the budget, and this row's first space sits
			// right after the label ("INSTALLED  1.2.3-a-long-tag") — a wrap would drop
			// the entire version rather than shorten it, and a second line would land at
			// PANEL_ROW_Y + 2*PANEL_ROW_STEP = 150, eight pixels above the message block
			// at PANEL_MSG_Y (158). So this is a hard truncation instead, budgeted at the
			// SAME PANEL_MSG_COLS the message already proved safe for this x — one column
			// count for the panel, not two.
			if (strlen(row) > PANEL_MSG_COLS)
				row[PANEL_MSG_COLS] = '\0';
			s_used += textDraw(row, PANEL_X + PANEL_BAR_INSET, PANEL_ROW_Y,
			                   PANEL_ROW_SC, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			// P24, wave 7 — reuses this frame's `panelLatest` snapshot copy instead of
			// two more independent updaterLatestVersion() calls, so this row cannot
			// print a version the header/message above already moved past.
			if (panelLatest[0] != '\0') {
				snprintf(row, sizeof(row), "NEWEST     %s", panelLatest);
				// P24, wave 7 — same guard, same reason: see INSTALLED above.
				if (strlen(row) > PANEL_MSG_COLS)
					row[PANEL_MSG_COLS] = '\0';
				s_used += textDraw(row, PANEL_X + PANEL_BAR_INSET,
				                   PANEL_ROW_Y + PANEL_ROW_STEP,
				                   PANEL_ROW_SC, APSIS_TOP_H,
				                   STAR_R, STAR_G, STAR_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			// The message, wrapped. An updater that could not start at all never sets
			// one, so that case gets its own line rather than an empty panel — this is
			// what a .3dsx build shows, every time, and "nothing happened" would be
			// the worst possible way to report it.
			// P24, wave 7 — `panelMsg` is this frame's snapshot copy, not a fresh
			// updaterMessage() call; see the comment above where it was taken.
			const char *const msg =
				updaterAvailable()
					? panelMsg
					: "UPDATES NEED THE CIA BUILD ON A CONSOLE RUNNING CFW";

			// ONE line while a progress bar is on screen, three otherwise. The
			// percentage is right-aligned just above the bar, and at three lines the
			// third would land on it. Capping the rows makes the two impossible to
			// collide by construction rather than by hoping every DOWNLOADING message
			// stays short — which is the same class of mistake as the header and the
			// rule above.
			//
			// P24, wave 7 — reuses `panelProgress`, this frame's snapshot, so the row
			// count picked here cannot disagree with the "N%" text or the bar rect,
			// both of which now read the same value.
			const int msgRows = (panelProgress >= 0) ? 1 : PANEL_MSG_ROWS;

			size_t at = 0;
			for (int line = 0; line < msgRows; line++) {
				char wrapped[PANEL_MSG_COLS + 1];
				const size_t next = wrapLine(msg, at, PANEL_MSG_COLS,
				                             wrapped, sizeof(wrapped));
				if (next == at)
					break;
				at = next;

				s_used += textDraw(wrapped, PANEL_X + PANEL_BAR_INSET,
				                   PANEL_MSG_Y + (float)line * PANEL_ROW_STEP,
				                   PANEL_ROW_SC, APSIS_TOP_H,
				                   failed ? HAZARD_R : SHADE_R,
				                   failed ? HAZARD_G : SHADE_G,
				                   failed ? HAZARD_B : SHADE_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			// The percentage, right-aligned over its own bar so the number and the
			// fill can never disagree about where they came from.
			//
			// P24, wave 7 — and now cannot disagree with the BAR RECT drawn in the atlas
			// span earlier in this same frame either: both reuse `panelProgress`.
			const int progress = panelProgress;
			if (progress >= 0) {
				snprintf(row, sizeof(row), "%d%%", progress);
				s_used += textDraw(row,
				                   PANEL_X + PANEL_W - PANEL_BAR_INSET -
				                       textWidth(row, PANEL_ROW_SC),
				                   PANEL_BAR_Y - 13.0f, PANEL_ROW_SC, APSIS_TOP_H,
				                   STAR_R, STAR_G, STAR_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			const char *const phint = panelHint(state);
			s_used += textDraw(phint,
			                   ((float)APSIS_TOP_W -
			                    textWidth(phint, HINT_SCALE)) * 0.5f,
			                   HINT_Y, HINT_SCALE, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}
		// The MENU TEXT IS NOT ON THIS SCREEN ANY MORE — see the bottom pass below.
	}
	const int fontCount = s_used - fontFirst;

	if (atlasCount > 0) {
		atlasBind();
		C3D_DrawArrays(GPU_TRIANGLES, atlasFirst, atlasCount);
		// The instrument has to see this scene too. Without these two calls the 0.4 readout
		// showed "draws 0 verts 0" over a screen that was visibly full of geometry, which is
		// an instrument reporting a number that is not true — the first Azahar run of 10.3
		// showed exactly that (scratchpad/shots10/t004_none.png).
		//
		// The backdrop is the only full-screen fill here; the stars and the selection bar are
		// small enough that charging them a screen each would drown it. Charged as STARS
		// because that is what the great majority of these quads are.
		metricsCountDrawLayer(MET_LAYER_STARS, (unsigned)atlasCount,
		                      APSIS_TOP_W * APSIS_TOP_H);
	}
	if (fontCount > 0) {
		textBind();
		C3D_DrawArrays(GPU_TRIANGLES, fontFirst, fontCount);
		// Cells, not a screen: six vertices per glyph, each glyph one FONT_CELL_W x
		// FONT_CELL_H box scaled up. The wordmark is scale 3, the menu 2 and the rest 1, so
		// this deliberately under-counts rather than inventing a per-run scale table — an
		// honest floor beats a precise-looking guess.
		metricsCountDrawLayer(MET_LAYER_PARTS, (unsigned)fontCount,
		                      (unsigned)(fontCount / 6) * (FONT_CELL_W * FONT_CELL_H));
	}

	// -- the BOTTOM screen: the menu, the worlds, or the keyboard --------------------
	//
	// The title took the bottom render target in 13.x so the menu could live on the
	// touch panel. Which of the three views draws is the one titleUpdate is in; while
	// the OPTIONS panel is open the pad is the panel's, and the sound controls are what
	// the bottom screen shows instead.
	if (screenDrawOnBottom()) {
		C3D_Mtx bproj;
		Mtx_OrthoTilt(&bproj, 0.0f, (float)APSIS_BOT_W, 0.0f, (float)APSIS_BOT_H,
		              0.0f, 1.0f, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_locProjection, &bproj);

		const int bAtlasFirst = s_used;

		if (s_panel) {
			// P22 — THE TWO BUTTONS. The action plate carries the primary colour when
			// it can be pressed and is dimmed flat when it cannot, so "PLEASE WAIT" is
			// not a button that ignores you; BACK is neutral and smaller because it is
			// the way out, not the thing to do.
			const bool act = panelActionAvailable();
			pushPlate(PBTN_X, PBTN_ACT_Y, PBTN_W, PBTN_H,
			          ORBIT_R, ORBIT_G, ORBIT_B, 1.0f, act ? 0.0f : 0.62f);
			pushPlate(PBTN_BACK_X, PBTN_BACK_Y, PBTN_BACK_W, PBTN_BACK_H,
			          0.227f, 0.251f, 0.286f, 0.92f, 0.0f);
		} else if (s_view == VIEW_SETTINGS) {
			// P22 — THE SETTINGS ROWS. One plate each, the highlighted one brighter,
			// plus the volume row's own minus and plus plates on top of it.
			for (int i = 0; i < SET_COUNT; i++) {
				const float y = SET_ROW_TOP + SET_ROW_STEP * (float)i;
				pushPlate(SET_ROW_X, y, SET_ROW_W, SET_ROW_H,
				          0.090f, 0.110f, 0.150f, 0.94f,
				          i == s_setSel ? 0.0f : 0.30f);
				if (i == s_setSel)
					pushRect(SET_ROW_X, y, 3.0f, SET_ROW_H,
					         ORBIT_R, ORBIT_G, ORBIT_B, 0.95f);
			}

			const float vy = SET_ROW_TOP + SET_ROW_STEP * (float)SET_VOLUME;
			const float px = SET_ROW_X + SET_ROW_W - 8.0f - SET_STEP_BTN;
			const float mx = px - SET_STEP_GAP - SET_STEP_BTN;
			const float bh = SET_STEP_BTN;
			const float by = vy + (SET_ROW_H - bh) * 0.5f;
			pushPlate(mx, by, SET_STEP_BTN, bh, 0.227f, 0.251f, 0.286f, 0.95f, 0.0f);
			pushPlate(px, by, SET_STEP_BTN, bh, 0.227f, 0.251f, 0.286f, 0.95f, 0.0f);
		} else if (s_view == VIEW_MENU) {
			for (int i = 0; i < MENU_COUNT; i++) {
				const float y = BTN_TOP_Y + BTN_STEP * (float)i;
				pushRect(BTN_X, y, BTN_W, BTN_H,
				         VOID_R, VOID_G, VOID_B, i == s_sel ? 0.92f : 0.55f);
			}
			// The selection bar: orbit teal at low alpha over the highlighted button,
			// the same control the top-screen menu used since 10.3, moved with it.
			const float y = BTN_TOP_Y + BTN_STEP * (float)s_sel;
			pushRect(BTN_X - BAR_PAD_X, y - BAR_PAD_Y,
			         BTN_W + BAR_PAD_X * 2.0f, BTN_H + BAR_PAD_Y * 2.0f,
			         ORBIT_R, ORBIT_G, ORBIT_B, 0.22f);
		} else if (s_view == VIEW_WORLDS) {
			for (int i = 0; i < SLOT_COUNT; i++) {
				const float y = SLOT_ROW_TOP + SLOT_ROW_STEP * (float)i;
				pushRect(SLOT_ROW_X, y, SLOT_ROW_W, SLOT_ROW_H,
				         VOID_R, VOID_G, VOID_B, 0.75f);
				if (s_deleteArmed && slotsExists(i))
					pushRect(SLOT_ROW_X, y, SLOT_ROW_W, SLOT_ROW_H,
					         HAZARD_R, HAZARD_G, HAZARD_B, 0.18f);
			}
			const float dy = SLOT_ROW_TOP + SLOT_ROW_STEP * (float)SLOT_COUNT + 8.0f;
			pushRect(SLOT_ROW_X, dy, 92.0f, BTN_H,
			         VOID_R, VOID_G, VOID_B, s_deleteArmed ? 0.92f : 0.55f);
			pushRect(SLOT_ROW_X + 104.0f, dy, 92.0f, BTN_H,
			         VOID_R, VOID_G, VOID_B, 0.55f);
		} else {
			// VIEW_KEYBOARD: the name box, the letter grid, backspace, CREATE.
			pushRect(KB_LEFT_X, NAME_BOX_Y,
			         (float)APSIS_BOT_W - KB_LEFT_X * 2.0f, NAME_BOX_H,
			         VOID_R, VOID_G, VOID_B, 0.85f);
			for (int k = 0; k <= 26; k++) {
				const float x0 = KB_LEFT_X + (float)(k % KB_COLS) * KB_CELL_W;
				const float y0 = KB_TOP_Y + (float)(k / KB_COLS) * KB_CELL_H;
				pushRect(x0, y0, KB_CELL_W - 3.0f, KB_CELL_H - 3.0f,
				         VOID_R, VOID_G, VOID_B, 0.65f);
			}
			const float cy = KB_TOP_Y + (float)((26 / KB_COLS) + 1) * KB_CELL_H + 10.0f;
			pushRect(BTN_X, cy, BTN_W, BTN_H,
			         VOID_R, VOID_G, VOID_B, s_name[0] != '\0' ? 0.92f : 0.35f);
		}

		const int bAtlasCount = s_used - bAtlasFirst;
		if (bAtlasCount > 0) {
			atlasBind();
			C3D_DrawArrays(GPU_TRIANGLES, bAtlasFirst, bAtlasCount);
			metricsCountDrawLayer(MET_LAYER_STARS, (unsigned)bAtlasCount,
			                      APSIS_BOT_W * APSIS_BOT_H);
		}

		const int bFontFirst = s_used;
		if (s_panel) {
			// The action label is VOID on the teal plate for the same reason the build
			// screen's LAUNCH label is: a dark word on a bright plate is the one
			// combination that cannot be mistaken for a caption.
			//
			// P24, wave 7 — DEFECT: this used to be a THIRD independent updaterState()
			// call in the same frame, on the bottom screen, well after the top screen's
			// header/message/version rows had already drawn from their own separate
			// reads. Reuses `panelState`, this frame's one snapshot (see where it is
			// taken, near the top of this function), so the button cannot ask the
			// player to act on a state the top screen already stopped describing.
			const char *const alabel = panelActionLabel(panelState);
			s_used += textDraw(alabel,
			                   PBTN_X + (PBTN_W - textWidth(alabel, MENU_SCALE)) * 0.5f,
			                   PBTN_ACT_Y + (PBTN_H - textHeight(MENU_SCALE)) * 0.5f,
			                   MENU_SCALE, APSIS_BOT_H,
			                   VOID_R, VOID_G, VOID_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			const char *const blabel = "BACK";
			s_used += textDraw(blabel,
			                   PBTN_BACK_X +
			                       (PBTN_BACK_W - textWidth(blabel, MENU_SCALE)) * 0.5f,
			                   PBTN_BACK_Y +
			                       (PBTN_BACK_H - textHeight(MENU_SCALE)) * 0.5f,
			                   MENU_SCALE, APSIS_BOT_H,
			                   updaterBusy() ? SHADE_R : STAR_R,
			                   updaterBusy() ? SHADE_G : STAR_G,
			                   updaterBusy() ? SHADE_B : STAR_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		} else if (s_view == VIEW_SETTINGS) {
			for (int i = 0; i < SET_COUNT; i++) {
				const float y = SET_ROW_TOP + SET_ROW_STEP * (float)i;
				const float ty = y + (SET_ROW_H - textHeight(SET_LABEL_SC)) * 0.5f;
				const bool  on = (i == s_setSel);

				s_used += textDraw(s_setLabel[i], SET_ROW_X + 12.0f, ty,
				                   SET_LABEL_SC, APSIS_BOT_H,
				                   on ? STAR_R : SHADE_R,
				                   on ? STAR_G : SHADE_G,
				                   on ? STAR_B : SHADE_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);

				char val[16];
				settingsValue(i, val, sizeof val);

				// The volume's number sits LEFT of its two plates; every other row's
				// value is flush with the row's right edge. Same rule either way —
				// the value ends where the row's controls begin.
				const float vright = (i == SET_VOLUME)
				    ? SET_ROW_X + SET_ROW_W - 8.0f - SET_STEP_BTN * 2.0f
				          - SET_STEP_GAP - 8.0f
				    : SET_ROW_X + SET_ROW_W - 12.0f;

				s_used += textDraw(val, vright - textWidth(val, SET_LABEL_SC), ty,
				                   SET_LABEL_SC, APSIS_BOT_H,
				                   ORBIT_R, ORBIT_G, ORBIT_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			const float vy = SET_ROW_TOP + SET_ROW_STEP * (float)SET_VOLUME;
			const float px = SET_ROW_X + SET_ROW_W - 8.0f - SET_STEP_BTN;
			const float mx = px - SET_STEP_GAP - SET_STEP_BTN;
			const float gy = vy + (SET_ROW_H - textHeight(MENU_SCALE)) * 0.5f;
			s_used += textDraw("-", mx + (SET_STEP_BTN - textWidth("-", MENU_SCALE)) * 0.5f,
			                   gy, MENU_SCALE, APSIS_BOT_H,
			                   STAR_R, STAR_G, STAR_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
			s_used += textDraw("+", px + (SET_STEP_BTN - textWidth("+", MENU_SCALE)) * 0.5f,
			                   gy, MENU_SCALE, APSIS_BOT_H,
			                   STAR_R, STAR_G, STAR_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			const char *const shint = "TAP A ROW   B BACK";
			s_used += textDraw(shint,
			                   ((float)APSIS_BOT_W - textWidth(shint, HINT_SCALE)) * 0.5f,
			                   BTN_HINT_Y, HINT_SCALE, APSIS_BOT_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		} else if (s_view == VIEW_MENU) {
			for (int i = 0; i < MENU_COUNT; i++) {
				const char *const label = s_menu[i];
				s_used += textDraw(label,
				                   ((float)APSIS_BOT_W -
				                    textWidth(label, MENU_SCALE)) * 0.5f,
				                   BTN_TOP_Y + BTN_STEP * (float)i +
				                       (BTN_H - textHeight(MENU_SCALE)) * 0.5f,
				                   MENU_SCALE, APSIS_BOT_H,
				                   i == s_sel ? STAR_R : SHADE_R,
				                   i == s_sel ? STAR_G : SHADE_G,
				                   i == s_sel ? STAR_B : SHADE_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}
			const char *const hint = "A SELECT   START QUIT";
			s_used += textDraw(hint,
			                   ((float)APSIS_BOT_W - textWidth(hint, HINT_SCALE)) * 0.5f,
			                   BTN_HINT_Y, HINT_SCALE, APSIS_BOT_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		} else if (s_view == VIEW_WORLDS) {
			const char *const head = "SELECT WORLD";
			s_used += textDraw(head, SLOT_ROW_X, 6.0f, HINT_SCALE, APSIS_BOT_H,
			                   ORBIT_R, ORBIT_G, ORBIT_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
			for (int i = 0; i < SLOT_COUNT; i++) {
				char row[24];
				if (slotsExists(i)) {
					char nm[20];
					slotsName(i, nm, sizeof nm);
					snprintf(row, sizeof row, "%d %s", i + 1, nm);
				} else {
					snprintf(row, sizeof row, "%d EMPTY", i + 1);
				}
				s_used += textDraw(row, SLOT_ROW_X + 10.0f,
				                   SLOT_ROW_TOP + SLOT_ROW_STEP * (float)i +
				                       (SLOT_ROW_H - textHeight(HINT_SCALE)) * 0.5f,
				                   HINT_SCALE, APSIS_BOT_H,
				                   STAR_R, STAR_G, STAR_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}
			const float dy = SLOT_ROW_TOP + SLOT_ROW_STEP * (float)SLOT_COUNT + 8.0f;
			s_used += textDraw(s_deleteArmed ? "SURE?" : "DELETE",
			                   SLOT_ROW_X + (92.0f - textWidth("DELETE", MENU_SCALE)) * 0.5f,
			                   dy + (BTN_H - textHeight(MENU_SCALE)) * 0.5f,
			                   MENU_SCALE, APSIS_BOT_H,
			                   s_deleteArmed ? HAZARD_R : SHADE_R,
			                   s_deleteArmed ? HAZARD_G : SHADE_G,
			                   s_deleteArmed ? HAZARD_B : SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
			s_used += textDraw("BACK",
			                   SLOT_ROW_X + 104.0f +
			                       (92.0f - textWidth("BACK", MENU_SCALE)) * 0.5f,
			                   dy + (BTN_H - textHeight(MENU_SCALE)) * 0.5f,
			                   MENU_SCALE, APSIS_BOT_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		} else {
			// The name being typed, one box behind a cursor so typing is visible.
			char shown[sizeof s_name + 2];
			snprintf(shown, sizeof shown, "%s_", s_name);
			s_used += textDraw(shown, KB_LEFT_X + 8.0f,
			                   NAME_BOX_Y + (NAME_BOX_H - textHeight(HINT_SCALE)) * 0.5f,
			                   HINT_SCALE, APSIS_BOT_H,
			                   STAR_R, STAR_G, STAR_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
			for (int k = 0; k <= 26; k++) {
				const char glyph[2] = { k == 26 ? '<' : (char)('A' + k), '\0' };
				const float x0 = KB_LEFT_X + (float)(k % KB_COLS) * KB_CELL_W;
				const float y0 = KB_TOP_Y + (float)(k / KB_COLS) * KB_CELL_H;
				s_used += textDraw(glyph,
				                   x0 + (KB_CELL_W - 3.0f -
				                         textWidth(glyph, HINT_SCALE)) * 0.5f,
				                   y0 + (KB_CELL_H - 3.0f -
				                         textHeight(HINT_SCALE)) * 0.5f,
				                   HINT_SCALE, APSIS_BOT_H,
				                   STAR_R, STAR_G, STAR_B, 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}
			const char *const clabel = "CREATE";
			const float cy = KB_TOP_Y + (float)((26 / KB_COLS) + 1) * KB_CELL_H + 10.0f;
			s_used += textDraw(clabel,
			                   ((float)APSIS_BOT_W -
			                    textWidth(clabel, MENU_SCALE)) * 0.5f,
			                   cy + (BTN_H - textHeight(MENU_SCALE)) * 0.5f,
			                   MENU_SCALE, APSIS_BOT_H,
			                   s_name[0] != '\0' ? STAR_R : SHADE_R,
			                   s_name[0] != '\0' ? STAR_G : SHADE_G,
			                   s_name[0] != '\0' ? STAR_B : SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}

		const int bFontCount = s_used - bFontFirst;
		if (bFontCount > 0) {
			textBind();
			C3D_DrawArrays(GPU_TRIANGLES, bFontFirst, bFontCount);
			metricsCountDrawLayer(MET_LAYER_PARTS, (unsigned)bFontCount,
			                      (unsigned)(bFontCount / 6) *
			                          (FONT_CELL_W * FONT_CELL_H));
		}
	}
}
