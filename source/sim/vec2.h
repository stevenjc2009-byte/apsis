// APSIS — local-space vector, single precision (Phase 2.1).
//
// The INNER half of the precision split. Everything the rigid-body solver touches
// lives here, in float, in metres, measured from the floating origin — never from
// the Sun. See wvec2.h for why the split exists and origin.h for the only place the
// two halves are allowed to meet.
//
// Deliberately NOT Box2D's b2Vec2: b2Vec2 is C++ and lives behind the b2c wrapper so
// that the simulation layer stays pure C and stays host-testable. Nothing in
// source/sim/ may include a Box2D header.
//
// Every function here is float-in / float-out with float literals, because both
// Makefiles build with -Wdouble-promotion: writing `1.0` instead of `1.0f` in this
// file is a compile warning, on purpose. That warning is the tripwire for the exact
// bug this whole split exists to prevent.

#pragma once

#include <math.h>

typedef struct {
	float x, y;
} vec2;

static inline vec2 v2(float x, float y)
{
	vec2 v = { x, y };
	return v;
}

static inline vec2 v2Add(vec2 a, vec2 b)     { return v2(a.x + b.x, a.y + b.y); }
static inline vec2 v2Sub(vec2 a, vec2 b)     { return v2(a.x - b.x, a.y - b.y); }
static inline vec2 v2Neg(vec2 a)             { return v2(-a.x, -a.y); }
static inline vec2 v2Scale(vec2 a, float s)  { return v2(a.x * s, a.y * s); }

static inline float v2Dot(vec2 a, vec2 b)    { return a.x * b.x + a.y * b.y; }
static inline float v2Cross(vec2 a, vec2 b)  { return a.x * b.y - a.y * b.x; }

static inline float v2Len2(vec2 a) { return a.x * a.x + a.y * a.y; }
static inline float v2Len(vec2 a)  { return sqrtf(v2Len2(a)); }

static inline vec2 v2Norm(vec2 a)
{
	const float l2 = v2Len2(a);
	if (l2 <= 0.0f)
		return v2(0.0f, 0.0f);
	return v2Scale(a, 1.0f / sqrtf(l2));
}

static inline vec2 v2Rot(vec2 a, float rad)
{
	const float c = cosf(rad), s = sinf(rad);
	return v2(a.x * c - a.y * s, a.x * s + a.y * c);
}

static inline float v2Angle(vec2 a) { return atan2f(a.y, a.x); }
