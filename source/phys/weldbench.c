#include "phys/weldbench.h"

#include <stdio.h>
#include <string.h>

#include <3ds.h>

#include "parts_txt.h"
#include "phys/craftbody.h"
#include "sim/atmosphere.h"
#include "sim/craft.h"
#include "sim/part.h"
#include "sim/terrain.h"
#include "sim/weld.h"

// The same planet the game builds. Copied from scene/world.c rather than shared, because a
// benchmark that follows the game's constants around is a benchmark whose numbers stop
// being comparable to each other the day one of them moves. If world.c's planet changes,
// this one is deliberately left where it is and the divergence noted.
#define BENCH_PLANET_R 318550.0
#define BENCH_SEED     0x5f3759dfU
#define BENCH_ATMO_H   50000.0
#define BENCH_SCALE_H  10000.0
#define BENCH_PAD      0.0
#define BENCH_DROP     0.5f
#define BENCH_DT       (1.0f / 60.0f)

// Statics, not stack. A Craft is 2.7 KB, a PartTable more, and the 3DS main thread's stack
// is 32 KB by default — putting these on it is how a benchmark becomes a stack overflow
// that looks like a physics crash.
static PartTable  s_table;
static Craft      s_craft;
static Terrain    s_terrain;
static Atmosphere s_atmo;
static CraftBody  s_body;

WeldBenchResult weldBenchRun(int parts, int steps, float drop, float throttle)
{
	WeldBenchResult r;
	memset(&r, 0, sizeof(r));
	r.parts = parts;
	r.steps = steps;

	if (parts < 1 || parts > CRAFT_PART_MAX || steps < 1)
		return r;

	PartParseError err;
	if (!partTableParse(&s_table, (const char *)parts_txt, parts_txt_size, &err))
		return r;

	terrainInit(&s_terrain, BENCH_PLANET_R, BENCH_SEED);
	atmosphereInit(&s_atmo, BENCH_PLANET_R, BENCH_ATMO_H, BENCH_SCALE_H, 90, 140, 210);

	// One engine at the bottom, tanks all the way up. The 1-part case is the engine alone,
	// which is the smallest craft that can still be given a throttle — a lone tank would
	// measure a step with no thrust in it and would not be comparing like with like.
	craftInit(&s_craft, &s_table);
	if (craftSetRoot(&s_craft, "engine_small") < 0)
		return r;
	for (int i = 1; i < parts; i++)
		if (craftAttach(&s_craft, "tank_small", i - 1, "top", "bottom") != i)
			return r;

	const Weld w = weldGroup(&s_craft, NULL, CRAFT_GROUP_ROOT);
	r.weld_inertia = w.inertia;

	if (!craftBodyInit(&s_body, &s_craft, &s_terrain, &s_atmo,
	                   BENCH_PAD, drop, CRAFT_GROUP_ROOT))
		return r;

	// Wide open, so the step includes thrust, the fuel burn and the density rewrite that
	// follows it. A benchmark of an idle craft measures a Box2D body that is asleep.
	craftBodySetThrottle(&s_body, throttle);

	craftBodyMass(&s_body, &r.mass_kg, NULL, NULL, &r.inertia);

	u64 worst = 0;
	const u64 t0 = svcGetSystemTick();
	for (int i = 0; i < steps; i++) {
		const u64 a = svcGetSystemTick();
		craftBodyStep(&s_body, BENCH_DT);
		const u64 d = svcGetSystemTick() - a;
		if (d > worst)
			worst = d;
	}
	const u64 total = svcGetSystemTick() - t0;

	r.total_ms = (float)((double)total / CPU_TICKS_PER_MSEC);
	r.max_ms   = (float)((double)worst / CPU_TICKS_PER_MSEC);
	r.mean_ms  = r.total_ms / (float)steps;
	r.ok       = true;

	craftBodyExit(&s_body);
	return r;
}

