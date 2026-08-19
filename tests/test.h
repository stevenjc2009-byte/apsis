// APSIS host test harness — assertion macros (Phase 0.6).
//
// No external test framework: the whole point of a host harness is that reaching
// for it costs nothing, so pulling in Unity/CMocka/etc. would be adding weight to
// save none. This is deliberately small.
//
// CHECK_NEAR_F and CHECK_NEAR_D are separate, not just for the argument type: the
// orbital layer is double on purpose (patched-conics drift over long time warps
// if it isn't) and the local physics layer is float on purpose (VFPv2 has no NEON
// and only 16 double registers — see the -Wdouble-promotion comment in both
// Makefiles). Comparing a float result against a float epsilon, and a double
// result against a double epsilon, keeps a test honest about which layer it is
// actually exercising. Collapsing both into one macro would let a float-layer
// test silently pass at double precision and hide exactly the promotion bugs
// -Wdouble-promotion exists to catch.
//
// Counters are `extern` rather than defined here because this header can be
// included from more than one .c file; only tests/test_main.c defines the real
// storage, so every translation unit shares one running total instead of each
// getting its own private (and silently wrong) copy.

#pragma once

#include <math.h>
#include <stdio.h>

extern int g_tests_passed;
extern int g_tests_failed;

// Set while a test is deliberately exercising a FAILING assertion to prove the
// mechanism works. The check still runs and still counts; it just does not print.
// Without this the suite emits a line beginning "FAIL" on a perfectly green run,
// which is alarming and worthless — the reader cannot tell it from a real failure.
extern int g_tests_quiet;

#define TEST_LOG(...) \
	do { \
		if (!g_tests_quiet) \
			printf(__VA_ARGS__); \
	} while (0)

#define CHECK_TRUE(name, cond) \
	do { \
		if (cond) { \
			g_tests_passed++; \
			TEST_LOG("PASS  %s\n", name); \
		} else { \
			g_tests_failed++; \
			TEST_LOG("FAIL  %s  (%s)\n", name, #cond); \
		} \
	} while (0)

#define CHECK_EQ_INT(name, actual, expected) \
	do { \
		long long _a = (long long)(actual); \
		long long _e = (long long)(expected); \
		if (_a == _e) { \
			g_tests_passed++; \
			TEST_LOG("PASS  %s\n", name); \
		} else { \
			g_tests_failed++; \
			TEST_LOG("FAIL  %s  (got %lld, want %lld)\n", name, _a, _e); \
		} \
	} while (0)

#define CHECK_NEAR_F(name, actual, expected, eps) \
	do { \
		float _a = (float)(actual); \
		float _e = (float)(expected); \
		float _d = fabsf(_a - _e); \
		if (_d <= (float)(eps)) { \
			g_tests_passed++; \
			TEST_LOG("PASS  %s\n", name); \
		} else { \
			g_tests_failed++; \
			TEST_LOG("FAIL  %s  (got %f, want %f, diff %f > eps %f)\n", \
			       name, (double)_a, (double)_e, (double)_d, (double)(eps)); \
		} \
	} while (0)

#define CHECK_NEAR_D(name, actual, expected, eps) \
	do { \
		double _a = (double)(actual); \
		double _e = (double)(expected); \
		double _d = fabs(_a - _e); \
		if (_d <= (double)(eps)) { \
			g_tests_passed++; \
			TEST_LOG("PASS  %s\n", name); \
		} else { \
			g_tests_failed++; \
			TEST_LOG("FAIL  %s  (got %.9f, want %.9f, diff %.9f > eps %.9f)\n", \
			       name, _a, _e, _d, (double)(eps)); \
		} \
	} while (0)
