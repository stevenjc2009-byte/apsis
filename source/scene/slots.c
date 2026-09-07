// APSIS — the four world slots. See slots.h.

#include "scene/slots.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <3ds.h>

// The active slot, 0-based. Default 0 so a boot straight past the title (scene.txt,
// chords) reads the same directory every run.
//
// P24, wave 6 — VOLATILE, because this is written on the main thread and read on the save
// worker. An aligned word store on ARM11 cannot tear, so the value itself was never at
// risk; what was at risk is the compiler hoisting the read out of the worker's loop and
// pinning it to whichever slot happened to be active when the worker started, so a save
// begun before a slot change would finish writing into the OLD slot's directory. This is
// the same one-word discipline net/updater.c uses for its own cross-thread state, and it
// costs a reload per call on a path that runs a handful of times per save.
static volatile int s_active;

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

// True if `name` exists inside the slot's directory. Opens and closes without reading.
static bool slotFileExists(int slot, const char *name)
{
	char dir[48];
	slotDir(slot, dir, sizeof dir);
	char path[64];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

// A slot is IN USE the moment the player names it, not the moment a craft is first
// saved into it. Testing craft.txt alone (which is what this did until 2026-08-24) meant
// a world created from the title and then left without a save came back as an empty slot
// on the next boot, with its name.txt sitting there unread — the player's name silently
// discarded and the slot offered again as blank.
//
// The order is cheapest-first only by accident; all three are one fopen. name.txt leads
// because it is the file slotsCreate writes, so it is the one a just-created slot has.
bool slotsExists(int slot)
{
	return slotFileExists(slot, "name.txt")
	    || slotFileExists(slot, "craft.txt")
	    || slotFileExists(slot, "world.sav");
}

void slotsName(int slot, char *out, size_t len)
{
	// P24. `len == 0` used to walk straight into `fread(out, 1, len - 1, f)`, and `len` is a
	// size_t — so the subtraction wraps to SIZE_MAX and a bounded read becomes an unbounded
	// one into a buffer with no room in it at all. No caller passes 0 today; this costs one
	// compare on a path that already does an fopen, and it means the next caller cannot make
	// that mistake silently.
	if (!out || len == 0)
		return;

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

	// P24 — THE WRITE IS CHECKED, and the file is removed if it did not land. This returned
	// true unconditionally: a card that filled up between the fopen and the fwrite left a
	// zero-length or half-written name.txt and told the caller the world had been created.
	// The consequence is not only a lost name — slotsExists() answers on name.txt, so the
	// truncated file also keeps claiming the slot is in use.
	//
	// fclose is checked too, and separately: on a buffered stream it is where the write
	// actually reaches the card, so an fwrite that "succeeded" says very little on its own.
	// Both results are taken before either is acted on, so the file is always closed.
	const size_t n  = strlen(name);
	const size_t wr = fwrite(name, 1, n, f);
	const bool   closed_ok = (fclose(f) == 0);
	if (wr != n || !closed_ok) {
		remove(path);   // better an absent slot than one that lies about its name
		return false;
	}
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
	// P24, wave 7 — GUARD PER FILE, NOT PER FUNCTION. This used to test only slotsHasCraft(0)
	// once at the top and return for the WHOLE function if that was already true. That meant a
	// boot where craft.txt's rename landed but world.sav's rename failed — a card pulled
	// mid-migration, a read-only volume, the exact fault class the retry below exists for — set
	// slotsHasCraft(0) permanently true, and every boot after that returned before world.sav's
	// loop iteration ever ran again. The bytes stay at sdmc:/apsis/world.sav forever; nothing
	// else in the game reads that path once slots exist. Checking each legacy file's OWN
	// destination, instead of gating the whole function on one of them, lets a partial
	// migration finish on a later boot instead of being abandoned by the other file's success.
	//
	// craft.txt's half of this is still effectively slotsHasCraft(0) — slotFileExists(0,
	// "craft.txt") is that function's own body — and deliberately not slotsExists(0), for the
	// same reason the old top-of-function guard gave: since 2026-08-24 slotsExists(0) also
	// counts a slot that has only been named, and a named-but-empty slot 0 must still receive
	// the legacy craft. Guarding craft.txt on slotsExists here would skip that migration
	// forever the moment the player names slot 0. world.sav has no such "named but not yet
	// saved" state to protect, so its destination check is the plain per-file existence test.
	static const char *const legacy[] = { "sdmc:/apsis/craft.txt", "sdmc:/apsis/world.sav" };
	static const char *const bases[]  = { "craft.txt", "world.sav" };

	for (int i = 0; i < 2; i++) {
		if (slotFileExists(0, bases[i]))
			continue;   // this file's half of the migration already landed

		FILE *f = fopen(legacy[i], "rb");
		if (!f)
			continue;
		fclose(f);

		char dir[48];
		slotDir(0, dir, sizeof dir);
		slotsEnsureDir(0);

		char dest[64];
		snprintf(dest, sizeof dest, "%s/%s", dir, bases[i]);

		// P24 — TRY THE MOVE FIRST, and only clear the destination if the move says it is in
		// the way. This used to `remove(dest)` unconditionally and then ignore what rename
		// returned, so a rename that failed for any other reason — a card pulled mid-migration,
		// a read-only volume — had already destroyed whatever was at the destination and left
		// the legacy file behind under a name nothing looks at any more. Both halves of the
		// player's save, gone, from a housekeeping path that runs once and reports nothing.
		//
		// Same filesystem, so this is a move rather than a copy. FAT's rename refuses to
		// overwrite an existing file, which is the whole reason the remove was there; doing it
		// second means it only ever runs when there really is something to displace, and the
		// retry then either succeeds or leaves the legacy file exactly where it was.
		if (rename(legacy[i], dest) != 0) {
			remove(dest);
			if (rename(legacy[i], dest) != 0) {
				// P24, wave 7 — still failed. The legacy file is untouched (never removed on
				// failure), and the guard above tests "does the destination exist" rather than
				// a one-shot flag, so boot N+1 sees the same missing destination and tries this
				// file again. There is nothing further to do on THIS boot — the retry lives in
				// the next boot's guard check, not in a loop here.
			}
		}
	}
}
