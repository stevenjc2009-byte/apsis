#include "scene/spike.h"

#include <math.h>
#include <string.h>

#include <3ds.h>
#include <citro3d.h>

#include "debug/metrics.h"
#include "gfx/atlas.h"
#include "gfx/screen.h"
#include "gfx/vertex.h"
#include "phys/b2c.h"

// ---------------------------------------------------------------------------
// Scene constants. Every one of these comes from PLAN.md step 1.1 except
// STAR_COUNT, which the plan does not specify — see the note on it below.
// ---------------------------------------------------------------------------

#define ROCKET_COLS    4
#define ROCKET_ROWS    20
#define ROCKET_QUADS   (ROCKET_COLS * ROCKET_ROWS)   // 80, as the plan requires
#define ROCKET_QUAD_W  16.0f
#define ROCKET_QUAD_H  12.0f

#define PLUME_QUADS    8
#define PLUME_W        48.0f
#define PLUME_H        64.0f

#define TRAJ_POINTS    200
#define TRAJ_SEGS      (TRAJ_POINTS - 1)
#define TRAJ_HALF_W    1.5f

#define TERRAIN_VERTS  512
#define TERRAIN_COLS   (TERRAIN_VERTS / 2)           // one top/bottom pair each

// The plan says "a star-field layer" without a count. 128 is this file's choice, not
// the plan's: it is enough that the layer costs something measurable and few enough
// that it is not secretly the whole benchmark. Flagged to steve rather than buried.
#define STAR_COUNT     128
#define STAR_SIZE      4.0f

// Physics world is in metres; the screen shows a 40 m window.
#define PX_PER_M       10.0f
#define WORLD_HALF_W   20.0f
#define GROUND_PX      20.0f    // screen y of physics y = 0

#define TERRAIN_EDGES  64       // static Box2D edges under the terrain strip
#define ROCKET_REST_X  1.25f    // a flat spot — see the spawn comment in spikeInit

// 3008 for the standing scene + 1200 for a drawn staging burst, rounded up.
#define MAX_VERTS      6144

// Step 1.2. 200 exactly, as the plan specifies.
#define BURST_BODIES   200
#define BURST_HALF     0.12f    // metres; 0.24 m boxes
#define BURST_PITCH_X  0.30f    // > 2 * BURST_HALF, so debris never spawns interpenetrating
#define BURST_PITCH_Y  0.30f
#define BURST_COLS     20

// The vertex format is frozen in gfx/vertex.h (Phase 2.2) and this scene uses it
// directly rather than declaring its own. It shrank from 36 bytes to 20 between the
// Phase 1 measurements and now; the numbers in the vault are labelled with which.

static int             s_locProjection;

static Vertex *s_vbo;
static unsigned     s_used;      // vertices written this frame

static b2cWorld *s_world;
static b2cBody  *s_rocket;

static float s_starX[STAR_COUNT];
static float s_starY[STAR_COUNT];
static float s_starA[STAR_COUNT];

static float s_time;

// -- staging burst state (step 1.2) -----------------------------------------------
// The burst has to live for exactly one step, so it needs two flags rather than one:
// `requested` is set by input at any point in the frame, `alive` says the previous
// step ran with the bodies in the world and they are now due for destruction.
static b2cBody *s_burst[BURST_BODIES];
static bool     s_burstRequested;
static bool     s_burstAlive;
static int      s_bodyCount;

// The burst lives for one step, so a screenshot can never catch it. The peak is
// latched instead — that is the only way to prove from a capture that 200 bodies were
// really in the world rather than merely requested.
static int      s_peakBodies;

// Split timing for the burst frame. "the burst costs 27 ms" is not actionable; "the
// spawn costs X and the step costs Y" is. Latched, because the frame is gone by the
// time anybody reads the screen.
static float    s_burstSpawnMs;
static float    s_burstStepMs;

// ---------------------------------------------------------------------------
// Terrain. One function, used by BOTH the render strip and the Box2D static edges,
// so the body cannot end up resting on a surface that is not the one being drawn.
// ---------------------------------------------------------------------------

