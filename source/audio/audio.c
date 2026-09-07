#include "audio/audio.h"

#include <string.h>

#include <3ds.h>

// The six embedded PCM blobs, one #include per bin2s-generated header -- exactly the
// pattern source/gfx/atlas.c uses for parts_atlas_bin.h. Each file
// "data/snd_<x>.bin" becomes the symbols `snd_<x>_bin`, `snd_<x>_bin_end` and
// `snd_<x>_bin_size` (bin2s replaces the dots in the filename with underscores and
// appends the byte count) -- see tools/gen_audio.py's "WHY .bin AND NOT .pcm" note for
// why the extension is .bin rather than the more obvious .pcm.
#include "snd_engine_bin.h"
#include "snd_fail_bin.h"
#include "snd_ignition_bin.h"
#include "snd_stage_bin.h"
#include "snd_ui_ok_bin.h"
#include "snd_ui_tick_bin.h"

// ---------------------------------------------------------------------------
// Channel budget. The 3DS has 24 ndsp channels (0..23); this module takes 5:
//
//   CHN_ENGINE (1 channel)      the one always-present looping voice.
//   CHN_ONESHOT_FIRST.. (4)     a round-robin pool for every other sound.
//
// Four one-shot channels rather than one is what "a staging clack cannot cut off a
// failure crunch" (the task's own requirement) actually costs: with a single shared
// one-shot channel, queuing a new sound always cuts whatever was already playing on
// it. Round-robin over four means a sound is only at risk of being cut by the FOURTH
// one-shot fired after it, and BRANDING.md's whole sound set is five categories total
// (engine excluded, since that owns its own channel) -- so in the worst realistic
// case (stage + ignition + both UI sounds firing in the same instant) every one of
// them still gets its own channel. Nineteen of the 24 channels are left completely
// unused by this module.
// ---------------------------------------------------------------------------
#define CHN_ENGINE          0
#define CHN_ONESHOT_FIRST   1
#define CHN_ONESHOT_COUNT   4

// ---------------------------------------------------------------------------
// Engine gain/pitch law -- BRANDING.md: "a low looping rumble, pitch and volume driven
// by throttle and ambient pressure... cuts to near-silence outside atmosphere." Every
// tunable number lives here, in one place, so the curve can be re-tuned in one edit
// without hunting through audioEngine().
//
// PITCH comes from ndspChnSetRate: this is the standard "change the playback rate"
// trick for pitch-bending a fixed sample -- it also changes the loop's perceived
// tempo, which is fine for a texture loop like this one and is exactly how a real
// engine's rumble both rises in pitch AND quickens as RPM climbs.
// ---------------------------------------------------------------------------
#define ENGINE_RATE_MIN     0.85f   // playback rate multiplier at throttle 0
#define ENGINE_RATE_MAX     1.35f   // playback rate multiplier at throttle 1
#define ENGINE_GAIN_IDLE    0.15f   // gain floor while "on" at throttle 0 (not silent --
                                     // an idling engine is still audible)
#define ENGINE_GAIN_MAX     1.00f   // gain at throttle 1, full ambient pressure
#define ENGINE_VACUUM_FLOOR 0.05f   // gain never drops fully to 0 in vacuum -- BRANDING
                                     // says "near-silence", and a hard cut to exactly 0
                                     // reads as a bug (did the sound break?) rather than
                                     // as the intended "free realism" of reaching space

static bool s_no_audio = true;   // true until audioInit() proves otherwise
static bool s_ready    = false;  // ndsp is up and every buffer is queued
static bool s_engine_on = false;

// One linearAlloc'd copy of each sound, made once at init and kept for the process's
// lifetime -- see the loop in audioInit() for why a copy is made instead of pointing
// ndsp straight at the compiled-in .rodata blob.
static s16 *s_pcm[AUDIO_SND_COUNT];

static ndspWaveBuf s_engine_buf;
static ndspWaveBuf s_oneshot_buf[CHN_ONESHOT_COUNT];
static int         s_oneshot_next;   // round-robin cursor into CHN_ONESHOT_FIRST..

