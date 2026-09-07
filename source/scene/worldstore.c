#include "scene/worldstore.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "scene/slots.h"

// See the header: ~46 KB does not go on a 32 KB stack. Save and load never overlap (the async
// half is save-only, and worldStoreLoad is blocking-only — see the header), so one buffer serves
// every path through this file.
static char s_buf[WORLDSAVE_MAX_BYTES];

// ---------------------------------------------------------------------------
// The filesystem, once, in one place
// ---------------------------------------------------------------------------
//
// Both the blocking entry points and the worker thread go through these two, so there is one
// copy of the open-retry rule and one copy of the truncation check no matter which way in.

// `len` bytes of s_buf to the slot. The mkdir is the RETRY and not the first move — craftstore.c
// measured an unconditional mkdir at 24.449 ms of pure waste on a card where sdmc:/apsis already
// exists, which is every save after the first, because the directory has existed since the run's
// first frame wrote frames.csv into it. Only attempted once fopen has already failed, which is
// the one case it was ever for.
// The active world slot's flight state. 13.x: four named worlds at worlds/w1..w4; the
// title picks the slot before the flight scene runs.
static void slotPath(char *out, size_t len)
{
	snprintf(out, len, "sdmc:/apsis/worlds/w%d/world.sav", slotsActive() + 1);
}

static bool ioWrite(int len)
{
	// P24 — WRITE ASIDE, THEN SWAP. The old shape opened the live slot with "wb", which
	// truncates it to zero bytes BEFORE a single byte of the new save has been written. Every
	// check after that was honest and every one of them was too late: a card that fills up or
	// is pulled halfway through the fwrite left the player with a half file where their
	// world used to be, worldStoreLoad's own truncation test rejected it on the next boot,
	// and world.c fell back to a fresh world. A long flight, its mission log and its tallies,
	// gone — with the failure correctly reported and nothing left to report it about.
	//
	// So the bytes go to a temporary beside the slot and the live file is only touched once
	// they are all down and fclose has agreed. The window in which neither file is the good
	// one shrinks from the length of a 46 KB write to the gap between two directory
	// operations. The pattern is not new here: scene/slots.c:156 already moves the legacy
	// saves across with rename for the same "same filesystem, so this is a move" reason.
	char path[64], tmp[72];
	slotPath(path, sizeof path);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);

	FILE *f = fopen(tmp, "wb");
	if (!f) {
		slotsEnsureDir(slotsActive());   // full parent chain, not just sdmc:/apsis
		f = fopen(tmp, "wb");
		if (!f)
			return false;
	}

	const size_t got = fwrite(s_buf, 1, (size_t)len, f);

	// fclose can fail on a card that filled up while buffered data was still in flight, and a
	// world file that is 90% written is one that loads. Checked, not assumed.
	const bool closed = (fclose(f) == 0);

	if (!closed || got != (size_t)len) {
		remove(tmp);       // leave no half file behind to be mistaken for a save later
		return false;      // and the previous save is still exactly where it was
	}

	// P24, wave 6 — THE MOVE IS TRIED FIRST, AND THE OLD FILE IS ONLY DESTROYED IF THE MOVE
	// SAYS IT IS IN THE WAY. This used to `remove(path)` unconditionally and then rename, so
	// there was a window in which the player's previous world was already gone and the new
	// one was still under its temporary name: any rename failure in that window — a card
	// pulled, a full directory, a read-only volume — lost BOTH halves of the save, and the
	// comment two lines above promising "the previous save is still exactly where it was"
	// stopped being true the moment control reached here.
	//
	// FAT's rename refuses to overwrite an existing file, which is the entire reason the
	// remove was there in the first place; doing it second means it only ever runs when
	// there really is something to displace. The retry then either succeeds or leaves the
	// completed temporary file on the card, which is a far better failure than an empty
	// slot. remove() stays unchecked for its original reason: a missing slot is the normal
	// first-save case, and what matters is what the SECOND rename returns.
	if (rename(tmp, path) != 0) {
		remove(path);
		if (rename(tmp, path) != 0) {
			remove(tmp);
			return false;
		}
	}
	return true;
}

// The slot into s_buf. `*out_len` is only meaningful on true.
static bool ioRead(size_t *out_len)
{
	char path[64];
	slotPath(path, sizeof path);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;

	const size_t got = fread(s_buf, 1, sizeof s_buf, f);

	// A file at least as long as the buffer is one that was TRUNCATED into it, and the last part
	// or body line would be cut mid-number. worldSaveParse would reject most such files and
	// silently accept the ones cut on a line boundary, which is the worse half — so length is
	// checked here rather than left to it.
	const bool complete = (got < sizeof s_buf) && (feof(f) != 0);
	fclose(f);

	*out_len = got;
	return complete;
}

// ---------------------------------------------------------------------------
// Blocking — worldInit's path, before there is a frame to spoil
// ---------------------------------------------------------------------------

bool worldStoreSave(const WorldSave *w, const Craft *c)
{
	const int n = worldSaveWrite(w, c, s_buf, sizeof s_buf);
	if (n <= 0)
		return false;
	return ioWrite(n);
}

bool worldStoreLoad(WorldSave *w, Craft *c, const PartTable *table)
{
	size_t got = 0;
	if (!ioRead(&got)) {
		// worldSaveParse never runs on this path, so its zero/empty guarantee (see the header)
		// has to be reproduced by hand here rather than relied on.
		worldSaveClear(w);
		craftInit(c, table);
		return false;
	}
	WorldSaveError err;
	return worldSaveParse(w, c, table, s_buf, got, &err);
}

bool worldStoreExists(void)
{
	char path[64];
	slotPath(path, sizeof path);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

void worldStoreDelete(void)
{
	// Not checked: the caller wants "no world on the card" either way, whether this removed a
	// real file or found none to remove.
	char path[64];
	slotPath(path, sizeof path);
	remove(path);
}

bool worldStorePreserveUnusable(void)
{
	// See the header for the bug. The shape here is ioWrite's and slots.c's, third instance of
	// it in this tree: TRY THE MOVE FIRST, and only clear the destination if the move says it is
	// in the way. FAT's rename refuses to overwrite, so an existing world.sav.bad from an
	// earlier failure is the one thing that can legitimately block this — clearing it second
	// means the remove only ever runs when there really is something to displace, and a rename
	// that fails for any other reason (card pulled, read-only volume) leaves BOTH files alone
	// instead of destroying the destination on the way to not writing it.
	char path[64], bad[72];
	slotPath(path, sizeof path);
	snprintf(bad, sizeof bad, "%s.bad", path);

	if (rename(path, bad) == 0)
		return true;

	remove(bad);
	return rename(path, bad) == 0;
}
