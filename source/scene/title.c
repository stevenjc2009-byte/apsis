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

#include "sprite_shbin.h"

// Background stars, the wordmark, the subtitle, three menu rows and the hint line.
// Worst case is 96 star quads plus about 70 glyph quads plus 4 panel quads — 1,020
// vertices. 1,536 is that with room for a longer menu, and at 20 bytes a vertex the
// whole buffer is 30 KB of linear memory, which is nothing against the 2.46 MB the
// 9.4 audit measured for the game.
#define MAX_VERTS   1536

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

// The three rows, in the order they are drawn and selected.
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
#define MENU_TOP_Y     116.0f
#define MENU_STEP_Y    30.0f
#define MENU_SCALE     2.0f
#define HINT_Y         220.0f
#define HINT_SCALE     1.0f

// The selection bar. Full width of the text plus this much breathing room each side,
// so a 3-letter row and a 5-letter row look like the same control.
#define BAR_PAD_X      10.0f
#define BAR_PAD_Y      3.0f

static const char *const s_menu[MENU_COUNT] = { "FLY", "BUILD", "QUIT" };

static const TitleChoice s_menuChoice[MENU_COUNT] = {
	TITLE_FLY, TITLE_BUILD, TITLE_QUIT
};

static DVLB_s         *s_dvlb;
static shaderProgram_s s_program;
static int             s_locProjection;

static Vertex *s_vbo;
static int     s_used;

static int         s_sel;
static TitleChoice s_choice;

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
	shaderProgramFree(&s_program);
	if (s_dvlb) {
		DVLB_Free(s_dvlb);
		s_dvlb = NULL;
	}
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------

void titleUpdate(float dt)
{
	(void)dt;

	if (s_choice != TITLE_NONE)
		return;

	const u32 down = hidKeysDown();

	// D-pad and circle pad both move the highlight. The circle pad is read through
	// hidKeysDown's KEY_C* aliases rather than the analogue position, so a held stick
	// steps once — a menu that scrolls at 60 rows a second is unusable, and that is
	// exactly what reading circlePosition here would produce.
	const int step = ((down & (KEY_DOWN | KEY_CSTICK_DOWN | KEY_CPAD_DOWN)) ? 1 : 0) -
	                 ((down & (KEY_UP   | KEY_CSTICK_UP   | KEY_CPAD_UP))   ? 1 : 0);

	if (step) {
		// Wraps, because three rows on a screen with no scrollbar read as a ring, and
		// a player holding down at QUIT expecting FLY is not making a mistake.
		s_sel = (s_sel + step + MENU_COUNT) % MENU_COUNT;
		audioPlay(AUDIO_SND_UI_TICK);
	}

	if (down & KEY_A) {
		s_choice = s_menuChoice[s_sel];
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
// Draw
// ---------------------------------------------------------------------------

void titleDraw(void)
{
	C3D_BindProgram(&s_program);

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

	// The selection bar, behind the row it belongs to. Orbit teal at low alpha rather
	// than an outline: an outline at this size is one pixel wide and disappears on a
	// 3-inch panel, which is the same reason gfx/uidraw.c fills its selected cells.
	{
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

		for (int i = 0; i < MENU_COUNT; i++) {
			const bool on = (i == s_sel);
			s_used += textDraw(s_menu[i],
			                   ((float)APSIS_TOP_W -
			                    textWidth(s_menu[i], MENU_SCALE)) * 0.5f,
			                   MENU_TOP_Y + MENU_STEP_Y * (float)i, MENU_SCALE,
			                   APSIS_TOP_H,
			                   on ? STAR_R : SHADE_R,
			                   on ? STAR_G : SHADE_G,
			                   on ? STAR_B : SHADE_B, 1.0f,
			                   &s_vbo[s_used], MAX_VERTS - s_used);
		}

		s_used += textDraw(hint,
		                   ((float)APSIS_TOP_W - textWidth(hint, HINT_SCALE)) * 0.5f,
		                   HINT_Y, HINT_SCALE, APSIS_TOP_H,
		                   SHADE_R, SHADE_G, SHADE_B, 1.0f,
		                   &s_vbo[s_used], MAX_VERTS - s_used);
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