static float terrainH(float x)
{
	return 4.0f + 1.5f * sinf(x * 0.35f) + 0.7f * sinf(x * 0.9f + 1.3f);
}

static inline float worldToScreenX(float wx) { return (wx + WORLD_HALF_W) * PX_PER_M; }
static inline float worldToScreenY(float wy) { return wy * PX_PER_M + GROUND_PX; }

// ---------------------------------------------------------------------------
// Vertex emission. Everything goes into one linear buffer, filled fresh every frame
// — that is the honest cost, because in the real game the rocket's parts move with
// the body and there is nothing static to cache.
// ---------------------------------------------------------------------------

static inline void push(float x, float y, float u, float v,
                        float r, float g, float b, float a)
{
	if (s_used >= MAX_VERTS)
		return;
	Vertex *o = &s_vbo[s_used++];
	o->x = x;  o->y = y;
	o->u = u;  o->v = v;
	o->colour = vertexPackRGBA(r, g, b, a);
}

// An axis-aligned quad as two triangles. Six vertices, not four: the PICA200 can do
// indexed draws, but Phase 1 measures the simple path the rest of the game will use
// until step 9.x proves indexing is worth the bookkeeping.
static void quad(float x0, float y0, float x1, float y1, int cell,
                 float r, float g, float b, float a)
{
	float u0, v0, u1, v1;
	atlasCellUV(cell, &u0, &v0, &u1, &v1);

	push(x0, y0, u0, v0, r, g, b, a);
	push(x1, y0, u1, v0, r, g, b, a);
	push(x1, y1, u1, v1, r, g, b, a);

	push(x0, y0, u0, v0, r, g, b, a);
	push(x1, y1, u1, v1, r, g, b, a);
	push(x0, y1, u0, v1, r, g, b, a);
}

