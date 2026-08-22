# Changelog

All notable changes to APSIS. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/); versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- **LAUNCH button in the builder** (top-right of the bottom screen): tap it and the
  craft on the canvas is saved to the active slot and flown immediately — no detour
  through the title. The scene hands over only when the save has COMPLETED, because
  worldInit reads the file back from SD; a failed save refuses to fly rather than
  launching the previous build, and an empty canvas saves header-only, which reads
  back as no craft — so LAUNCH from a blank canvas flies the demo stack on the pad.
  The handover lands on the drawn launchpad: the pad geometry and the spawn plant
  share one PAD_ANGLE constant, the slab's top face is exactly the surface the
  physics plants on, and the camera opens a ~100 m window framing rocket, slab and
  service tower.

### Fixed

- **Saves failed with the amber toast on any card without `sdmc:/apsis/worlds/`.**
  The write-retry paths in craftstore.c and worldstore.c only ever re-created
  `sdmc:/apsis` after a failed fopen, but since 13.x every save lives two levels
  deeper at `worlds/wN/`, and 3DS mkdir does not create parents. slotsCreate and
  slotsMigrateLegacy had the same single-level mkdir, so migration itself silently
  did nothing on those cards. All four now go through one `slotsEnsureDir()` that
  builds root, parent and slot in order; proven end-to-end in Azahar on a card
  where no worlds/ tree existed (LAUNCH tap → directories created → save OK →
  flight world).
- **Flight's telemetry console rendered as noise after any visit to the builder or
  title.** screenInitBottomTarget turns the bottom screen into a C3D render target
  and re-enables double buffering, but nothing ever undid it: consoleInit's cached
  framebuffer pointer went stale, printf wrote into memory nobody scans out (the
  confetti half of the panel) while C3D kept presenting the last editor frame
  (the frozen-UI other half). New `screenExitBottomTarget()` is the symmetric undo —
  target deleted, single-buffered, console format restored and consoleInit re-run so
  the cached pointer is current. main.c calls it on both world entries (TITLE_FLY
  and LAUNCH), which also repairs FLY-from-title, broken the same way since 1.1.0.

## [1.4.0] - 2026-08-22

### Added

- **Part-sheet art pass 2 — sprites rebuilt from a drawing toolkit, not one ramp.**
  `tools/gen_atlas.py` no longer fills every family from the same horizontal gradient;
  it now composes four primitives per family the way the hardware itself is assembled.
  `sheen_band()` draws metal as one strong off-centre highlight band whose falloff
  sinks all the way to HULL_DARK at the silhouette edges; `vertical_gradient()` keeps
  the four-stop top-lit falloff multiplied over it; `ellipse_cap()` ends every
  pressurised cylinder in a shallow domed face plus a crisp one-texel seam arc;
  `ribbed_bell()` paints nozzles with centre-line glow, circumferential stiffener
  rings and cooling channels that radiate WITH the flare instead of staying vertical
  columns. Engines are drawn as the three-segment assembly they are — bolted mount
  plate with a row of bolt dots, machinery deck carrying turbopump dome plus offset
  pump hump, dark throat, then the bell finished with an inner-exit shadow and lit
  exit lip — with per-tier proportions in `ENGINE_TIERS`, so bigger engines spend
  proportionally less height on plate and more on bell: a longer-winded Condor, not a
  scaled-up Kestrel. Silhouettes gained curvature without breaking the sprite-subset-
  of-collision-hull invariant: `engine_profile()` bends each bell's outline inside its
  hull trapezoid (late flare), and `nose_profile()` closes the cone with an ogive over
  a straight stacking skirt, both enforced per supersample during rasterisation.
  tank_wide reads as two stacked drums via its mid-height weld bead (groove plus lit
  bead, on any cylinder ≥ 24 rows); tank_tiny stays a clean single band. The decoupler,
  RCS block, parachute, legs and docking port keep their geometry but wear the same
  material treatment through the shared palette. Atlas dimensions are unchanged
  (512×256 atlas, 232-row parts blob) and output remains byte-reproducible under
  `--check`; device build is warning-free and the host suite stays at 2724 passed /
  0 failed.

### Fixed

- **Main-menu bottom screen glitched for ~0.5 s every few seconds.**
  The instrument's own console readout was painting into the live LCD.
  `consoleInit` caches its framebuffer as a plain pointer while the bottom
  screen is still single-buffered (screen.c); when the title scene takes that
  screen as its C3D render target via `screenInitBottomTarget`, bottom double
  buffering comes back on and the cached pointer silently becomes one of the
  two LCD buffers citro3d's display transfers alternate between. The recurring
  `metricsPrint` (every ~0.5 s) then wrote changed digits straight into it:
  whenever that buffer happened to be the one being scanned out, console
  glyph cells flashed over the menu for a frame or two until the buffer's next
  transfer wiped them. Bottom screen ONLY (the top never receives console
  output), periodic, and unaffected by the earlier CSV-worker fix because it
  was never an SD-write problem at all. It does not reproduce under Azahar,
  which snapshots each framebuffer at swap time - only real scanout catches
  mid-scan writes, which is why steve saw it and the automated bursts did not.
  Fix: main.c gates the one recurring print on `!title`, exactly like the
  world-readout block already did; measurement itself is unchanged and
  frames.csv keeps flowing. Full RCA: wiki/apsis/agents/menu-glitch-rca.md.

