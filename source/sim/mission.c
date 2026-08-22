// APSIS — the mission log and per-body achievements. Phase 8.5. See mission.h.

#include "mission.h"

#include <string.h>

// True for a value with exactly one bit set, and that bit inside MISSION_ALL. Both halves
// matter: `missionEarn` writes the flag into a log entry as a single value, so a caller
// passing `MISSION_ARRIVED | MISSION_ORBIT` would produce a line the readout cannot render.
static bool oneFlag(int flag)
{
	if (flag <= 0 || (flag & ~MISSION_ALL) != 0)
		return false;
	return (flag & (flag - 1)) == 0;
}

static bool bodyOk(int body)
{
	return body >= 0 && body < BODIES_COUNT;
}

void missionInit(MissionLog *m)
{
	if (!m)
		return;
	memset(m, 0, sizeof(*m));
}

bool missionEarn(MissionLog *m, int body, MissionFlag flag, double t)
{
	if (!m || !bodyOk(body) || !oneFlag((int)flag))
		return false;

	if (m->earned[body] & (unsigned char)flag)
		return false;   // already earned; the caller may hammer this every frame

	m->earned[body] |= (unsigned char)flag;

	// The log entry is written from the SAME branch that set the flag, so there is no
	// arrangement of calls in which the table and the log can disagree.
	MissionEntry *e = &m->entry[m->head];
	e->t    = t;
	e->body = (unsigned char)body;
	e->flag = (unsigned char)flag;

	m->head = (m->head + 1) % MISSION_LOG_MAX;
	m->total++;
	return true;
}

bool missionHas(const MissionLog *m, int body, MissionFlag flag)
{
	if (!m || !bodyOk(body))
		return false;
	return (m->earned[body] & (unsigned char)flag) != 0;
}

// P8. Deaths go to the ring and nowhere else — see the enum's comment in mission.h for
// why they are not achievements. The write mirrors missionEarn's tail deliberately:
// one code shape for "append a line", so there is no second path that could disagree
// about how the ring advances.
bool missionLogDeath(MissionLog *m, int body, MissionDeath how, double t)
{
	if (!m || !bodyOk(body))
		return false;

	// Exactly one death tag, not none and not a pair. Same shape as oneFlag, against a
	// range instead of a bit pattern, because 0x10 and 0x11 are adjacent values rather
	// than separate bits.
	if (how < MISSION_DEATH_SOLAR || how > MISSION_DEATH_CRUSH)
		return false;

	MissionEntry *e = &m->entry[m->head];
	e->t    = t;
	e->body = (unsigned char)body;
	e->flag = (unsigned char)how;

	m->head = (m->head + 1) % MISSION_LOG_MAX;
	m->total++;
	return true;
}

bool missionFlyby(const MissionLog *m, int body)
{
	if (!m || !bodyOk(body))
		return false;
	const unsigned char e = m->earned[body];
	return (e & MISSION_ARRIVED) && (e & MISSION_LEFT)
	       && !(e & (MISSION_ORBIT | MISSION_LANDED));
}

int missionBodyScore(const MissionLog *m, int body)
{
	if (!m || !bodyOk(body))
		return 0;
	int n = 0;
	for (unsigned char bit = 1; bit <= (unsigned char)MISSION_LEFT; bit = (unsigned char)(bit << 1))
		if (m->earned[body] & bit)
			n++;
	return n;
}

int missionScore(const MissionLog *m)
{
	if (!m)
		return 0;
	int n = 0;
	for (int b = 0; b < BODIES_COUNT; b++)
		n += missionBodyScore(m, b);
	return n;
}

int missionBodiesVisited(const MissionLog *m)
{
	if (!m)
		return 0;
	int n = 0;
	for (int b = 0; b < BODIES_COUNT; b++)
		if (m->earned[b])
			n++;
	return n;
}

const MissionEntry *missionRecent(const MissionLog *m, int back)
{
	if (!m || back < 0 || back >= MISSION_LOG_MAX)
		return NULL;

	// Only as far back as there actually are entries. Without this, a log with two lines
	// in it would hand out fourteen zeroed ones, which would read as fourteen things
	// having happened at the Sun at t = 0.
	const int have = (m->total < MISSION_LOG_MAX) ? m->total : MISSION_LOG_MAX;
	if (back >= have)
		return NULL;

	// `head` is where the NEXT one goes, so the newest is one before it, modulo the ring.
	const int i = ((m->head - 1 - back) % MISSION_LOG_MAX + MISSION_LOG_MAX) % MISSION_LOG_MAX;
	return &m->entry[i];
}

char missionFlagChar(MissionFlag flag)
{
	switch (flag) {
	case MISSION_ARRIVED: return 'A';
	case MISSION_ORBIT:   return 'O';
	case MISSION_LANDED:  return 'L';
	case MISSION_LEFT:    return 'D';
	default:              return '?';
	}
}

void missionFlagString(const MissionLog *m, int body, char out[MISSION_FLAG_COUNT + 1])
{
	if (!out)
		return;

	static const MissionFlag order[MISSION_FLAG_COUNT] = {
		MISSION_ARRIVED, MISSION_ORBIT, MISSION_LANDED, MISSION_LEFT
	};

	for (int i = 0; i < MISSION_FLAG_COUNT; i++)
		out[i] = missionHas(m, body, order[i]) ? missionFlagChar(order[i]) : '-';
	out[MISSION_FLAG_COUNT] = '\0';
}