// Master volume, 0..1, multiplied into every channel mix (scene/config.c drives it).
static float s_master = 1.0f;

void audioSetMaster(float m)
{
	// P24 — `!(m >= 0.0f)` rather than `m < 0.0f`, so a NaN lands on 0 instead of sailing
	// through both tests and into s_master, where audioEngine multiplies it into the mix and
	// hands it to ndspChnSetMix. scene/config.c now refuses a NaN at its own boundary, which
	// is the only caller today; this is the guard on the value that actually reaches the DSP,
	// and the two are worth having separately — the clamp belongs where the hardware is.
	if (!(m >= 0.0f)) m = 0.0f;
	if (m > 1.0f)     m = 1.0f;
	s_master = m;
}

typedef struct {
	const s16 *src;    // the embedded .rodata blob, signed PCM16 LE, mono
	unsigned   bytes;
} SoundSource;

static const SoundSource s_sources[AUDIO_SND_COUNT] = {
	[AUDIO_SND_ENGINE]   = { (const s16 *)snd_engine_bin,   snd_engine_bin_size },
	[AUDIO_SND_IGNITION] = { (const s16 *)snd_ignition_bin, snd_ignition_bin_size },
	[AUDIO_SND_STAGE]    = { (const s16 *)snd_stage_bin,    snd_stage_bin_size },
	[AUDIO_SND_UI_TICK]  = { (const s16 *)snd_ui_tick_bin,  snd_ui_tick_bin_size },
	[AUDIO_SND_UI_OK]    = { (const s16 *)snd_ui_ok_bin,    snd_ui_ok_bin_size },
	[AUDIO_SND_FAIL]     = { (const s16 *)snd_fail_bin,     snd_fail_bin_size },
};

static void configChannel(int id)
{
	ndspChnReset(id);
	ndspChnInitParams(id);
	ndspChnSetFormat(id, NDSP_FORMAT_MONO_PCM16);
	ndspChnSetInterp(id, NDSP_INTERP_LINEAR);
	ndspChnSetRate(id, (float)AUDIO_SAMPLE_RATE);
}

bool audioInit(void)
{
	if (s_ready)
		return true;

	s_no_audio = true;   // pessimistic until every step below proves otherwise

	if (R_FAILED(ndspInit())) {
		// Expected on any console with no dumped DSP firmware -- see audio.h's
		// header comment. This is NOT an error: the game still boots, just with
		// every function below now a no-op.
		return true;
	}

	ndspSetOutputMode(NDSP_OUTPUT_STEREO);

	// Copy each sound out of .rodata into its own linearAlloc'd buffer, rather than
	// handing ndsp a pointer straight into the compiled-in blob. Two reasons:
	//
	//   1. ndsp needs buffers it can hand the DSP a PHYSICAL address for, which
	//      means linear memory specifically (linearAlloc), and the toolchain gives
	//      no guarantee that .rodata lands there -- only that it happens to, on
	//      this platform's memory layout, which is not something to build on.
	//   2. Every buffer handed to ndsp must be cache-flushed with
	//      DSP_FlushDataCache before the DSP reads it. Skipping this is THE most
	//      common ndsp bug, and it does not throw an error -- it presents at
	//      runtime as silence, or as garbage/noise if the DSP reads a half-written
	//      cache line. Flushing is only needed after the copy writes the buffer,
	//      which is why the copy happens at all: it turns "flush the buffer I'm
	//      about to hand off" into a normal, unambiguous, one-time step instead of
	//      something that would have to reason about whether .rodata is already
	//      coherent.
	//
	// This is a one-time few-hundred-KB copy at boot (135,680 bytes total across
	// all six sounds, measured by tools/gen_audio.py), never repeated -- nothing
	// here runs per frame.
	bool ok = true;
	for (int i = 0; i < AUDIO_SND_COUNT && ok; i++) {
		const SoundSource *src = &s_sources[i];
		s_pcm[i] = (s16 *)linearAlloc(src->bytes);
		if (!s_pcm[i]) {
			ok = false;
			break;
		}
		memcpy(s_pcm[i], src->src, src->bytes);
		DSP_FlushDataCache(s_pcm[i], src->bytes);
	}
	if (!ok) {
		for (int i = 0; i < AUDIO_SND_COUNT; i++) {
			if (s_pcm[i]) {
				linearFree(s_pcm[i]);
				s_pcm[i] = NULL;
			}
		}
		ndspExit();
		return true;   // still not fatal to the game -- see audio.h
	}

	// -- Engine channel: one persistent, looping voice, silent until the first
	// audioEngine(true, ...) call sets a real mix. --
	configChannel(CHN_ENGINE);
	float silent_mix[12] = { 0 };
	ndspChnSetMix(CHN_ENGINE, silent_mix);

	memset(&s_engine_buf, 0, sizeof(s_engine_buf));
	s_engine_buf.data_pcm16 = s_pcm[AUDIO_SND_ENGINE];
	s_engine_buf.nsamples   = audio_assets[AUDIO_SND_ENGINE].samples;
	s_engine_buf.looping    = true;
	ndspChnWaveBufAdd(CHN_ENGINE, &s_engine_buf);

	// -- One-shot pool. --
	for (int c = 0; c < CHN_ONESHOT_COUNT; c++) {
		configChannel(CHN_ONESHOT_FIRST + c);
		float full_mix[12] = { 0 };
		full_mix[0] = full_mix[1] = s_master;
		ndspChnSetMix(CHN_ONESHOT_FIRST + c, full_mix);
		memset(&s_oneshot_buf[c], 0, sizeof(s_oneshot_buf[c]));
	}
	s_oneshot_next = 0;

	s_no_audio  = false;
	s_ready     = true;
	s_engine_on = false;
	return true;
}

