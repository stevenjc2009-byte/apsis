// APSIS — THE frozen vertex format (Phase 2.2).
//
// Every triangle APSIS ever draws uses this struct. Parts, terrain strips, trajectory
// lines, plumes, the atmosphere gradient, UI — all of it. PLAN.md freezes the format
// at step 2.2 rather than later "because it multiplies by everything": the shader, the
// attribute loader, every emitter, and the VBO size all depend on it, so changing it
// after Phase 4 means touching all of them at once.
//
// THE LAYOUT
// ----------
//     float x, y      8 bytes   screen-space position, pixels
//     float u, v      8 bytes   atlas texture coordinates
//     u32   colour    4 bytes   packed RGBA, one byte per channel
//                    --------
//                    20 bytes
//
// Down from the 36 bytes the Phase 1 spike measured with (3 floats position + 2 floats
// UV + 4 floats colour). That is a 44% cut in vertex bandwidth, and on the worst frame
// measured so far — 4208 vertices — it is 151.5 KB of attribute fetch down to 84.2 KB.
//
// WHY POSITION IS 2D, NOT 3D
// --------------------------
// The spike wrote a constant 0.5f into z on every single vertex, and the depth test is
// disabled (C3D_DepthTest(false, ..., GPU_WRITE_COLOR)) because this is a 2D game drawn
// back-to-front. Four bytes per vertex to carry the same constant everywhere is waste.
//
// It is NOT dropped by letting the attribute loader default z to zero. The projection
// matrix still transforms z, and a vertex whose depth lands outside the clip volume is
// discarded — silently, and looking exactly like a rendering bug. Instead the shader
// supplies the constant 0.5 itself (`mov r0.z, myconst.w`), so the value reaching the
// projection matrix is bit-for-bit what it was before the format shrank. See
// shaders/sprite.v.pica.
//
// COLOUR BYTE ORDER — AND THE TRAP
// --------------------------------
// A GPU_UNSIGNED_BYTE attribute with 4 components is read as four consecutive bytes
// mapping to x, y, z, w — that is, r, g, b, a in increasing address order. On a
// little-endian ARM11 that packs into a u32 as:
//
//     r | (g << 8) | (b << 16) | (a << 24)          i.e. 0xAABBGGRR
//
// THIS IS THE OPPOSITE ORDER TO THE ATLAS. GPU_RGBA8 texel data wants bytes A,B,G,R in
// increasing address order, so a texel packs as a | (b << 8) | (g << 16) | (r << 24)
// — see the `rgba()` helper in gfx/atlas.c. Two different orders in one renderer is a
// genuine trap, and the reason both are written down at their definition rather than
// left to be re-derived.
//
// THE PICA200 DOES **NOT** NORMALISE UNSIGNED-BYTE ATTRIBUTES
// -----------------------------------------------------------
// A byte of 255 arrives at the vertex shader as 255.0, NOT as 1.0. The shader has to
// scale it down itself — see the `invbyte` constant and `mul outclr, invbyte, inclr`
// in shaders/sprite.v.pica. Do not remove that multiply.
//
// This was established by rendering, after the opposite was assumed here first. The
// first 20-byte build came out with every VERTEX-COLOURED layer (atmosphere, stars,
// terrain, trajectory) pure white, while every TEXTURED layer (rocket, bands, plume)
// looked perfectly correct. That split is the signature of a colour attribute
// saturating: the TEV clamps 255.0 to 1.0, so all four channels become 1.0 and alpha
// becomes fully opaque, and textured geometry survives because white vertex colour
// modulates to a no-op. citro2d scales by 1/255 in its own shader for the same reason.

#pragma once

#include <3ds.h>
// citro3d is included for C3D_AttrInfo, which vertexDeclareAttrs below is written in
// terms of. It was missing until 4.2 and went unnoticed only because every translation
// unit that had reached this header so far happened to include citro3d.h first — the
// first one that did not (source/gfx/partdraw.c) failed to compile with "unknown type
// name 'C3D_AttrInfo'". A header has to stand on its own.
#include <citro3d.h>
// isfinite() for the NaN guard in vertexPackRGBA below. Not pulled in reliably by
// either header above — same "a header has to stand on its own" reasoning.
#include <math.h>

