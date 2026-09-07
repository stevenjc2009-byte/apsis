// APSIS — the flight bottom screen. P20. See flighthud.h for what this is and why.

#include "scene/flighthud.h"

#include <math.h>    // P24: isfinite, for hudSanitised below
#include <stdio.h>
#include <string.h>

#include "gfx/screen.h"
#include "gfx/text.h"
#include "gfx/uidraw.h"

// BRANDING.md's palette as 0..1 floats, the same six scene/title.c takes and in the same
// form. Restated rather than shared because there is still no gfx/palette.h and inventing
// one to serve two callers would be a refactor of title.c that nobody asked for; if a third
// scene needs them, that is the moment it earns its own header.
#define VOID_R      0.024f
#define VOID_G      0.039f
#define VOID_B      0.078f
#define HAZE_R      0.055f
#define HAZE_G      0.082f
#define HAZE_B      0.149f
#define STAR_R      0.910f
#define STAR_G      0.941f
#define STAR_B      1.000f
#define ORBIT_R     0.247f
#define ORBIT_G     0.816f
#define ORBIT_B     0.788f
#define SHADE_R     0.541f
#define SHADE_G     0.573f
#define SHADE_B     0.620f
#define HAZARD_R    0.941f
#define HAZARD_G    0.706f
#define HAZARD_B    0.161f
// P24, wave 7: was drifted toward pure red; restated to match BRANDING.md's Alert #E5484D.
#define ALERT_R     0.898f
#define ALERT_G     0.282f
#define ALERT_B     0.302f

// THE LAYOUT, in the touch panel's coordinates — origin top left, +y down — because that is
// what UiRect and textDraw both take and because the next thing this screen grows is a
// button, which will want to hit-test in the same numbers.
//
// 320 x 240, and it is laid out as four horizontal bands so that nothing has to be centred
// against anything else: a header, two gauges, the throttle, and a block of readouts. Every
// number below is a multiple of 2 so the whole thing still lands on whole pixels if it is
// ever drawn at half scale.
#define PAD          8.0f
#define GAUGE_X     12.0f
#define GAUGE_W    296.0f

#define HEAD_Y       6.0f
#define HEAD_H      26.0f

#define FUEL_LBL_Y  40.0f
#define FUEL_BAR_Y  54.0f
#define POWER_LBL_Y 82.0f
#define POWER_BAR_Y 96.0f
#define BAR_H       20.0f

#define THR_LBL_Y  124.0f
#define THR_BAR_Y  138.0f
#define THR_H       14.0f

#define READ_Y     162.0f
#define READ_STEP   16.0f
#define READ_L_X    16.0f
#define READ_R_X   168.0f

#define FOOT_Y     216.0f
#define FOOT_H      18.0f

// The trough is drawn at full width and the fill on top of it, rather than the fill being
// drawn beside an unfilled remainder. Two rectangles either way, but this one cannot leave a
// seam when the fill rounds to a fractional pixel — and a gauge with a hairline gap in it
// at 40% looks like a rendering bug rather than like 40%.
static int pushBar(float y, float h, float frac,
                   float fr, float fg, float fb,
                   Vertex *out, int max, int *n)
{
	const UiRect trough = { GAUGE_X, y, GAUGE_W, h };
	*n += uiDrawRect(&trough, APSIS_BOT_H, SHADE_R, SHADE_G, SHADE_B, 0.22f,
	                 &out[*n], max - *n);

	if (frac > 0.0f) {
		const float f = frac > 1.0f ? 1.0f : frac;
		const UiRect fill = { GAUGE_X, y, GAUGE_W * f, h };
		*n += uiDrawRect(&fill, APSIS_BOT_H, fr, fg, fb, 0.92f, &out[*n], max - *n);
	}

	// A one-pixel outline, always, INCLUDING on an empty bar. It is what stops a gauge at
	// zero from disappearing into the panel behind it — a player has to be able to see that
	// the tank is empty, which is a different message from the tank not being there.
	*n += uiDrawOutline(&trough, 1.0f, APSIS_BOT_H,
	                    SHADE_R, SHADE_G, SHADE_B, 0.55f, &out[*n], max - *n);
	return *n;
}

