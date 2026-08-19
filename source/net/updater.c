#include "net/updater.h"

#include "sim/version.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>

// The socket buffer libctru hands to the network stack. It has to be aligned to 0x1000
// and a multiple of 0x1000, and 1 MB is the size every devkitPro socket example is
// written against. Smaller almost certainly works for one connection at a time, but
// "almost certainly" is not worth debugging over wifi on a handheld.
//
// This is a megabyte of the linear heap that Phase 9.4's memory audit did not account
// for, and it is allocated at init and held for the life of the process rather than
// taken and given back around a check — socInit/socExit are service calls, not
// allocations, and cycling them per check is a way to leave the network stack in a state
// nothing else recovers from.
#define SOC_BUFFER_SIZE (0x100000)

// The worker's stack. An mbedtls handshake is not shy with stack, so this is
// deliberately roomier than the 32 KB a plain worker would get.
#define WORKER_STACK_SIZE (0x10000)

// Ceiling on the GitHub API response held in memory. A releases payload is a few KB;
// anything past this is a sign something other than the API answered, and truncating
// beats growing a buffer until the heap gives out.
#define API_RESPONSE_MAX (128 * 1024)

// What the worker was asked to do. The thread body switches on this once.
typedef enum {
	JOB_CHECK,
	JOB_INSTALL,
} UpdateJob;

static bool s_available;      ///< Did updaterInit get its services up.
static u32 *s_socBuf;
static bool s_socUp, s_amUp, s_romfsUp;

static Thread    s_worker;
static bool      s_workerLive;  ///< A thread exists and has not been reaped.
static UpdateJob s_job;

// Written by the worker, read by the main thread every frame.
//
// The ordering rule that makes this safe without a mutex: the worker fills in s_msg,
// s_latest, s_assetUrl and s_progress BEFORE it moves s_state to the value that makes
// them meaningful. The main thread reads s_state first and only then touches the rest. A
// word-sized store on ARM11 will not tear, so the worst a badly timed frame can do is
// paint one frame of stale progress.
static volatile UpdateState s_state    = UPDATE_IDLE;
static volatile int         s_progress = -1;
static char s_msg[192];
static char s_latest[32];
static char s_assetUrl[512];

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

