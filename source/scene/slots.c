// APSIS — the four world slots. See slots.h.

#include "scene/slots.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <3ds.h>

// The active slot, 0-based. Default 0 so a boot straight past the title (scene.txt,
// chords) reads the same directory every run.
static int s_active;

void slotsSetActive(int slot)
{
	if (slot >= 0 && slot < SLOT_COUNT)
		s_active = slot;
}

int slotsActive(void)
{
	return s_active;
}

static void slotDir(int slot, char *out, size_t len)
{
	snprintf(out, len, "sdmc:/apsis/worlds/w%d", slot + 1);
}

// Make sure the slot's directory exists, parents included: 3DS mkdir has no recursive
// form, and a single-level mkdir(".../worlds/wN") silently fails on any card where the
// worlds/ parent was never made — which is exactly what left every save failing with
// the amber toast on cards that predate the slot layout (and on fresh emulator SDs).
// Only called on slow paths (slot creation, migration, write retries): three no-op
// mkdir calls cost nothing next to the fopen that proved they were needed.
void slotsEnsureDir(int slot)
{
	mkdir("sdmc:/apsis", 0777);
	mkdir("sdmc:/apsis/worlds", 0777);
	char dir[48];
	slotDir(slot, dir, sizeof dir);
	mkdir(dir, 0777);
}

bool slotsExists(int slot)
{
	char path[64];
	char dir[48];
	slotDir(slot, dir, sizeof dir);
	snprintf(path, sizeof path, "%s/craft.txt", dir);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

void slotsName(int slot, char *out, size_t len)
{
	out[0] = '\0';
	char path[64];
	char dir[48];
	slotDir(slot, dir, sizeof dir);
	snprintf(path, sizeof path, "%s/name.txt", dir);

	FILE *f = fopen(path, "rb");
	if (!f)
		return;
	const size_t got = fread(out, 1, len - 1, f);
	fclose(f);
	out[got] = '\0';
	// One line; strip trailing newlines if a hand edit left any.
	size_t n = got;
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r'))
		out[--n] = '\0';
}

bool slotsCreate(int slot, const char *name)
{
	slotsEnsureDir(slot);

	char dir[48];
	slotDir(slot, dir, sizeof dir);
	char path[64];
	snprintf(path, sizeof path, "%s/name.txt", dir);
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	const size_t n = strlen(name);
	fwrite(name, 1, n, f);
	fclose(f);
	return true;
}

bool slotsDelete(int slot)
{
	char dir[48];
	slotDir(slot, dir, sizeof dir);
	char path[64];
	static const char *const files[] = { "/craft.txt", "/world.sav", "/name.txt" };
	for (int i = 0; i < 3; i++) {
		snprintf(path, sizeof path, "%s%s", dir, files[i]);
		remove(path);
	}
	// The player's intent is "gone"; an absent file is fine, and the directory itself
	// is left — an empty directory costs nothing and rmdir on 3DS is fussier than it
	// is worth.
	return true;
}

void slotsMigrateLegacy(void)
{
	// Slot 0 already in use: nothing to carry over.
	if (slotsExists(0))
		return;

	static const char *const legacy[] = { "sdmc:/apsis/craft.txt", "sdmc:/apsis/world.sav" };
	for (int i = 0; i < 2; i++) {
		FILE *f = fopen(legacy[i], "rb");
		if (!f)
			continue;
		fclose(f);

		char dir[48];
		slotDir(0, dir, sizeof dir);
		slotsEnsureDir(0);

		char dest[64];
		const char *base = (i == 0) ? "/craft.txt" : "/world.sav";
		snprintf(dest, sizeof dest, "%s%s", dir, base);
		remove(dest);
		rename(legacy[i], dest);   // same filesystem, so this is a move
	}
}