// P24, wave 6 — EVERY FLOAT THIS FILE READS IS MADE FINITE ONCE, AT THE BOUNDARY, BEFORE
// ANYTHING CASTS IT OR MULTIPLIES A BAR WIDTH BY IT.
//
// flightHudText casts six of these straight to int for its readouts — `(int)h->altitude`,
// `(int)h->speed`, `(int)h->vspeed`, `(int)h->mass`, `(int)h->heat`, and the two percentage
// forms `(int)(x * 100.0f + 0.5f)`. Casting a NaN or an infinity to int is undefined
// behaviour: on ARM it does not trap, it yields a garbage integer, and the visible result is
// a fuel or power readout showing an impossible number on the very screen steve asked for to
// "monitor the fuel, the electricity". flightHudPanels has the matching problem in the other
// direction — a NaN fraction becomes a NaN gauge width and then a NaN vertex.
//
// Doing it here rather than at each of the two dozen use sites means one guard covers every
// present and future reader, and the readers below stay legible. Zero is the right
// substitute for all of them: every field is a magnitude or a 0..1 fraction whose zero is a
// meaningful, honest "nothing", so a broken value reads as a dead gauge rather than as a
// plausible wrong number a player might fly on.
static float hudFinite(float v)
{
	return isfinite(v) ? v : 0.0f;
}

static FlightHud hudSanitised(const FlightHud *h)
{
	FlightHud s = *h;

	s.fuel      = hudFinite(s.fuel);
	s.charge    = hudFinite(s.charge);
	s.power_net = hudFinite(s.power_net);
	s.exposure  = hudFinite(s.exposure);
	s.throttle  = hudFinite(s.throttle);
	s.altitude  = hudFinite(s.altitude);
	s.vspeed    = hudFinite(s.vspeed);
	s.speed     = hudFinite(s.speed);
	s.twr       = hudFinite(s.twr);
	s.mass      = hudFinite(s.mass);
	s.heat      = hudFinite(s.heat);
	s.leg_frac  = hudFinite(s.leg_frac);

	return s;
}

int flightHudPanels(const FlightHud *h, Vertex *out, int max)
{
	if (!h)
		return 0;

	// P24: see hudSanitised. Everything below reads the local copy.
	const FlightHud sane = hudSanitised(h);
	h = &sane;

	int n = 0;

	// The ground the whole screen sits on. Opaque, because the bottom target is not cleared
	// to anything meaningful between scenes and a translucent HUD over stale editor pixels
	// is the failure mode that would only show on the first frame after a launch.
	const UiRect page = { 0.0f, 0.0f, (float)APSIS_BOT_W, (float)APSIS_BOT_H };
	n += uiDrawRect(&page, APSIS_BOT_H, VOID_R, VOID_G, VOID_B, 1.0f, &out[n], max - n);

	const UiRect head = { PAD, HEAD_Y, (float)APSIS_BOT_W - PAD * 2.0f, HEAD_H };
	n += uiDrawRect(&head, APSIS_BOT_H, HAZE_R, HAZE_G, HAZE_B, 1.0f, &out[n], max - n);

	// FUEL. Amber, which is BRANDING.md's hazard colour, and it is the right one here for
	// the reason rule 3 gives: propellant is the thing that runs out and ends the flight.
	// It does NOT change colour when it gets low — a gauge that only turns amber near empty
	// has taught the player to ignore it the rest of the time.
	pushBar(FUEL_BAR_Y, BAR_H, h->has_fuel ? h->fuel : 0.0f,
	        HAZARD_R, HAZARD_G, HAZARD_B, out, max, &n);

	// POWER. Orbit teal, which is the instrumentation colour — and deliberately not amber,
	// so that a glance can tell the two gauges apart without reading either label. A craft
	// with no battery gets no fill at all; the "NO BATTERY" legend in the text pass is what
	// explains the empty trough.
	pushBar(POWER_BAR_Y, BAR_H, h->has_battery ? h->charge : 0.0f,
	        ORBIT_R, ORBIT_G, ORBIT_B, out, max, &n);

	// The bus-dark warning, drawn as a red wash OVER the power gauge rather than beside it.
	// It is the one state on this screen the player has to notice rather than read, and it
	// is a fact about the power system, so it belongs on the power system's own gauge.
	if (!h->powered) {
		const UiRect warn = { GAUGE_X, POWER_BAR_Y, GAUGE_W, BAR_H };
		n += uiDrawRect(&warn, APSIS_BOT_H, ALERT_R, ALERT_G, ALERT_B, 0.35f,
		                &out[n], max - n);
	}

	pushBar(THR_BAR_Y, THR_H, h->throttle, STAR_R, STAR_G, STAR_B, out, max, &n);

	const UiRect foot = { PAD, FOOT_Y, (float)APSIS_BOT_W - PAD * 2.0f, FOOT_H };
	n += uiDrawRect(&foot, APSIS_BOT_H, HAZE_R, HAZE_G, HAZE_B, 1.0f, &out[n], max - n);

	return n;
}

