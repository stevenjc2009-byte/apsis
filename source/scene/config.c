// APSIS — the settings store. See config.h.

#include "scene/config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio/audio.h"

#define CONFIG_PATH "sdmc:/apsis/config.txt"

static float s_volume = 0.8f;   // loud enough to hear, not loud enough to clip

// The overlay starts OFF and the plumes start ON: see config.h for why each is
// the only sane default for its kind of setting.
static bool s_metrics   = false;
static bool s_particles = true;

void configLoad(void)
{
	FILE *f = fopen(CONFIG_PATH, "rb");
	if (!f)
		return;

	char line[64];
	while (fgets(line, sizeof line, f)) {
		float v;
		if (sscanf(line, " volume %f", &v) == 1 || sscanf(line, "volume %f", &v) == 1)
			s_volume = (v < 0.0f) ? 0.0f : (v > 1.0f) ? 1.0f : v;

		int b;
		if (sscanf(line, " metrics %d", &b) == 1 || sscanf(line, "metrics %d", &b) == 1)
			s_metrics = (b != 0);
		if (sscanf(line, " particles %d", &b) == 1 || sscanf(line, "particles %d", &b) == 1)
			s_particles = (b != 0);
	}
	fclose(f);

	audioSetMaster(s_volume);
}

// Rewrites the WHOLE file from the live settings. Every setter funnels through
// here because fopen "wb" truncates: a setter that wrote only its own line
// would erase the other three on every change, and with one setting that bug
// was invisible. A malformed or half-written line simply falls back to the
// default on the next load, so there is no versioning to carry.
static void configWrite(void)
{
	FILE *f = fopen(CONFIG_PATH, "wb");
	if (!f)
		return;   // the settings still apply this run; they just will not survive one
	fprintf(f, "volume %.2f\n", (double)s_volume);
	fprintf(f, "metrics %d\n", s_metrics ? 1 : 0);
	fprintf(f, "particles %d\n", s_particles ? 1 : 0);
	fclose(f);
}

float configVolume(void)
{
	return s_volume;
}

void configSetVolume(float v)
{
	if (v < 0.0f)
		v = 0.0f;
	if (v > 1.0f)
		v = 1.0f;
	s_volume = v;
	audioSetMaster(v);

	configWrite();
}

bool configMetrics(void)
{
	return s_metrics;
}

void configSetMetrics(bool on)
{
	s_metrics = on;
	configWrite();
}

bool configParticles(void)
{
	return s_particles;
}

void configSetParticles(bool on)
{
	s_particles = on;
	configWrite();
}
