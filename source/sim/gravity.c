#include "sim/gravity.h"

double gravityMu(double surface_g, double radius)
{
	return surface_g * radius * radius;
}

double gravityAccel(double mu, double r)
{
	if (r <= 0.0)
		return 0.0;
	return mu / (r * r);
}