## [1.3.0] - 2026-08-22

### Added

- **Landing legs look like landing legs — and are seen to deploy (P14).** The
  SELECT+X chord used to flip a bool no renderer ever read: a "deployed" lander was
  pixel-for-pixel identical to a packed one, and `MECH_LEG_REACH` existed only inside
  the solver. Legs now carry a continuous extension fraction, advanced once per frame
  by new pure `mechLegStep` in `sim/mechanics.{c,h}` toward whatever `legs_out`
  commands: cruise at 1.5 fractions/s outside the last quarter of travel, uniform
  deceleration to zero speed exactly at the end stop inside it (springs do not stop
  instantly, so neither does the actuator winding them), total trip `(1 +
  MECH_LEG_EASE) / MECH_LEG_RATE = 0.833 s` either way. Arrival is a branch rather
  than an asymptote — the step that would cross an end stop returns the stop itself,
  so callers compare against literal 0/1 — and a non-positive dt moves nothing, so a
  paused frame cannot animate. One fraction per body, not per leg part, for the same
  reason `legs_out` is one switch (`phys/craftbody.h`); it lives on the stepped body,
  so rails bodies hold their pose and a split half starts packed like it starts its
  chute. In flight (`scene/world.c`, banner LEG DEPLOY (P14)) every extended leg part
  grows real geometry in the parts' span — two struts from its hull-bottom corners to
  splayed feet plus one pad per foot, flat ATLAS_WHITE quads in BRANDING.md's Hull
  shade/dark mechanism tones — culled by one viewport circle per leg and budgeted as
  `LEG_DEPLOY_MAX_VERTS`. The feet sit at
  `±MECH_LEG_SPREAD · half_w · f, hull bottom − MECH_LEG_REACH · f` part-local, and
  the physics contact point rides the SAME fraction: `craftbody.c` slides its cached
  fully-deployed foot back to the hinge and out again by `leg_frac`, so at any moment
  the spring-damper pushes exactly where the pads on screen touch. One contact per leg
  part, unchanged — the central point is the exact resultant of the symmetric drawn
  pair, so the tuned 320 kN/m + 18 kN·s/m landing behaviour is untouched. The editor
  (`scene/editor.c`, banner LEG PREVIEW (P14)) draws the identical full-extension pose
  ghosted at 35% alpha beside every placed leg part, from the same two constants and
  the same hull scan, so builders see where the feet will reach before committing;
  the worst all-legs editor frame re-counted to 6,222 vertices and
  `MAX_VERTS_ATLAS` moves 4,096 → **8,192** rather than pretend the old budget stood.
  Pinned by 13 new assertions in tests/test_mechanics.c: cruise rate both directions,
  the ease profile hand-computed at remain 0.10, strictly shrinking deltas near the
  stop, exact arrival inside the expected 45–53 substep window for deploy AND retract,
  [0..1] held across five dt scales from warp frames to slow motion, and exact holds
  at both stops.

- **Part sprites redrawn at double resolution (16 texels/metre).** Every generated
  part sprite in `tools/gen_atlas.py` was repainted from flat ramp-plus-nubs into
  SFS-style machined metal, and the whole parts atlas now rasterises at 16 texels
  per metre instead of 8 — sprite rectangles and `ATLAS_TEXELS_PER_METRE` move
  together out of the generator, so every world-space part size is exactly what it
  was; only the pixels doubled. Per family: tanks carry the cylinder ramp plus a
  faint four-stop vertical sheen, bright two-texel rim rings top and bottom and a
  weld seam at mid-height; engines are painted as hardware — mount plate, turbopump
  dome on its machinery deck, throat shadow, centreline-lit bell with cooling-
  channel grooves, inner-exit shadow ellipse and a lit exit lip; decouplers wear
  hazard yellow as a double ring flanking a dark centre seam; RCS nozzles moved to
  the edge centres they actually fire from; the parachute canister gained a domed
  packed-canopy cap; landing legs went structure-only (everything off the struts
  and foot pad is transparent) so they read as an A-frame instead of a rectangle;
  docking ports became concentric capture rings with alignment ticks. The parts
  region could not grow to fit the bigger rectangles — the host test pins the atlas
  at 512×256 with the star tile fixed at x=256 — so the packer changed from one
  id-ordered shelf to first-fit-decreasing (tallest sprite first, scanned against
  all open shelves); still fully deterministic, still byte-identical on re-run
  (`--check`), packing all fourteen sprites into 232 rows where plain id order
  needed 276. The blob grows 57,344 → 118,784 bytes of .rodata. Sampling: the atlas
  texture now magnifies NEAREST while keeping LINEAR minification — bilinear
  smoothing was what made zoomed-in parts mushy; zoomed-out craft keep anti-aliased
  edges, at the accepted cost of slight banding on the shared atmosphere column and
  plume falloff when they too are magnified.

### Fixed

