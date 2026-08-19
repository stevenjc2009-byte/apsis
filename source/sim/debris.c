#include "sim/debris.h"

#include <stddef.h>

int debrisExpired(const DebrisInfo *d, int n, float atmo_top, int *out, int max_out)
{
	if (!d || !out || n <= 0 || max_out <= 0)
		return 0;

	int count = 0;

	// Insertion by age, oldest at index 0. The same shape as damageFailedJoints' sort and for
	// the same reason: n is at most a handful of bodies, so a sort with no allocation and no
	// second array beats anything cleverer, and the guard below is what stops the insert
	// walking off the end of `out` once it is full.
	for (int i = 0; i < n; i++) {
		if (d[i].active)
			continue;
		if (d[i].on_screen)
			continue;
		if (d[i].altitude <= atmo_top)
			continue;

		if (count == max_out && d[i].age >= d[out[max_out - 1]].age)
			continue;   // full, and this one is younger than everything kept

		int k = (count < max_out) ? count : max_out - 1;
		while (k > 0 && d[out[k - 1]].age > d[i].age) {
			out[k] = out[k - 1];
			k--;
		}
		out[k] = i;

		if (count < max_out)
			count++;
	}

	return count;
}

int debrisOldest(const DebrisInfo *d, int n)
{
	if (!d || n <= 0)
		return -1;

	int best = -1;
	for (int i = 0; i < n; i++) {
		if (d[i].active)
			continue;
		if (best < 0 || d[i].age < d[best].age)
			best = i;
	}
	return best;
}
