// Throwaway host harness for the b2c wrapper — NOT part of the game.
// Compiled and run only by smoke.sh. See that file for why it exists.

#include <cstdio>

#include "phys/b2c.h"

int main(void)
{
	b2cWorld *world = b2cWorldCreate(0.0f, -9.81f);
	b2cAddStaticEdge(world, -50.0f, 0.0f, 50.0f, 0.0f);

	// The same count Phase 1's staging burst uses.
	b2cBody *boxes[200];
	for (int i = 0; i < 200; i++) {
		const float x = -20.0f + 0.2f * (float)i;
		const float y = 10.0f + 0.05f * (float)i;
		boxes[i] = b2cAddDynamicBox(world, x, y, 0.25f, 0.25f, 1.0f);
	}

	float x0, y0, a0;
	b2cBodyGetTransform(boxes[0], &x0, &y0, &a0);
	printf("bodies      %d\n", b2cWorldBodyCount(world));
	printf("box0 before y=%.4f\n", (double)y0);

	for (int step = 0; step < 60; step++)
		b2cWorldStep(world, 1.0f / 60.0f, 8, 3);

	float x1, y1, a1;
	b2cBodyGetTransform(boxes[0], &x1, &y1, &a1);
	printf("box0 after  y=%.4f  awake=%d\n", (double)y1, b2cBodyAwake(boxes[0]) ? 1 : 0);
	printf("fell        %.4f m in 1.0 s\n", (double)(y0 - y1));

	// Free fall for one second is 0.5*9.81*1^2 = 4.905 m, minus whatever the
	// ground took away. Anything near zero means the wrapper is not stepping.
	printf("%s\n", (y0 - y1) > 1.0f ? "SMOKE PASS" : "SMOKE FAIL - nothing moved");

	b2cWorldDestroy(world);
	return (y0 - y1) > 1.0f ? 0 : 1;
}