// One line of text, tallied. Every caller below wants the same four constants and the same
// two bookkeeping updates, and writing them out eleven times is eleven chances to forget the
// cell count that the metrics fill estimate is built on.
static void pushText(const char *s, float x, float y, float scale,
                     float cr, float cg, float cb, float ca,
                     Vertex *out, int max, int *n, unsigned *cells)
{
	const int before = *n;
	*n += textDraw(s, x, y, scale, APSIS_BOT_H, cr, cg, cb, ca, &out[*n], max - *n);
	*cells += (unsigned)((*n - before) / 6);
}

int flightHudText(const FlightHud *h, Vertex *out, int max, unsigned *cells)
{
	if (!h)
		return 0;

	// P24: see hudSanitised. This is the function with the `(int)` casts in it, so it is the
	// one that would have been undefined behaviour rather than merely a wrong-looking gauge.
	const FlightHud sane = hudSanitised(h);
	h = &sane;

	int      n = 0;
	unsigned c = 0;
	char     buf[48];

	// -- the header: where you are, and how fast time is running ---------------------
	pushText(h->body ? h->body : "SPACE", PAD + 6.0f, HEAD_Y + 5.0f, 2.0f,
	         STAR_R, STAR_G, STAR_B, 1.0f, out, max, &n, &c);

	if (h->warp > 0) {
		// Right-aligned off textWidth rather than off a guessed column, because the string
		// is one to three glyphs longer depending on the level and a fixed x would either
		// clip "x100000" or leave a gap at "x2".
		snprintf(buf, sizeof buf, "WARP x%d", h->warp);
		pushText(buf, (float)APSIS_BOT_W - PAD - 6.0f - textWidth(buf, 1.0f),
		         HEAD_Y + 9.0f, 1.0f, HAZARD_R, HAZARD_G, HAZARD_B, 1.0f,
		         out, max, &n, &c);
	} else if (h->parts > 0) {
		// The part count is the honest cheap answer to "what is still attached", and it is
		// the reading that MOVES when a decoupler fires — which is the one thing a player
		// needs confirmed at the instant they press the stage key.
		snprintf(buf, sizeof buf, "PARTS %d", h->parts);
		pushText(buf, (float)APSIS_BOT_W - PAD - 6.0f - textWidth(buf, 1.0f),
		         HEAD_Y + 9.0f, 1.0f, SHADE_R, SHADE_G, SHADE_B, 1.0f,
		         out, max, &n, &c);
	}

	// -- the two gauges -------------------------------------------------------------
	pushText("FUEL", GAUGE_X, FUEL_LBL_Y, 1.0f,
	         SHADE_R, SHADE_G, SHADE_B, 1.0f, out, max, &n, &c);
	if (h->has_fuel)
		snprintf(buf, sizeof buf, "%d%%", (int)(h->fuel * 100.0f + 0.5f));
	else
		snprintf(buf, sizeof buf, "NO TANKS");
	pushText(buf, GAUGE_X + GAUGE_W - textWidth(buf, 1.0f), FUEL_LBL_Y, 1.0f,
	         STAR_R, STAR_G, STAR_B, 1.0f, out, max, &n, &c);

	pushText("POWER", GAUGE_X, POWER_LBL_Y, 1.0f,
	         SHADE_R, SHADE_G, SHADE_B, 1.0f, out, max, &n, &c);
	if (h->has_battery) {
		// The net watts sit WITH the percentage, because the percentage alone cannot
		// distinguish a craft at 40% and charging from a craft at 40% and ten minutes from
		// dark. The sign is always printed, so the two cases differ by a character in a
		// fixed place rather than by a colour.
		snprintf(buf, sizeof buf, "%d%%  %+d W",
		         (int)(h->charge * 100.0f + 0.5f), (int)(h->power_net));
	} else {
		snprintf(buf, sizeof buf, "NO BATTERY");
	}
	pushText(buf, GAUGE_X + GAUGE_W - textWidth(buf, 1.0f), POWER_LBL_Y, 1.0f,
	         STAR_R, STAR_G, STAR_B, 1.0f, out, max, &n, &c);

	pushText("THROTTLE", GAUGE_X, THR_LBL_Y, 1.0f,
	         SHADE_R, SHADE_G, SHADE_B, 1.0f, out, max, &n, &c);
	snprintf(buf, sizeof buf, "%d%%", (int)(h->throttle * 100.0f + 0.5f));
	pushText(buf, GAUGE_X + GAUGE_W - textWidth(buf, 1.0f), THR_LBL_Y, 1.0f,
	         STAR_R, STAR_G, STAR_B, 1.0f, out, max, &n, &c);

	// -- the readouts ---------------------------------------------------------------
	//
	// Altitude switches to kilometres above 10 km. Below that a player is landing or
	// launching and wants metres; above it, four digits of metres is noise that changes
	// every frame. The switch is at 10 km rather than 1 km so the digit count only ever
	// falls when it changes, never rises.
	if (h->altitude >= 10000.0f || h->altitude <= -10000.0f)
		snprintf(buf, sizeof buf, "ALT  %.1f km", (double)(h->altitude / 1000.0f));
	else
		snprintf(buf, sizeof buf, "ALT  %d m", (int)h->altitude);
	pushText(buf, READ_L_X, READ_Y, 1.0f, STAR_R, STAR_G, STAR_B, 1.0f,
	         out, max, &n, &c);

	snprintf(buf, sizeof buf, "SPD  %d m/s", (int)h->speed);
	pushText(buf, READ_R_X, READ_Y, 1.0f, STAR_R, STAR_G, STAR_B, 1.0f,
	         out, max, &n, &c);

	// Signed, always, and that sign is the whole reading during a descent — an unsigned
	// vertical speed cannot tell a player whether their parachute has taken hold.
	snprintf(buf, sizeof buf, "V/S  %+d m/s", (int)h->vspeed);
	pushText(buf, READ_L_X, READ_Y + READ_STEP, 1.0f, STAR_R, STAR_G, STAR_B, 1.0f,
	         out, max, &n, &c);

	// TWR under 1.0 while the engines are lit means the rocket is not going up, which is
	// worth colouring. With the engines OFF the number is zero and means nothing, so it is
	// shown grey rather than being shown as an alarm.
	snprintf(buf, sizeof buf, "TWR  %.2f", (double)h->twr);
	{
		const bool lit  = h->throttle > 0.0f && h->twr > 0.0f;
		const bool weak = lit && h->twr < 1.0f;
		pushText(buf, READ_R_X, READ_Y + READ_STEP, 1.0f,
		         weak ? ALERT_R : (lit ? STAR_R : SHADE_R),
		         weak ? ALERT_G : (lit ? STAR_G : SHADE_G),
		         weak ? ALERT_B : (lit ? STAR_B : SHADE_B),
		         1.0f, out, max, &n, &c);
	}

	// A third row, and it exists partly because the band between the readouts and the footer
	// was empty and a HUD with a hole in it looks unfinished. Both numbers earn the space:
	// mass is what TWR is a ratio of and is the only way to watch a stage burn down, and skin
	// temperature is the entry model's own reading — the thing the player is managing when
	// they pick an entry angle.
	//
	// Tonnes above 1000 kg for the same reason altitude switches to kilometres: five digits
	// of kilograms changing every frame is noise.
	if (h->mass >= 1000.0f)
		snprintf(buf, sizeof buf, "MASS %.1f t", (double)(h->mass / 1000.0f));
	else
		snprintf(buf, sizeof buf, "MASS %d kg", (int)h->mass);
	pushText(buf, READ_L_X, READ_Y + READ_STEP * 2.0f, 1.0f,
	         STAR_R, STAR_G, STAR_B, 1.0f, out, max, &n, &c);

	// Amber past 800 K, which is where sim/heating.h starts glowing — so the colour change
	// and the glow on the top screen arrive together and mean the same thing.
	snprintf(buf, sizeof buf, "SKIN %d K", (int)h->heat);
	{
		const bool hot = h->heat >= 800.0f;
		pushText(buf, READ_R_X, READ_Y + READ_STEP * 2.0f, 1.0f,
		         hot ? HAZARD_R : SHADE_R, hot ? HAZARD_G : SHADE_G,
		         hot ? HAZARD_B : SHADE_B, 1.0f, out, max, &n, &c);
	}

	// -- the footer: the two states that are on or off ------------------------------
	//
	// EVA (P23) OUTRANKS EVERYTHING BELOW IT, including BUS DARK. That looks like the wrong
	// precedence for about a second and then does not: while the crew are outside, the
	// rocket's bus is not the thing the player is doing, and the one line they need is how to
	// get back in. A dark bus on a landed craft is also not an emergency — it is a rocket
	// sitting on the ground with its batteries flat.
	//
	// The REFUSAL comes first within that, because it is the answer to a button that was just
	// pressed and it lasts a second and a half. Everything else here is a state; this is a
	// reply, and a reply that loses to a state is a reply nobody sees.
	if (h->eva_denied) {
		pushText(h->eva_on ? "TOO FAR FROM THE HATCH" : "NO CREW ABOARD - CANNOT WALK",
		         PAD + 6.0f, FOOT_Y + 5.0f, 1.0f,
		         ALERT_R, ALERT_G, ALERT_B, 1.0f, out, max, &n, &c);
	} else if (h->eva_on) {
		// Two lines and not one, because "you may board" and "you may not yet" are the whole
		// of what a player standing outside needs to know, and a single line saying EVA would
		// leave them walking back and forth guessing where the radius is.
		pushText(h->eva_board ? "EVA - SELECT+B TO BOARD" : "EVA - WALK BACK TO THE CRAFT",
		         PAD + 6.0f, FOOT_Y + 5.0f, 1.0f,
		         h->eva_board ? ORBIT_R : HAZARD_R,
		         h->eva_board ? ORBIT_G : HAZARD_G,
		         h->eva_board ? ORBIT_B : HAZARD_B,
		         1.0f, out, max, &n, &c);
	} else if (!h->powered) {
		pushText("BUS DARK - NO CONTROL", PAD + 6.0f, FOOT_Y + 5.0f, 1.0f,
		         ALERT_R, ALERT_G, ALERT_B, 1.0f, out, max, &n, &c);
	} else if (h->dock_state != HUD_DOCK_NONE) {
		// DOCKING (P20). This TAKES the footer's left slot rather than finding a corner of
		// its own, and that is the point: while the magnet has hold, how much sun is on the
		// panels is not what the player needs to be reading. It is also the slot BUS DARK
		// already claims for exactly the same reason, so the precedence above is unchanged —
		// having no control at all still outranks a dock in progress.
		//
		// "HOLD STILL" and not "DOCKING": the pull gives up after eight weld times if the
		// pair never settles, and the single most common cause is the player still nudging
		// the translation keys. The line is the instruction, not the status.
		const bool joined = h->dock_state == HUD_DOCK_JOINED;
		pushText(joined ? "DOCKED" : "DOCKING - HOLD STILL",
		         PAD + 6.0f, FOOT_Y + 5.0f, 1.0f,
		         joined ? ORBIT_R : HAZARD_R,
		         joined ? ORBIT_G : HAZARD_G,
		         joined ? ORBIT_B : HAZARD_B,
		         1.0f, out, max, &n, &c);
	} else {
		// SUN is the number that explains the power gauge, so it lives on the same line as
		// the other power state rather than up beside the bar where it would compete with
		// the percentage for the same eye.
		snprintf(buf, sizeof buf, "SUN %d%%", (int)(h->exposure * 100.0f + 0.5f));
		pushText(buf, PAD + 6.0f, FOOT_Y + 5.0f, 1.0f,
		         h->exposure > 0.05f ? HAZARD_R : SHADE_R,
		         h->exposure > 0.05f ? HAZARD_G : SHADE_G,
		         h->exposure > 0.05f ? HAZARD_B : SHADE_B,
		         1.0f, out, max, &n, &c);
	}

	// The two toggles share the footer's right end, RCS outermost and the gear inboard of
	// it. Right-aligned off textWidth and stacked by measuring, not by a guessed column,
	// for the same reason the WARP readout is: "GEAR DOWN" and "GEAR UP" differ by two
	// glyphs and a fixed x would leave one of them either clipped or floating.
	float right = (float)APSIS_BOT_W - PAD - 6.0f;

	if (h->rcs_on) {
		const float w = textWidth("RCS", 1.0f);
		pushText("RCS", right - w, FOOT_Y + 5.0f, 1.0f,
		         ORBIT_R, ORBIT_G, ORBIT_B, 1.0f, out, max, &n, &c);
		right -= w + 8.0f;
	}

	// LANDING GEAR (P20). Shown only on a craft that HAS gear — on anything else the line
	// would be a permanently-off label taking up the one bit of footer that is left.
	//
	// Three states, because two would not be honest. `leg_frac` is the airframe's actual
	// extension and `legs_on` is the command, so gear that is running out reads MOVING in
	// hazard amber, gear that has arrived reads DOWN in the same blue RCS uses for "this
	// system is active", and gear commanded down that is not moving stays amber — which is
	// a fault the player can see rather than one they have to infer from the craft sinking
	// into the pad.
	if (h->has_legs) {
		const bool  down = h->leg_frac >= 0.999f;
		const bool  up   = h->leg_frac <= 0.001f;
		const char *lbl  = down ? "GEAR DOWN" : (up ? "GEAR UP" : "GEAR ...");
		const bool  lit  = h->legs_on || !up;
		pushText(lbl, right - textWidth(lbl, 1.0f), FOOT_Y + 5.0f, 1.0f,
		         down ? ORBIT_R : (lit ? HAZARD_R : SHADE_R),
		         down ? ORBIT_G : (lit ? HAZARD_G : SHADE_G),
		         down ? ORBIT_B : (lit ? HAZARD_B : SHADE_B),
		         1.0f, out, max, &n, &c);
	}

	if (cells)
		*cells = c;
	return n;
}
