#include "warp.h"

// The ladder itself. A plain array rather than a formula (e.g. powers of ten) because
// the brief calls for the 1-2-5 sequence, not a decade sequence — 1-2-5 gives a player
// finer control near 1x, where the difference between 10x and 50x is felt, and coarser
// control at the top, where the difference between 10000x and 100000x is not.
static const double WARP_LADDER[WARP_LEVELS] = {
	1.0, 2.0, 5.0, 10.0, 50.0, 100.0, 1000.0, 10000.0, 100000.0
};

// Clamp an index into 0..WARP_LEVELS-1. Shared by every function below that takes a
// level, so "out of range clamps rather than reads out of bounds" only has to be typed
// once.
static int clampLevelIndex(int level)
{
	if (level < 0) return 0;
	if (level > WARP_LEVELS - 1) return WARP_LEVELS - 1;
	return level;
}

double warpRate(int level)
{
	return WARP_LADDER[clampLevelIndex(level)];
}

int warpMaxLevel(const WarpLimit *l)
{
	// Rule 1: no limit struct, or a timestep that can't be trusted, means there is
	// nothing to reason about — hold the clock at real time.
	if (!l || !isfinite(l->dt) || !(l->dt > 0.0))
		return 0;

	// Rule 2: warp is a property of the whole world, not of the flown craft alone. If
	// any body anywhere is still being integrated by Box2D rather than flown on rails,
	// or the player is actively commanding thrust, steering or RCS, the clock cannot
	// safely run fast — either the physics would desync or the player's own input
	// would be skipped over.
	if (!l->all_on_rails || l->commanded)
		return 0;

	// 8.3. Parked on a surface: there is no conic, so rules 3 and 4 have nothing to
	// reason about and the fields they read are meaningless. Nothing is being
	// integrated and the craft is not moving, so there is no per-frame risk at all —
	// a strictly safer case than rule 3's, which at least still has a craft in motion.
	//
	// AFTER rule 2 and never before it: `commanded` still outranks this, because the
	// frame the player throttles up on a landed rocket is the frame the clock has to
	// come back to real time.
	if (l->parked)
		return WARP_LEVELS - 1;

	// Rule 3: the conic never touches the atmosphere. There is no reentry, no
	// atmospheric interface, nothing on this orbit a fast frame could carry the craft
	// through unnoticed, so nothing is budgeted — this is the case that makes 100,000x
	// actually reachable.
	if (isfinite(l->periapsis_r) && isfinite(l->safe_r) && l->periapsis_r > l->safe_r)
		return WARP_LEVELS - 1;

	// Rule 4: the conic does dip into the air (or the radii aren't known well enough
	// to prove otherwise), so cap the per-frame advance to a small slice of the orbit
	// — this is what stops a single warped frame from carrying the craft straight
	// through its own reentry, which is exactly what an unbudgeted warp does on a
	// decaying or suborbital conic. An open/escaping conic has no period to slice, so
	// it falls back to a flat ceiling instead.
	const double budget = (isfinite(l->period) && l->period > 0.0)
	                           ? l->period / (double)WARP_ORBIT_STEPS
	                           : WARP_OPEN_MAX_S;

	// Walk the ladder from the top down and take the first (highest) rate whose
	// per-frame advance stays inside the budget. `best` starts at 0 so that if even
	// level 0 blows the budget, the answer is still 0 rather than nothing — refusing
	// to advance time at all would freeze the game, which is worse than a slightly
	// over-budget real-time frame.
	int best = 0;
	for (int lvl = WARP_LEVELS - 1; lvl >= 0; lvl--) {
		if (WARP_LADDER[lvl] * l->dt <= budget) {
			best = lvl;
			break;
		}
	}
	return best;
}

int warpClamp(int level, const WarpLimit *l)
{
	const int max = warpMaxLevel(l);
	if (level < 0)   return 0;
	if (level > max) return max;
	return level;
}

int warpStep(int level, int delta, const WarpLimit *l)
{
	const int max = warpMaxLevel(l);
	// Widen to a wider integer type before adding so that an extreme `delta` (a caller
	// mashing the warp key, or a test probing the boundary) can't wrap the sum through
	// INT_MIN/INT_MAX before the clamp ever sees it.
	long long sum = (long long)level + (long long)delta;
	if (sum < 0)        sum = 0;
	if (sum > (long long)max) sum = max;
	return (int)sum;
}

double warpAdvance(int level, double dt)
{
	return warpRate(level) * dt;
}