#ifdef APSIS_AUDIO_PROBE
// Defined with the rest of the probe, further down. Forward-declared here because the dump
// has to happen on the way OUT and audioExit is the only place that runs then.
static void probeDump(void);
#endif

void audioExit(void)
{
#ifdef APSIS_AUDIO_PROBE
	// The editor is the one scene with no text console (its bottom screen is the palette),
	// so the row-2 line cannot be read there at all. The same counters go to a file on the
	// way out, which is the only way to see whether editor.c's tick and confirm cues are
	// really wired -- and it survives a run whose screenshots landed on the wrong window.
	probeDump();
#endif
	if (s_ready) {
		ndspChnWaveBufClear(CHN_ENGINE);
		for (int c = 0; c < CHN_ONESHOT_COUNT; c++)
			ndspChnWaveBufClear(CHN_ONESHOT_FIRST + c);
		for (int i = 0; i < AUDIO_SND_COUNT; i++) {
			if (s_pcm[i]) {
				linearFree(s_pcm[i]);
				s_pcm[i] = NULL;
			}
		}
		ndspExit();
	}
	s_ready     = false;
	s_no_audio  = true;
	s_engine_on = false;
}

bool audioAvailable(void)
{
	return !s_no_audio;
}

#ifdef APSIS_AUDIO_PROBE
// 10.6 PROBE. Sound leaves no picture, so the only way to show the six cues are really
// wired -- rather than that the call sites merely compile -- is to count them at runtime.
//
// TWO sets of counters, deliberately, because they answer two different questions:
//
//   CALLS  -- incremented at the very TOP of audioPlay/audioEngine, before every early
//             return. This is the one that tests the WIRING: did world.c fire ignition on
//             the frame the engine lit, did editor.c fire a tick on a palette grab. It has
//             to sit before the returns because Azahar has no dumped DSP firmware, so
//             s_no_audio is normally true there and a counter behind that gate could never
//             go red for a wiring bug -- it would read 0 for "nothing is wired" and 0 for
//             "no DSP", which is precisely the ambiguity a probe exists to remove.
//   QUEUED -- incremented after ndspChnWaveBufAdd, so it counts buffers that actually
//             reached the hardware. On a machine with audio, CALLS == QUEUED; on Azahar
//             QUEUED stays 0 and only hardware (H48) can move it.
//
// The line is printed by audioUpdate below, on console ROW 2 -- the one blank line between the
// banner and the fps readout. NOT row 30: main.c prints the world HUD there AFTER
// audioUpdate runs, so a probe on 30 would be overwritten on every 15th frame and read as
// an intermittent probe rather than a stable one.
#include <stdio.h>
#include <sys/stat.h>
static unsigned s_probeCalls[AUDIO_SND_COUNT];
static unsigned s_probeQueued[AUDIO_SND_COUNT];
static unsigned s_probeRearm;
static unsigned s_probeTick;       // frames since the last SD dump, see probePrint
static unsigned s_probeEngCalls;   // audioEngine(on=true) calls, wiring-side
static float    s_probeEngThr;     // last requested throttle 0..1
static float    s_probeEngPr;      // last requested pressure ratio 0..1
#endif

