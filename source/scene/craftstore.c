#include "scene/craftstore.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <3ds.h>

#include "scene/slots.h"
#include "sim/craftfile.h"

#ifdef APSIS_SAVE_PROBE
#include "debug/metrics.h"
#endif

// See the header: 12 KB does not go on a 32 KB stack. Save and load never overlap, so one
// buffer serves both.
static char s_buf[CRAFTFILE_MAX_BYTES];

// 7.4c. WHERE THE SAVE FRAME'S 75 ms GOES.
//
// The first device measurement of a blocking save put work_ms at 75.350 on a frame that
// otherwise costs 0.494, five presses in a row, to the same millisecond every time (frames
// 1124, 1575, 2026, 2477, 2929 of scratchpad/shots74h). This probe is what said WHICH of the
// four filesystem calls to attack; the answer, and what was done about it, is in the header.
//
// It stays because 7.5 and 7.6 will move this code again and the next person to widen the
// format or add a second slot will want the same four numbers without rebuilding the reasoning.
// Built out unless -DAPSIS_SAVE_PROBE, same as the 6.3/6.4/6.5 probes, and for the same reason:
// it opens a file to write its rows and this is code that measures opening files.
#ifdef APSIS_SAVE_PROBE
static FILE *s_probeLog;
static int   s_probeRow;

static void probeOpen(void)
{
	if (s_probeLog)
		return;
	mkdir("sdmc:/apsis", 0777);
	s_probeLog = fopen("sdmc:/apsis/saveprobe.csv", "w");
	if (s_probeLog)
		fprintf(s_probeLog,
		        "row,op,cpu_ms,mkdir_ms,open_ms,io_ms,close_ms,total_ms,bytes\n");
}

// A free-text row on the same log, for the hand-off itself rather than the I/O. Costs a real
// SD write, so it is only ever called on an event, never per frame.
//
// Neither this nor probeRow opens the log — probeOpen is the MAIN thread's job, done before the
// worker exists. The first version let whichever thread got there first open it, and both did:
// two fopen("w") calls truncated each other and the file lost its first row, which is a fine way
// to spend twenty minutes chasing a bug in the thing you are using to chase a bug.
static void probeNote(const char *what, int a, int b, int c)
{
	if (s_probeLog) {
		fprintf(s_probeLog, "%d,%s,%d,%d,%d,0,0,0,0\n", s_probeRow++, what, a, b, c);
		fflush(s_probeLog);
	}
}

static void probeRow(const char *op, u64 tCpu, u64 tMkdir, u64 tOpen, u64 tIo, u64 tClose,
                     int bytes)
{
	if (!s_probeLog)
		return;
	const double k = CPU_TICKS_PER_MSEC;
	fprintf(s_probeLog, "%d,%s,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n", s_probeRow++, op,
	        (double)tCpu / k, (double)tMkdir / k, (double)tOpen / k, (double)tIo / k,
	        (double)tClose / k,
	        (double)(tCpu + tMkdir + tOpen + tIo + tClose) / k, bytes);
	fflush(s_probeLog);
}
#define PROBE_TICK(v) const u64 v = svcGetSystemTick()
#define PROBE_OPEN()  probeOpen()
#else
#define PROBE_TICK(v) ((void)0)
#define PROBE_OPEN()  ((void)0)
#endif

// ---------------------------------------------------------------------------
// The filesystem, once, in one place
// ---------------------------------------------------------------------------
//
// Both the blocking entry points and the worker thread go through these two, so there is one
// copy of the open-retry rule and one copy of the truncation check no matter which way in.

// The active world slot's craft file. 13.x: four named worlds at worlds/w1..w4; the
// title picks the slot before the editor or the flight scene runs.
static void slotPath(char *out, size_t len)
{
	snprintf(out, len, "sdmc:/apsis/worlds/w%d/craft.txt", slotsActive() + 1);
}

