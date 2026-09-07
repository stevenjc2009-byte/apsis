// Classifying a rejected CIA install (Phase 24, wave 8, the self-updater).
//
// This lives in sim/ rather than beside the updater for the same reason version.h does:
// sim/ is the only directory Makefile.host compiles, and this is the one decision in the
// whole updater that is worth being provably right rather than merely reasoned-about.
//
// AM_FinishCiaInstall fails for two very different reasons that look identical from the
// call site. Before this existed, net/updater.c printed "INSTALL REJECTED - NEEDS CFW
// WITH SIGNATURE PATCHES" unconditionally on that failure, and that is the one wrong
// answer that costs a player real time: it sends someone with perfectly good CFW off to
// reinstall firmware that was never the problem. Finish also fails on a CIA that simply
// is not all there — libcurl returns CURLE_PARTIAL_FILE when a body stops short of an
// announced Content-Length, but a server that announces none and closes early gives
// CURLE_OK with HTTP 200 and a non-zero byte count, so the transport-level guard above it
// in runInstall lets that case through undetected. The byte counts taken right after the
// transfer are the only thing left that separates the two, so they decide the message —
// and getting that classification wrong in either direction has a real cost, which is why
// it is tested here instead of only reasoned about.
//
// Provoking the real failure needs a live server that announces a Content-Length and then
// closes the connection early, which cannot be staged against the real release host and
// cannot be reached from source/net/ at all (device-only, outside Makefile.host). This
// function is the pure decision pulled out of that unreachable code so tests/test_updateclass.c
// can drive it directly on the host.

#pragma once

#include <stdbool.h>
#include <stdint.h>

// True when a completed-but-rejected CIA install should be reported to the player as an
// incomplete download rather than a signature-check rejection.
//
// `announcedLength` is whatever the server declared via Content-Length, or a
// non-positive value (curl hands back -1) when it declared none at all. `receivedBytes`
// is how many bytes actually reached the install handle.
//
// With no announced length there is nothing to compare against, and this deliberately
// returns false — report the signature message — rather than guessing: inventing a
// truncation off a length nobody sent risks telling a player to "try again" when a retry
// cannot fix the real problem.
bool updateWasIncomplete(int64_t announcedLength, uint64_t receivedBytes);