typedef struct {
	float x, y;
	float u, v;
	u32   colour;
} Vertex;

// Pack four 0.0-1.0 channels into the attribute layout described above.
//
// Values are clamped rather than wrapped. An out-of-range channel is a bug in the
// caller either way, but clamping makes it look like an over-bright sprite, while
// wrapping makes it look like a completely unrelated colour — and the first is far
// easier to trace back to its source.
static inline u32 vertexPackRGBA(float r, float g, float b, float a)
{
	// P24, wave 7: `x < 0.0f` / `x > 1.0f` are BOTH false for a NaN `x` (every IEEE 754
	// comparison against NaN is false), so a NaN channel used to fall through this
	// clamp untouched and reach `(u32)(x * 255.0f + 0.5f)` below. Casting a non-finite
	// float to an integer is undefined behaviour on ARM — it does not trap, it produces
	// a garbage integer — so a NaN vertex colour used to come out as a silently wrong,
	// possibly hardware-dependent byte value with nothing to trace it back by.
	//
	// A 2026-09 audit traced every call site of this function and found none that can
	// deliver a NaN today: they are either compile-time BRANDING-macro literals, or
	// already sit behind an `isfinite`/`!(x > 0.0f)` guard upstream (see gfx/plumedraw.c
	// and gfx/heatdraw.c for that pattern). This is hardening against the defect class,
	// not a fix for an observed bug.
	//
	// Substitute: opaque magenta for the WHOLE colour, not a per-channel clamp to 0 or
	// 1. A per-channel clamp would let a NaN alpha on an otherwise-legit colour blend
	// straight into a plausible result (e.g. solid red with alpha clamped to 1.0) —
	// invisible, exactly the "silently garbage" failure mode this guards against.
	// Rejected: clamping to 0 (black) or dropping the vertex — both read as a normal
	// dark/absent sprite, not as bad data, and would send the next person chasing a
	// content bug instead of a data bug. Magenta with full alpha draws instead of
	// vanishing, so it cannot be missed on screen or mistaken for anything else.
	if (!isfinite(r) || !isfinite(g) || !isfinite(b) || !isfinite(a))
		return 0xFFFF00FFu; // 0xAABBGGRR: a=FF, b=FF, g=00, r=FF — opaque magenta

	if (r < 0.0f) r = 0.0f; else if (r > 1.0f) r = 1.0f;
	if (g < 0.0f) g = 0.0f; else if (g > 1.0f) g = 1.0f;
	if (b < 0.0f) b = 0.0f; else if (b > 1.0f) b = 1.0f;
	if (a < 0.0f) a = 0.0f; else if (a > 1.0f) a = 1.0f;

	// + 0.5f to round rather than truncate. Without it, 1.0f * 255.0f can land on
	// 254.999... on VFPv2 and truncate to 254, so "full white" quietly becomes
	// 254/255 and alpha-blended layers stack up a visible tint over several draws.
	return (u32)(r * 255.0f + 0.5f)
	     | ((u32)(g * 255.0f + 0.5f) << 8)
	     | ((u32)(b * 255.0f + 0.5f) << 16)
	     | ((u32)(a * 255.0f + 0.5f) << 24);
}

// Declares this format to the PICA200. Kept next to the struct so a change to one
// cannot be made without the other being right there.
//
// Attribute registers must match the .alias lines in shaders/sprite.v.pica:
//     v0 = position (2 x float)
//     v1 = texcoord (2 x float)
//     v2 = colour   (4 x unsigned byte, arriving as 0..255 — the shader scales it)
static inline void vertexDeclareAttrs(C3D_AttrInfo *attr)
{
	AttrInfo_Init(attr);
	AttrInfo_AddLoader(attr, 0, GPU_FLOAT,         2);
	AttrInfo_AddLoader(attr, 1, GPU_FLOAT,         2);
	AttrInfo_AddLoader(attr, 2, GPU_UNSIGNED_BYTE, 4);
}