void audioPlay(AudioSound id)
{
#ifdef APSIS_AUDIO_PROBE
	// Before the availability gate on purpose -- see the CALLS/QUEUED note above.
	if ((unsigned)id < AUDIO_SND_COUNT)
		s_probeCalls[id]++;
#endif
	if (s_no_audio || !s_ready)
		return;
	// AUDIO_SND_ENGINE belongs to audioEngine(), not this function. Ignored rather
	// than asserted: a stray audioPlay(AUDIO_SND_ENGINE) from calling code is a
	// mistake worth catching in review, but this function's whole contract (see
	// audio.h) is that it never takes the game down, so it declines quietly instead
	// of crashing a build that already shipped it.
	if ((unsigned)id >= AUDIO_SND_COUNT || id == AUDIO_SND_ENGINE)
		return;

	const int slot = s_oneshot_next;
	s_oneshot_next = (s_oneshot_next + 1) % CHN_ONESHOT_COUNT;
	const int chn = CHN_ONESHOT_FIRST + slot;

	// This channel is the OLDEST one-shot still in flight (round robin), not an
	// arbitrary victim -- cutting it for the new sound is the same trade-off any
	// fixed-size voice pool makes.
	ndspChnWaveBufClear(chn);

	ndspWaveBuf *buf = &s_oneshot_buf[slot];
	memset(buf, 0, sizeof(*buf));
	buf->data_pcm16 = s_pcm[id];
	buf->nsamples   = audio_assets[id].samples;
	buf->looping    = false;
	ndspChnWaveBufAdd(chn, buf);
#ifdef APSIS_AUDIO_PROBE
	s_probeQueued[id]++;
#endif
}

void audioEngine(bool on, float throttle, float pressure_ratio)
{
#ifdef APSIS_AUDIO_PROBE
	// Before the availability gate on purpose -- see the CALLS/QUEUED note above. Records
	// what the caller ASKED for, unclamped, so a caller handing over real kg/m^3 instead of
	// the normalised 0..1 ratio shows up as a pressure well outside [0,1] rather than being
	// silently clamped into looking correct.
	if (on) {
		s_probeEngCalls++;
		s_probeEngThr = throttle;
		s_probeEngPr  = pressure_ratio;
	}
#endif
	if (s_no_audio || !s_ready)
		return;

	if (!on) {
		if (s_engine_on) {
			float mix[12] = { 0 };
			ndspChnSetMix(CHN_ENGINE, mix);
			s_engine_on = false;
		}
		return;
	}

	// P24, wave 7 — DEFECT: `<` / `>` against NaN are both false, so the old
	// less-than/greater-than pair let a NaN throttle or pressure_ratio sail through
	// untouched into `rate` and `gain` below, which go straight to ndspChnSetRate() and
	// ndspChnSetMix() with nothing downstream able to reject them. audioSetMaster() eight
	// lines above this function already carries the house NaN-safe spelling for exactly
	// this reason — `if (!(m >= 0.0f)) m = 0.0f;` catches NaN because EVERY comparison
	// against NaN, including `>=`, is false, so inverting the test is what makes NaN fail
	// it instead of slipping through. These two clamps are brought into line with their
	// own neighbour.
	//
	// Said plainly: this pass could not confirm whether today's sim math can actually
	// hand audioEngine a NaN throttle or pressure ratio — no reproduction was found or
	// attempted. What is documented is that this clamp is the defensive backstop for a
	// per-frame audio path with nowhere to send an error if its input is bad, and the
	// backstop had the one gap the house NaN rule exists to close. Closing it costs
	// nothing on the frames where the input was already fine.
	if (!(throttle >= 0.0f))
		throttle = 0.0f;
	else if (throttle > 1.0f)
		throttle = 1.0f;
	if (!(pressure_ratio >= 0.0f))
		pressure_ratio = 0.0f;
	else if (pressure_ratio > 1.0f)
		pressure_ratio = 1.0f;

	const float rate = ENGINE_RATE_MIN + (ENGINE_RATE_MAX - ENGINE_RATE_MIN) * throttle;
	ndspChnSetRate(CHN_ENGINE, (float)AUDIO_SAMPLE_RATE * rate);

	const float throttle_gain = ENGINE_GAIN_IDLE + (ENGINE_GAIN_MAX - ENGINE_GAIN_IDLE) * throttle;
	const float pressure_gain = ENGINE_VACUUM_FLOOR + (1.0f - ENGINE_VACUUM_FLOOR) * pressure_ratio;
	const float gain = throttle_gain * pressure_gain;

	float mix[12] = { 0 };
	mix[0] = mix[1] = gain * s_master;
	ndspChnSetMix(CHN_ENGINE, mix);

	s_engine_on = true;
}

