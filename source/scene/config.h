// APSIS — the settings store. 13.x.
//
// One file, sdmc:/apsis/config.txt, one line per setting, written on change and read at
// boot. Deliberately tiny: it holds exactly the settings that DO something — sound
// volume today — and grows only when another real one exists. A settings screen full of
// switches wired to nothing would be worse than no switches.

#pragma once

#include <stdbool.h>

// Read sdmc:/apsis/config.txt if it exists. Called once from the title's init; every
// value defaults sanely when the file is absent or malformed.
void configLoad(void);

// Master sound volume, 0..1.
float configVolume(void);

// Set the volume, apply it to the mixer immediately, and persist it. Clamps to 0..1.
void configSetVolume(float v);

// The frame-time overlay, drawn over the flight scene while playing. Default OFF:
// it is an instrument for measuring the game, not a feature of it, and a player
// who never asked for it should never see it.
bool configMetrics(void);

// Set the overlay switch and persist it.
void configSetMetrics(bool on);

// Exhaust plume quads behind running engines. Default ON — this is the one
// graphics toggle that trades real fill rate (the GPU's scarcest resource here,
// see debug/metrics.h) for a visual the player can live without.
bool configParticles(void);

// Set the plume switch and persist it.
void configSetParticles(bool on);

// P22 — the predicted-trajectory line and its Ap/Pe markers, drawn over the planet in
// flight. Default ON, because a 2D orbital game without a conic to aim at is a guessing
// game. It is a setting rather than a fixture because it is also the single most
// expensive line layer in the flight scene, and because a player who wants the view
// unobstructed for a screenshot has nowhere else to turn it off.
bool configTrajectory(void);

// Set the trajectory switch and persist it.
void configSetTrajectory(bool on);