// Uppercases as it copies, because APSIS's bitmap font is ASCII 32..96 — there are no
// lowercase glyphs, and gfx/text.c draws anything outside the range as a blank cell.
// Every literal below is already written in capitals; this exists for the strings that
// are NOT ours, specifically curl_easy_strerror's, which come back as "Couldn't resolve
// host name" and would otherwise reach the screen as a row of gaps. Getting this wrong
// looks like bad art rather than an error, which is exactly the failure mode that is
// hard to spot — see the font's ASCII_FIRST/ASCII_LAST in tools/gen_font.py.
static void setMessage(const char *text)
{
	if (!text) {
		s_msg[0] = '\0';
		return;
	}

	size_t i = 0;
	for (; text[i] != '\0' && i + 1 < sizeof(s_msg); i++) {
		const char c = text[i];
		s_msg[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
	}
	s_msg[i] = '\0';
}

// Copies the JSON string value that starts at `cursor` — which must point at the opening
// quote — into out, undoing the two escapes GitHub actually emits in these fields.
// Returns the character after the closing quote, or NULL.
static const char *jsonCopyString(const char *cursor, char *out, size_t outSize)
{
	if (!cursor || *cursor != '"' || outSize == 0)
		return NULL;
	cursor++;

	size_t written = 0;
	while (*cursor && *cursor != '"') {
		char c = *cursor++;
		if (c == '\\' && *cursor) {
			const char escaped = *cursor++;
			c = (escaped == 'n') ? '\n' : (escaped == 't') ? '\t' : escaped;
		}
		if (written + 1 < outSize)
			out[written++] = c;
	}

	out[written] = '\0';
	return (*cursor == '"') ? cursor + 1 : NULL;
}

// Finds "key": "value" and copies the value out. Deliberately naive — it does not
// understand nesting — which is fine because the one field wanted here is unambiguous in
// a releases payload.
static const char *jsonFindValue(const char *json, const char *key)
{
	char pattern[64];
	snprintf(pattern, sizeof(pattern), "\"%s\"", key);

	const char *at = strstr(json, pattern);
	if (!at)
		return NULL;

	at += strlen(pattern);
	while (*at == ' ' || *at == ':' || *at == '\t' || *at == '\n' || *at == '\r')
		at++;
	return (*at == '"') ? at : NULL;
}

static bool jsonGetString(const char *json, const char *key, char *out, size_t outSize)
{
	const char *at = jsonFindValue(json, key);
	return at && jsonCopyString(at, out, outSize) != NULL;
}

// Walks every browser_download_url in the payload and keeps the first that ends in
// ".cia". An APSIS release also carries apsis.3dsx and GitHub adds two source archives,
// so picking whichever came first would download the wrong thing into an install handle.
static bool jsonFindCiaAsset(const char *json, char *out, size_t outSize)
{
	static const char *const key = "\"browser_download_url\"";
	const char *scan = json;

	while ((scan = strstr(scan, key)) != NULL) {
		scan += strlen(key);
		while (*scan == ' ' || *scan == ':')
			scan++;

		char candidate[512];
		const char *after = jsonCopyString(scan, candidate, sizeof(candidate));
		if (!after)
			break;
		scan = after;

		const size_t length = strlen(candidate);
		if (length > 4 && strcmp(candidate + length - 4, ".cia") == 0) {
			snprintf(out, outSize, "%s", candidate);
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// curl plumbing
// ---------------------------------------------------------------------------

typedef struct {
	char  *data;
	size_t length;
} MemoryBuffer;

static size_t writeToMemory(char *chunk, size_t size, size_t count, void *userData)
{
	MemoryBuffer *buffer   = (MemoryBuffer *)userData;
	const size_t  incoming = size * count;

	if (buffer->length + incoming > API_RESPONSE_MAX)
		return 0;

	char *grown = realloc(buffer->data, buffer->length + incoming + 1);
	if (!grown)
		return 0;

	buffer->data = grown;
	memcpy(buffer->data + buffer->length, chunk, incoming);
	buffer->length += incoming;
	buffer->data[buffer->length] = '\0';
	return incoming;
}

// The far end of the download: bytes go straight into the AM install handle rather than
// to a file on the SD card. Nothing is staged, so the update needs no free space beyond
// what the installed title takes, and there is no half-written .cia left in sdmc:/apsis/
// for the player to find and try to install by hand.
typedef struct {
	Handle handle;
	u64    offset;
	bool   failed;
} InstallSink;

static size_t writeToInstall(char *chunk, size_t size, size_t count, void *userData)
{
	InstallSink *sink     = (InstallSink *)userData;
	const size_t incoming = size * count;

	u32 written = 0;
	if (R_FAILED(FSFILE_Write(sink->handle, &written, sink->offset, chunk, (u32)incoming, 0))) {
		sink->failed = true;
		return 0;
	}

	sink->offset += written;
	return written;
}

static int reportProgress(void *userData, curl_off_t total, curl_off_t now,
                          curl_off_t upTotal, curl_off_t upNow)
{
	(void)userData;
	(void)upTotal;
	(void)upNow;

	// A response with no Content-Length leaves this at its previous value rather than
	// dividing by zero. The screen then shows no bar, which is honest — an invented
	// percentage on a download of unknown length is worse than none.
	if (total > 0)
		s_progress = (int)((now * 100) / total);

	return 0;
}

// Everything both requests need set the same way. Split out so the check and the
// download cannot drift apart on the settings that matter — particularly the certificate
// bundle and redirect following, either of which silently breaks the updater if only one
// request has it.
static void applyCommonOptions(CURL *curl, const char *url)
{
	curl_easy_setopt(curl, CURLOPT_URL, url);

	// GitHub serves release assets as a redirect to a separate host, and it has used
	// relative Location headers in the past. Without this the download is a zero-byte
	// file that installs as a corrupt title.
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);

	// GitHub rejects requests with no User-Agent outright.
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "apsis-3ds/" APSIS_VERSION);

	// The whole reason this project has a RomFs.
	curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/cacert.pem");
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

	// A handheld on hotel wifi should give up and say so, not hang the front end until
	// the battery goes.
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 64L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 45L);
}

// ---------------------------------------------------------------------------
// Asking which release is current without touching the JSON API
// ---------------------------------------------------------------------------
//
// api.github.com allows sixty unauthenticated requests an hour per IP address and
// answers 403 to the sixty-first. That allowance is shared by everything on the same
// connection, so an update check can fail for reasons that have nothing to do with this
// console and then work an hour later on its own — the "GitHub answered with HTTP 403"
// report, which retrying cannot help with.
//
// The plain release page has no such ceiling. /releases/latest answers 302 with the tag
// in its Location header, which is the only thing the check needs, so that is asked
// first and the API is kept as the fallback.

// Pulls the version tag out of the URL /releases/latest redirects to. That URL is
// .../releases/tag/v1.0.2, so the tag is simply what follows.
static bool tagFromRedirect(const char *url, char *out, size_t outSize)
{
	static const char *const mark = "/releases/tag/";
	if (!url)
		return false;

	const char *found = strstr(url, mark);
	if (!found)
		return false;

	found += strlen(mark);
	if (*found == '\0')
		return false;

	snprintf(out, outSize, "%s", found);
	return true;
}

// Builds the download URL from the tag rather than from /releases/latest/download/, so
// that a release published between the check and the download cannot quietly hand over a
// different version than the one the player was shown.
static void buildAssetUrl(const char *tag, char *out, size_t outSize)
{
	snprintf(out, outSize, "https://github.com/%s/%s/releases/download/%s/%s",
	         APSIS_REPO_OWNER, APSIS_REPO_NAME, tag, APSIS_CIA_ASSET);
}

// Returns true only if GitHub redirected and the tag could be read out of it. Anything
// else — no redirect, a transport error, a shape that has changed — falls through to the
// API, which still works; it is only rationed.
static bool checkViaRedirect(char *tag, size_t tagSize)
{
	char url[256];
	snprintf(url, sizeof(url), "https://github.com/%s/%s/releases/latest",
	         APSIS_REPO_OWNER, APSIS_REPO_NAME);

	CURL *curl = curl_easy_init();
	if (!curl)
		return false;

	applyCommonOptions(curl, url);

	// The redirect IS the answer here, so it must not be followed, and the page body it
	// would lead to is of no interest.
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);

	const CURLcode result = curl_easy_perform(curl);

	long  status   = 0;
	char *redirect = NULL;
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
	curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirect);

	// Read before cleanup — `redirect` points into the handle's own memory.
	const bool got = (result == CURLE_OK && status >= 300 && status < 400 &&
	                  tagFromRedirect(redirect, tag, tagSize));

	curl_easy_cleanup(curl);
	return got;
}

