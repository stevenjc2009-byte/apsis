// APSIS host tests — CIA install failure classification (Phase 24, wave 8).
//
// See sim/updateclass.h for why this exists: net/updater.c used to print "INSTALL
// REJECTED - NEEDS CFW WITH SIGNATURE PATCHES" on every AM_FinishCiaInstall failure,
// which sends a player with perfectly good CFW off to reinstall firmware that was never
// the problem. Real network conditions can't be staged against the release host, so the
// pure decision was pulled into updateWasIncomplete() and is exercised here directly.

#include "sim/updateclass.h"

#include "test.h"

void test_updateclass(void)
{
	// --- the ordinary complete download: byte counts agree ----------------------
	// AM_FinishCiaInstall still failed, and with a full file the signature is
	// genuinely the usual cause.
	CHECK_TRUE("complete download, exact match -> CFW message",
	           !updateWasIncomplete(1500000, 1500000));
	CHECK_TRUE("complete tiny download, exact match -> CFW message",
	           !updateWasIncomplete(1, 1));

	// --- the truncated download: server announced more than arrived -------------
	// This is the case the signature message used to swallow.
	CHECK_TRUE("truncated download -> INCOMPLETE message",
	           updateWasIncomplete(1500000, 900000));
	CHECK_TRUE("truncated by a single byte -> INCOMPLETE message",
	           updateWasIncomplete(1000, 999));

	// --- no Content-Length at all: -1 is curl's documented "unknown" -------------
	// There is nothing to compare against here, so this must fall through to the
	// CFW message rather than guess at a truncation that cannot be proven.
	CHECK_TRUE("no announced length (-1), some bytes received -> CFW message",
	           !updateWasIncomplete(-1, 900000));
	CHECK_TRUE("no announced length (-1), zero bytes received -> CFW message",
	           !updateWasIncomplete(-1, 0));

	// --- announced == 0: same "nothing to compare" case as -1 --------------------
	// A server that declares a zero-length body announced something, but the
	// existing decision (announced > 0) treats zero the same as "no announcement" —
	// this pins that so the boundary can't drift silently.
	CHECK_TRUE("announced length is zero -> CFW message",
	           !updateWasIncomplete(0, 0));
	CHECK_TRUE("announced length is zero, bytes received anyway -> CFW message",
	           !updateWasIncomplete(0, 500));

	// --- more bytes arrived than were announced -----------------------------------
	// Should not happen on a well-behaved server, but the byte counts still
	// mismatch, and a mismatch in either direction says "the transfer did not
	// match what was promised" rather than "the signature is bad".
	CHECK_TRUE("received MORE than announced -> INCOMPLETE message",
	           updateWasIncomplete(1000, 1200));
}
