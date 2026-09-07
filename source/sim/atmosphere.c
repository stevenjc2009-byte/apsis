#include "sim/atmosphere.h"

#include <math.h>

void atmosphereInit(Atmosphere *a, double radius, double height, double scale_height,
                    unsigned char r, unsigned char g, unsigned char b)
{
	a->radius       = radius;
	a->height       = height;
	a->scale_height = scale_height;
	a->rho0         = ATMO_DEFAULT_RHO0;   // 8.1 — Earth's, unless the caller overrides it
	a->colour[0]    = r;
	a->colour[1]    = g;
	a->colour[2]    = b;
}

double atmosphereDensity(const Atmosphere *a, double altitude)
{
	// P24, wave 7: `altitude <= 0.0` and `altitude >= a->height` are both false for a NaN
	// altitude, so it fell through to the exp() curve below and returned NaN — which
	// atmosphereBakeGradient then casts to `unsigned char`, undefined behaviour on ARM, and
	// which atmosphereBuildBand's caller would otherwise blend straight into a vertex colour.
	if (!isfinite(altitude)) return 0.0;

	// P24, wave 7 (finishing this file): `altitude`'s own finiteness check above does
	// nothing for `a->height` / `a->scale_height` — they are struct fields set once by
	// atmosphereInit, and `altitude >= a->height` is false for a NaN a->height for the exact
	// same reason a NaN altitude used to get through: NaN fails every ordered comparison.
	// A corrupt body definition would fall through to `exp(-a->height / a->scale_height)`
	// below and return NaN, which atmosphereBakeGradient's `(unsigned char)` cast and every
	// vertex-colour blend downstream have no way to survive.
	// NOT REACHABLE TODAY: every atmosphereInit call site in this tree (sim/bodies.c's body
	// table, weldbench.c, gfx/atlas.c, and every test) passes compile-time literal constants
	// for height and scale_height. Nothing computes them at runtime yet, so guarded here
	// rather than relied on.
	if (!isfinite(a->height) || !isfinite(a->scale_height)) return 0.0;

	if (altitude <= 0.0)      return 1.0;
	if (altitude >= a->height) return 0.0;

	// P24, wave 7: same spelling defect as gravity.c's `r <= 0` guard — `scale_height` must
	// be strictly positive for the division below to mean anything, but `<= 0.0` is false
	// for a NaN, so the old spelling let a NaN scale_height fall through to
	// exp(-altitude / a->scale_height) = exp(-altitude / NaN) = NaN. The isfinite guard just
	// above already closes this for a NaN specifically; `!(x > 0.0)` is fixed here too so
	// the zero/negative case reads correctly on its own, matching the rest of this wave.
	if (!(a->scale_height > 0.0)) return 0.0;

	// Shifted and renormalised so the curve hits exactly 0 at the top of atmosphere.
	// A bare exp(-alt/hs) is ~0.007 at the top for a 5-scale-height atmosphere, and 2/255
	// of alpha across a screen-wide quad is a visible line, not a rounding error.
	const double top = exp(-a->height / a->scale_height);
	const double den = 1.0 - top;
	// P24, wave 7: same spelling defect. `den` must be strictly positive for the division
	// below to be meaningful. With the guards above, `top` can no longer be NaN, so this is
	// defence in depth rather than a live gap today — but the wrong spelling would silently
	// readmit one if a future edit ever reopened the guards above.
	if (!(den > 0.0))
		return 0.0;

	return (exp(-altitude / a->scale_height) - top) / den;
}

void atmosphereBakeGradient(const Atmosphere *a, unsigned char *rgba, int rows)
{
	if (rows < 2)
		return;

	for (int i = 0; i < rows; i++) {
		// i/(rows-1), NOT (i+0.5)/rows. The endpoints have to be exact: row 0 IS the
		// ground and the last row IS the top of atmosphere. Spacing the samples at texel
		// centres across the full 0..1 range instead put row 0 at 781 m of altitude,
		// where the density is 0.924 — so the densest sky the game could ever show was
		// 236/255 alpha and never reached the colour it was designed around.
		//
		// The cost is that the renderer must address texel CENTRES: v = 0 samples the
		// centre of row 0 and v = 1 the centre of the last row. That is exactly the
		// half-texel inset atlasCellUV already applies.
		const double alt = ((double)i / (double)(rows - 1)) * a->height;
		const double d   = atmosphereDensity(a, alt);

		rgba[i * 4 + 0] = a->colour[0];
		rgba[i * 4 + 1] = a->colour[1];
		rgba[i * 4 + 2] = a->colour[2];
		rgba[i * 4 + 3] = (unsigned char)(d * 255.0 + 0.5);
	}
}