- **Periodic ~0.5 s screen glitch on every scene, worst on the title menu.**
  The frames.csv logger wrote to the SD card from inside `metricsEndFrame` —
  an `fprintf` every frame and an `fflush` every 60 rows (metrics.c's old
  `LOG_FLUSH_FRAMES`) — all on the render thread, which main.c calls right
  after `screenEndFrame`. When one of those writes landed on an expensive
  card operation (cluster allocation or the SD controller's internal garbage
  collection) the frame loop stalled for hundreds of milliseconds, GPU
  submission stopped, and the panel showed stale content: a glitch every few
  seconds, matching the title console's "dropped 1 of 150" signature of one
  wall-clock stall past 25 ms per ~150 frames. The logger now buffers rows in
  a 2,048-row ring (~34 s of frames at full rate; ~516 KiB of .bss, kept out
  of the linear heap so the memory audit does not measure its own plumbing)
  that the render path only ever memcpy's into, and flushes from a worker
  thread — one thread per flush, craftstore.c's save-worker pattern including
  its documented zero-timeout-join pitfall — roughly every 10 s of samples.
  `metricsLogClose` joins any in-flight flush and drains the ring before
  `fclose`, so nothing buffered can be lost at exit; if the SD open fails,
  logging degrades to disabled exactly as before ("CSV FAILED" on the
  console). CSV output is byte-identical to the old logger's — same printf
  engine, same column order, tools/frame_stats.py unaffected. The readout's
  "CSV" tag grows into "CSV+LOST" only if the ring ever drops rows (SD dead
  for over 30 s of samples), so lost data announces itself without changing
  the file format.

## [1.2.0] - 2026-08-22

### Added

- **Build-canvas zoom and pan (P4), plus browser part labels.** The build canvas
  can now be zoomed (6–24 px per metre, √2 per tap) with a two-button cluster on
  its bottom-right edge, and panned by dragging empty canvas when no part is
  picked up — a gesture that previously did nothing, so no existing placement,
  move or detach path changed. Two-finger pinch is deliberately absent: the 3DS
  touch panel is resistive and single-touch, so any "pinch" would be theatre.
  The live view is one new datum-pixel pair — `s_viewX`/`s_viewY` in `scene/editor.c`
  — threaded through additive `canvasTouchToCraftAt` / `canvasCraftToScreenAt`
  helpers in `sim/canvasmap.{c,h}`; `s_cam.mpp` stays the only scale authority
  (`mpp_min`/`mpp_max` widened to the P4 range) and `s_cam.pos` never moves after
  init, because `cameraUp()` derives from it and would tilt the build as it slid —
  pan rides `partDrawBuild`'s origin argument instead. Zoom anchors the datum, pan
  is clamped so the datum can never leave the screen (and clears the regolith band,
  where the grid's horizontals stop and a parked datum's own axis line would be
  culled), snap radius stays metric at
  every zoom, and at the home view the mapping arithmetic reduces bit-for-bit to
  what shipped before (pinned by 16 new assertions in tests/test_canvasmap.c:
  datum pins, exact reduction and round trips at ppm 6/12/24). The part browser's
  grid cells gain a label band: the part name uppercased and truncated to whole
  glyphs that fit — no ellipsis exists in the ASCII-range font sheet, and none is
  improvised — plus a "2X4"-style size line only when both dimensions are whole
  metres and the text fits. The labels join MAX_VERTS_ATLAS's span, so the
  accounting was re-done with them in it: the gestures wave's worst editor frame
  is **2,382 vertices**, and `MAX_VERTS_ATLAS` moves from 2,048 to **4,096**
  rather than pretend a budget that had already been crossed was still standing.

- **Parachutes and landing legs (P6).** Two new utility parts: `parachute_small`
  (2.0 × 1.0 m, 60 kg, 150 m² canopy, bottom node only — nothing stacks above a
  chute) and `legs_small` (2.0 × 0.5 m, 120 kg, each deployed foot reaches 0.8 m
  below the part). Both declare themselves with one number each — `chute` and
  `legs` in `data/parts.txt` — following part.h's no-kind-field rule; the physics
  lives in new pure module `sim/mechanics.{c,h}`: a PACKED → DROGUE (quarter
  area) → FULL state machine whose drogue holds 2.5 s before the canopy comes out,
  and a per-foot spring-damper (320 kN/m + 18 kN·s/m, tuned near-critical for a
  light lander at the fixed 1/60 substep) that pushes straight up the local radial.
  Deployment is gated, not queued: below 300 km altitude (above every atmosphere
  in bodies.c, so the airspeed gate is the real one) and strictly under 250 m/s —
  derived from heating.h's glow-onset power budget of 6750 W/kg, which puts the
  reference hull's own drag power past glow only near 292 m/s at sea level. Chute
  drag folds into `craftBodyDrag`, so reentry heating sees an open canopy exactly
  as it sees hull drag. In flight: the stage button (A) asks any packed chute on
  the surviving body to open after a separation, SFS-style; landing legs toggle
  on the SELECT+X chord, edge-triggered like the RCS chord beside it. Forces are
  applied inside craftbody.c's per-substep field pass (banner-marked CHUTES/LEGS
  (P6)), sharing the density sample, the velocity rotate and the explicit-
  integration momentum clamp the 4.5 hull drag already pays for.
