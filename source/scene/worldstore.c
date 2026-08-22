#include "scene/worldstore.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <3ds.h>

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
	char path[64];
	slotPath(path, sizeof path);
	FILE *f = fopen(path, "wb");
	if (!f) {
		slotsEnsureDir(slotsActive());   // full parent chain, not just sdmc:/apsis
		f = fopen(path, "wb");
		if (!f)
			return false;
	}

	const size_t got = fwrite(s_buf, 1, (size_t)len, f);

	// fclose can fail on a card that filled up while buffered data was still in flight, and a
	// world file that is 90% written is one that loads. Checked, not assumed.
	const bool closed = (fclose(f) == 0);

	return closed && got == (size_t)len;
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

// ---------------------------------------------------------------------------
// 8.6 — saving on a worker thread
// ---------------------------------------------------------------------------
//
// One thread, created per save and reaped by the poll — craftstore.c's reasoning for not parking
// a persistent worker on an event applies unchanged: "a thread exists" and "a save is in flight"
// staying the same fact is worth more than the ~0.1 ms threadCreate a persistent worker would
// save.
//
// PRIORITY is derived from the calling thread, one step LOWER, for craftstore.c's reason: the
// worker must never preempt the frame, only use the idle time the main thread already spends
// blocked in gspWaitForVBlank.
//
// CORE is -2, the default appcore, for craftstore.c's reason: nothing here is worth an
// APT_SetAppCpuTimeLimit dependency.
//
// SYNCHRONISATION is the same flag-then-blocking-join as craftstore.c, and for the same reason —
// see scene/craftstore.c's 7.4c comment for the device measurement showing why a zero-timeout
// "is it done yet" join reaps the wrong operation and reads results a save hasn't written yet.
// `s_done` is volatile and the worker raises it behind a `__dsb()` so the results are visible
// before the flag is.

#define IO_THREAD_STACK 8192   // stdio's FILE machinery, with room; freed with the thread

static Thread        s_thread;
static int           s_writeLen;   // main -> worker, set before threadCreate
static bool          s_result;     // worker -> main, read only once s_done is up
static volatile bool s_done;       // worker -> main, the one flag poll is allowed to test

static void ioEntry(void *arg)
{
	(void)arg;
	s_result = ioWrite(s_writeLen);
	// LAST. The barrier is what makes the flag mean anything: without it the store to s_done may
	// land before the store to s_result, and poll could read the flag it was waiting for next to
	// a result it was not.
	__dsb();
	s_done = true;
}

bool worldStoreBeginSave(const WorldSave *w, const Craft *c)
{
	if (s_thread)
		return false;

	// Serialised HERE and not on the worker: the flight loop keeps mutating the world and the
	// craft the instant this returns, and a worker reading either mid-mutation would save a
	// world that never existed on any single frame — same reasoning as craftStoreBeginSave.
	const int n = worldSaveWrite(w, c, s_buf, sizeof s_buf);
	if (n <= 0)
		return false;

	s_writeLen = n;

	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	prio += 1;
	if (prio > 0x3F)
		prio = 0x3F;

	s_result = false;
	s_done   = false;
	__dsb();      // s_done must be down before the thread that raises it can exist
	s_thread = threadCreate(ioEntry, NULL, IO_THREAD_STACK, prio, -2, false);
	return s_thread != NULL;
}

WorldStoreResult worldStorePoll(void)
{
	if (!s_thread)
		return WORLDSTORE_IDLE;

	// The flag, not the join, is the test — see the block above for the measurement that says
	// why. Once it is up the join has nothing left to wait for, so blocking on it costs a
	// context switch and not a frame.
	if (!s_done)
		return WORLDSTORE_IDLE;

	threadJoin(s_thread, U64_MAX);
	threadFree(s_thread);
	s_thread = NULL;

	return s_result ? WORLDSTORE_OK : WORLDSTORE_FAILED;
}

bool worldStoreBusy(void)
{
	return s_thread != NULL;
}

void worldStoreWait(void)
{
	if (!s_thread)
		return;
	threadJoin(s_thread, U64_MAX);
	threadFree(s_thread);
	s_thread = NULL;
}