#ifdef APSIS_AUDIO_PROBE
// One line on console ROW 2 -- the blank line main.c leaves between the banner (row 1) and
// the fps readout (row 3). NOT row 30: main.c prints the world HUD at "\x1b[30;2H"
// (main.c:672/674/686) AFTER it calls audioUpdate(), so a probe there is overwritten every
// 15th frame and reads as an intermittent probe rather than a broken cue.
//
// Fields, in order:
//   a<n>   1 if ndsp says the engine channel is PLAYING (asked of ndsp, not of our flag)
//   e<n>   audioEngine(on=true) calls -- the wiring count, climbs once per burning frame
//   t/p    last REQUESTED throttle and pressure ratio, unclamped. p outside 0..1 means a
//          caller handed over real kg/m^3 instead of the normalised ratio.
//   c<..>  audioPlay CALL counts, enum order after ENGINE: ignition/stage/tick/ok/fail.
//          A count that never leaves 0 is a cue wired to nothing.
//   q<n>   total buffers that actually reached the hardware. 0 on Azahar; on hardware it
//          must equal the sum of the c fields.
//   x<n>   defensive re-arms. A number that climbs is the engine loop dying and being
//          resuscitated every time.
//
// The gain and playback rate that audioEngine programs into the channel are NOT printed:
// they are a pure function of t and p (see ENGINE_GAIN_*/ENGINE_RATE_* above), which the
// host tests already cover, and the 40-column console has no room for fields that carry no
// independent information.
//
// Printed through a buffer and then "%-39.39s" so the line can never wrap onto row 3 and
// clobber the fps readout, and so a shorter line always erases the longer one before it.
static void probePrint(int playing)
{
	unsigned q = 0;
	for (int i = 0; i < AUDIO_SND_COUNT; ++i)
		q += s_probeQueued[i];

	char buf[96];
	snprintf(buf, sizeof buf,
	         "a%d e%u t%.2f p%.2f c%u/%u/%u/%u/%u q%u x%u",
	         playing, s_probeEngCalls,
	         (double)s_probeEngThr, (double)s_probeEngPr,
	         s_probeCalls[AUDIO_SND_IGNITION], s_probeCalls[AUDIO_SND_STAGE],
	         s_probeCalls[AUDIO_SND_UI_TICK],  s_probeCalls[AUDIO_SND_UI_OK],
	         s_probeCalls[AUDIO_SND_FAIL], q, s_probeRearm);
	printf("\x1b[2;1H%-39.39s", buf);

	// Also to SD every two seconds, not only from audioExit. MEASURED reason: three probe
	// runs in a row ended with the harness force-stopping the emulator because the START
	// keypress never arrived (another Azahar automation had the foreground), audioExit never
	// ran, and the run produced no file at all -- so a wiring result that WAS collected got
	// thrown away by how the run happened to end. The counters only ever climb, so a
	// half-written periodic dump is at worst one interval stale, never wrong.
	//
	// It does put an SD write on one frame in 120, so frame times measured in a probe build
	// are NOT the shipping build's -- every timing number in this project comes from a plain
	// build for exactly that reason.
	if (++s_probeTick >= 120) {
		s_probeTick = 0;
		probeDump();
	}
}