- **Docking ports (P7).** A new utility part, `docking_port` (1.0 × 0.5 m,
  60 kg, top and bottom nodes — it docks through either face), declaring itself
  with one number: `dock`, metres of magnetic capture reach per face, 3.0 as
  shipped. Two bodies dock when each has an undocked port face pointing at the
  other, they are inside that range, and they are closing at under 1 m/s. Capture
  is not the merge: a soft weld first bleeds the pair toward their momentum-
  conserving common velocity with a 62.5 ms exponential (about a quarter second to
  effectively zero, so the eye reads a magnet and not a crash) while easing the
  remaining gap closed at up to 1 m/s, split inversely to mass; when the two are
  nearly touching and nearly still, new pure module `sim/docking.{c,h}` renumbers
  the smaller body's group into the larger's — never allocating an id, so eight
  groups in use weld to seven and CRAFT_GROUP_MAX holds — and rewrites the
  incoming section's craft-space offsets through the relative body transform, so
  the merged hull compiles exactly where the two craft physically met. Fuel
  crosses with the parts. The graft honours craft.h's parent-below-index rule
  (the craftfile parser enforces it too), which is what makes every dock survive
  its own save: undocking is simply firing the decoupler chain that separates the
  halves, and staging cuts the seam the magnets made without learning that docks
  exist. A pair that just undocked stays locked against instant re-capture until
  it has drifted beyond capture range once, and those links persist in
  `world.sav` as additive `link` lines — version unchanged, the islands
  precedent; a pre-docking save loads exactly as before. The flight scene's whole
  docking footprint is one banner-marked block (`// DOCKING (P7)`) after the SOI
  hand-off plus one call per save/load/fresh-world site.
- **A sense of place (P3).** Both scenes gained environment art, all flat
  `ATLAS_WHITE` quads off the existing atlas — no new textures. The builder's
  canvas now hangs in a VAB interior drawn behind its grid: one wall wash, a
  dado rail splitting two wall tones, five girders at fixed pixel columns, a
  roof chord, and a three-step vignette running back toward Void. The wall
  wash, dado, girders and roof chord are Hull-family grey at alpha ≤ 0.16 and
  the vignette is VOID itself darkening in three steps, so the grid stays the
  loudest layer either way (11 quads / 66 vertices; with this wave's art the
  worst editor frame re-counts to 1,922 of the 2,048-vertex budget — see the
  zoom-and-pan entry above for the gestures recount that follows it).
  Flight now spawns onto a concrete launch pad — flush-topped slab, deck lip,
  centre marking — with a lattice service tower beside it: mast, back rail,
  three cross-braces, a maintenance arm reaching over the deck and a Burn-
   orange beacon on top. Pad geometry is authored in pad-local metres, sampled
   against `terrainRadiusAt` per corner so it sits on the actual ground, lit by
   the same day/night term as the terrain, and gated by one `viewportAccepts`
   circle so frames flown anywhere else emit nothing (10 quads / 60 vertices,
   charged to MET_LAYER_TERRAIN by true shoelace area). The mast's inner face
   stands 18 m screen-right of the spawn datum — sixteen metres of lateral
   clearance on the ascent line — and the pad rides `adoptPrimary` like the
   terrain, so it marks the spawn site of whichever world is loaded.
- **Celestial rules (P8).** Three gaps between the system map and the flight
  model close together, all decided in new pure module `sim/celestial_rules`
  and only executed in scene/world.c's single banner-marked block near the
  heating logic. **The Sun kill:** bodies.h gains a class — `star`, `gas`,
  `cloud_top` and `kill_radius` per row — and the Sun ships star-classed with
  its kill radius at twice the photospheric radius; inside it a craft sheds
  one join per frame through 5.3's existing break machinery (the SAME
  `s_heatBreak` handshake a HEAT_BURNUP raises), which puts any craft
  buildable today under half a second and the 160-slot format cap at 2.7 s —
  the spec's "~2 s regardless of shields", delivered by reusing one
  destruction path rather than inventing a second. Rails are released first,
  because breakJoints skips conics and a doomed craft coasting on rails would
  otherwise sail through its own death sentence untouched. **Gas-giant
  pass-through:** gas-class rows have no surface to crash into — inside
  `cloud_top` a craft takes the row atmosphere's own heavy drag through
  craftbody.c's existing drag path, and below `kill_radius` it dies by
  pressure ("CRUSHED IN THE ATMOSPHERE"); solid rows keep every behaviour
  they had, and no shipping row is gas-classed yet (appending giants couples
  to worldsave.c's BODIES_COUNT-wide mission line, so it waits for the phase
  that owns content) — the fields are live, host-tested, and the recommended
  Jupiter/Saturn values are written where the table will take them.
  **Death reasons:** deaths are repeatable events, not achievements, so they
  ride the mission log RING as tags above the achievement bit-space (0x10+,
  one range test for the parser) via `missionLogDeath` — "SOLAR HEAT" and
  "CRUSHED IN THE ATMOSPHERE" come from celestial_rules itself, earned[]
  never sees them, scores never change, and a pre-P8 save loads exactly as
  before while a death-carrying save refuses loudly on an older build (the
  docks precedent). **Trajectory markers:** sim/trajectory.c gains pure
  marker maths — apoapsis at nu = PI on closed conics only, periapsis at
  nu = 0 always, and the SOI hand-off from cos(nu*) = (p/soi − 1)/e with the
  next crossing ahead chosen in travel direction, its side decided by the
  sign of dr/dnu — and gfx/trajdraw.c projects them into octagonal rings
  (Orbit cyan for the apses, Burn orange for the hand-off), culled per marker
  by the grown-rectangle test; altitude labels ("AP 142 KM") format beside
  the rings and ride the existing font span, so no extra bind and no extra
   draw call. Host suite 2581 → **2664 passed / 0 failed** (+83, red-checked:
   an off-by-one on the kill boundary produced exactly the boundary failure,
   a swapped crossing direction exactly the two crossing failures); device
   build clean, zero warnings.
