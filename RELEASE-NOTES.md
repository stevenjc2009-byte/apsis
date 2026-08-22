# APSIS 1.2.0 — release notes

**Downloads:** `apsis.cia` (install with FBI) or `apsis.3dsx` (Homebrew Launcher).
Both are the same game.

<https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.2.0>

![QR code for the apsis.cia download](gfx/qr.png)

The QR encodes the `apsis.cia` download link exactly — scan it with FBI's *Remote
Install → Scan QR Code* to pull the title straight onto the console over Wi-Fi.
Running 1.1.0 or later? Just press **UPDATE** on the title screen.

## The rocket can now come home, and meet itself

Six waves land in this release:

- **Parachutes and landing legs.** `parachute_small` (150 m² canopy: drogue at a
  quarter area, full canopy 2.5 s later) and `legs_small` (each foot reaches
  0.8 m below the part on a near-critically damped spring). Deployment is gated,
  not queued — refused at or above 300 km or 250 m/s, so ascent staging is always
  a no-op. Chute drag feeds reentry heating through the same drag path as the
  hull; the stage button asks packed chutes to open after a separation;
  SELECT+X toggles the legs.
- **Docking ports with magnetic capture.** Two craft join when each has an
  undocked port face pointing at the other within 3 m and closing under 1 m/s.
  Capture starts a soft weld — about a quarter second of bleeding toward the
  common momentum while the magnets close the gap — then the smaller craft's
  sections become part of the larger one, fuel included. Docks survive saving:
  `world.sav` records which ports are joined, version unchanged. To undock, fire
  the decoupler chain that separates the halves.
- **Celestial rules and trajectory markers.** The Sun kills: inside twice its
  photospheric radius a craft sheds one join per frame through the ordinary
  burn-up machinery (~2 s regardless of size). Gas giants would crush below
  their cloud tops (the fields are live and tested; no giant ships yet). Deaths
  log as tags — SOLAR HEAT, CRUSHED IN THE ATMOSPHERE — never achievements. And
  conics grow Ap/Pe rings plus the SOI hand-off marker, labelled in flight.
- **A sense of place.** Launches happen from a concrete pad with a lattice
  service tower (18 m clearance off the ascent line), sampled against the real
  terrain and lit by the same day/night term. The builder's canvas hangs inside
  a quiet VAB interior — wall bands, girders, a roof losing light in three steps.
- **Plasma shock stack and parallax starfield.** Three translucent quads step
  back along −velocity when a body crosses the glow threshold, igniting where
  the fireball does and answering to the PARTICLES switch. Twelve brighter stars
  drift nearer than the tiled field, in the same draw call.
- **Editor zoom and pan.** The build canvas zooms 6–24 px per metre (√2 per tap
  on + / − at its bottom-right edge); dragging empty canvas pans. No pinch: the
  resistive panel reports one point, so pinch would be theatre. Browser cells
  now name their parts, truncated honestly to whole glyphs.

Host test suite on this tree: **2,711 passed / 0 failed**. Device build:
**0 warnings**.

## Install

- **CIA**: copy `apsis.cia` to the SD card and install with FBI, or scan `qr.png`
  with FBI's Remote Install. Running 1.1.0 or later? Press **UPDATE** on the
  title screen and the console fetches this release itself.
- **3dsx**: copy `apsis.3dsx` to `sdmc:/3ds/` and launch from the Homebrew
  Launcher.

## What has not been verified

- Parachute feel, leg stiffness on real regolith, docking capture at frame rate,
  and the plasma stack's look on the actual screen are host- and Azahar-measured
  but not yet soaked on hardware; `HARDWARE-TESTS.md` lists what a console still
  has to answer.
- The self-updater's download-and-install path (since 1.0.2) still has never run
  end-to-end on a console with signature patches; this release is its next chance.
- Known, deliberate: Phobos's SOI lies inside Phobos; SOI crossings under heavy
  warp can be late by one warped frame.

Full detail in [CHANGELOG.md](CHANGELOG.md).