// ---------------------------------------------------------------------------
// The two jobs
// ---------------------------------------------------------------------------

static void runCheck(void)
{
	s_progress = -1;

	// Nothing to compare against. Said plainly and stopped here, because the
	// alternative — reading a blank version as 0.0.0 — would make every release on
	// GitHub look newer and offer an update that is not one. See sim/version.h.
	if (!APSIS_VERSION_SET) {
		setMessage("THIS BUILD HAS NO VERSION NUMBER, SO THERE IS NOTHING TO COMPARE");
		s_state = UPDATE_FAILED;
		return;
	}

	setMessage("ASKING GITHUB FOR THE LATEST RELEASE");
	s_state = UPDATE_CHECKING;

	// The unrationed route first. When it answers there is no API request at all, so a
	// check cannot be spent out of an allowance shared with whatever else is on the
	// same connection.
	char redirectTag[32] = { 0 };
	if (checkViaRedirect(redirectTag, sizeof(redirectTag))) {
		snprintf(s_latest, sizeof(s_latest), "%s", redirectTag);

		if (!versionIsNewer(redirectTag, APSIS_VERSION)) {
			setMessage("THIS IS THE NEWEST VERSION");
			s_state = UPDATE_UP_TO_DATE;
			return;
		}

		buildAssetUrl(redirectTag, s_assetUrl, sizeof(s_assetUrl));
		setMessage("A NEWER VERSION IS AVAILABLE");
		s_state = UPDATE_AVAILABLE;
		return;
	}

	char url[256];
	snprintf(url, sizeof(url), "https://api.github.com/repos/%s/%s/releases/latest",
	         APSIS_REPO_OWNER, APSIS_REPO_NAME);

	MemoryBuffer buffer = { NULL, 0 };

	CURL *curl = curl_easy_init();
	if (!curl) {
		setMessage("COULD NOT START THE NETWORK CLIENT");
		s_state = UPDATE_FAILED;
		return;
	}

	applyCommonOptions(curl, url);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToMemory);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);

	struct curl_slist *headers = curl_slist_append(NULL, "Accept: application/vnd.github+json");
	if (headers)
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

	const CURLcode result = curl_easy_perform(curl);

	long status = 0;
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);

	if (headers)
		curl_slist_free_all(headers);
	curl_easy_cleanup(curl);

	if (result != CURLE_OK) {
		char reason[192];
		snprintf(reason, sizeof(reason), "COULD NOT REACH GITHUB: %s",
		         curl_easy_strerror(result));
		setMessage(reason);
		s_state = UPDATE_FAILED;
		free(buffer.data);
		return;
	}

	if (status == 404) {
		// The overwhelmingly likely cause, and worth naming precisely: the repo is
		// reachable but has never had a release published, so there is nothing to
		// compare against.
		setMessage("NO RELEASES HAVE BEEN PUBLISHED YET");
		s_state = UPDATE_FAILED;
		free(buffer.data);
		return;
	}

	if (status != 200 || !buffer.data) {
		char reason[128];
		snprintf(reason, sizeof(reason), "GITHUB ANSWERED WITH HTTP %ld", status);
		setMessage(reason);
		s_state = UPDATE_FAILED;
		free(buffer.data);
		return;
	}

	char tag[32] = { 0 };
	if (!jsonGetString(buffer.data, "tag_name", tag, sizeof(tag))) {
		setMessage("GITHUB'S ANSWER HAD NO VERSION TAG IN IT");
		s_state = UPDATE_FAILED;
		free(buffer.data);
		return;
	}

	if (!versionIsNewer(tag, APSIS_VERSION)) {
		snprintf(s_latest, sizeof(s_latest), "%s", tag);
		setMessage("THIS IS THE NEWEST VERSION");
		s_state = UPDATE_UP_TO_DATE;
		free(buffer.data);
		return;
	}

	// Prefer the URL GitHub actually gave us; fall back to the stable path that
	// resolves as long as the asset keeps its name. The fallback is what keeps this
	// working if the payload shape ever changes under us.
	if (!jsonFindCiaAsset(buffer.data, s_assetUrl, sizeof(s_assetUrl))) {
		snprintf(s_assetUrl, sizeof(s_assetUrl),
		         "https://github.com/%s/%s/releases/latest/download/%s",
		         APSIS_REPO_OWNER, APSIS_REPO_NAME, APSIS_CIA_ASSET);
	}

	free(buffer.data);

	snprintf(s_latest, sizeof(s_latest), "%s", tag);
	setMessage("A NEWER VERSION IS AVAILABLE");
	s_state = UPDATE_AVAILABLE;
}