int atmosphereBuildBand(const Atmosphere *a, double camera_radius, double ground_radius,
                        double mpp, int screen_w, int screen_h,
                        AtmoVertex *out, AtmoBandInfo *info)
{
	AtmoBandInfo local;
	if (!info)
		info = &local;

	info->visible        = false;
	info->camera_outside = false;
	info->band_lo        = 0.0;
	info->band_hi        = 0.0;
	info->band_px        = 0.0;
	info->overdraw       = 0.0;
	info->v_lo           = 0.0;
	info->v_hi           = 0.0;

	// P24, wave 7 (finishing this file): `mpp` and `a->height` are doubles, so `<= 0.0` is
	// the spelling that lets a NaN through — `screen_w`/`screen_h` are ints and cannot be
	// NaN, so they are untouched. A NaN mpp would reach `half_w_m`/`half_h_m` below, and a
	// NaN a->height would reach `hi` a few lines further down (see that fix too); both are
	// caught here instead. NOT REACHABLE TODAY: mpp is the renderer's zoom state in world.c,
	// driven by finite arithmetic, and a->height is the same compile-time-literal field
	// covered in atmosphereDensity above.
	if (!(mpp > 0.0) || screen_w <= 0 || screen_h <= 0 || !(a->height > 0.0))
		return 0;

	// P24, wave 7: world.c reads camera_radius off cameraRadius(&s_cam) with no finiteness
	// guard of its own before calling this. A NaN camera_radius (or ground_radius) makes
	// `alt_cam` NaN, which fails the `alt_cam >= a->height` outside-check below AND the
	// `hi <= lo` clip-away check further down — both are false for NaN, same as everywhere
	// else in this wave — so info->visible ended up true with NaN vertices reaching the
	// renderer. One upfront check on every caller-supplied radius, matching trajectory.c's
	// trajSegmentVisible fix, rather than patching each downstream comparison individually.
	if (!isfinite(camera_radius) || !isfinite(ground_radius))
		return 0;

	const double alt_cam = camera_radius - a->radius;

	// --- C11, first half: skipped entirely when the camera is outside ---
	if (alt_cam >= a->height) {
		info->camera_outside = true;
		return 0;
	}

	const double half_w_m = 0.5 * (double)screen_w * mpp;
	const double half_h_m = 0.5 * (double)screen_h * mpp;

	// --- C11, second half: clip to the visible band ---
	// Top: the top of atmosphere, a fixed radius.
	double hi = (a->radius + a->height) - camera_radius;

	// Bottom: the ground at its LOWEST point across the screen width, not the point
	// directly below the camera. The ground curves away towards both edges, and clipping
	// at the near point leaves an unpainted wedge in each bottom corner.
	//
	// `ground_radius` is the lowest SURFACE radius actually on screen, which the caller
	// reads off the terrain strip it has just built. The first version used the planet's
	// global minimum radius from the height envelope instead, and that is useless exactly
	// where the game spends most of its time: standing on the ground at 0.25 m/px, the
	// envelope claims the ground might be 8.2 km down, so the band covered the whole
	// screen and C11 clipped nothing at all.
	double lo;
	const double rm2 = ground_radius * ground_radius - half_w_m * half_w_m;
	if (rm2 > 0.0)
		lo = sqrt(rm2) - camera_radius;
	else
		lo = -half_h_m;   // the screen is wider than the planet: the ground leaves the sides

	if (hi >  half_h_m) hi =  half_h_m;
	if (lo < -half_h_m) lo = -half_h_m;

	// P24 audit — THE REPORTED FAIL-OPEN: `hi` and `lo` are both doubles built from the
	// caller-supplied radii and this file's own `a->radius`/`a->height`. `hi <= lo` is false
	// whenever either operand is NaN, so a NaN that reached this far (e.g. a NaN a->radius
	// corrupting `hi = (a->radius + a->height) - camera_radius` above) fell straight through
	// this check, left `info->visible = true`, and the vertex block below wrote NaN
	// positions and UVs into what the renderer treats as a normal, drawable quad.
	// `!(hi > lo)` rejects `hi <= lo` exactly as before (equality — a zero-height band — must
	// still be rejected here, so this is not a "zero is legitimate" site) AND rejects a NaN
	// in either operand.
	// REACHABLE TODAY only through a->radius: the isfinite checks above cover
	// camera_radius/ground_radius, but nothing upstream of this function guards a->radius
	// itself. In practice every current atmosphereInit caller sets it from a compile-time
	// literal (sim/bodies.c's body table), so it is not reachable through real data yet —
	// fixed anyway because this is the one place in the function a NaN a->radius could still
	// get past.
	if (!(hi > lo))
		return 0;   // the band is entirely off screen

	info->visible  = true;
	info->band_lo  = lo;
	info->band_hi  = hi;
	info->band_px  = (hi - lo) / mpp;
	info->overdraw = info->band_px / (double)screen_h;

	// The gradient is addressed by ALTITUDE, not by position in the quad, so clipping the
	// band moves the UVs with it instead of stretching the ramp to fit.
	double v_lo = (lo + alt_cam) / a->height;
	double v_hi = (hi + alt_cam) / a->height;
	if (v_lo < 0.0) v_lo = 0.0;
	if (v_lo > 1.0) v_lo = 1.0;
	if (v_hi < 0.0) v_hi = 0.0;
	if (v_hi > 1.0) v_hi = 1.0;
	info->v_lo = v_lo;
	info->v_hi = v_hi;

	if (!out)
		return 4;

	// Triangle-strip order: bottom-left, bottom-right, top-left, top-right.
	//
	// UVs are CELL-RELATIVE, 0..1, and the renderer maps them into the atlas cell with
	// atlasCellUV. This file knows nothing about citro3d or where the gradient landed in
	// the atlas — that is what lets the whole thing be tested on the host. U is 0.5
	// throughout because the gradient is a single column: every texel in a row is
	// identical, so sampling the middle avoids the cell's edge inset entirely.
	const float xl = (float)(-half_w_m);
	const float xr = (float)( half_w_m);
	const float yb = (float)lo;
	const float yt = (float)hi;

	out[0].pos = v2(xl, yb); out[0].u = 0.5f; out[0].v = (float)v_lo;
	out[1].pos = v2(xr, yb); out[1].u = 0.5f; out[1].v = (float)v_lo;
	out[2].pos = v2(xl, yt); out[2].u = 0.5f; out[2].v = (float)v_hi;
	out[3].pos = v2(xr, yt); out[3].u = 0.5f; out[3].v = (float)v_hi;

	return 4;
}