- **Plasma shockwave and parallax starfield (P9).** Two reentry/sky effects,
  both built so their numbers come from the models they describe rather than from
  the drawing code. **Shock stack:** when a body crosses the glow threshold it now
  draws three stacked translucent quads (banner `// PLASMA (P9)` in world.c, next to
  the plume loop) stepping back along −velocity from exactly where 8.4's fireball is
  anchored — white-hot at the nose cooling to dull orange at the tail — with every
  offset and alpha computed in `sim/heating.{c,h}` (`heatingPlasmaOffset`,
  `heatingPlasmaAlpha`) so there is no second threshold: the stack ignites where the
  glow does and fades with `heatingGlow`'s same ramp. Emission is gated by
  `configParticles()` like the plumes, because pure fill with no information in it
  must answer to the one switch that buys fill back. **Near starfield:** the Phase-3
  sky gains a second DEPTH (banner `// STARFIELD (P9)`): twelve brighter sprites
  sampled from ATLAS_STAR and pushed into the SAME span as the tiled field (one bind,
  one draw call), drifting at STAR_NEAR_PARALLAX = 0.85× the tiled layer's
  metres-per-pixel — i.e. ~1.18 px per far-layer pixel, which is what "nearer" looks
  like — wrapped toroidally inside the screen rectangle so all twelve are on screen by
  construction. Layout is deterministic (fixed seed, distinct from the tile's so near
  sprites do not sit on far stars and flicker as the pair slides apart). The Phase-3
  "one layer, not two" decision is recorded as superseded for THIS shape only: a
  second full-screen blend stays rejected; a bounded dozen of point sprites costs less
  fill than one split quad of the layer below it.
  **Budget, measured:** plasma ≤3 quads = 18 verts worst case (gated, usually zero);
  near stars 12 × 6 = 72 verts on every flight frame by construction; total added
  **90 verts/frame worst case against the 120 allowed**. The tiled field keeps its own
  ≤36 claim per layer; MET_LAYER_STARS now reports up to 108 for the combined span and
  its pixel charge carries the sprites' own bounding squares (~≤450 px) instead of
  letting them hide under the screen charge; the plasma quads are charged into
  MET_LAYER_HEAT beside the fireball that leads them. MAX_VERTS grows by named terms
  PLASMA_MAX_VERTS + NEARSTAR_MAX_VERTS (~1.8 KB of linearAlloc).
  **Host tests:** new tests/test_pfx.c (+31 checks) pins the stack geometry (zero
  anchor offset at k = 0, exact k·STEP·radius spacing antiparallel to flow, k clamps),
  the alpha contract (zero at glow 0, exact leading value, strict monotone fade to
  HEAT_PLASMA_TAIL, glow clamp), and the near layer (count/cap/degenerate returns,
  bounds, determinism, drift direction matching the tiled field,
  near/far ratio = 1/0.85 measured against starfieldBuild's unwrapped scroll, radius
  feed parallax on y, and one full tile-width of travel closing the torus). Suite:
  **2682 passed / 0 failed** across every suite that links (a parallel branch's
  canvasmap work was mid-flight without its sim function, verified via a private
  runner identical to test_main.c minus that one suite); device build clean, zero
  warnings.

## [1.1.0] — 2026-08-22

### Added

- **The frame-time instrument is now an in-game toggle, and plumes are a
  setting.** Flight's pause menu and the builder's SELECT menu both gain a
  METRICS row that flips a new `metrics` key in `sdmc:/apsis/config.txt`
  (default OFF). While on, a two-line fps / frame-ms / work-ms readout draws
  over the flight scene in the tutorial line's slot — the same windowed means
  debug/metrics.c latches for its console readout, exposed through three new
  const getters. A second key, `particles` (default ON), gates exhaust-plume
  quad emission at its call site in world.c: the first graphics switch that
  trades visible detail for real fill rate.
- **Config settings no longer overwrite each other.** With more than one
  setting in `config.txt`, each setter rewrote the file with only its own
  line, erasing the rest. Every setter now funnels through one writer that
  emits all current settings.
- **SELECT opens a menu in the builder and in flight.** In the builder it is a
  touch panel over the canvas — RESUME, SOUND (tap left/right halves or use
  LEFT/RIGHT), QUIT TO TITLE. In flight SELECT opens the existing pause menu,
  which now carries an OPTIONS row with the same sound setting. Both scenes
  share one volume: scene/config.c applies it to the mixer that frame and
  persists it.
- **Four named worlds.** PLAY opens the world list: four slots, each showing
  its name or EMPTY. An occupied slot opens its rocket in the VAB; an empty
  one opens a touch keyboard to name it, and CREATE makes it and goes straight
  to the VAB. DELETE arms a single-use delete pass. Every save — craft and
  flight state both — now reads and writes the active slot at
  `sdmc:/apsis/worlds/w1..w4/`; a pre-slots install's lone `craft.txt` and
  `world.sav` are moved into world 1 on first boot.