static void runInstall(void)
{
	s_progress = 0;
	setMessage("DOWNLOADING THE UPDATE");
	s_state = UPDATE_DOWNLOADING;

	InstallSink sink = { 0, 0, false };
	if (R_FAILED(AM_StartCiaInstall(MEDIATYPE_SD, &sink.handle))) {
		setMessage("THE CONSOLE REFUSED TO START THE INSTALL");
		s_state = UPDATE_FAILED;
		return;
	}

	CURL *curl = curl_easy_init();
	if (!curl) {
		AM_CancelCIAInstall(sink.handle);
		setMessage("COULD NOT START THE NETWORK CLIENT");
		s_state = UPDATE_FAILED;
		return;
	}

	applyCommonOptions(curl, s_assetUrl);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToInstall);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, reportProgress);

	const CURLcode result = curl_easy_perform(curl);

	long status = 0;
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
	curl_easy_cleanup(curl);

	// Every failure below has to cancel the install handle. A handle left open is a
	// half-written title on the SD card that the player then has to delete by hand
	// through Data Management.
	if (result != CURLE_OK || status != 200 || sink.failed || sink.offset == 0) {
		AM_CancelCIAInstall(sink.handle);

		char reason[192];
		if (sink.failed)
			snprintf(reason, sizeof(reason), "THE CONSOLE STOPPED ACCEPTING THE DOWNLOAD");
		else if (result != CURLE_OK)
			snprintf(reason, sizeof(reason), "DOWNLOAD FAILED: %s", curl_easy_strerror(result));
		else
			snprintf(reason, sizeof(reason), "DOWNLOAD FAILED WITH HTTP %ld", status);

		setMessage(reason);
		s_state = UPDATE_FAILED;
		return;
	}

	s_progress = 100;
	setMessage("INSTALLING");
	s_state = UPDATE_INSTALLING;

	if (R_FAILED(AM_FinishCiaInstall(sink.handle))) {
		// Nothing to cancel here — Finish consumes the handle either way. The usual
		// cause is an unsigned title on a console without signature patches, which is
		// worth saying plainly rather than as an error code.
		setMessage("INSTALL REJECTED - NEEDS CFW WITH SIGNATURE PATCHES");
		s_state = UPDATE_FAILED;
		return;
	}

	setMessage("UPDATE INSTALLED");
	s_state = UPDATE_DONE;
}