// `len` bytes of s_buf to the slot. The mkdir is the RETRY and not the first move: the probe
// measured it at 24.449 ms and it always failed, because sdmc:/apsis has existed since the
// first frame of the run wrote frames.csv into it. A card that has genuinely never run this
// build still gets the directory — it just costs the fopen that proves it was needed.
static bool ioWrite(int len)
{
	PROBE_TICK(t0);
	PROBE_TICK(t1);   // no mkdir on the fast path; the two ticks make the column read 0.000

	// P24 — WRITE ASIDE, THEN SWAP, for the reason spelled out in scene/worldstore.c's copy
	// of this function: "wb" on the live slot truncates the player's saved craft before the
	// first byte of the new one is written, so a card that fills up or is pulled mid-write
	// destroys the old craft as well as failing to store the new one. The bytes go to a
	// temporary and the live file is only touched once fclose has agreed.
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

	PROBE_TICK(t2);

	const size_t got = fwrite(s_buf, 1, (size_t)len, f);

	PROBE_TICK(t3);

	// fclose can fail on a card that filled up while buffered data was still in flight, and a
	// craft file that is 90% written is one that loads. Checked, not assumed.
	const bool closed = (fclose(f) == 0);

#ifdef APSIS_SAVE_PROBE
	{
		const u64 t4 = svcGetSystemTick();
		probeRow("write", 0, t1 - t0, t2 - t1, t3 - t2, t4 - t3, len);
	}
#endif

	if (!closed || got != (size_t)len) {
		remove(tmp);       // no half file left behind to be mistaken for a save
		return false;      // and the previous craft is still exactly where it was
	}

	// P24, wave 6 — MOVE FIRST, DESTROY ONLY IF THE MOVE SAYS THE DESTINATION IS IN THE WAY.
	// Exactly the change made in worldstore.c's ioWrite and in scene/slots.c's legacy
	// migration, for exactly the same reason: `remove(path)` before the rename opened a
	// window in which the player's saved craft was already deleted and its replacement was
	// still under a temporary name, so any failure in that window lost both. See the longer
	// note in worldstore.c. remove() stays unchecked — a missing slot is the normal
	// first-save case, and the thing that decides the outcome is the second rename.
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
	PROBE_TICK(t0);

	char path[64];
	slotPath(path, sizeof path);
	FILE *f = fopen(path, "rb");

	PROBE_TICK(t1);

	if (!f)
		return false;

	const size_t got = fread(s_buf, 1, sizeof s_buf, f);

	PROBE_TICK(t2);

	// A file at least as long as the buffer is one that was TRUNCATED into it, and the last
	// part line would be cut mid-number. The parser would reject most such files and silently
	// accept the ones cut on a line boundary, which is the worse half — so length is checked
	// here rather than left to it.
	const bool complete = (got < sizeof s_buf) && (feof(f) != 0);
	fclose(f);

#ifdef APSIS_SAVE_PROBE
	{
		const u64 t3 = svcGetSystemTick();
		probeRow("read", 0, 0, t1 - t0, t2 - t1, t3 - t2, (int)got);
	}
#endif

	*out_len = got;
	return complete;
}

// ---------------------------------------------------------------------------
// Blocking — worldInit's path, before there is a frame to spoil
// ---------------------------------------------------------------------------

bool craftStoreSave(const Craft *c)
{
	PROBE_OPEN();
	const int n = craftFileWrite(c, s_buf, sizeof s_buf);
	if (n <= 0)
		return false;
	return ioWrite(n);
}

bool craftStoreLoad(Craft *c, const PartTable *table)
{
	PROBE_OPEN();
	size_t got = 0;
	if (!ioRead(&got)) {
		craftInit(c, table);
		return false;
	}
	CraftFileError err;
	return craftFileParse(c, table, s_buf, got, &err);
}

