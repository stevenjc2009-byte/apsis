// APSIS host test harness — runner (Phase 0.6, extended in Phase 2).
//
// The two self-tests below came first and stay first: they prove the harness can
// register a pass AND correctly register a failure, so that everything after them is
// worth reading. Phase 2's suites are declared here and called in plan order.

#include <stdio.h>
#include <stdlib.h>

#include "test.h"

int g_tests_passed = 0;
int g_tests_failed = 0;
int g_tests_quiet  = 0;

// Phase suites. Declared here rather than in a header because each one is a single
// entry point with no shared state — a header for four prototypes would be ceremony.
void test_origin(void);
void test_orbit(void);
void test_soi(void);
void test_landing(void);
void test_heating(void);
void test_impact(void);
void test_explosion(void);
void test_vab(void);
void test_mission(void);
void test_worldsave(void);
void test_worldsave_consistent(void);
void test_terrain(void);
void test_terrain_chunk(void);
void test_terrain_view(void);
void test_atmosphere(void);
void test_starfield(void);
void test_camera(void);
void test_daynight(void);
void test_part(void);
void test_atlas_uv(void);
void test_craft(void);
void test_frame(void);
void test_groundwin(void);
void test_engine(void);
void test_aero(void);
void test_aero_behaviour(void);
void test_plume(void);
void test_sepfx(void);
void test_viewport(void);
void test_weld(void);
void test_weld_hull(void);
void test_staging(void);
void test_damage(void);
void test_debris(void);
void test_thrust(void);
void test_rcs(void);
void test_rails(void);
void test_trajectory(void);
void test_mapview(void);
void test_warp(void);
void test_node(void);
void test_uilayout(void);
void test_placement(void);
void test_stagelist(void);
void test_craftfile(void);
void test_bodies(void);
void test_tutorial(void);
void test_version(void);
void test_updateclass(void);
void test_canvasmap(void);
void test_docking(void);
void test_mechanics(void);
void test_eva(void);
void test_celestial(void);
void test_pfx(void);
void test_electric(void);
void test_gravity(void);
void test_atmo_nan(void);
void test_uilayout_nan(void);

int main(void)
{
	printf("APSIS host tests\n");

	// Self-test 1: the runner can register a passing assertion.
	CHECK_EQ_INT("2 + 2 == 4", 2 + 2, 4);

	// Self-test 2: the runner can register — and correctly REPORT — a failing
	// assertion, without that alone leaving the overall suite red.
	//
	// This runs the real CHECK_TRUE macro on a condition that is genuinely
	// false, through the exact same counting path every other test uses, then
	// checks that the failure was actually recorded (fail count went up by
	// exactly one, pass count did not move). The deliberate failure is then
	// netted back out of the tally so it doesn't sink the suite: what is being
	// graded here is "did the mechanism detect it", not "did the mechanism
	// leave a scar".
	//
	// Its output is silenced with g_tests_quiet. Printing a line starting
	// "FAIL" on a green run is worse than useless — a reader scanning the
	// output cannot tell the expected one from a real regression.
	//
	// Confirmed a genuinely broken assertion WOULD turn the suite red by
	// temporarily changing self-test 1 above to
	// `CHECK_EQ_INT("2 + 2 == 4", 2 + 2, 5)`, running
	// `make -f Makefile.host test`, observing a FAIL line, a
	// "tests: N passed, 1 failed" summary, and exit code 1, then reverting it
	// and re-running to confirm green again — see the session report for the
	// verbatim output of both runs.
	{
		int passed_before = g_tests_passed;
		int failed_before = g_tests_failed;

		g_tests_quiet = 1;
		CHECK_TRUE("deliberately false assertion (silenced)", 1 == 2);
		g_tests_quiet = 0;

		int recorded_a_failure = (g_tests_failed == failed_before + 1) &&
		                          (g_tests_passed == passed_before);

		g_tests_failed = failed_before; // net the deliberate failure back out

		CHECK_TRUE("check mechanism correctly reported the false assertion as a failure",
		           recorded_a_failure);
	}

	test_origin();
	test_orbit();
	test_soi();
	test_landing();
	test_heating();
	test_mission();
	test_worldsave();
	test_worldsave_consistent();
	test_terrain();
	test_terrain_chunk();
	test_terrain_view();
	test_atmosphere();
	test_starfield();
	test_camera();
	test_daynight();
	test_part();
	test_atlas_uv();
	test_craft();
	test_frame();
	test_groundwin();
	test_engine();
	test_aero();
	test_aero_behaviour();
	test_plume();
	test_sepfx();
	test_viewport();
	test_weld();
	test_weld_hull();
	test_staging();
	test_damage();
	test_debris();
	test_thrust();
	test_rcs();
	test_rails();
	test_trajectory();
	test_mapview();
	test_warp();
	test_node();
	test_uilayout();
	test_placement();
	test_stagelist();
	test_craftfile();
	test_bodies();
	test_tutorial();
	test_version();
	test_updateclass();
	test_canvasmap();
	test_docking();
	test_mechanics();
	test_eva();
	test_celestial();
	test_impact();
	test_explosion();
	test_vab();
	test_pfx();
	test_electric();
	test_gravity();
	test_atmo_nan();
	test_uilayout_nan();

	printf("\ntests: %d passed, %d failed\n", g_tests_passed, g_tests_failed);
	exit(g_tests_failed ? 1 : 0);
}
