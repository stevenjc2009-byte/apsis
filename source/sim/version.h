// Version strings and how to compare them (Phase 13.1, the self-updater).
//
// This lives in sim/ rather than beside the updater for one reason: sim/ is the only
// directory Makefile.host compiles, and version comparison is the part of the updater
// that can be wrong quietly. A network failure announces itself; a comparison that
// reads "1.0.10" as older than "1.0.9" ships a build that refuses the update it exists
// to deliver, and nobody finds out until a release goes unnoticed on every console.
//
// So the comparison is tested on the host with the console nowhere in sight, and
// net/updater.c calls into here rather than carrying its own copy.

#pragma once

#include <stdbool.h>

// The version this binary believes it is.
//
// Compared numerically against the newest release tag on GitHub, with a leading "v"
// tolerated on either side, so a tag of "v1.0.2" and a value here of "1.0.2" are the
// same version. BUMP THIS IN THE SAME COMMIT THAT CUTS THE RELEASE, or the shipped
// build offers itself an update forever.
//
// An empty string is not treated as 0.0.0. See versionIsSet.
#define APSIS_VERSION "1.5.0"

// Whether the line above has been filled in. Everything that prints or compares the
// version goes through this so there is one answer to "do we know what we are".
//
// A blank version deliberately DISABLES the check rather than defaulting to 0.0.0:
// zero would make every release on GitHub look newer and offer a pointless update on
// every single check.
#define APSIS_VERSION_SET (APSIS_VERSION[0] != '\0')

// Splits "v1.2.3", "1.2.3", "1.2" or "1" into three numbers.
//
// Anything unreadable stays zero, which makes a malformed tag compare as OLDER than
// any real release rather than newer — a garbled answer from GitHub must not be able
// to trigger a download. A NULL string parses as 0.0.0.
void versionParse(const char *text, int out[3]);

// True when `candidate` is a strictly newer version than `current`.
//
// Component-wise, most significant first, so 1.0.10 is newer than 1.0.9 — which
// string comparison gets wrong, and which is the whole reason this function exists
// instead of a strcmp.
bool versionIsNewer(const char *candidate, const char *current);
