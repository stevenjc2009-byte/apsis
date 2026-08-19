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
#define MAX_VERTS   2048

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

// The four rows, in the order they are drawn and selected.
#define MENU_COUNT  4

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
// A fourth row did not fit under the old 116/30 ladder: the last row would have started
// at 206 and, at scale 2, run to 222 — through the hint line at 220. Tightened to
// 108/27, which puts the rows at 108/135/162/189 and the last one's baseline at 205.
#define MENU_TOP_Y     108.0f
#define MENU_STEP_Y    27.0f
#define MENU_SCALE     2.0f
#define HINT_Y         220.0f
#define HINT_SCALE     1.0f

// The selection bar. Full width of the text plus this much breathing room each side,
// so a 3-letter row and a 6-letter row look like the same control.
#define BAR_PAD_X      10.0f
#define BAR_PAD_Y      3.0f

// --- the update panel ------------------------------------------------------------
//
// A mode of this scene rather than a scene of its own — see title.h. It covers the menu
// but not the star field, so the screen still reads as the title screen with something
// open on it rather than as a different place.
#define PANEL_X        26.0f
#define PANEL_Y        86.0f
#define PANEL_W        348.0f
#define PANEL_H        124.0f
#define PANEL_ALPHA    0.94f

#define PANEL_HEAD_Y   94.0f
#define PANEL_HEAD_SC  2.0f
#define PANEL_ROW_Y    120.0f   // "INSTALLED" row
#define PANEL_ROW_STEP 11.0f
#define PANEL_MSG_Y    148.0f
#define PANEL_ROW_SC   1.0f

// The message is one line from the updater and can be a curl error of any length, so it
// is wrapped rather than clipped. Three lines of 46 characters at scale 1 is 276 px of
// the panel's 348 — wide enough for every message in net/updater.c and for
// curl_easy_strerror's longest, and short enough that the wrap never touches the frame.
#define PANEL_MSG_COLS 46
#define PANEL_MSG_ROWS 3

#define PANEL_BAR_Y    186.0f
#define PANEL_BAR_H    6.0f
#define PANEL_BAR_INSET 14.0f

static const char *const s_menu[MENU_COUNT] = { "FLY", "BUILD", "UPDATE", "QUIT" };

// UPDATE has no TitleChoice of its own: choosing it opens the panel here instead of
// handing control back to main.c, so its entry is TITLE_NONE and the row is special-
// cased in titleUpdate. TITLE_RELAUNCH is reached from inside the panel, not from a row.
static const TitleChoice s_menuChoice[MENU_COUNT] = {
	TITLE_FLY, TITLE_BUILD, TITLE_NONE, TITLE_QUIT
};

#define MENU_ROW_UPDATE 2

static int             s_locProjection;

static Vertex *s_vbo;
static int     s_used;

static int         s_sel;
static TitleChoice s_choice;