// The same numbers, one per line so they can be read without parsing a fixed-width row, to
// sdmc:/apsis/audioprobe.txt. Called once from audioExit.
static void probeDump(void)
{
	// P24, wave 7 — DEFECT: this used to fopen() straight into sdmc:/apsis with no mkdir
	// first. If nothing else had touched that directory yet, fopen failed, the silent
	// `if (!f) return;` swallowed it, and the probe run produced no file at all — the
	// exact "did this even run" ambiguity the probe exists to remove (see the block
	// comment above, lines 246-247 in the audit's numbering). Matches debug/metrics.c's
	// own probeLogOpen()/overdrawLogWrite() form: mkdir unconditionally, ignore its
	// result, because an already-existing directory is not an error and there is no
	// other case worth branching on here.
	mkdir("sdmc:/apsis", 0777);

	FILE *f = fopen("sdmc:/apsis/audioprobe.txt", "w");
	if (!f)
		return;
	unsigned q = 0;
	for (int i = 0; i < AUDIO_SND_COUNT; ++i)
		q += s_probeQueued[i];
	fprintf(f, "engine_calls %u\n",   s_probeEngCalls);
	fprintf(f, "last_throttle %.3f\n", (double)s_probeEngThr);
	fprintf(f, "last_pressure %.3f\n", (double)s_probeEngPr);
	fprintf(f, "call_ignition %u\n",  s_probeCalls[AUDIO_SND_IGNITION]);
	fprintf(f, "call_stage %u\n",     s_probeCalls[AUDIO_SND_STAGE]);
	fprintf(f, "call_ui_tick %u\n",   s_probeCalls[AUDIO_SND_UI_TICK]);
	fprintf(f, "call_ui_ok %u\n",     s_probeCalls[AUDIO_SND_UI_OK]);
	fprintf(f, "call_fail %u\n",      s_probeCalls[AUDIO_SND_FAIL]);
	fprintf(f, "queued_total %u\n",   q);
	fprintf(f, "rearms %u\n",         s_probeRearm);
	fclose(f);
}
#endif

void audioUpdate(void)
{
#ifdef APSIS_AUDIO_PROBE
	// Printed BEFORE the early return as well as after it, so the no-audio case still
	// reports the wiring counters instead of printing nothing at all -- a blank row cannot
	// be told apart from a probe that was never compiled in, which is exactly the ambiguity
	// a probe exists to remove. Azahar takes this path (no dumped DSP firmware).
	if (s_no_audio || !s_ready) {
		probePrint(0);
		return;
	}
#endif

	if (s_no_audio || !s_ready)
		return;

	// The engine wave buffer was queued once with looping=true; ndsp replays it
	// forever on the DSP side without any per-frame help from here. What this DOES
	// do is a defensive re-arm: if the engine channel is ever found silent while
	// the game still thinks it is on, re-add the buffer. Not expected to ever
	// fire -- it exists because "the loop silently never restarts after some DSP
	// hiccup" is a failure mode with no other place that would notice it, and
	// audio going quiet is exactly the kind of bug that is easy to not notice on a
	// handheld with its own speakers half-muffled in a pocket.
	if (s_engine_on && !ndspChnIsPlaying(CHN_ENGINE)) {
		ndspChnWaveBufAdd(CHN_ENGINE, &s_engine_buf);
#ifdef APSIS_AUDIO_PROBE
		s_probeRearm++;
#endif
	}

#ifdef APSIS_AUDIO_PROBE
	probePrint(ndspChnIsPlaying(CHN_ENGINE) ? 1 : 0);
#endif
}