- **A settings store, and real sound volume in OPTIONS.** The OPTIONS panel
  now carries a SOUND row on the bottom screen: tap − or + and the mixer's
  master volume changes that frame and is persisted to `sdmc:/apsis/config.txt`.
  It is deliberately the only setting so far — video/graphics switches wired to
  nothing would be worse than none.
- **The title screen's screens swapped.** The TOP screen is now the title card —
  the wordmark, the subtitle, and the credit: *created by Claude, and Steve*.
  The BOTTOM screen is the menu: three touch buttons (PLAY, OPTIONS, QUIT)
  that answer the stylus directly. The D-pad and A still drive the menu.
- **The build editor's screens swapped.** The part picker moved to the TOP
  screen as a proper browser — a slim category rail down the left edge and the
  open category's parts in a grid beside it, driven entirely by the D-pad and A
  (the top screen has no touch panel). The BOTTOM screen is now the build
  canvas full time: what the stylus touches is what moves. The staging panel
  rides the canvas's left edge and its rows are selected by tapping them.
- **Part categories.** Parts declare a `category` in `data/parts.txt`
  (`tanks`, `engines`, `utility`, ...; default `utility`), and the browser's
  rail is built from what the table actually declares — a category with no
  parts does not appear.
- **The part library grew from five to eleven.** The tank family gained tiny
  (2.0 × 1.0 m), medium (2.0 × 6.0 m) and the first wide body (4.0 × 4.0 m);
  the engine ladder above the Kestrel gained the Saker (180 kN) and the Condor
  (300 kN); and a nose cone caps the stack at last — BRANDING.md has named it
  since Phase 4 and part.h's header has promised one as long. Every number is
  derived rather than invented: all five tanks obey one stated law (50 kg of
  structure and 450 kg of fuel per square metre of drawn area), and both new
  engines are exact thrust multiples of the Kestrel with isp drifting up as
  their bells grow and gimbal range falling as the nozzles get heavier.

### Fixed

- **A picked part stays picked only until it lands.** Placing used to leave
  the pick armed forever, so every later tap on the canvas spawned another of
  whatever was chosen. One pick now places exactly one part.

### Changed

- **Time warp moved off SELECT.** SELECT opens the pause menu in flight now, so
  warp-up moved to **Y** (C-stick up also works on a New 3DS), and the RCS
  toggle moved to the **SELECT+Y** chord. Warp-down is still B. The frame-driven
  warp probe is unaffected — it never touched the keys.
- **OPTIONS absorbs UPDATE.** The old menu row became the OPTIONS button; the
  panel it opens carries the sound volume and the update panel kept whole —
  version info and the check/install/restart controls.
- **The staging D-pad moved.** Stage rows were selected with D-pad up/down;
  those keys drive the browser rail now, and row selection is a stylus tap on
  the row itself. A still links and unlinks whichever row is selected — when a
  row is selected, A belongs to it, and B clears the selection to give A back
  to the browser.
- **The editor's C20 skip follows the canvas.** The bottom screen is the
  interactive one now, so the unchanged-frame skip is keyed to everything the
  canvas draws (craft, selection, ghost, staging, toast) instead of the old
  palette state. An idle editor still skips; a drag never does.
- **Free placement, SFS-style.** A part dropped away from any node pair is no
  longer refused: it goes where the pen let go, as a detached piece — an
  "island" that is its own welded group. Dragging a placed piece into empty
  space detaches it the same way; snapping it back onto a node pair welds it
  into the rocket again.