static void workerBody(void *argument)
{
	(void)argument;

	if (s_job == JOB_CHECK)
		runCheck();
	else
		runInstall();
}

// Reaps a finished worker so the next press can start a fresh one. Called from the main
// thread only, and only when the state says the worker has stopped.
static void reapWorker(void)
{
	if (!s_workerLive)
		return;

	threadJoin(s_worker, U64_MAX);
	threadFree(s_worker);
	s_workerLive = false;
}

static void startWorker(UpdateJob job)
{
	reapWorker();

	s_job = job;

	s32 priority = 0x30;
	svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);

	// One notch above the main thread. The worker spends nearly all its life blocked on
	// the network, so it costs the front end nothing, and it means a busy frame cannot
	// stall the download.
	priority -= 1;
	if (priority < 0x18)
		priority = 0x18;
	if (priority > 0x3F)
		priority = 0x3F;

	s_worker = threadCreate(workerBody, NULL, WORKER_STACK_SIZE, priority, -2, false);
	if (!s_worker) {
		setMessage("COULD NOT START THE UPDATE THREAD");
		s_state = UPDATE_FAILED;
		return;
	}
	s_workerLive = true;
}

// ---------------------------------------------------------------------------
// Public surface
// ---------------------------------------------------------------------------

bool updaterInit(void)
{
	// RomFs carries the certificate bundle. Without it every HTTPS request fails, so
	// there is no point bringing the rest up.
	if (R_FAILED(romfsInit()))
		return false;
	s_romfsUp = true;

	s_socBuf = (u32 *)memalign(0x1000, SOC_BUFFER_SIZE);
	if (!s_socBuf) {
		romfsExit();
		s_romfsUp = false;
		return false;
	}

	if (R_FAILED(socInit(s_socBuf, SOC_BUFFER_SIZE))) {
		free(s_socBuf);
		s_socBuf = NULL;
		romfsExit();
		s_romfsUp = false;
		return false;
	}
	s_socUp = true;

	// am:net is in cia/apsis.rsf's service list, so this is expected to succeed on a
	// CIA build. It will not on a bare .3dsx without elevated services, which is
	// exactly the case the greyed-out menu entry exists for.
	if (R_FAILED(amInit())) {
		socExit();
		s_socUp = false;
		free(s_socBuf);
		s_socBuf = NULL;
		romfsExit();
		s_romfsUp = false;
		return false;
	}
	s_amUp = true;

	curl_global_init(CURL_GLOBAL_DEFAULT);

	s_available   = true;
	s_state       = UPDATE_IDLE;
	s_latest[0]   = '\0';
	s_assetUrl[0] = '\0';
	setMessage("");
	return true;
}

void updaterExit(void)
{
	reapWorker();

	if (s_available)
		curl_global_cleanup();

	if (s_amUp)    { amExit();       s_amUp    = false; }
	if (s_socUp)   { socExit();      s_socUp   = false; }
	if (s_socBuf)  { free(s_socBuf); s_socBuf  = NULL;  }
	if (s_romfsUp) { romfsExit();    s_romfsUp = false; }

	s_available = false;
}

bool updaterAvailable(void)
{
	return s_available;
}

void updaterStartCheck(void)
{
	if (!s_available)
		return;

	const UpdateState now = s_state;
	if (now == UPDATE_CHECKING || now == UPDATE_DOWNLOADING ||
	    now == UPDATE_INSTALLING || now == UPDATE_DONE)
		return;

	startWorker(JOB_CHECK);
}

void updaterStartInstall(void)
{
	if (!s_available || s_state != UPDATE_AVAILABLE)
		return;

	startWorker(JOB_INSTALL);
}

UpdateState updaterState(void)
{
	return s_state;
}

bool updaterBusy(void)
{
	const UpdateState now = s_state;
	return now == UPDATE_CHECKING || now == UPDATE_DOWNLOADING || now == UPDATE_INSTALLING;
}

const char *updaterMessage(void)
{
	return s_msg;
}

int updaterProgress(void)
{
	return s_progress;
}

const char *updaterLatestVersion(void)
{
	return s_latest;
}

void updaterRelaunch(void)
{
	if (s_state != UPDATE_DONE)
		return;

	// Sets the target and returns; the jump itself happens when the app exits, so the
	// caller has to fall out of its main loop straight after this. By then the title on
	// the SD card is the new build, which is what comes back.
	aptSetChainloaderToSelf();
}
