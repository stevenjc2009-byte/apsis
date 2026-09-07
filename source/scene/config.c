// APSIS — the settings store. See config.h.

#include "scene/config.h"

#include <math.h>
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

// P22. On by default: see config.h.
static bool s_trajectory = true;

// P24. 0..1, with NaN landing on the DEFAULT rather than on an end of the range.
//
// Written as `!(v >= 0.0f)` rather than `v < 0.0f` because every comparison against NaN is
// false, so the old spelling failed both tests and stored the NaN unclamped. config.txt is a
// plain text file on the SD card that a player can edit, `%f` accepts the literal "nan", and
// the value goes straight to audioSetMaster and from there into ndspChnSetMix — a NaN in the
// DSP mix, from one word in a text file.
//
// NaN falls back to VOLUME_DEFAULT instead of 0 because a silent game and a corrupt config
// look identical to the player, and 0 is a value they might have chosen on purpose.
#define VOLUME_DEFAULT 0.8f
static float clampVolume(float v)
{
	if (isnan(v))    return VOLUME_DEFAULT;
	if (!(v >= 0.0f)) return 0.0f;
	if (v > 1.0f)    return 1.0f;
	return v;
}

void configLoad(void)
{
	FILE *f = fopen(CONFIG_PATH, "rb");
	if (!f)
		return;

	char line[64];
	while (fgets(line, sizeof line, f)) {
		float v;
		if (sscanf(line, " volume %f", &v) == 1 || sscanf(line, "volume %f", &v) == 1)
			s_volume = clampVolume(v);

		int b;
		if (sscanf(line, " metrics %d", &b) == 1 || sscanf(line, "metrics %d", &b) == 1)
			s_metrics = (b != 0);
		if (sscanf(line, " particles %d", &b) == 1 || sscanf(line, "particles %d", &b) == 1)
			s_particles = (b != 0);
		if (sscanf(line, " trajectory %d", &b) == 1 || sscanf(line, "trajectory %d", &b) == 1)
			s_trajectory = (b != 0);
	}
	fclose(f);

	audioSetMaster(s_volume);
}

// Rewrites the WHOLE file from the live settings. Every setter funnels through
// here because fopen "wb" truncates: a setter that wrote only its own line
// would erase the other three on every change, and with one setting that bug
// was invisible. A malformed or half-written line simply falls back to the
// default on the next load, so there is no versioning to carry.
// P24 — ONE BUFFERED WRITE, AND THE RESULT IS CHECKED. This was four bare `fprintf`s and a
// bare `fclose`, none of them checked, and "wb" truncates at open: a card that failed partway
// through left a file holding, say, only the volume line, and configLoad silently reverts
// EVERY MISSING SETTING to its compile-time default. Toggling the trajectory overlay could
// therefore reset the player's volume, their particles and their overlay all at once, with
// nothing said. Building the text first makes it one all-or-nothing fwrite, and if it does
// not land the half-written file is removed — configLoad's missing-file path leaves the live
// settings exactly as they are, so the player keeps this run's choices either way.
//
// fclose is checked separately from fwrite because on a buffered stream it is where the bytes
// actually reach the card; both results are taken before either is acted on, so the file is
// always closed.
static void configWrite(void)
{
	char text[192];
	const int n = snprintf(text, sizeof text,
	                       "volume %.2f\nmetrics %d\nparticles %d\ntrajectory %d\n",
	                       (double)s_volume,
	                       s_metrics    ? 1 : 0,
	                       s_particles  ? 1 : 0,
	                       s_trajectory ? 1 : 0);
	if (n < 0 || (size_t)n >= sizeof text)
		return;   // cannot happen with four short lines; not a reason to write a truncated one

	// P24, wave 7 — WRITE ASIDE, THEN SWAP, for the reason spelled out in craftstore.c's
	// ioWrite (the reference implementation this follows exactly, house-wide): `fopen(path,
	// "wb")` on the live file truncates it to zero bytes before one byte of the replacement is
	// on the card. If the write or the close then failed, this used to `remove(CONFIG_PATH)`
	// on that empty remnant — so a full or pulled SD card cost the player all four settings,
	// including the three they did not touch this session, not just the one they meant to
	// change. The bytes now go to a temporary beside CONFIG_PATH, and the live file is only
	// ever touched once fclose has agreed the write landed.
	char tmp[32];   // CONFIG_PATH plus ".tmp" — longer than CONFIG_PATH itself; room made for it
	snprintf(tmp, sizeof tmp, "%s.tmp", CONFIG_PATH);

	FILE *f = fopen(tmp, "wb");
	if (!f)
		return;   // the settings still apply this run; they just will not survive one

	const size_t wr        = fwrite(text, 1, (size_t)n, f);
	const bool   closed_ok = (fclose(f) == 0);
	if (!closed_ok || wr != (size_t)n) {
		remove(tmp);   // no half file left behind to be mistaken for a settings file
		return;
	}

	// P24, wave 7 — MOVE FIRST, DESTROY ONLY IF THE MOVE SAYS THE DESTINATION IS IN THE WAY.
	// Same shape as craftstore.c's ioWrite and slots.c's legacy migration, for the same reason:
	// removing CONFIG_PATH before the rename opens a window in which the old settings are
	// already gone and the replacement is still under the temporary name, so any failure in
	// that window loses the lot. FAT's rename refuses to overwrite an existing file, which is
	// the whole reason a remove is needed at all; doing it second means it only ever runs when
	// there really is something to displace, and the retry then either succeeds or leaves the
	// previous settings file exactly where it was.
	if (rename(tmp, CONFIG_PATH) != 0) {
		remove(CONFIG_PATH);
		if (rename(tmp, CONFIG_PATH) != 0)
			remove(tmp);   // better no settings file than one stuck under the temp name
	}
}

float configVolume(void)
{
	return s_volume;
}

void configSetVolume(float v)
{
	v = clampVolume(v);   // P24: shares configLoad's clamp, NaN included. See clampVolume.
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

bool configTrajectory(void)
{
	return s_trajectory;
}

void configSetTrajectory(bool on)
{
	s_trajectory = on;
	configWrite();
}
