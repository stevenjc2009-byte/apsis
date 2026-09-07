// See sim/updateclass.h for why this exists and what the two failure classes mean.

#include "sim/updateclass.h"

bool updateWasIncomplete(int64_t announcedLength, uint64_t receivedBytes)
{
	// announcedLength <= 0 covers both curl's "-1, unknown" and a server that
	// declared a literal zero-length body — either way there is nothing to
	// compare against, so this falls through to false (the CFW message) rather
	// than guess at a truncation nobody can prove.
	if (announcedLength <= 0)
		return false;

	return (uint64_t)announcedLength != receivedBytes;
}