bool weldBenchReport(void)
{
	// 600 steps is ten seconds of simulated flight each. Long enough that the one-off
	// terrain-window build is a small part of the mean and short enough that the whole
	// benchmark is over before the loading screen would have finished.
	const int STEPS = 600;

	// TWO COMPARISONS, EACH BETWEEN CRAFTS DOING THE SAME THING.
	//
	// The first version of this benchmark ran both crafts at full throttle on the pad, and
	// that comparison was CONFOUNDED: 120 kN under 300 kg is a TWR of 40 and the 1-part craft
	// leaves the ground on step one, losing its terrain window and its contacts for the other
	// 599 steps, while 120 kN under 316 tonnes is a TWR of 0.04 and the 80-part craft sits on
	// the pad grinding contacts for all 600. Part of the ratio that measured was "flying
	// versus resting", which is not what 5.1 asks about.
	//
	//   FLIGHT — spawned at 2000 m, above CRAFTBODY_GROUND_SUSPEND_Y, throttle wide open.
	//            No ground for either craft, and every per-part cost in the step is live:
	//            the burn, the per-engine thrust, the fields and the weld mass update.
	//            This is the headline number.
	//   PAD    — resting at the spawn drop with the throttle shut. Both crafts settle, so
	//            this is the contact and sleeping path, again with neither craft privileged.
	const float FLY_DROP = 2000.0f;

	printf("\x1b[2J\x1b[0;0H APSIS  weld bench (5.1)\n\n");
	printf("  flight 1-part...\n");
	const WeldBenchResult f1 = weldBenchRun(1,  STEPS, FLY_DROP,  1.0f);
	printf("  flight 80-part...\n");
	const WeldBenchResult f80 = weldBenchRun(80, STEPS, FLY_DROP,  1.0f);
	printf("  pad 1-part...\n");
	const WeldBenchResult p1 = weldBenchRun(1,  STEPS, BENCH_DROP, 0.0f);
	printf("  pad 80-part...\n");
	const WeldBenchResult p80 = weldBenchRun(80, STEPS, BENCH_DROP, 0.0f);

	printf("\x1b[2J\x1b[0;0H APSIS  weld bench (5.1)\n\n");
	if (!f1.ok || !f80.ok || !p1.ok || !p80.ok) {
		printf("  \x1b[31mBUILD FAILED\x1b[0m %d%d%d%d\n",
		       (int)f1.ok, (int)f80.ok, (int)p1.ok, (int)p80.ok);
		return false;
	}

	const float fr = (f1.mean_ms > 0.0f) ? f80.mean_ms / f1.mean_ms : 0.0f;
	const float pr = (p1.mean_ms > 0.0f) ? p80.mean_ms / p1.mean_ms : 0.0f;
	const bool  ok = fr > 0.0f && fr < 2.0f && pr > 0.0f && pr < 2.0f;

	printf("        mean ms  max ms   1p vs 80p\n");
	printf("  fly1 %8.4f %7.3f\n", (double)f1.mean_ms,  (double)f1.max_ms);
	printf("  fly80%8.4f %7.3f  %5.2fx %s\n", (double)f80.mean_ms, (double)f80.max_ms,
	       (double)fr, (fr < 2.0f) ? "\x1b[32mPASS\x1b[0m" : "\x1b[31mFAIL\x1b[0m");
	printf("  pad1 %8.4f %7.3f\n", (double)p1.mean_ms,  (double)p1.max_ms);
	printf("  pad80%8.4f %7.3f  %5.2fx %s\n", (double)p80.mean_ms, (double)p80.max_ms,
	       (double)pr, (pr < 2.0f) ? "\x1b[32mPASS\x1b[0m" : "\x1b[31mFAIL\x1b[0m");

	printf("\n  target < 2.00x    80x = %.2f ms\n", (double)(f1.mean_ms * 80.0f));

	// The mass and inertia are printed too, because a ratio measured on the wrong craft is a
	// meaningless ratio. 80 parts is 300 kg of engine plus 79 x 4000 kg of tank.
	printf("  mass  %8.0f %10.0f kg\n", (double)f1.mass_kg, (double)f80.mass_kg);

	// The cross-check 5.1 exists to make: sim/weld.h and Box2D integrate the same polygons
	// with the same formula, so they must agree to float precision. A ratio here that is not
	// 1.0000 means one of the two is looking at a different rocket.
	printf("  I     %8.3g %10.3g  box2d\n", (double)f1.inertia, (double)f80.inertia);
	printf("  Irat  %8.4f %10.4f\n",
	       (double)(f1.inertia  > 0.0f ? f1.weld_inertia  / f1.inertia  : 0.0f),
	       (double)(f80.inertia > 0.0f ? f80.weld_inertia / f80.inertia : 0.0f));

	printf("\n  START exits.\n");
	return ok;
}
