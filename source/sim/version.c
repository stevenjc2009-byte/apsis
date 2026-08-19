#include "sim/version.h"

#include <stdlib.h>

void versionParse(const char *text, int out[3])
{
	out[0] = out[1] = out[2] = 0;
	if (!text)
		return;

	// GitHub tags carry a leading "v" and the API has been known to hand back a
	// leading space. Neither is part of the number, and refusing to parse because of
	// one would report every release as unreadable.
	while (*text == 'v' || *text == 'V' || *text == ' ')
		text++;

	for (int i = 0; i < 3 && *text; i++) {
		char *end = NULL;
		const long value = strtol(text, &end, 10);

		// Nothing numeric here — stop rather than skipping ahead looking for a digit.
		// "1.x.3" is a malformed tag, and reading it as 1.0.3 would be inventing a
		// version nobody published.
		if (end == text)
			break;

		out[i] = (int)value;
		text   = end;

		if (*text != '.')
			break;
		text++;
	}
}

bool versionIsNewer(const char *candidate, const char *current)
{
	int a[3], b[3];
	versionParse(candidate, a);
	versionParse(current, b);

	for (int i = 0; i < 3; i++) {
		if (a[i] != b[i])
			return a[i] > b[i];
	}
	return false;
}