- **Islands fly as their own bodies.** Each detached piece launches beside the
  rocket as its own rigid body — it spawns where it was built and settles under
  gravity exactly like a separated booster, using the same one-body-per-group
  machinery staging has used since 5.2. Islands keep their own fuel, engines
  and staging; nothing crosses between an island and the rocket. A craft may
  hold up to seven islands (the flight scene's body budget), and the editor
  refuses a drop past that rather than building a piece that could never fly.
- **A half-height fuel tank.** `tank_half` — 2.0 × 2.0 m, 200 kg dry, 1,800 kg
  of fuel: half of the small tank in every number, because halving the height
  halves the volume and fuel is stored in the tank rather than along its
  height. Same width as every other hull segment, so it stacks and snaps like
  one; same drag coefficient and joint strength too. Its sprite is generated
  from its own collision hull by `tools/gen_atlas.py` like every other part.

### Changed (earlier)

- **Craft files carry detached pieces.** A saved island is written with parent
  `-1` and its own group id, and the parser accepts exactly that shape — while
  still refusing a second parentless part inside group 0, which would be two
  rockets welded into one body id at flight. Files written by older versions
  load unchanged.

## [1.0.2] — 2026-08-19

### Added

- **A self-updater, on the title screen.** A fourth menu entry, UPDATE, asks
  GitHub for the newest release, compares it against the version compiled into
  the running build, and — if GitHub is ahead — downloads the new `.cia` and
  installs it on the console, then relaunches into it. The download is streamed
  straight into the AM install handle, so nothing is written to the SD card and
  a failure part-way through leaves no file to clean up.

  Three details are load-bearing, and were carried over from the model-kit
  project where they were first proven:

  - The console's own root certificate store predates every CA in use today, so
    HTTPS to github.com cannot verify on its own. The Mozilla bundle ships as
    `romfs:/cacert.pem` and is handed to libcurl explicitly. That one file is
    the only reason APSIS has a RomFs at all.
  - The version check reads the `302` that `github.com/.../releases/latest`
    answers with, rather than asking `api.github.com`. The API allows sixty
    unauthenticated requests an hour **per IP address**, shared, so a check made
    through it fails at random for reasons that have nothing to do with the
    console. The API is kept only as a fallback.
  - The work runs on its own thread. 3DS Wi-Fi is slow enough that a synchronous
    fetch would freeze the front end for most of a minute, which reads as a
    crash.

  Every failure path calls `AM_CancelCIAInstall`; a handle left open would be a
  half-written title the player has to delete by hand in Data Management.

  On a `.3dsx` the entry greys out and the panel explains why — installing a
  title needs services a Homebrew Launcher process does not have. That is a
  runtime check (`amInit` failing), not a compile-time one, so both builds come
  off the same source.

  Verified in Azahar against the live repository: the panel opens, the check
  completes over the real network, and it reports UP TO DATE with NEWEST 1.0.1
  against an installed 1.0.1. The **download and install path is not verified** —
  it needs a release genuinely newer than the running build, and a console with
  custom firmware, and Azahar will not boot a `.cia` at all.

  Version comparison lives in `source/sim/version.c` because `sim/` is the only
  directory the host test harness compiles. 65 new assertions cover it,
  including the trap that matters most — `1.0.10` must read as newer than
  `1.0.9`, not older. Host suite: 2,281 passed, 0 failed.

## [1.0.1] — 2026-08-19

The first release ran on real hardware, and two things came back. Both are fixed
here. Nothing else changed — no gameplay, no balance, no new content.

### Fixed

- **APSIS could hard-crash an Old 3DS.** Not the app — the console, on returning
  to the title screen after a flight. One player's New 2DS XL ran 1.0.0 for an
  hour without complaint while another's Old 3DS died the moment he pressed
  START, and the difference between them turned out to be luck, not logic.

  Every scene parsed `sprite.shbin` into its own `DVLB_s` and its own
  `shaderProgram_s`, and freed both on exit. libctru's `shaderProgramFree` frees
  `program->vertexShader` and **does not clear the field** — disassembled out of
  the shipped 1.0.0 binary at `0x139d80`, there is no store of zero anywhere in
  that function. citro3d meanwhile keeps its own pointer to the last program
  bound and nothing clears that either, so the instant a scene exited, citro3d
  held a pointer to freed heap — and the *next* scene's first `C3D_BindProgram`
  walked `oldProg->vertexShader->dvle` straight through it.

  Measured, from the crash dump off the console that died: data abort, DFSR
  `0x05` (translation fault), **FAR `0x00000009`**, PC `0x00134D5C` — the
  instruction `ldr ip, [ip, #8]` inside `C3D_BindProgram`, with `ip` holding the
  value `1` that whatever was allocated after the free had left in the recycled
  block. `titleDraw` and `main` sit under it on the stack, so it died on the
  first frame drawn after the return to the title.

  The fix is one vertex shader for the whole process, built in `screenInit` and
  torn down in `screenExit`, bound by all four scenes. With a single address,
  `C3D_BindProgram`'s `oldProg != program` test is never true after the first
  bind and the path that does the walking is never entered. It also deletes
  three redundant DVLBs, since all four scenes were parsing the identical shader.

  Nulling the freed pointer would **not** have fixed it: the only null check in
  that path guards the program pointer, not the shader instance behind it, so a
  nulled `vertexShader` would have moved the same crash from address 9 to
  address 0.

- **The tutorial text was hard to read against the sky.** The prompts in the
  top-left of the flight screen were drawn straight onto daylight blue.
  Measured off a native-resolution frame: glyph `(200,208,223)` on sky
  `(88,136,205)` is **2.33:1**, well under the 4.5:1 that body text needs, and no
  colour-only change reaches it — pure white on that sky is still only 3.0:1.
  The prompts now sit on a dark backing panel. Re-measured on the same frame:
  **10.89:1**. It costs six vertices and one draw call, and no extra texture
  bind.

### Known

- **The Old 3DS crash cannot be reproduced on demand.** It is a read of recycled
  heap, so whether it faults depends on what the allocator happened to put there
  — which is why a New 2DS XL survived it and why Azahar never caught it. The fix
  is therefore proven by construction and by a no-regression soak, not by a
  red-then-green test. Only real hardware can close it.

- **52 FPS on a New 2DS XL**, stable — about 19.2 ms of work against the 13.0 ms
  budget. Left undiagnosed in this release, deliberately. The per-frame CPU/GPU
  split is on the SD card at `sdmc:/apsis/frames.csv` for whoever chases it.

## [1.0.0] — 2026-08-19

The first release. Build a rocket part by part, launch it, and fly patched-conic
transfers across an eight-body solar system, on an Old 3DS.

**Nothing in this release has ever run on real hardware.** Every number below was
measured in the Azahar emulator or on the host, and Azahar does not emulate GPU
cost or the console's memory bandwidth. `HARDWARE-TESTS.md` lists the fifty
checks (H1–H50) that a real console still has to answer.

### Added

- **The flight model.** Thrust, fuel burn, atmospheric drag and radial gravity,
  stepped by a vendored Box2D at a fixed 1/60 s. Gravity is radial rather than
  uniform, which the HUD proves rather than asserts: local *g* reads 9.81 m/s²
  on the pad and falls visibly by 100 km.

- **Welded assembly and staging.** A connected group of parts becomes one rigid
  body; firing a decoupler splits it into two, and both hulls are recomputed on
  the spot. Joints carry a real strength and fail under load, so a rocket that
  is shedding welds under thrust shows up on the break counter before its pieces
  visibly drift apart.

- **Two simulations, and a boundary between them.** Close in, craft are stepped
  by Box2D; out on a coast they are evaluated from a conic on rails. Crossing
  between the two is continuous in position and velocity — the counters on the
  HUD exist because a clean hand-off is, by design, invisible.

- **Patched conics and SOI hand-off.** Eight bodies at 1:20 of real scale.
  Falling into a moon's sphere of influence re-parents the craft exactly; every
  number on the readout changes meaning at that moment, so the primary's name is
  on the HUD beside them.

- **Time warp** up to 100,000×, refused whenever anything is being commanded or
  is off rails, and capped when the craft's own conic dips into the atmosphere.

- **Manoeuvre nodes** on the touch screen, with the predicted orbit drawn and its
  apoapsis, periapsis, ETA and Δv broken into prograde and normal components.

- **Reentry heating**, as one first-order balance driven by the drag force —
  glow, peak temperature, and destruction handed to the same break machinery a
  structural failure uses.

- **Landing detection** with a dwell, surface persistence, and full time warp
  unlocked once parked.

- **The craft editor.** A parts palette, stylus drag-and-drop with attach-node
  snapping, rotate and mirror, a staging panel with mergeable links, and save /
  load to `sdmc:/apsis/craft.txt`.

- **A persistent world save**, written on leaving the flight scene and reloaded
  on the next launch — and, from this release, on demand from the pause menu.

- **Mission log** — four achievements per body, thirty-two in all.

- **Title screen, tutorial flow, audio** (engine, ignition, staging, UI,
  failure), an original part atlas, an 8-pixel bitmap font, and a HOME-menu icon
  and CIA banner.

- **The instrument.** A live CPU / GPU / heap / draw-call overlay and a
  frame-time sparkline, with every frame appended to a CSV on the SD card. It
  exists because the whole project is a performance argument: one 268 MHz ARM11
  core, a 16.71 ms frame at 59.83 Hz, and a self-imposed 13.0 ms budget.

- **2,216 host tests.** Every simulation module — Kepler, conics, terrain,
  camera, damage, staging, rails, warp, nodes, heating, the save format — builds
  and runs on the host, so it is tested before it is ever drawn.

### Fixed

- **The camera now follows the craft.** It rides the craft's motion frame by
  frame rather than being snapped onto it, so a pan is preserved exactly, and
  the craft is held inside the middle 30 % of the shorter screen axis. Measured
  on the host over five seconds of a 20 m/s² climb: the followed camera ends
  0.0 px off centre, the old one 5,000 px — with the terrain floor still
  refusing to put the eye inside a hill.

- **START no longer ends the flight without asking.** It opens a pause menu —
  Resume, Save, Quit to title — which is also the manual save the game did not
  have. The simulation is stopped while the menu is up, so the ~50 ms write
  costs no dropped frame, and the menu reports what the write returned rather
  than that it was attempted.

- **The editor asks before overwriting a saved craft.**

- **The pad no longer imparts roll.** A rocket resting on a terrain chain is a
  stack of contact constraints being re-solved sixty times a second, and each
  solve leaves an angular residual that nothing in the game damps — so the
  moment the craft broke contact, that spin was conserved all the way to orbit.
  Measured on the default rocket before the fix: −0.4 °/s standing still, then a
  constant +1.0 °/s from seven seconds after throttle-up to the end of the
  ascent, with no steer and no gimbal commanded — about 60° of tilt over a
  minute, none of it asked for. A craft whose lowest hull point is within 0.5 m
  of the terrain is now held spin-free, powered or not; above that the solver is
  on its own, so nothing anyone meant in flight is touched. Re-measured after:
  **0.0 °/s** on the pad and **0.0 °/s** at every sample through to 21,995 m and
  1,011 m/s. The one thing it costs is that a craft cannot begin to topple while
  it is still touching the ground.

- **The reported break-up at 3.8 km did not survive measurement, and no code
  changed for it.** A host probe integrated the whole ascent through the game's
  own aerodynamic and structural models: worst joint load anywhere **98,069.8 N**
  against the 4,000,000 N limit — a 41× margin — with a fully-broadside
  hypothetical peaking at 5.6 % and q_max 81,767.9 Pa at 12,053 m. On the console
  the break counter reads zero at full throttle to 21.9 km. It is recorded here
  because the roll above is almost certainly what was seen.

### Known

- Phobos's sphere of influence lies inside Phobos. That is physically correct at
  this scale and is left as it is.

- The editor has one craft slot, not named slots.

[1.0.2]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.2
[1.0.1]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.1
[1.0.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.0
[1.1.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.1.0
[1.3.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.3.0
[1.2.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.2.0
[Unreleased]: https://github.com/stevenjc2009-byte/apsis/compare/v1.3.0...HEAD
