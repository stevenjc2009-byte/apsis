#include "system/n3ds.h"

#include <3ds.h>

// The cached probe result. s_label is a pointer to a literal, never a buffer, so it is
// valid from the instant the .data segment exists -- which is what makes n3dsLabel()
// safe before n3dsInit() has run. "OLD3DS" is the pre-init default because the Old 3DS
// is the baseline the whole frame budget is measured against; a wrong "OLD3DS" costs
// only performance headroom, while a wrong "NEW3DS" would cost honesty.
static bool        s_new   = false;
static const char *s_label = "OLD3DS";

bool n3dsInit(void)
{
	bool isNew = false;

	// See n3ds.h for why this is APT_CheckNew3DS and not osGetModel()/MODEL_NEW_3DS.
	// One IPC round trip at boot; that is why the answer is cached rather than re-asked
	// by every getter below.
	const Result res = APT_CheckNew3DS(&isNew);

	// Anything other than a clean "New 3DS" answer lands on the OLD3DS baseline: probe
	// failure, unknown model, or a genuine Old 3DS all behave identically. On that path
	// osSetSpeedupEnable() is never called, so on old hardware this module is a no-op
	// beyond the single probe call.
	if (R_SUCCEEDED(res) && isNew) {
		// libctru's official request for the New 3DS speedup: both the higher clock and
		// the L2 cache in one call. Its result is deliberately ignored -- a kernel or
		// firmware refusal leaves us at baseline clocks, which is exactly where every
		// measurement in the vault says the game must still be playable. There is no
		// error path worth reporting; the console either gives the headroom or not.
		osSetSpeedupEnable(true);

		s_new   = true;
		s_label = "NEW3DS";
	}

	return true;
}

bool n3dsIsNew(void) { return s_new; }

const char *n3dsLabel(void) { return s_label; }