// True while the update panel is open. Cleared by titleInit, so re-entering the title
// after a flight always comes back to the menu.
static bool s_panel;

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
static void pushRect(float x, float y, float w, float h,
                     float r, float g, float b, float a)
{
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

// A vertical two-colour gradient over the whole screen, top to bottom. One quad, so
// it is 96,000 blended fragments — the 9.3 audit's single most expensive layer in
// every scene that has one. Drawn opaque (a = 1) rather than blended over the clear,
// because there is nothing under it worth compositing with.
static void pushBackdrop(void)
{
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
	if (!textInit())
		return false;

	// The GPU reads vertices by physical address, so this must be linear memory.
	s_vbo = linearAlloc(MAX_VERTS * sizeof(Vertex));
	if (!s_vbo)
		return false;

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

// One frame of the update panel. Split out so titleUpdate reads as "menu, or panel"
// rather than as one function with two jobs interleaved.
static void panelUpdate(u32 down)
{
	const UpdateState state = updaterState();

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

void titleUpdate(float dt)
{
	(void)dt;

	if (s_choice != TITLE_NONE)
		return;

	const u32 down = hidKeysDown();

	if (s_panel) {
		panelUpdate(down);
		return;
	}

	// D-pad and circle pad both move the highlight. The circle pad is read through
	// hidKeysDown's KEY_C* aliases rather than the analogue position, so a held stick
	// steps once — a menu that scrolls at 60 rows a second is unusable, and that is
	// exactly what reading circlePosition here would produce.
	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);

	if (step) {
		// Wraps, because four rows on a screen with no scrollbar read as a ring, and
		// a player holding down at QUIT expecting FLY is not making a mistake.
		s_sel = (s_sel + step + MENU_COUNT) % MENU_COUNT;
		audioPlay(AUDIO_SND_UI_TICK);
	}

	if (down & KEY_A) {
		if (s_sel == MENU_ROW_UPDATE) {
			// Opening the panel starts the check. The player asked the question by
			// choosing UPDATE; making them press A a second time to actually ask it
			// would be a step that exists only because the code is in two parts.
			s_panel = true;
			updaterStartCheck();
		} else {
			s_choice = s_menuChoice[s_sel];
		}
		audioPlay(AUDIO_SND_UI_OK);
	}

	// START is QUIT wherever you are standing. main.c's loop already treats START as
	// "leave this scene"; on the title there is nothing to leave to.
	if (down & KEY_START) {
		s_choice = TITLE_QUIT;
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

	// -- span 1: everything that samples the PART atlas -----------------------------
	const int atlasFirst = s_used;

	pushBackdrop();

	for (int i = 0; i < STAR_COUNT; i++)
		pushRect(s_starX[i], s_starY[i], 1.0f, 1.0f,
		         STAR_R, STAR_G, STAR_B, s_starA[i]);

	if (s_panel) {
		// The panel body, near-opaque VOID so the stars behind it do not read through
		// the text. Not fully opaque: a hair of the star field showing through the
		// corners is what makes it look like a panel on this screen rather than a
		// screen of its own.
		pushRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H,
		         VOID_R, VOID_G, VOID_B, PANEL_ALPHA);

		// A one-pixel ORBIT rule under the header, which is all the separation two
		// rows of 8 px text need at this size.
		pushRect(PANEL_X + PANEL_BAR_INSET, PANEL_Y + 26.0f,
		         PANEL_W - PANEL_BAR_INSET * 2.0f, 1.0f,
		         ORBIT_R, ORBIT_G, ORBIT_B, 0.55f);

		// The progress bar, drawn only when the updater has a real percentage. A bar
		// invented from an unknown length would be a lie about how long this takes.
		const int progress = updaterProgress();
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
	} else {
		// The selection bar, behind the row it belongs to. Orbit teal at low alpha rather
		// than an outline: an outline at this size is one pixel wide and disappears on a
		// 3-inch panel, which is the same reason gfx/uidraw.c fills its selected cells.
		const float y = MENU_TOP_Y + MENU_STEP_Y * (float)s_sel;
		const float w = textWidth(s_menu[s_sel], MENU_SCALE);
		const float h = (float)textHeight(MENU_SCALE);
		pushRect(((float)APSIS_TOP_W - w) * 0.5f - BAR_PAD_X, y - BAR_PAD_Y,
		         w + BAR_PAD_X * 2.0f, h + BAR_PAD_Y * 2.0f,
		         ORBIT_R, ORBIT_G, ORBIT_B, 0.22f);
	}

	const int atlasCount = s_used - atlasFirst;

	// -- span 2: everything that samples the FONT sheet -----------------------------
	//
	// One contiguous run, drawn after ONE textBind — gfx/text.h's contract. Splitting
	// it would cost a second bind for nothing.
	const int fontFirst = s_used;
	{
		const char *const title = "APSIS";
		const char *const sub   = "ORBITAL FLIGHT SIMULATOR";
		const char *const hint  = "A SELECT   START QUIT";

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

		if (s_panel) {
			const UpdateState state = updaterState();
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
			s_used += textDraw(row, PANEL_X + PANEL_BAR_INSET, PANEL_ROW_Y,
			                   PANEL_ROW_SC, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);

			if (updaterLatestVersion()[0] != '\0') {
				snprintf(row, sizeof(row), "NEWEST     %s", updaterLatestVersion());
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
			const char *const msg =
				updaterAvailable()
					? updaterMessage()
					: "UPDATES NEED THE CIA BUILD ON A CONSOLE RUNNING CFW";

			size_t at = 0;
			for (int line = 0; line < PANEL_MSG_ROWS; line++) {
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
			const int progress = updaterProgress();
			if (progress >= 0) {
				snprintf(row, sizeof(row), "%d%%", progress);
				s_used += textDraw(row,
				                   PANEL_X + PANEL_W - PANEL_BAR_INSET -
				                       textWidth(row, PANEL_ROW_SC),
				                   PANEL_BAR_Y - 11.0f, PANEL_ROW_SC, APSIS_TOP_H,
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
		} else {
			for (int i = 0; i < MENU_COUNT; i++) {
				const bool on = (i == s_sel);

				// UPDATE greys out when the updater could not bring its services up —
				// the .3dsx case, where installing a title is not something the
				// process has the rights to do. It is still selectable, because the
				// panel is where the reason is explained.
				const bool dim = (i == MENU_ROW_UPDATE) && !updaterAvailable();

				s_used += textDraw(s_menu[i],
				                   ((float)APSIS_TOP_W -
				                    textWidth(s_menu[i], MENU_SCALE)) * 0.5f,
				                   MENU_TOP_Y + MENU_STEP_Y * (float)i, MENU_SCALE,
				                   APSIS_TOP_H,
				                   on ? STAR_R : SHADE_R,
				                   on ? STAR_G : SHADE_G,
				                   on ? STAR_B : SHADE_B,
				                   dim ? 0.45f : 1.0f,
				                   &s_vbo[s_used], MAX_VERTS - s_used);
			}

			s_used += textDraw(hint,
			                   ((float)APSIS_TOP_W - textWidth(hint, HINT_SCALE)) * 0.5f,
			                   HINT_Y, HINT_SCALE, APSIS_TOP_H,
			                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}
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
}