bool craftStoreExists(void)
{
	char path[64];
	slotPath(path, sizeof path);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

// ---------------------------------------------------------------------------
// 7.4c — the same two operations on a worker thread
// ---------------------------------------------------------------------------
//
// One thread, created per operation and reaped by the poll. A persistent worker parked on an
// event would save the ~0.1 ms of threadCreate, which is not worth the second lifetime to get
// wrong: as written, "a thread exists" and "an operation is in flight" are the same fact, so
// there is no state pair that can disagree.
//
// PRIORITY is main+1, i.e. one step LOWER. The worker must never preempt the frame — it only
// wants the 16.2 ms the main thread already spends blocked in gspWaitForVBlank, and taking any
// of the other 0.5 would be trading the hitch for a slower frame.
//
// CORE is -2, the default, which is the appcore the caller is already on. Old 3DS syscore gives
// an application 15% of core 1 and needs APT_SetAppCpuTimeLimit to give even that; there is
// nothing here worth that dependency for work that fits in idle time.
//
// SYNCHRONISATION is a flag the worker raises as its last act, and a BLOCKING threadJoin once
// that flag is up. The obvious version — threadJoin with a zero timeout as a "is it done yet?"
// test — was written first and is wrong. Measured, on the load path, with -DAPSIS_SAVE_PROBE:
//
//     1,read,        24.567 open, 3.421 read, 13.262 close, 273 bytes   <- worker, succeeded
//     2,worker_done, load=1 result=1 len=273                            <- worker, succeeded
//     3,poll_reap,   load=0 result=0 len=0                              <- main, reaped a
//                                                                          DIFFERENT operation
//
// The zero-timeout join returned success on a thread that had not started work, so poll reaped
// it immediately and read the values ioStart had just cleared. Every save and every load
// reported failure, and because a failed load empties the craft, the next save wrote a 14-byte
// empty rocket over the player's 273-byte one — the worst possible way for this to be wrong.
//
// So: `s_done` is volatile, the worker raises it behind a __dsb() so the results are visible
// before the flag is, and the join that follows is a real one that cannot return early because
// there is nothing left to wait for. This costs one bool and is correct whether or not any
// particular svcWaitSynchronization honours a zero timeout.

#define IO_THREAD_STACK 8192   // stdio's FILE machinery, with room; freed with the thread

static Thread        s_thread;
static bool          s_pendingLoad;   // main-thread-only: which operation is running
static int           s_writeLen;      // main -> worker, set before threadCreate
static bool          s_result;        // worker -> main, read only once s_done is up
static size_t        s_readLen;       // worker -> main, read only once s_done is up
static volatile bool s_done;          // worker -> main, the one flag poll is allowed to test

static void ioEntry(void *arg)
{
	(void)arg;
	if (s_pendingLoad)
		s_result = ioRead(&s_readLen);
	else
		s_result = ioWrite(s_writeLen);
#ifdef APSIS_SAVE_PROBE
	probeNote("worker_done", s_pendingLoad ? 1 : 0, s_result ? 1 : 0, (int)s_readLen);
#endif
	// LAST. The barrier is what makes the flag mean anything: without it the store to s_done
	// may land before the stores to s_result and s_readLen, and poll would read the flag it
	// was waiting for next to the values it was not.
	__dsb();
	s_done = true;
}

// True if the thread was created. Everything above it is already set up.
static bool ioStart(bool load)
{
	PROBE_OPEN();   // on THIS thread, before the worker that would race it into existence

	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	prio += 1;
	if (prio > 0x3F)
		prio = 0x3F;

	s_pendingLoad = load;
	s_result      = false;
	s_readLen     = 0;
	s_done        = false;
	__dsb();      // s_done must be down before the thread that raises it can exist
	s_thread      = threadCreate(ioEntry, NULL, IO_THREAD_STACK, prio, -2, false);
	return s_thread != NULL;
}

bool craftStoreBeginSave(const Craft *c)
{
	if (s_thread)
		return false;

	// Serialised HERE and not on the worker: the player carries on editing s_craft the moment
	// this returns, and craftFileWrite reading a craft that is being dragged would write a
	// rocket that never existed. 0.253 ms measured, which is the whole reason this split works.
	const int n = craftFileWrite(c, s_buf, sizeof s_buf);
	if (n <= 0)
		return false;

	s_writeLen = n;
	return ioStart(false);
}

bool craftStoreBeginLoad(void)
{
	if (s_thread)
		return false;
	return ioStart(true);
}

CraftStoreResult craftStorePoll(Craft *c, const PartTable *table)
{
	if (!s_thread)
		return CRAFTSTORE_IDLE;

	// The flag, not the join, is the test — see the block above for the measurement that says
	// why. Once it is up the join has nothing left to wait for, so blocking on it costs a
	// context switch and not a frame.
	if (!s_done)
		return CRAFTSTORE_IDLE;

	threadJoin(s_thread, U64_MAX);
	threadFree(s_thread);
	s_thread = NULL;

	const bool wasLoad = s_pendingLoad;
	bool       ok      = s_result;

#ifdef APSIS_SAVE_PROBE
	probeNote("poll_reap", wasLoad ? 1 : 0, ok ? 1 : 0, (int)s_readLen);
#endif

	// The parse is on THIS thread, not the worker's, because it writes the craft the editor is
	// drawing. 0.073 ms measured — it was never the part worth moving.
	if (wasLoad && c && table) {
		if (!ok) {
			craftInit(c, table);
		} else {
			CraftFileError err;
			ok = craftFileParse(c, table, s_buf, s_readLen, &err);
#ifdef APSIS_SAVE_PROBE
			probeNote("poll_parse", ok ? 1 : 0, c->count, (int)s_readLen);
#endif
		}
	}

	return ok ? CRAFTSTORE_OK : CRAFTSTORE_FAILED;
}

bool craftStoreBusy(void)
{
	return s_thread != NULL;
}

void craftStoreWait(void)
{
	if (!s_thread)
		return;
	threadJoin(s_thread, U64_MAX);
	threadFree(s_thread);
	s_thread = NULL;
}
