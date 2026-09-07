// APSIS — the flight bottom screen. P20.
//
// steve asked for this in one sentence on 2026-08-24: *"I want that to be in flight. I want
// the bottom screen to monitor the fuel, the electricity."* This is that screen, and it is a
// separate file rather than another eight hundred lines of scene/world.c because it is the
// one part of flight that has nothing to do with the simulation — it takes a struct of
// numbers somebody else measured and turns them into rectangles.
//
// WHAT THIS REPLACES, AND WHY THAT WAS A DECISION
// ------------------------------------------------
// Until P20 the flight bottom screen was a libctru TEXT CONSOLE carrying sixteen rows of
// developer telemetry — throttle, thrust, TWR, rho, drag, heat, plume, group counts, gimbal,
// the manoeuvre node. That is a debugger, not a game, and steve's brief for this run is
// explicitly "make it look like a game that's been on the Apple App Store".
//
// The telemetry is NOT deleted. It is behind `APSIS_HUD_DEBUG` in source/main.c: build with
// it and the console comes back exactly as it was, which is what any future measurement pass
// wants. The shipping build does not print it, and therefore does not need the console at
// all, which is why worldDraw can hold the graphical bottom target for the whole scene.
//
// The four numbers that were only visible on that console and are worth a player seeing —
// altitude, vertical speed, orbital speed and thrust-to-weight — are on this HUD as text.
// Everything else the console printed was a probe reading.
//
// WHY BARS AND NOT NUMBERS
// -------------------------
// Fuel and charge are both "how much is left", which is a question a bar answers at a glance
// and a percentage answers after reading. Both get a bar AND their percentage, because a
// player planning a burn wants the number and a player flying wants the shape. Throttle gets
// a bar alone: it is a command, not a reserve, and the player already knows what they set.
//
// A CRAFT WITH NO BATTERY DOES NOT SHOW AN EMPTY POWER BAR
// --------------------------------------------------------
// It shows the bar greyed with "NO BATTERY" across it. An empty gauge means "you have spent
// this and it is gone", which is a lie about a rocket that never had one — and it is exactly
// the lie that would make a player think their solar panel was broken.

#pragma once

#include <stdbool.h>

#include "gfx/vertex.h"

// DOCKING (P20) — the three values `dock_state` may take. See the field for what each means.
#define HUD_DOCK_NONE      0
#define HUD_DOCK_CAPTURED  1
#define HUD_DOCK_JOINED    2

// Everything the HUD draws, gathered by the caller in one place so this module never asks
// the world a question. Frozen at the top of a frame, which also means the panel and the
// text passes below cannot disagree about what they are describing.
typedef struct {
	float fuel;          // 0..1 of the tanks, 0 for a craft with none
	bool  has_fuel;      // false when the craft has no tanks at all
	float charge;        // 0..1 of the batteries
	bool  has_battery;   // false when the craft has no batteries at all
	float power_net;     // watts into (+) or out of (-) the bank
	float exposure;      // 0..1 sunlight on the panels
	bool  powered;       // false only for an uncrewed craft whose bus has gone dark
	float throttle;      // 0..1 as the player set it
	float altitude;      // metres above the reference radius
	float vspeed;        // m/s, positive up
	float speed;         // m/s, orbital
	float twr;           // thrust to weight, 0 with the engines off
	float mass;          // kg, dry plus what is left in the tanks
	float heat;          // kelvin, the skin temperature the entry model is tracking
	bool  rcs_on;
	// LANDING GEAR (P20). Two fields and not one, deliberately: `legs_on` is what the
	// player COMMANDED and `leg_frac` is how far the airframe has actually got. The gap
	// between them is the only thing that separates gear still swinging out from gear
	// whose animation is not running, and a single bool would have hidden exactly that.
	bool  has_legs;      // false when the craft carries no leg part at all
	bool  legs_on;       // the commanded state: down (true) or up (false)
	float leg_frac;      // 0..1 actual extension, so a moving gear reads differently
	// DOCKING (P20). The magnet in scene/world.c captures, pulls and welds entirely on its
	// own and used to say nothing at all: two craft drifted together, the halves snapped into
	// one, and the only evidence was the part count changing. This is the whole feedback —
	// three states, and the same three the mechanism itself has.
	//
	//   HUD_DOCK_NONE     nothing in range, or the pair is not the craft being flown
	//   HUD_DOCK_CAPTURED the magnet has hold and is pulling the ports together
	//   HUD_DOCK_JOINED   the weld took, shown for a few seconds and then gone
	//
	// An int and not two bools because the states are exclusive and ordered, and because the
	// dirty digest has to hash it: one value that cannot be half-set.
	int   dock_state;
	// EVA (P23). Three separate facts, because the footer says a different thing for each
	// and collapsing them would make one of the three unreachable:
	//
	//   eva_on      the crew are outside the craft, walking
	//   eva_board   ...and they are close enough to climb back in
	//   eva_denied  a SELECT+B press was REFUSED this second — no crew, not landed, or too
	//               far from the hatch. A latch set by the press, not a live condition; see
	//               s_evaDenied in scene/world.c for why a live one would be useless.
	bool  eva_on;
	bool  eva_board;
	bool  eva_denied;
	int   warp;          // time-warp level, 0 for real time
	int   parts;         // parts still attached to the active body; 0 hides the readout
	const char *body;    // the primary's name, e.g. "EARTH"
} FlightHud;

// The filled quads: panels, gauge troughs, gauge fills, the frame. Emitted against the ATLAS
// texture (they are all the flat white cell, tinted), so the caller draws them BEFORE
// binding the font. Returns the vertex count written, stopping cleanly at `max`.
int flightHudPanels(const FlightHud *h, Vertex *out, int max);

// The labels and readouts, against the FONT texture. `cells` receives the number of glyph
// cells emitted, for the metrics fill estimate — the same accounting every other text pass
// in the project does. Returns the vertex count written.
int flightHudText(const FlightHud *h, Vertex *out, int max, unsigned *cells);