// A quad rotated about its own centre. The rocket's 80 parts go through this every
// frame because that is what a welded body actually costs: one transform per part,
// on the CPU, every frame.
static void quadRot(float cx, float cy, float halfW, float halfH, float sinA,
                    float cosA, int cell, float r, float g, float b, float a)
{
	float u0, v0, u1, v1;
	atlasCellUV(cell, &u0, &v0, &u1, &v1);

	const float ox[4] = { -halfW,  halfW,  halfW, -halfW };
	const float oy[4] = { -halfH, -halfH,  halfH,  halfH };
	const float qu[4] = {  u0,     u1,     u1,     u0    };
	const float qv[4] = {  v0,     v0,     v1,     v1    };

	float px[4], py[4];
	for (int i = 0; i < 4; i++) {
		px[i] = cx + ox[i] * cosA - oy[i] * sinA;
		py[i] = cy + ox[i] * sinA + oy[i] * cosA;
	}

	push(px[0], py[0], qu[0], qv[0], r, g, b, a);
	push(px[1], py[1], qu[1], qv[1], r, g, b, a);
	push(px[2], py[2], qu[2], qv[2], r, g, b, a);

	push(px[0], py[0], qu[0], qv[0], r, g, b, a);
	push(px[2], py[2], qu[2], qv[2], r, g, b, a);
	push(px[3], py[3], qu[3], qv[3], r, g, b, a);
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

bool spikeInit(void)
{
	// P24, wave 7 — EVERY MUTABLE STATIC IN THIS FILE IS RESET HERE, not just the ones the
	// original code happened to think of. main.c's scene loop is `while (scene >= 0)`, so a
	// scene is torn down and re-entered inside the SAME process and every file-scope static
	// below survives across the boundary. The dangerous one is s_burst: it holds b2cBody
	// pointers into the world that spikeExit just destroyed, and with s_burstAlive still
	// true from the previous run, the first step of the NEW scene would hand those dead
	// pointers to b2cBodyDestroy against a different world. That is a use-after-free, and
	// on hardware it takes the console rather than raising anything a log would catch.
	//
	// The rest are readouts — s_time, s_bodyCount, s_peakBodies and the two split timings
	// are the numbers the benchmark exists to produce, and a latched peak carried over from
	// a previous run reports the old figure as if it were this one. A benchmark that
	// silently quotes the last run's number is worse than one that reports nothing.
	//
	// Not reachable today: there is no TITLE_SPIKE in the menu enum, and SCENE_SPIKE is
	// assigned exactly once at main.c:198 and never by the scene loop's exit logic. This is
	// a benchmark harness that is only reached by a boot-time override, so it never
	// re-enters in practice. Fixed anyway — the moment someone wires it to a menu the fault
	// is a hard crash, and nothing at that point would connect it to this function.
	s_burstRequested = false;
	s_burstAlive     = false;
	s_bodyCount      = 0;
	s_peakBodies     = 0;
	s_burstSpawnMs   = 0.0f;
	s_burstStepMs    = 0.0f;
	s_time           = 0.0f;
	for (int i = 0; i < BURST_BODIES; i++)
		s_burst[i] = NULL;

	// 1.0.1. The shader belongs to screen.c and outlives every scene — see screenShader
	// in gfx/screen.h for the Old 3DS crash that came of each scene owning its own.
	s_locProjection =
		shaderInstanceGetUniformLocation(screenShader()->vertexShader, "projection");
	if (s_locProjection < 0)
		return false;

	if (!atlasInit())
		return false;

	// The GPU reads vertices by physical address, so this must be linear memory.
	//
	// P24, wave 7 — FROM HERE DOWN, A FAILURE UNWINDS. Every `return false` below this
	// point used to walk out holding whatever had already been acquired: the atlas, then
	// the linear VBO, then a b2c world carrying TERRAIN_EDGES static colliders. title.c
	// (see its own init, which unwinds all four of its acquisitions) is the house pattern
	// and this file was the outlier.
	//
	// spikeExit is the unwind rather than a hand-written ladder because it is already
	// NULL-safe on every member and already tears them down in the reverse of this order,
	// so a second implementation could only drift from it. Calling it after a successful
	// atlasInit is correct: atlasExit is matched, and the two members it frees are still
	// NULL at that point.
	//
	// Masked today by main.c:268-293, which treats any scene-Init failure as fatal and ends
	// the process — so the leak has never outlived its own program. That is a property of
	// today's caller, not of this function, and it is exactly the assumption the rest of
	// this wave has been removing.
	s_vbo = linearAlloc(MAX_VERTS * sizeof(Vertex));
	if (!s_vbo) {
		spikeExit();
		return false;
	}

	// Fixed seed. A benchmark whose star positions change between runs cannot be
	// compared against itself.
	unsigned seed = 0x51ACu;
	for (int i = 0; i < STAR_COUNT; i++) {
		seed = seed * 1103515245u + 12345u;
		s_starX[i] = (float)((seed >> 16) % APSIS_TOP_W);
		seed = seed * 1103515245u + 12345u;
		s_starY[i] = 90.0f + (float)((seed >> 16) % (APSIS_TOP_H - 90));
		seed = seed * 1103515245u + 12345u;
		s_starA[i] = 0.25f + (float)((seed >> 16) % 100) * 0.0075f;
	}

	s_world = b2cWorldCreate(0.0f, -9.81f);
	if (!s_world) {
		spikeExit();            // P24, wave 7 — the atlas and the VBO are both live here
		return false;
	}

	// Static colliders sampled from the SAME terrainH used by the render strip.
	for (int i = 0; i < TERRAIN_EDGES; i++) {
		const float x0 = -WORLD_HALF_W + (2.0f * WORLD_HALF_W) * (float)i / TERRAIN_EDGES;
		const float x1 = -WORLD_HALF_W + (2.0f * WORLD_HALF_W) * (float)(i + 1) / TERRAIN_EDGES;
		b2cAddStaticEdge(s_world, x0, terrainH(x0), x1, terrainH(x1));
	}

	// One body, dropped just above the surface so it settles into resting contact
	// within the first second rather than being teleported into it.
	//
	// x = 1.25 m, not 0. At x = 0 the terrain slope is 0.69 (35 degrees) and Box2D's
	// 0.3 friction cannot hold a box on it — the first run showed the body lying over
	// at 35 degrees, and a benchmark whose subject creeps downhill is not repeatable.
	// dh/dx = 0.525*cos(0.35x) + 0.63*cos(0.9x + 1.3) crosses zero near x = 1.25.
	s_rocket = b2cAddDynamicBox(s_world, ROCKET_REST_X,
	                            terrainH(ROCKET_REST_X) + 1.2f, 0.4f, 0.6f, 1.0f);
	if (!s_rocket) {
		// P24, wave 7 — the heaviest of the three: atlas, VBO, and a world holding
		// TERRAIN_EDGES static edge colliders. s_rocket is left NULL by the failure and
		// spikeExit clears it alongside the world it belongs to.
		spikeExit();
		return false;
	}

	return true;
}

void spikeStageBurst(void) { s_burstRequested = true; }
int  spikeBodyCount(void)  { return s_bodyCount; }
int  spikePeakBodies(void) { return s_peakBodies; }

float spikeBurstSpawnMs(void) { return s_burstSpawnMs; }
float spikeBurstStepMs(void)  { return s_burstStepMs; }

void spikeUpdate(float dt)
{
	s_time += dt;

	// Tear down the previous burst BEFORE anything else, so the 200 bodies were
	// present for exactly one call to b2cWorldStep and no more.
	if (s_burstAlive) {
		for (int i = 0; i < BURST_BODIES; i++) {
			if (s_burst[i]) {
				b2cBodyDestroy(s_world, s_burst[i]);
				s_burst[i] = NULL;
			}
		}
		s_burstAlive = false;
	}

	if (s_burstRequested) {
		s_burstRequested = false;

		// Debris is laid out on a grid with pitch 0.30 m and half-extent 0.12 m, so
		// nothing spawns interpenetrating.
		//
		// The first version used a 0.18 m pitch with the same 0.24 m boxes, i.e. every
		// body overlapped its neighbours on both axes, and the comment justified it as
		// "real work for the solver". That was wrong twice over. It cost 27 ms and
		// dropped a frame (measured 2026-08-18: 28.301 / 28.259 / 27.905 ms), and it
		// is not what staging does — separating parts were already apart, so a real
		// staging frame never starts with 200 mutually interpenetrating boxes. The
		// old layout measured a pathological case the game cannot produce.
		const u64 t0 = svcGetSystemTick();
		const float originY = terrainH(ROCKET_REST_X) + 3.0f;
		for (int i = 0; i < BURST_BODIES; i++) {
			const float fx = ROCKET_REST_X +
			                 BURST_PITCH_X * (float)((i % BURST_COLS) - BURST_COLS / 2);
			const float fy = originY + BURST_PITCH_Y * (float)(i / BURST_COLS);
			s_burst[i] = b2cAddDynamicBox(s_world, fx, fy, BURST_HALF, BURST_HALF, 1.0f);
		}
		s_burstSpawnMs = (float)((double)(svcGetSystemTick() - t0) / CPU_TICKS_PER_MSEC);
		s_burstAlive = true;
	}

	const u64 tStep = svcGetSystemTick();
	b2cWorldStep(s_world, dt, 8, 3);
	if (s_burstAlive)
		s_burstStepMs = (float)((double)(svcGetSystemTick() - tStep) / CPU_TICKS_PER_MSEC);

	s_bodyCount = b2cWorldBodyCount(s_world);
	if (s_bodyCount > s_peakBodies)
		s_peakBodies = s_bodyCount;
}

// ---------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------

void spikeDraw(void)
{
	C3D_BindProgram(screenShader());

	C3D_AttrInfo *attr = C3D_GetAttrInfo();
	vertexDeclareAttrs(attr);

	C3D_BufInfo *buf = C3D_GetBufInfo();
	BufInfo_Init(buf);
	BufInfo_Add(buf, s_vbo, sizeof(Vertex), 3, 0x210);

	// One atlas, bound once, for the entire frame. Untextured geometry samples the
	// flat white cell, so there is not a single texture change in this scene.
	atlasBind();

	C3D_TexEnv *env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

	// No depth buffer in this pipeline — layer order is draw order, exactly as
	// citro2d works, which is why alpha fill rather than part count is the GPU risk.
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

	// Backface culling OFF. citro3d defaults to GPU_CULL_BACK_CCW, and on 2026-08-18
	// that silently deleted the entire trajectory: a screen-space line quad extruded
	// along the left normal winds clockwise, so all 1194 of its vertices were
	// transformed and then thrown away at the rasteriser. In a 2D game there are no
	// back faces to cull — a rocket flying left is a mirrored sprite, not a reversed
	// surface — so culling can only ever delete something we meant to draw. citro2d
	// does the same thing in C2D_Prepare.
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
	               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

	C3D_Mtx proj;
	Mtx_OrthoTilt(&proj, 0.0f, (float)APSIS_TOP_W, 0.0f, (float)APSIS_TOP_H,
	              0.0f, 1.0f, true);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_locProjection, &proj);

	s_used = 0;

	// -- layer 1: atmosphere gradient -------------------------------------------
	// A full-screen alpha quad, dark at the top and hazy at the horizon. This is the
	// single most expensive thing on the screen: 96,000 blended fragments, every
	// frame, that nothing else can occlude.
	const unsigned atmosFirst = s_used;
	{
		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);
		const float top[4] = { 0.05f, 0.07f, 0.16f, 0.85f };
		const float bot[4] = { 0.35f, 0.45f, 0.62f, 0.35f };

		push(0.0f,               0.0f,               u0, v0, bot[0], bot[1], bot[2], bot[3]);
		push((float)APSIS_TOP_W, 0.0f,               u1, v0, bot[0], bot[1], bot[2], bot[3]);
		push((float)APSIS_TOP_W, (float)APSIS_TOP_H, u1, v1, top[0], top[1], top[2], top[3]);

		push(0.0f,               0.0f,               u0, v0, bot[0], bot[1], bot[2], bot[3]);
		push((float)APSIS_TOP_W, (float)APSIS_TOP_H, u1, v1, top[0], top[1], top[2], top[3]);
		push(0.0f,               (float)APSIS_TOP_H, u0, v1, top[0], top[1], top[2], top[3]);
	}
	const unsigned atmosCount = s_used - atmosFirst;

	// -- layer 2: star field ------------------------------------------------------
	const unsigned starFirst = s_used;
	for (int i = 0; i < STAR_COUNT; i++) {
		// A slow twitch so the layer is not accidentally constant-folded by anything
		// and so it is visibly alive on the handheld.
		const float tw = 0.75f + 0.25f * sinf(s_time * 1.7f + (float)i);
		quad(s_starX[i], s_starY[i], s_starX[i] + STAR_SIZE, s_starY[i] + STAR_SIZE,
		     ATLAS_STAR, 1.0f, 1.0f, 1.0f, s_starA[i] * tw);
	}
	const unsigned starCount = s_used - starFirst;

	// -- layer 3: terrain strip ---------------------------------------------------
	// 512 vertices as one triangle strip: top/bottom pair per column.
	const unsigned terrFirst = s_used;
	{
		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);
		for (int i = 0; i < TERRAIN_COLS; i++) {
			const float wx = -WORLD_HALF_W + (2.0f * WORLD_HALF_W) * (float)i / (TERRAIN_COLS - 1);
			const float sx = worldToScreenX(wx);
			const float sy = worldToScreenY(terrainH(wx));
			// Darker at the base: the terminator shading has nowhere else to live.
			push(sx, sy,   u0, v1, 0.42f, 0.38f, 0.34f, 1.0f);
			push(sx, 0.0f, u0, v0, 0.14f, 0.12f, 0.11f, 1.0f);
		}
	}
	const unsigned terrCount = s_used - terrFirst;

	// -- layer 4: trajectory ------------------------------------------------------
	// ⚠ The PICA200 has NO line primitive. A "200-point line strip" has to be 199
	// quads. This is a real cost the plan's wording hides, and it is why the
	// trajectory is the second-largest vertex producer in the scene.
	const unsigned trajFirst = s_used;
	{
		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

		float prevX = 0.0f, prevY = 0.0f;
		for (int i = 0; i < TRAJ_POINTS; i++) {
			const float t  = (float)i / (float)(TRAJ_POINTS - 1);
			const float wx = -WORLD_HALF_W * 0.9f + t * (2.0f * WORLD_HALF_W * 0.9f);
			// Peak height chosen so the whole arc stays on screen: 6 + 13.5 + 1.2 =
			// 20.7 m -> y = 227 px, just under the 240 px top edge. An arc that
			// clips off the top would have its fill silently scissored away, and a
			// worst-case benchmark that quietly draws less than it claims is worse
			// than useless.
			const float wy = 6.0f + 13.5f * sinf(t * 3.14159f) + 1.2f * sinf(s_time + t * 9.0f);
			const float sx = worldToScreenX(wx);
			const float sy = worldToScreenY(wy);

			if (i > 0) {
				float dx = sx - prevX, dy = sy - prevY;
				const float len = sqrtf(dx * dx + dy * dy);
				const float nx = (len > 0.0001f) ? (-dy / len) * TRAJ_HALF_W : 0.0f;
				const float ny = (len > 0.0001f) ? ( dx / len) * TRAJ_HALF_W : 0.0f;

				const float a = 0.85f - 0.5f * t;
				push(prevX + nx, prevY + ny, u0, v0, 0.25f, 0.82f, 0.79f, a);
				push(sx    + nx, sy    + ny, u1, v0, 0.25f, 0.82f, 0.79f, a);
				push(sx    - nx, sy    - ny, u1, v1, 0.25f, 0.82f, 0.79f, a);

				push(prevX + nx, prevY + ny, u0, v0, 0.25f, 0.82f, 0.79f, a);
				push(sx    - nx, sy    - ny, u1, v1, 0.25f, 0.82f, 0.79f, a);
				push(prevX - nx, prevY - ny, u0, v1, 0.25f, 0.82f, 0.79f, a);
			}
			prevX = sx;
			prevY = sy;
		}
	}
	const unsigned trajCount = s_used - trajFirst;

	// -- layer 5: the rocket, 80 quads --------------------------------------------
	// Rebuilt from the Box2D body's transform every frame. No cached vertex buffer:
	// a welded body rotates, and every part rotates with it.
	const unsigned rockFirst = s_used;
	float bx, by, ba;
	b2cBodyGetTransform(s_rocket, &bx, &by, &ba);
	const float sinA = sinf(ba);
	const float cosA = cosf(ba);
	const float baseX = worldToScreenX(bx);
	const float baseY = worldToScreenY(by);
	{
		const float halfW = ROCKET_QUAD_W * 0.5f;
		const float halfH = ROCKET_QUAD_H * 0.5f;
		for (int c = 0; c < ROCKET_COLS; c++) {
			for (int r = 0; r < ROCKET_ROWS; r++) {
				// Local offset, in screen pixels, before the body rotation.
				const float lx = ((float)c - (ROCKET_COLS - 1) * 0.5f) * ROCKET_QUAD_W;
				const float ly = (float)r * ROCKET_QUAD_H;

				// Cell choice by row: bell at the bottom, nose at the top, a
				// decoupler band every fifth row, tank everywhere else. The mix
				// matters — different cells means different parts of the atlas are
				// touched, which is what a texture cache actually sees.
				int cell = ATLAS_TANK;
				if (r == 0)                      cell = ATLAS_BELL;
				else if (r == ROCKET_ROWS - 1)   cell = ATLAS_NOSE;
				else if ((r % 5) == 0)           cell = ATLAS_BAND;
				else if (c == 0 || c == ROCKET_COLS - 1) {
					if ((r % 7) == 3)            cell = ATLAS_FIN;
				}

				const float cx = baseX + lx * cosA - ly * sinA;
				const float cy = baseY + lx * sinA + ly * cosA;
				quadRot(cx, cy, halfW, halfH, sinA, cosA, cell,
				        1.0f, 1.0f, 1.0f, 1.0f);
			}
		}
	}
	const unsigned rockCount = s_used - rockFirst;

	// -- layer 6: plumes ----------------------------------------------------------
	// Large, soft, fully blended, and stacked on top of each other — the shape of
	// overdraw that actually threatens the frame.
	const unsigned plumeFirst = s_used;
	{
		const float halfW = PLUME_W * 0.5f;
		const float halfH = PLUME_H * 0.5f;
		for (int i = 0; i < PLUME_QUADS; i++) {
			const float flick = 0.65f + 0.35f * sinf(s_time * 21.0f + (float)i * 1.9f);
			const float lx = ((float)(i % 4) - 1.5f) * 12.0f;
			const float ly = -halfH - (float)(i / 4) * 26.0f;
			const float cx = baseX + lx * cosA - ly * sinA;
			const float cy = baseY + lx * sinA + ly * cosA;
			// P24, wave 7: was drifted; restated to match BRANDING.md's Burn #FF9A3C.
			quadRot(cx, cy, halfW * flick, halfH, sinA, cosA, ATLAS_PLUME,
			        1.0f, 0.604f, 0.235f, 0.85f * flick);
		}
	}
	const unsigned plumeCount = s_used - plumeFirst;

	// -- layer 7: staging debris (only on a burst frame) ---------------------------
	// The burst IS drawn. steve left the choice to me on 2026-08-18 and this is the
	// honest one: in the real game a staging event both simulates and renders its
	// debris, so a worst-frame benchmark that simulates 200 bodies and draws none is
	// measuring half the worst frame. 200 quads = 1200 vertices, +40% on the standing
	// scene's 3008 — which is exactly the kind of spike the gate is supposed to catch.
	const unsigned debrisFirst = s_used;
	if (s_burstAlive) {
		const float half = BURST_HALF * PX_PER_M;
		for (int i = 0; i < BURST_BODIES; i++) {
			if (!s_burst[i])
				continue;
			float dx, dy, da;
			b2cBodyGetTransform(s_burst[i], &dx, &dy, &da);
			quadRot(worldToScreenX(dx), worldToScreenY(dy), half, half,
			        sinf(da), cosf(da), ATLAS_BAND, 1.0f, 1.0f, 1.0f, 1.0f);
		}
	}
	const unsigned debrisCount = s_used - debrisFirst;

	// -- submit -------------------------------------------------------------------
	// Six draw calls, one per layer. They are kept separate deliberately: a single
	// merged call would measure better and tell us less, because the real game has to
	// change blend or order between these layers anyway.
	//
	// The pixel figures are estimates of covered fragments, used only for the
	// overdraw factor. They are calculated from the geometry above, not guessed.
	C3D_DrawArrays(GPU_TRIANGLES, atmosFirst, atmosCount);
	metricsCountDraw(atmosCount, APSIS_TOP_W * APSIS_TOP_H);

	C3D_DrawArrays(GPU_TRIANGLES, starFirst, starCount);
	metricsCountDraw(starCount, (unsigned)(STAR_COUNT * STAR_SIZE * STAR_SIZE));

	C3D_DrawArrays(GPU_TRIANGLE_STRIP, terrFirst, terrCount);
	metricsCountDraw(terrCount, (unsigned)(APSIS_TOP_W * 55));   // mean terrain height

	C3D_DrawArrays(GPU_TRIANGLES, trajFirst, trajCount);
	metricsCountDraw(trajCount, (unsigned)(TRAJ_SEGS * 2.0f * TRAJ_HALF_W * 4.0f));

	C3D_DrawArrays(GPU_TRIANGLES, rockFirst, rockCount);
	metricsCountDraw(rockCount, (unsigned)(ROCKET_QUADS * ROCKET_QUAD_W * ROCKET_QUAD_H));

	C3D_DrawArrays(GPU_TRIANGLES, plumeFirst, plumeCount);
	metricsCountDraw(plumeCount, (unsigned)(PLUME_QUADS * PLUME_W * PLUME_H));

	if (debrisCount) {
		C3D_DrawArrays(GPU_TRIANGLES, debrisFirst, debrisCount);
		metricsCountDraw(debrisCount,
		                 (unsigned)(BURST_BODIES * (2.0f * BURST_HALF * PX_PER_M) *
		                            (2.0f * BURST_HALF * PX_PER_M)));
	}
}

void spikeExit(void)
{
	if (s_world) {
		b2cWorldDestroy(s_world);
		s_world  = NULL;
		s_rocket = NULL;
	}
	if (s_vbo) {
		linearFree(s_vbo);
		s_vbo = NULL;
	}
	atlasExit();
}
