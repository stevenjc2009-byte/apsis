# APSIS — the full build plan

**A 2D orbital flight simulator for Nintendo 3DS.**
Build a rocket part by part, launch it, and fly real orbital transfers to other worlds.

Written 2026-08-17 21:15, before any code, from the research in
`code-vault/wiki/apsis/apsis-research.md`.

---

## The three decisions that are already settled — do not reopen

Answered by steve 2026-08-17 21:12:

1. **Old 3DS is the target.** 268 MHz, one usable ARM11 core, 64 MB app RAM,
   6 MB VRAM. New 3DS is free headroom, never a crutch.
2. **2D only. No stereoscopic 3D.** The 3D slider does nothing. This buys back
   the single largest block of GPU budget available on the platform.
3. **1:20 scale, inner system + moons.** Sun, Mercury, Venus, Earth + Moon,
   Mars + Phobos + Deimos. No Jupiter at launch. No 1:1 scale at launch.

---

## Progress convention

Each step carries a status marker. As work lands, the step is updated **in place**
*and* a dated entry is appended to `code-vault/wiki/apsis/apsis-log.md` with what
happened, what broke, and **what was measured**. The plan says what we intend; the
log says what actually occurred. Never overwrite log history.

`[ ]` not started · `[~]` in progress · `[x]` done + verified ·
`[!]` blocked (blocker named) · `[-]` dropped (reason given)

**Phase gate:** every phase ends with a **stop and playtest handoff to steve**.
No phase begins until the previous one is signed off by him.

---

# Part I — The performance contract

Everything in this plan exists to serve one number.

## The frame

The 3DS refreshes at **59.83 Hz = 16.71 ms per frame**. At 268 MHz on the single
application core that is **~4,479,000 CPU cycles per frame**, realistically
2–3.5M useful instructions after cache misses and VFP latency.

Vsync is a **cliff, not a slope**. Miss 16.71 ms and you wait for the next vblank —
there is no 45 FPS, you go straight to 30. This is why "no dips" is a design
constraint and not a polish task.

## The budget — a hard allocation, not a guideline

Target is **≤ 13.0 ms**, not 16.71 ms. The 3.7 ms reserve exists because dips
come from the tail of the distribution, not the mean. A build that averages
15 ms is a build that stutters.

| System | Budget | Notes |
|---|---|---|
| Physics step (Box2D) | 2.0 ms | Welded bodies keep this near zero in steady flight |
| Orbital math + trajectory | 1.0 ms | Analytic; time warp costs the same as 1× |
| Terrain generate/update | 1.0 ms | Amortised across frames, never a spike |
| Scene build + culling + cmdlist | 2.5 ms | The CPU-side cost of drawing |
| GPU — top screen | 4.0 ms | Fillrate; alpha overdraw is the enemy |
| GPU — bottom screen (UI) | 1.5 ms | Skipped entirely when unchanged |
| Audio + input + OS | 1.0 ms | |
| **Reserve** | **3.7 ms** | |
| **Total** | **16.71 ms** | |

**A phase does not pass its gate if it exceeds its allocation.** If a system needs
more, it takes it from another system explicitly and the table is edited — it does
not quietly eat the reserve.

## The no-dips rule

Average frame time is not the metric. Three things are enforced from Phase 0
onwards:

1. **Every phase is measured on the worst-case scene, not a pretty one.** The
   worst-case scene is defined in Phase 1 and grows as features land. Benchmarking
   an empty sky proves nothing.
2. **Frame-time CSV comparison between builds.** Phase 0 ships the logger. Every
   later phase reports **p50, p99 and max** frame time, and **dropped-frame count**
   over a 60-second run. p99 is the number that matters.
3. **No unamortised work.** Any operation that can take more than ~0.5 ms — terrain
   chunk generation, save/load, part-catalogue parsing, atlas upload — is split
   across frames or done during an explicit loading screen. A single 20 ms hitch is
   a failure even if the average is 8 ms.

---

# Part II — Why the order is this order

Five research findings drive the entire sequence. Sources in
`apsis-sources.md`.

### 1. The welded-body insight is the whole game

Spaceflight Simulator's parts are **rigidly attached**. A rocket that is not
currently decoupling is physically **one rigid body**, not sixty. Solving it as one
body collapses the expensive part of the simulation to almost nothing.

SFS itself does not appear to do this — it is the documented cause of its part-count
lag, and of the time-warp-with-large-craft bug. We do it from Phase 5 onward, and
it is the single reason 60 FPS on a 268 MHz core is reachable at all.

### 2. Orbits are on rails, so time warp is free

SFS is **patched conics with spheres of influence**, not N-body. Outside atmosphere
and thrust there is no integration — you solve Kepler's equation once per frame for
the active craft. Inactive craft cost literally nothing. This is why 100,000× time
warp will not cost more than 1×, and why the map view can show every craft in the
system.

### 3. The GPU threat is alpha overdraw, not part count

citro2d has **no depth buffer**, so every transparent layer is paid in full
fillrate. Community measurement puts unbatched citro2d slowdown at **~350 sprites** —
80 parts is a fifth of that and not a concern. What *is* a concern: a full-screen
atmosphere gradient plus multi-quad engine plumes blending the whole screen several
times over. SFS builds each plume from several separate objects and it is a known
lag source there.

**Therefore:** one quad per plume, one pre-baked gradient for atmosphere, and
overdraw is a tracked metric from Phase 1.

### 4. The PICA200 has no programmable fragment shader

Fixed-function TEV combiners only. Every colour, gradient and shading effect must
be **baked into vertex colours, into a texture, or expressed as a TEV stage**. This
makes the vertex format a load-bearing early decision (step 2.2), not a detail.

Convenient for us: APSIS is flat vector art. This constraint costs nothing here,
where it would kill a 3D port.

### 5. Float precision needs designing for on day one

Earth-radius distances (~6.4×10⁶ m at 1:1, ~3.2×10⁵ m at 1:20) in float32 give
roughly metre-level resolution, degrading outward. ARM11 has VFPv2: 16 double
registers, no NEON, doubles at reduced throughput.

**Therefore:** `double` for orbital elements and world positions (updated rarely,
analytically), `float` for local rigid-body physics around a **floating origin**.
This split is built in Phase 2 and never revisited. Retrofitting it later is a
rewrite.

---

# Part III — The culling ledger

steve's instruction: *"make sure there's culling where available."*

Culling is not a phase, it is a standing rule. Every item below has an owning phase.
The list is the checklist for the Phase 9 sweep, and **no item may be silently
dropped** — a dropped item is marked `[-]` with a reason.

## Geometry / draw culling

- `[x]` **C1 — Viewport rect reject.** Every part, plume, marker and terrain chunk
  is screen-rect tested before it generates a single vertex. *Phase 4.* Terrain
  chunks were done at 3.3 (horizon cull + backface reject), plumes at 4.6, parts at
  4.7 — all three now through the one `viewportAccepts` in `source/sim/viewport.h`
  except terrain, which culls in ANGLE against the horizon rather than in pixels and
  is the stronger test. **Markers do not exist yet**: the first ones are Phase 6's
  map icons and trajectory nodes, and they inherit this predicate rather than
  re-deriving one. That is the only part of C1 still outstanding and it cannot be
  written before the thing it culls. **CLOSED 2026-08-19 at 9.1.** The markers
  arrived at 6.3 and they do inherit the predicate. Proved on the device rather than
  read: `mapprobe.csv` gained a `bod_dot_culled` column (the count of bodies that
  reached `mapDiscVisible` and were rejected), because the pre-existing `bod_dot`
  counts the LOD tier and is incremented *before* the visibility test — comparing it
  against anything already in the file was a check that could not go red. With the
  real counter, **679 of 1,201 frames culled at least one marker**, up to 6 in a
  single frame, first at frame 522 / mpp 51.761; ring markers were culled 5–7 per
  frame on **every one of the 1,201 frames**; and trajectory segments clip as C9
  already measured (`c` sweeps 127 → 0 → 127).
- `[x]` **C2 — Zoom LOD collapse.** Past a zoom threshold the whole rocket stops
  being N part sprites and becomes **one quad**; past a further threshold, **one
  2×2 pixel dot**. This is the highest-value cull in the project — at map zoom a
  200-part station costs the same as a pixel. *Phase 6.* **DONE 2026-08-18 23:50
  at 6.3.** Ladder in `source/sim/mapview.c`, thresholds 12 / 3 / 1 px, decided
  once per frame per body in `world.c` and read by the plume, part and proxy loops
  alike. Measured on the device with a per-frame zoom ramp: the craft's vertex
  contribution goes **36 → 6** and the boundaries fire at `d_px` **11.9546** and
  **2.9974** against thresholds of 12 and 3. A/B against a build with the collapse
  disabled: `cmdlist` p50 0.677 → **0.650** ms.
- `[x]` **C3 — Sub-pixel reject.** Anything whose projected size is under one pixel
  is not drawn at all (or is promoted to a fixed-size icon if it must stay visible).
  *Phase 6.* **DONE 2026-08-18 23:50 at 6.3.** The `pinned` argument to `mapLod` is
  the "must stay visible" clause: the flown craft and every celestial body are
  pinned, debris is not. Red-checked on the device by dropping the clause — the
  craft the player is flying then vanishes at map zoom (`tier3 craft_v 0`).
- `[x]` **C4 — Terrain arc culling.** Only the visible angular arc of a planet's
  radial heightmap is generated and drawn. The other 359° does not exist. *Phase 3.*
- `[x]` **C5 — Horizon culling.** Terrain below the local horizon line is never
  emitted. *Phase 3.*
- `[x]` **C6 — Terrain angular LOD.** Vertex spacing scales with zoom. Zoomed out,
  a whole planet is a coarse circle; on the surface, it is dense. Vertex count per
  frame stays roughly constant regardless of zoom. *Phase 3.*
- `[-]` **C7 — Occluded-part culling.** Parts fully hidden inside a fairing or
  behind a larger part in the stack are skipped. *Phase 9.* **DROPPED 2026-08-19 at
  9.2, with the measurement.** There is nothing in the game that can occlude anything.
  `data/parts.txt` holds exactly four parts and **every one of them is 2.0 m wide**
  (`tank_small 2.0 4.0`, `engine_small 2.0 1.5`, `decoupler_small 2.0 0.5`,
  `rcs_block 2.0 0.5`). No part encloses another and there is no fairing, so an
  occlusion test would be a predicate that can never return true — a check that cannot
  go red, which by this project's own rule proves nothing. It re-opens the moment a
  wider part or a fairing is added; that is a content decision, not a code one.
- `[x]` **C8 — Backface / degenerate reject** on the terrain strip. *Phase 3.*
- `[x]` **C9 — Trajectory line adaptive density.** More sample points near the
  craft, fewer far away; segments outside the viewport are dropped before they are
  emitted. *Phase 6.* **DONE 2026-08-18 23:01.** Density warp
  `nu(s) = nu_now + 2π(s − (d/2π)·sin 2πs)`, derivative `1 − d·cos 2πs`, so at the
  shipped `d = 0.7` the step next to the craft is **5.7× finer** than the step
  opposite it. The reject is a real Liang-Barsky clip against the screen rectangle
  grown by the line's half-width. Measured on device: `c` sweeps
  **127 → 0 → 127 monotonically** with zoom, `e + c == 127` every frame, and the cull
  saves **0.207 ms of `cmdlist_ms` per frame** (p50 0.639 → 0.432).
- `[x]` **C10 — Star field as a static tile**, scrolled and wrapped, never
  per-star geometry. *Phase 3.*
- `[x]` **C11 — Atmosphere band clipping.** The gradient quad is clipped to the
  visible band and skipped entirely when the camera is outside atmosphere. *Phase 3.*
- `[x]` **C12 — Plume culling.** Off-screen or sub-pixel plumes are skipped; a
  throttled-down engine below a threshold emits nothing. *Phase 4.* **CLOSED
  2026-08-19 at 9.1**, all three clauses located in code and confirmed live in the
  9.3 fill audit: the throttle floor is `PLUME_MIN_THROTTLE 0.02f`
  (`source/sim/plume.c:15`), the per-engine screen test is `sh.visible`
  (`source/gfx/plumedraw.c:40`), and the whole-body early-out is at
  `source/gfx/plumedraw.c:17`. Measured consequence: the plume layer is
  **129 px peak / 12 px mean per frame** over 127 windows — 0.006% of the fill.
- `[~]` **C13 — Map-view body dots.** Planets smaller than a few pixels on the map
  draw as a fixed dot with zero geometry generation. *Phase 6.* **Built and
  host-tested 2026-08-18 23:50 at 6.3** (`gfx/mapdraw.c`; a body at
  `MAP_LOD_FULL` is left to the terrain system and *not calling* the arc chunker
  is the saving). **NOT yet exercised on the device:** the world has exactly one
  celestial body, whose projected diameter is still ~53 px at `MPP_FAR`, so the
  dot path emits nothing on every frame of every run (`map_v` 0, HUD `M00`).
  It cannot fire until **Phase 8.1** adds the other bodies. **TICKED 2026-08-19 at
  9.1**, now that 8.1 has added them. Device-measured over a 1,201-frame zoom ramp
  with four bodies: the dot path first fires at **frame 627, mpp 209.160**, the quad
  tier is non-zero on **352 of 1,201 frames**, and the last frame of the ramp reads
  `bod_full 1 quad 0 dot 7 none 0` at mpp 421,026.8 — i.e. at full map zoom seven of
  the eight bodies cost a 2×2 dot each and only the primary runs the arc chunker.

## Simulation culling

- `[-]` **C14 — On-rails everything.** Only the active craft is integrated. Every
  other craft is six numbers advanced analytically. *Phase 6.* **DROPPED 2026-08-19
  at 9.1, with the measurement, because the saving does not exist.** The rails path is
  built and is what inactive craft already use whenever they qualify; what C14 asks for
  on top is *forcing* rails onto the ones that do not qualify. Staged 4-body run,
  3,892 frames (`c14.csv`, `APSIS_C14_PROBE`): inactive bodies took **3,527 integrator
  steps**, **0.9062 steps per frame**, costing **0.063358 ms per frame** — 0.49% of the
  13.0 ms budget — against the active craft's 0.146080 ms. Worst single frame
  **1.594838 ms**. The bodies that decline rails decline them because they are inside
  an atmosphere, so forcing them would delete their drag and their burn-up: that is a
  gameplay change, not a cull, and it is not mine to make. Half a percent of budget is
  not worth changing what the simulation does.
- `[x]` **C15 — Box2D body sleeping.** Landed and idle craft leave the solver
  entirely. *Phase 4.* **Done at 4.3.** Measured: the pad craft reads `ASLEEP` on
  the readout within a second of settling, and a 60 m-drop build showed the
  `AWAKE -> ASLEEP` transition at 4 s -> 5 s.
- `[x]` **C16 — Debris budget + despawn.** Hard cap on loose parts; oldest despawn
  first. Debris outside the viewport and outside atmosphere is deleted, not
  simulated. *Phase 5.* **CLOSED 2026-08-19 at 9.1** — the cap is `WORLD_BODY_MAX 8`,
  enforced on every spawn, and the despawn is `debrisExpired`. Already measured at 5.4
  (see line 593); 9.1 only confirmed both are still the live path and that no code
  since 5.4 spawns around the cap.
- `[x]` **C17 — Contact culling.** Terrain colliders are generated only for the arc
  directly beneath the active craft, not the whole planet. *Phase 4.* **Done at
  4.3** — `source/sim/groundwin.c`. Measured: **48 terrain points, 1 rebuild** for
  a planet 2,001,800 m around. Winding matters: Box2D takes an edge normal as
  `(e.y, -e.x)`, so the chain only pushes UP if its points run in decreasing
  physics x, which is why the sampler walks longitude ascending.
- `[x]` **C18 — Aero culling.** Drag is computed per-craft from a cached
  cross-section, not per-part per-frame, unless the craft's shape changed. *Phase 4.*
  **CLOSED 2026-08-19 at 9.1.** The cache is filled by `aeroGroupCrossSection`
  (`source/sim/craftbody.c:145`) and by nothing else — it is written on a shape change
  and read every frame — and the per-frame path is the single call
  `aeroDrag(&cb->cross, vloc, rho)` at `source/sim/craftbody.c:625`. There is no
  per-part per-frame aero anywhere in the tree.

## Draw-call / state culling

- `[x]` **C19 — One atlas, one draw call.** All part art in a single texture atlas
  so the whole rocket is one batched draw. *Phase 4.* — done at 4.2. Measured:
  adding a two-part craft took the frame from **3 draws / 152 verts** to
  **4 draws / 164 verts**, i.e. exactly one draw and 6 vertices per part.
- `[x]` **C20 — Bottom-screen dirty-rect skip.** The UI screen is not redrawn on
  frames where nothing on it changed. *Phase 7.* — done at 7.5. Measured: **4,374 of
  4,380 frames** skipped the bottom screen entirely (no clear, no vertices, no draw
  call, no display transfer), taking `gpu_ms` from **0.415 median / 0.479 max** on a
  drawn frame to **0.249 on every skipped one** and `cmdlist_ms` from 0.092 to 0.059.
  `work_ms` is unchanged (0.474 vs 0.471) — the palette's 162 vertices never were a
  CPU cost. Twelve screenshots across the run diff to `bbox=None` between every pair
  of idle frames, so nothing strobed.
- `[x]` **C21 — Overdraw meter.** A measured metric, not a vibe. Shown in the
  debug overlay from Phase 1. *Phase 1.* **CLOSED 2026-08-19 at 9.3** — the meter is
  per-layer (`MetricsLayer` in `source/debug/metrics.h`), on the readout every frame,
  and in `frames.csv`/`overdraw.csv` per refresh window. Standing caveat: it is an
  **estimate**, not a hardware fill register — each draw site declares its own covered
  pixel count, and one of those declarations (terrain) is a hardcoded half-screen
  constant at `source/scene/world.c:3595`. It is the right shape for finding the
  expensive layer; it is not a fragment counter.

---

# Part IV — The phases

## Phase 0 — A pipeline you can trust (no game yet)

**Outcome:** a `.3dsx` that boots, renders through our own shader, and tells us
exactly what the CPU and GPU are costing.
**Why first:** without the instrument, every performance claim in this document is
a guess, and this project lives or dies on measurement.

- `[x]` **0.1 — Project skeleton.** devkitPro `3ds` template Makefile into
  `sfs/`; `TARGET=apsis`; build an empty `.3dsx`. `-O3`, not `-O2`.
  ⚠ **Build only from devkitPro's own MSYS2 bash.** Git Bash cannot do it.
  ⚠ Path must stay space-free — `make` dies otherwise. `sfs` is already clean.
  *Verify:* `apsis.3dsx` exists; Azahar launches it to a black screen without error.
- `[x]` **0.2 — Both screens alive.** `gfxInitDefault`, C3D init, clear top and
  bottom to different colours.
  ⚠ **Known trap inherited from the model-kit project:** if only one screen is a
  C3D render target, the other goes black. Fix with
  `gfxScreenSwapBuffers(GFX_TOP, false)` after `C3D_FrameEnd`, or
  `gfxSetDoubleBuffering(GFX_BOTTOM, false)`.
  *Verify:* both screens show their colour in an Azahar screenshot.
- `[x]` **0.3 — First triangle through our own shader.** `sprite.v.pica`
  (PICA200 vertex assembly) compiled via the Makefile's `picasso` rule.
  *Why:* the shader toolchain is the most alien part of this platform. Learn it on
  a triangle.
  *Verify:* a coloured triangle, animating, on the top screen.
- `[x]` **0.4 — The instrument.** Bottom-screen overlay: fps,
  `C3D_GetProcessingTime()` (CPU ms), `C3D_GetDrawingTime()` (GPU ms),
  `C3D_GetCmdBufUsage()`, free linear heap, **draw calls**, **vertices**,
  **estimated overdraw factor** (C21).
  ⚠ **Azahar does not emulate the PICA200 drawing timer** — `C3D_GetDrawingTime()`
  reads a constant there. GPU ms is only real on hardware. Do not trust an
  emulator GPU number, ever.
  *Verify:* CPU ms rises under a busy-loop; draw-call count rises with geometry.
- `[x]` **0.5 — Frame-time history + SD CSV.** Rolling sparkline on the bottom
  screen; `sdmc:/apsis/frames.csv` written per frame.
  *Why:* lets two builds be compared numerically instead of by feel.
  *Verify:* CSV opens with real per-frame rows after a 60 s run; a forced 25 ms
  burn visibly turns the graph red and shows in the dropped-frame count.
- `[x]` **0.6 — Host test harness.** `build-host/` + `tests/` so pure logic
  (orbits, part maths, save format) is testable on the PC without a console.
  *Why:* orbital mechanics bugs are miserable to debug on a handheld.
  *Verify:* `make -f Makefile.host test` runs and reports pass/fail counts.

**⇒ PHASE 0 GATE — playtest handoff.** Load `apsis.3dsx`; expect an animating
triangle up top and live CPU/GPU/heap/draw-call numbers below.

---

## Phase 1 — The GO / NO-GO spike

**Outcome:** a measured number that says whether 60 FPS is achievable, before a
single line of game logic is written.
**Why here:** this is the Sunder Phase-0 move. Engine feasibility becomes a fact
instead of a hope. If this fails, the whole plan changes shape and we find out in a
day rather than a month.

**This phase contains no game. It is a synthetic worst case.**

- `[x]` **1.1 — The worst-case scene.** All at once, on one screen:
  - 80 textured quads from one atlas (a large rocket)
  - a full-screen alpha atmosphere gradient
  - 8 alpha plume quads
  - a 200-point trajectory line strip
  - a 512-vertex terrain strip
  - one Box2D body resting on terrain colliders
  - a star-field layer
- `[x]` **1.2 — The staging burst.** On a button press, spawn **200 loose Box2D
  bodies for one frame**. This is the worst frame the game will ever have.
  *Why:* the average case is not what breaks vsync.
- `[x]` **1.3 — Measure.** 60-second run. Report **p50 / p99 / max frame time,
  dropped frames, CPU ms, GPU ms, overdraw factor** — separately, against the
  **16.71 ms** gate and the **13.0 ms** target.
- `[ ]` **1.4 — Run it on real hardware.** Azahar's GPU timer is fake. The GPU
  half of this result does not exist until it runs on an actual Old 3DS.

**⇒ PHASE 1 GATE — GO / NO-GO.** If p99 is over 16.71 ms on hardware, we stop and
renegotiate scope with steve before proceeding. **Numbers reported verbatim, not
summarised.**

---

## Phase 2 — The maths spine

**Outcome:** orbital mechanics that are correct, tested on the PC, and cost
almost nothing.

- `[x]` **2.1 — Precision split.** `wvec2` (double) for world/orbit; `vec2`
  (float) for local physics. A `floating origin` that rebases the physics world
  whenever the active craft drifts past a threshold from it.
  *Why:* this is the decision that cannot be retrofitted.
  *Verify:* host test — a craft at maximum system distance still resolves position
  to sub-centimetre, and physics near the origin never sees a value over ~10⁴.
- `[x]` **2.2 — Vertex format frozen.** Position + UV + packed vertex colour, sized
  for the PICA200 and the atlas. Frozen here because it multiplies by everything.
- `[x]` **2.3 — Kepler.** Orbital elements struct; solve for position/velocity at
  time *t*; state vectors → elements and back.
  *Verify:* host tests — a circular orbit returns to its start after one period to
  within tolerance; an ellipse conserves specific orbital energy over 10,000 steps.
- `[x]` **2.4 — Patched conics + SOI.** SOI radius per body; entry/exit detection;
  re-parenting the craft's orbit on crossing.
  *Verify:* host test — a craft on a free-return trajectory enters and exits the
  Moon's SOI with continuous position and velocity across the patch.
- `[x]` **2.5 — Trajectory sampling.** Sample the predicted conic **by true anomaly
  directly** — never re-solve Kepler per point.
  *Why:* the naive version is the one thing in the orbital code that could actually
  cost milliseconds.
  *Verify:* 200-point prediction under 0.2 ms, measured.

**⇒ PHASE 2 GATE — host tests only, no playtest.** Report the pass count.

---

## Phase 3 — One world

**Outcome:** a planet you can look at, with terrain, atmosphere and a camera —
and every terrain cull in place from the start.

- `[x]` **3.1 — Radial heightmap.** Terrain as `height(angle)`, built from stacked
  noise formulas (SFS's own approach — craters, perlin, plains).
- `[x]` **3.2 — Arc chunking + cache (C4).** Terrain generated per angular chunk,
  cached, extended only at the edges. **Never regenerated per frame.**
  *Verify:* flying at max surface speed shows no generation spike in the CSV.
- `[x]` **3.3 — Angular LOD (C6) + horizon cull (C5) + backface reject (C8).**
  *Verify:* terrain vertex count stays within a narrow band from orbit to landed.
- `[x]` **3.4 — Atmosphere (C11).** One pre-baked gradient quad, clipped to the
  visible band, skipped when outside.
  *Verify:* overdraw meter — atmosphere adds at most 1.0 to the overdraw factor.
- `[x]` **3.5 — Star field (C10).** Static wrapped tile with parallax.
- `[x]` **3.6 — Camera + zoom.** Circle pad pan, **L/R zoom** (the touchscreen is
  resistive and single-touch — pinch-to-zoom is physically impossible, two touches
  average to a midpoint).
- `[x]` **3.7 — Day/night terminator** as a vertex-colour ramp (no fragment shader
  available).

**⇒ PHASE 3 GATE — playtest.** Look for: a planet you can zoom from surface to
orbit smoothly, an atmosphere that fades correctly, and **no stutter while
panning fast along the surface**.

---

## Phase 4 — One part that flies

**Outcome:** a single engine + tank that launches, burns fuel, feels gravity and
drag, and falls back down.

- `[x]` **4.1 — Part definition format.** Data-driven: mass, fuel, thrust, ISP,
  drag profile, collision polygon, atlas rect, attach nodes. Text format, parsed
  once at load.
- `[x]` **4.2 — Atlas + single draw call (C19).** Textures come from
  `tools/gen_atlas.py` — **procedurally generated, entirely original**, in the
  APSIS palette, using the baked cylinder-ramp technique. Full spec in
  `BRANDING.md`. The script emits `gfx/parts.png` **and** the UV manifest
  `source/gen/atlas_uv.h` together, so the atlas and the code cannot disagree.
  *Verify:* re-running the script reproduces a byte-identical atlas.
- `[x]` **4.3 — Box2D integration.** One body, terrain contacts generated only
  beneath the craft (C17), sleeping enabled (C15). **DONE 2026-08-18 15:41.**
  Measured on the pad craft: analytic and Box2D masses both **4300 kg**; centres of
  mass **2.558 m** and **2.555 m**, the 3 mm being the engine's trapezoidal hull
  centroid and nothing else; **48 terrain points, 1 rebuild** for a planet two
  million metres around; the craft spawned 0.5 m up, fell, settled at **+0.005 m**
  (Box2D's own linear slop) and went **ASLEEP**. Still **4 draws / 164 verts** —
  C19 survived becoming a real craft. `work` 0.75 → **0.77 ms** of 13.0.
- `[x]` **4.4 — Thrust, fuel burn, staging-less flight.** Throttle on the D-pad.
  **DONE 2026-08-18 17:34.** Constant-mass-flow engine (`sim/engine.*`), proportional
  tank drain with the live density rewrite pushed back into Box2D (`sim/fuel.*`),
  frame re-anchor past 1 km downrange, ground window suspended above 500 m.
  Measured in Azahar, Old 3DS: pad `twr 0.00 clr +0.005m ASLEEP`; full-throttle
  ascent `t=20 alt 2392m v +293.1` against 296.7 predicted (1.2%); `t=70 alt 56595m
  F 120000N rho0.000` — exactly the vacuum figure; burnout `t=88 alt 116435m
  v +4107.1 m 700kg`, which is `craftDryMass` to the kilogram. Burnout Δv 1809.2 m/s
  vs Tsiolkovsky-with-gravity-loss 1817.9 (0.5%). Still **4 draws / 164 verts**;
  `work` 0.77 → **0.81 ms** of 13.00, `fps 59.83`, 1 dropped frame of 1290.
  Required patching Box2D's `b2_maxTranslation` 2.0 → 256.0 m, which was a hard
  120.0 m/s speed cap — see `external/box2d/APSIS-PATCHES.md`. Host suite
  492 → **558** assertions.
- `[x]` **4.5 — Gravity + atmospheric drag** from a cached cross-section (C18).
  **DONE 2026-08-18 18:26.** Box2D's uniform world gravity is gone — the world is
  `(0,0)` and every substep applies a real `mu/r^2` force at the centre of mass
  (`sim/gravity.*`, `mu = g R^2 = 995,460,945,525 m^3/s^2`), plus quadratic drag
  from a cross-section cached once at craft build (`sim/aero.*`): two presented
  widths, unioned across parts so a two-part stack is 2.0 m nose-on and 5.5 m
  broadside, each with a width-weighted Cd taken from `data/parts.txt`'s own
  numbers (0.35 axial, 1.8/5.5 lateral), blended on `|dot(v_hat, craft_up)|`.
  Measured in Azahar, Old 3DS, every figure cross-checked against hand arithmetic
  rather than against the code: pad `g9.807` vs 9.8068 computed, `rho1.2186`,
  `drag 0N`, still `clr +0.006m ASLEEP`; `t=30 alt 1019m v +173.5 drag 11631N` vs
  11,650 computed (0.16%); `t=45 alt 5566m v +399.2 drag 38970N` vs 38,987 (0.04%),
  drag 35% of thrust at max-Q; `t=95 alt 64093m g6.801` vs 6.799 — the 1/r^2
  falloff is visible end-to-end, 9.807 → 6.801. Pad frame `work` 0.81 → **0.82 ms**
  of 13.00, `worst 2.42`, `fps 59.85`, still **4 draws / 164 verts**. Host suite
  558 → **595** assertions.
- `[x]` **4.6 — Plumes (C12).** **One quad per engine.** Scaled by throttle and
  ambient pressure. Culled off-screen and below a throttle threshold.
  **DONE 2026-08-18 19:12.** Sizing law in `sim/plume.*` (host-testable), six
  vertices in `gfx/plumedraw.*`, built into the SAME contiguous run as the parts so
  the whole rocket is still one draw. Length is linear in throttle and doubles from
  4 m at sea level to 8 m in vacuum; width goes 2.0 → 3.6 m — the altitude signature.
  Measured in Azahar, Old 3DS, both culls isolated: craft **on screen** with
  `thr 0%` → `plume 0v of 1 engine` (threshold cull); craft **on screen** with
  `thr100%` → `6v of 1`; craft **off screen** with `thr100%` → `0v of 1`
  (viewport cull). **Still 4 draws**, verts 164 → **170** — exactly six. `work`
  0.80 → **0.85 ms** of 13.00, overdraw unchanged at 2.10×. Host suite 595 →
  **633** assertions. One visual bug found and fixed on the device: the ATLAS_PLUME
  cell's `(1-d)^2` falloff is zero at the quad's own edge, so anchoring the top edge
  on the nozzle drew a flame detached from the engine by ~2 m of sky —
  `PLUME_MOUNT_OVERLAP` slides the quad a quarter of its length up inside the bell,
  which the parts draw over. **Not verified:** the vacuum plume has never been
  *looked at*, because the camera does not follow the craft (3.6) — see the gate
  note below.
- `[x]` **4.7 — Viewport reject (C1).** A part whose circumscribed circle cannot
  touch the screen returns before it writes a vertex. The predicate 4.6 had written
  as `plumeOnScreen` moved to `source/sim/viewport.h` (`viewportAccepts` +
  `viewportRadius`) so the flame and the rocket it belongs to cannot cull on
  different frames; its tests moved with it to `tests/test_viewport.c`. Host suite
  **633 → 642 assertions, 0 failed**, red-checked (breaking the `+ radius` bound and
  the `|ax|+|ay|` sum gave exactly 6 failures). **Measured on the device:** craft on
  the pad `164 verts / 4 draws`, launching `170 / 4`, and at 4,914 m with the
  throttle still at **100%** and the craft off screen `152 verts / 3 draws` — the
  12 vertices are the two parts, and the whole parts draw call disappears with them.
  `work` 0.85 → 0.81 ms of 13.00, `fps 59.83`, overdraw unchanged at 2.10×.

**⇒ PHASE 4 GATE — playtest.** Launch it, watch it arc, watch it come down.
Check the plume looks right at full and low throttle.

---

## Phase 5 — A real rocket

**Outcome:** a multi-part welded craft that stages, breaks, and does not cost 60×
one part.

- `[x]` **5.1 — Welded assembly.** A connected part group compiles to **one Box2D
  body** with a combined mass, centre of mass, moment of inertia and collision
  hull. *This is the load-bearing performance decision of the project.*
  *Verify:* 80-part craft physics step measured against the 1-part craft. Target:
  **under 2× the cost**, not 80×. **MET — 1.62× and 1.92×**, measured in Azahar on
  Old 3DS with `SELECT+X` held at boot (`source/phys/weldbench.c`, 600 steps each):
  **flight** (both crafts at 2,000 m, throttle 100%) 1-part `0.0182 ms` → 80-part
  `0.0294 ms` = **1.62×**; **pad** (both resting, throttle 0%) `0.0204` →
  `0.0392` = **1.92×**. Eighty times the 1-part cost would have been **1.45 ms**.
  `Irat 1.0000 / 1.0000` — `sim/weld.c` and Box2D agree to float precision on the
  moment of inertia at both 300 kg and 316,300 kg. **Three failures on the way, each
  fixed from a profile rather than a guess:** 18.91× (80 fixtures — `b2World::Step`
  193.5 µs + mass re-derivation 150.2 µs, both linear in fixture count → one 8-DOP
  fixture via `weldHull` + `b2cBodySetMassData`), 12.74× (per-frame `weldGroup`
  re-integration, 280.4 µs → `WeldCache` / `weldCached`), 2.91× (per-substep
  whole-craft loops → engine list, mass, fuel and max mass flow cached on
  `CraftBody`). The benchmark itself was rebuilt after the first version proved
  **confounded**: at TWR 40 the 1-part craft flew away on step one while the
  TWR 0.04 80-part craft ground contacts for all 600 steps, so part of the ratio
  measured "flying versus resting" rather than part count. Host suite
  **672 → 732 assertions, 0 failed**, red-checked (a 0.97 hull scale and a 1.02
  inertia factor gave exactly 9 failures). **Accepted fidelity cost:** the group
  collides as one 8-direction bounding polygon, so an engine bell's taper is filled
  in and a notched group collides as though solid — recorded in `source/sim/weld.h`.
- `[x]` **5.2 — Staging.** A decoupler splits one body into two, recomputing both
  hulls. The recompile must be **amortised or fast enough to fit one frame** — a
  staging hitch is exactly the dip we are refusing to ship.
  *Verify:* max frame time during staging, from the CSV.
  **Done.** New `decoupler_small` part with a `separate 4000` impulse; per-group
  geometry (`craftGroupBounds/Radius`, `aeroGroupCrossSection`) and per-group fuel,
  mass and thrust; `sim/staging.h` fires the DEEPEST decoupler in the flown group;
  `craftBodySplit` / `craftBodyRebuild` / `craftBodySeparate` in `phys/craftbody.c`;
  `scene/world.c` now holds up to `WORLD_BODY_MAX` = 4 bodies with an active index,
  stages on **KEY_A**, and draws every body in two contiguous runs so C19's single
  `C3D_DrawArrays` survives. **Measured, two independent Azahar runs:** the staging
  frame cost **3.197 ms** of work both times (frame 615 of run 1, frame 553 of run 2),
  against the **13.00 ms** budget — 25% of it — with `wall_ms` staying at 16.714 and
  no frame dropped. Baseline work rose 0.733 → 0.794 ms afterwards, which is the
  second body being stepped. Host suite **757 → 877 assertions, 0 failed**;
  red-checked at each step (disabling the group filter in the geometry pass gave 18
  failures, the group-root refusal 5, the depth choice 1, and the subtree-membership
  filter 14). **Bug found and fixed by those tests:** `craftGroupAssignSubtree` walked
  the parent tree without regard to group id, so firing an upper decoupler dragged an
  already-jettisoned lower stage into the new group — measured as group 1 holding 0
  parts and group 2 holding 5. Fixed with `craftGroupAssignSubtreeFrom`.
  **Accepted fidelity cost:** each `CraftBody` owns its own `b2cWorld`, so two
  separated stages CANNOT collide with each other — a spent booster falls through the
  stage it just released. Recorded in `source/phys/craftbody.h`.
- `[x]` **5.3 — Structural failure + collision damage.** Joint stress breaks welds
  and splits the body.
  **Done.** New pure-sim `source/sim/damage.c` — `damageJointForce` returns the axial
  load a join carries as `|m_above * (a - g) - T_above|` in the craft's own frame, and
  `damageFailedJoints` reports the overloaded slots worst-first. New `strength` keyword
  on parts (`source/sim/part.c`, zero = indestructible). `phys/craftbody.c` MEASURES the
  acceleration as the velocity delta across one 1/60 s substep — `phys/b2c.h` has no
  contact or impulse API, so there is no PostSolve to read — and breaks at most
  `CRAFTBODY_BREAK_MAX` = 1 join per body per frame, the substep loop bailing out the
  moment one goes. `scene/world.c` `breakJoints()` turns each report into a real split
  through the same `stagingSplitAt` / `craftBodySplit` path a decoupler uses, and the
  HUD gained `brk` (row 28) so a break and a fired decoupler — which both raise
  `bodies` — can be told apart. **Measured in Azahar, one run:** the break frame cost
  **2.874 ms** of work (frame 1224) against the **13.00 ms** budget — 22% of it — with
  `wall_ms` at 16.714 and no frame dropped; median work rose 0.743 → 0.816 ms
  afterwards, the second body being stepped for ever. **Visual proof from the same
  run:** `t020_none.png` shows the stack lying on the terrain in pieces with the
  engine detached, HUD `bodies 2 grp 0 brk 1`, `m 8700/8160` — the 300 kg bottom
  engine gone from the Box2D mass. Host suite **877 → 955 assertions, 0 failed**,
  red-checked three ways (3, 17 and 18 failures from three separate deliberate
  breakages of `damage.c`, back to 955/0 on restore). **Bug found and fixed:** the
  first `strength` was 1500000 N, which put the failure threshold at 179 m/s² — under
  the ~198 m/s² the craft's own 0.5 m spawn drop produces, so the rocket broke its own
  bottom join before the player touched anything (`bodies 2 grp 0 brk 1` with
  `m 8700/8400` on a craft still sitting on the pad). Retuned to **4000000 N**, with
  the arithmetic and the failure written into `data/parts.txt`'s header so it cannot be
  re-derived wrongly. **Accepted fidelity cost:** one break per body per frame, so a
  craft with several simultaneously overloaded joins sheds them over consecutive
  frames rather than all at once, and `WORLD_BODY_MAX` = 4 silently refuses breaks
  past the fourth body until 5.4's debris budget replaces it.
- `[x]` **5.4 — Debris budget + despawn (C16).** **Done.** `source/sim/debris.h` /
  `debris.c` hold the whole policy as two pure functions over a `DebrisInfo` array, so
  it is host-testable without a Box2D world: `debrisExpired` returns the bodies that
  have earned deletion, oldest first, and `debrisOldest` picks the one to evict when a
  new body is needed and there is no room. The caller decides what "on screen" means —
  `world.c` fills `on_screen` from `viewportAccepts` on the projected centre and the
  group radius in pixels, the same test 4.7 already uses for parts — so the policy
  never has to know about the camera. Three conditions must ALL hold before a body is
  deleted by expiry: it is not the body being flown, it is off screen, and it is
  strictly above the atmosphere top. Deliberately NOT reasons to despawn: being
  motionless, being asleep, being on the ground, or being merely old — wreckage the
  player can still see stays for ever, which is the behaviour SFS has.
  `world.c` gained `dropBody` (swap-with-last, `craftBodyExit` first, active index
  fixed up, draw lists rebuilt), `buildDebris` (project every body once per sweep),
  `expireDebris` (called each frame after `breakJoints`) and `makeRoom` (called before
  every body-creating event, in `fireStage` and in `breakJoints`). `WORLD_BODY_MAX`
  went **4 → 8** now that a full budget can free a slot instead of silently refusing.
  A `bodyAge` array plus a monotonic `s_bodySeq` gives "oldest" a meaning that survives
  the swap-with-last; `s_breaksGone` keeps 5.3's `brk` counter from going DOWN when the
  wreck carrying a break is deleted. HUD row 28 now reads `bodies N grp G brk B dsp D`.
  **Tests:** the host suite went 955 → **989 passed, 0 failed** (`tests/test_debris.c`,
  ~190 lines). Red-checked by breaking `debris.c` three ways — dropping the `active`
  guard (4 failures), making the atmosphere boundary inclusive instead of exclusive
  (1 failure), and reversing `debrisOldest`'s comparison (2 failures) — each reverted
  back to 989/0.
  **Measured, in Azahar.** Neither C16 path can fire in the SHIPPING configuration: a
  5-part craft makes at most 5 bodies, under the cap of 8, and with no attitude control
  until 5.5 the rocket tips over during ascent and never reaches the 50 km atmosphere
  top. A check that cannot go red proves nothing, so both paths were forced with probe
  builds and the shipping values then restored.
  *Eviction* — `WORLD_BODY_MAX` temporarily 2: stage at t17, crash, and the HUD read
  `bodies 2 grp 0 brk 2 dsp 1` — the budget held the count at the cap and the spent
  stage was evicted to make room for the wreckage (`shots54d/t042_none.png`). Worst
  non-cadence frame of that whole run: **3.016 ms** of the 13.00 ms budget (frame 2845,
  wall 16.714), and the only frame over 17.5 ms in 3321 was frame 1, the 92 ms first
  frame. *Expiry* — `ATMO_H` temporarily 800.0: stage at 1057 m off screen and the HUD
  read `bodies 1 grp 0 brk 0 dsp 1` with `plume 0v of 1 engine`, the lower stage gone
  (`shots54g/t018_none.png`). Worst non-cadence frame of that run: **0.875 ms** — an
  expiry is `craftBodyExit` plus a draw-list rebuild and does not show above the noise.
  Both probes reverted (`ATMO_H` 50000.0, `WORLD_BODY_MAX` 8) and re-run: the shipping
  build reads `bodies 4 grp 0 brk 2 dsp 0` after the same flight, i.e. nothing despawns
  when nothing has earned it (`shots54h/t046_none.png`).
  **Cost:** `.bss` 86,784 → **103,264 B** for the 4 → 8 raise, +16,480 B (~4,120 B per
  body slot); `text` 336,300 → 336,148.
  **Not verified:** every figure above is desktop-CPU Azahar, not hardware; and the
  expiry path has never been exercised at the real 50 km atmosphere top, because no
  craft this project can currently build can climb that far.
- `[x]` **5.5 — Multi-engine thrust, gimbal, RCS, torque.** **Done.** Thrust stopped
  being one force at the centre of mass. `source/sim/thrust.h` / `thrust.c` turn a list
  of `(local point, local direction, newtons)` into a resultant `Wrench` — force plus
  torque about a given centre — with `thrustGimbalAngle` clamping the player's −1..+1
  command to the part's own `gimbal` range and `thrustAxial` reporting how much of the
  resultant still points along the hull. `source/sim/rcs.h` / `rcs.c` solve the other
  half: given a thruster layout, a steer command and a translate command, decide which
  nozzles open, with `RCS_HELP_EPS 0.05f` so a nozzle that barely helps stays shut
  rather than burning propellant for nothing. Both are pure and host-tested.
  `phys/craftbody.c` now applies each engine through `b2cBodyApplyForceLocal` at the
  part's own offset, so **Box2D produces the torque itself** rather than being handed
  one, and `pushRcs` does the same for the four-nozzle blocks. `data/parts.txt` gained
  `gimbal 5` on `engine_small` and a new `rcs_block` part (500 N per nozzle — 8700 kg
  craft, a 2000 N·m couple over a 2 m arm; the arithmetic is in the file header).
  Controls: the D-pad's left/right axis steers, `Y` toggles RCS, `X` + circle pad
  translates. HUD row 29 reads `st±N gim±D w±R Y/y open/blocks` — command AND result
  side by side, because a full steer with a zero gimbal and no open nozzles is a craft
  with nothing to steer with, not a broken control.
  **Sign convention settled:** `steer` is positive counter-clockwise *everywhere*
  (Box2D angular velocity, `v2Cross`, `rcsSolve`). The single flip lives in
  `burnAndPush` — `thrustGimbalAngle(-cb->steer, range)` — because a nozzle swung CCW
  pushes the tail CCW and therefore the nose CW.
  **Tests:** host suite **1093 → 1138 passed, 0 failed**. Red-checked five ways against
  `tests/test_part.c` (2, 2, 2, 2 and 6 failures from five separate deliberate
  breakages), each restoring to 1138/0. Atlas determinism proven by `gen_atlas.py
  --check` (identical sha1s) and the `rcs_block` nubs verified numerically — `3A4049`
  exactly two texels wide at both ends of rows 0 and 3 — not just by eye.
  **Measured, in Azahar.** *Gimbal authority* (`shots55a/t018_dright.png`): steering
  right gave `st-1 gim +5.0`, exactly the data-file 5°, sign correct, on a 6-part
  8780 kg craft at `thr100% F 215044N`. *RCS* (`shots55a/t033_dleft.png`): `st+1
  gim +0.0 Y1/1` — engine off, so the gimbal is correctly zero, and exactly one nozzle
  of one block opens, which is what the geometry predicts because the ±Y pair has no
  moment arm. *The controlled turn* (`shots55d`, the PLAN criterion): `w` went
  **−0.4 → −29.1** under two seconds of right steer at `gim +5.0`, coasted to
  **−39.1** with the stick centred and `gim +0.0`, then an equal left steer at
  `gim −5.0` **nulled it to −3.4** and released at **+4.5 °/s**. The turn is
  commandable and, crucially, *stoppable*.
  **Frame cost of N engines:** unmeasurable at the only N the game can currently build.
  Over 2031 non-cadence frames of the turn run, work was p50 **0.755 ms** with both
  engines burning against p50 **0.791 ms** with both off — i.e. two live engines cost
  *less* than the terrain variation between those two stretches, and the worst frame in
  the entire run was **1.835 ms** of the 13.00 ms budget. The solve is O(parts) with
  `CRAFT_PART_MAX` 96, so the bound is known even though the measurement is not.
  **Bug found and fixed (harness, not game):** `run_azahar_keys.ps1` runs died at a
  clean `code=0` roughly a third of the time — twice in 5.4, twice more here, and the
  earlier occurrences were written off as unexplained. The cause is step *spacing*: a
  step list with steps one nominal second apart leaves no idle time, so the six focus
  clicks of one step land inside the previous step's, the emulator loses foreground and
  the app is closed under it. Steps two nominal seconds apart ran 11/11 and 21/21
  without a single failure. Nothing in APSIS was at fault — the last logged frame
  before each death was a healthy 0.756 ms.
  **Also fixed:** the D-pad steer keys are spelled `[` and `]` in the harness rather
  than `j`/`l`, because PowerShell hashtables are case-INSENSITIVE and `l` would have
  silently collided with the `L` zoom shoulder; and the screenshot tag rewrites them to
  `dleft`/`dright`, because `[` and `]` are legal in a filename but are PowerShell
  wildcards and a later `Test-Path` would have quietly matched nothing.
  **Not verified:** every figure above is desktop-CPU Azahar, not hardware; per-engine
  cost above N=2 is bounded but unmeasured; and the *feel* of the result is not mine to
  judge — gimbal authority works out at roughly **23×** RCS authority (≈56,500 N·m
  against ≈2,500 N·m), and a full-deflection hold will tumble the craft, which is
  physically what the data asks for but may not be what the game wants.

**⇒ PHASE 5 GATE — playtest.** Fly a two-stage rocket. Watch the CSV for the
staging frame.

---

## Phase 6 — Orbit, map, and time

**Outcome:** the game becomes a space game.

- `[x]` **6.1 — Rails transition.** Above atmosphere with no thrust, the craft
  leaves Box2D and becomes orbital elements. Thrust puts it back (C14).
  *Verify:* no visible position or velocity discontinuity across the transition.
  **DONE 2026-08-18 22:26.** `sim/rails` (hysteresis policy + capture/eval, 20 new
  host assertions, suite **1200/0**), a COM-state hand-off on `phys/craftbody`, and
  `stepOrRail` in `scene/world.c`. **Measured on device (Azahar) with an
  `APSIS_RAILS_PROBE` build that reports the seam from inside the transition:
  capture `dp 0.0000 m / dv 0.0000 m/s` @ 3016 m, release `dp 0.0001 m / dv 0.0000 m/s`
  @ 1999 m — 0.1 mm is 1/500th of a pixel at `MPP_NEAR`. One capture, one release,
  zero chatter, zero refusals.** Red-checked both ways: three host breaks produced
  3/5/1 failures, and dropping the COM offset from `craftBodySetState` moved the
  device release seam to **5.4516 m**. `railsCapture` returns bool and proves itself
  with a state→elements→state round trip, written `!(d <= tol)` because NaN compares
  false against everything — a purely radial state has no angular momentum and yields
  NaN elements. Probe used `-DAPSIS_RAILS_TOP=2500.0` because the default craft cannot
  reach 50 km (see the log's finding F7); the shipping `ATMO_H` was **not** touched.
  Full detail, the frame algebra, the three bugs fixed, and the retraction of the 5.5
  entry's Azahar early-exit root cause: `code-vault/wiki/apsis/apsis-log.md`.
- `[x]` **6.2 — Trajectory rendering (C9).** DONE 2026-08-18 23:01. The flown
  craft's conic drawn on the top screen as a fading cyan line, resampled every frame
  from either its rails elements or `orbitFromState` on its centre-of-mass state.
  Split along the line the host harness can reach: pure `sim/trajectory.c` (warp,
  open/closed sampling, `trajSegmentVisible`) is host-tested; `gfx/trajdraw.c`
  (projection through `Camera`, quad extrusion) is device-only because it needs
  citro3d's types. **The PICA200 has no line primitive** — 128 points is 127 quads
  and 762 alpha-blended vertices, which is the whole reason C9 exists.
  *Host:* **1200 → 1245 passed, 0 failed**, red-checked five ways (3, 5, 2, 1, 1
  failures); the two that matter are the endpoint-inside and bounding-box
  substitutes for a real clip, caught by a chord crossing the screen with both ends
  outside and by a diagonal whose bbox overlaps but whose line misses.
  *Device* (`shots62c`, 33 steps): on the pad `trj 0 e 0 c 0`; flying at 0.25 m/px
  `e 2 c125`; zoomed out to 12000 m/px `e127 c 0`; back in `e 0 c127`. Red-checked on
  device — forcing `trajSegmentVisible` to `return true` turns the hard zoom-in
  reading into `e127 c 0`. *Cost:* p99 work **3.773 ms** of 13.0; peak scene verts
  **1354**; bss 103,264 → **110,176** (+6,912 B).
  *Two bugs fixed:* a craft on the pad has `e = 1` and nothing NaN but a **zero
  semi-latus rectum**, so every sample landed on the planet's centre — the guard is
  `orbitSemiLatus(&o) > 1.0`, not a finiteness test; and the HUD read `e 0 c 0` for
  ever because `main.c` prints row 19 *between* `worldUpdate` and `worldDraw`, so
  draw-side counters must not be reset in the update. Full detail:
  `code-vault/wiki/apsis/apsis-log.md` at 23:01.
- `[x]` **6.3 — Map view** on the top screen: bodies, SOIs, craft, orbits, with
  body dots (C13), sub-pixel reject (C3) and the zoom LOD collapse (C2).
  **DONE 2026-08-18 23:50.** `source/sim/mapview.*` decides the tier
  (FULL / QUAD / DOT / NONE from a `MapLodPolicy` of 12 / 3 / 1 px, with C3's
  *pinned* clause promoting anything that must stay visible to a fixed icon rather
  than dropping it) and answers the two screen questions — including the SOI-ring
  test, which must reject a ring wholly INSIDE the screen as well as one wholly
  outside it, because that is the primary's own SOI on every surface-zoom frame.
  `source/gfx/mapdraw.*` projects and emits; a body at `MAP_LOD_FULL` is
  deliberately **not** drawn there, because leaving it to the terrain system —
  i.e. *not calling* the arc chunker, the angular LOD and the horizon cull — is
  the whole of C13's saving. `world.c` holds a `System` whose single root is the
  existing planet (`WORLD_MU`, `PLANET_R`); **the Sun, Mercury, Venus, Earth +
  Moon and Mars + moons are Phase 8.1's job and are not added here.** The craft
  collapse decides each body's tier **once** per frame and gates the plume loop,
  the part loop and the proxy loop on that one decision; the flown body is pinned
  and debris is not. Proxies go in the SAME contiguous run as the parts, so C19
  survives. `MAX_VERTS` grew by `MAP_MAX_VERTS` = 6,240 (linear heap, not .bss),
  sized for 8.1's bodies. HUD row 19 gained `L<full><quad><dot><none> M<dots><rings>`.
  Host suite **1245 → 1289 assertions, 0 failed**, red-checked five ways
  (3, 5, 2, 1, 1 failures). **Measured on the device:** the tier boundaries land
  on the policy to four decimals — FULL→QUAD at `d_px` **11.9546** (threshold 12),
  QUAD→DOT at **2.9974** (threshold 3) — and the craft's vertex contribution goes
  **36 → 6**. A/B against a build with the collapse disabled, same deterministic
  zoom ramp, 514 frames: total verts 376 → 346 (QUAD) and 340 → 310 (DOT),
  `cmdlist` p50 0.677 → **0.650** and 0.608 → **0.589** ms. `work` p50 **0.786 ms**
  of 13.00, `wall` p50 16.714 (59.83 Hz), 4 draws. Red-checked on the device too:
  forcing every tier to FULL gives 1,201 rows of `craft_v 36`, and dropping C3's
  pinning makes the flown craft vanish (`tier3 craft_v 0`). Visual + HUD proof
  captured: stack → quad → dot, `L1000` → `L0100` → `L0010`.
  *Three bugs fixed:* `sim/craft.h` and `sim/soi.h` both defined a type called
  `Craft` and had never met in one translation unit — soi.h's is now `SoiCraft`;
  the device probe reopened its own CSV with `"w"` after finishing and **truncated
  its only real data**, caught by a non-resetting `ramp` column reading 2398 on the
  row labelled frame 0; and the overdraw meter charged a collapsed body for six
  full-size sprites, which the A/B exposed as a `pixels` column that did not move
  while the vertex column moved 36 → 6. Full detail:
  `code-vault/wiki/apsis/apsis-log.md` at 23:50.
  **Not verified:** the map layer has never drawn anything on the device — with one
  celestial body, C13's dots and the SOI rings emit nothing (`map_v` 0, `M00`) on
  every frame, and cannot until Phase 8.1.
- `[x]` **6.4 — Time warp** to 100,000×. Analytic, so it must measure the same as
  1×. *Verify:* frame time at max warp vs 1× — expect no meaningful difference.
  **DONE 2026-08-19 00:37.** `source/sim/warp.*` is the whole rule set, in pure
  scalars: a nine-rung ladder **1, 2, 5, 10, 50, 100, 1000, 10000, 100000** and a
  ceiling, `warpMaxLevel`, that decides in four ordered steps — (1) a NULL, a
  non-finite input or `dt <= 0` gives 0; (2) **anything off rails, or any craft
  under command, gives 0** (warping a Box2D step is not analytic, so it is simply
  not offered); (3) a periapsis clear of `safe_r` gives the **top rung**, which is
  what makes 100,000× reachable at all; (4) otherwise the rate is capped so one
  frame advances no more than `period / 256` of the orbit — `WARP_ORBIT_STEPS`,
  or `WARP_OPEN_MAX_S` = 600 s on an open conic, which is a *sampling* limit, not
  a performance one: at 100,000× a 1,181 s orbit would jump 1,667 s per frame and
  the craft would teleport past its own periapsis. `world.c` owns the level
  (warp is a property of the world clock, not of the flown craft), rebuilds a
  `WarpLimit` every frame from the live rails state, and applies **`warpClamp`
  after the input** so a ceiling that drops mid-orbit pulls the player down with
  it rather than waiting for the next press. SELECT steps up, B steps down,
  neither wraps. HUD row 18 col 27 reads `x<rate> <level>/<max>`.
  Host suite **1289 → 1312 assertions, 0 failed**, red-checked five ways
  (1, 1, 3, 2, 2 failures). **Measured on the device**, nine rungs × 180 frames,
  the ladder driven by frame count so the sample is identical on every rung:

  | lvl | rate | work50 | work99 | wall50 | cmd50 | sim s per real s |
  |---|---|---|---|---|---|---|
  | 0 | 1 | 1.689 | 3.694 | 16.714 | 0.935 | 1.0 |
  | 4 | 50 | 1.704 | 3.707 | 16.714 | 0.936 | 50.0 |
  | 5 | 100 | **1.722** | 3.735 | 16.714 | 0.938 | 100.0 |
  | 8 | 100000 | 1.709 | 3.726 | 16.714 | 0.939 | 100000.0 |

  1× is **1.689 ms** and 100,000× is **1.709 ms** of the 13.00 ms budget — +0.020 ms,
  **0.15%** — and `wall50` is 16.714 ms (59.83 Hz) on every rung. The spread across
  the whole ladder is 0.033 ms and is **not ordered by rate**: the slowest rung is
  100×, above both 1,000× and 100,000×. The run was repeated and reproduced every
  figure in the table **to three decimal places on all nine rungs**, so the noise
  floor is below 0.001 ms and that 0.033 ms is a fixed property of the scene, not
  of the warp. What settles it is that the scene is *provably identical* on all
  nine rungs — `verts` 1056, `draws` 5, `pixels` 207,049, `craft_v` 6, `traj_v`
  762 — so the only thing that differs between 1× and 100,000× is the multiply in
  `warpAdvance`. **Both zoom levels were measured:** at `MPP_START` (terrain and
  sky only, everything else culled) 1.282 → 1.304 ms; at 7,000 m/px, with the whole
  418 km orbit on screen, the craft drawn as its 6.3 collapsed dot and **all 127
  trajectory segments surviving the C9 cull**, 1.689 → 1.709 ms. The second
  configuration exists because the first was the cheapest frame in the game and
  answered the question about a frame that was not drawing the thing being warped.
  *Cost:* text 365,532 → **368,284** (+2,752 B), data unchanged, bss +8 B.
  **Red-checked on the device three ways:** making `warpAdvance` ignore its level
  collapses the sim-seconds column to 1.0 on every rung, which is what proves that
  column is the clock and not a printout of the rate that was asked for; injecting
  an *elliptical* orbit (85% of circular speed) drops the periapsis into the air so
  rule 4 bites and the ceiling reads **5 on every row**, matching the arithmetic
  exactly (a = 327,632 m → period 1,181.0 s → budget 4.613 s → rate ≤ 276.8 → level
  5); and removing the final `warpClamp` with that same orbit puts the level
  **above the ceiling on 1,046 rows**, running 1,000× / 10,000× / 100,000× against a
  `max` of 0 — the exact failure the clamp exists to prevent.
  **Input proved on the device:** nine SELECT taps walked 0 → 8 (frames 0, 488,
  823, 1160, 1492, 1827, 2157, 2490, 2819) and the ninth press *at* the ceiling did
  not wrap; three B taps walked 8 → 7 → 6 → 5. HUD captured at `x1 0/8`, `x2 1/8`,
  `x100000 8/8`, `x100 5/8`. On the **shipping** build the craft is on the pad, so
  the readout is `x1 0/0` before, during and after a SELECT press — rule 2 doing
  its job. That is also why the input proof needs the probe: the shipping craft
  cannot reach space, so `WARP_PROBE_HOLD=0` keeps the orbital injection but hands
  the ladder back to the buttons.
  *One bug fixed:* `tests/test_soi.c:67` had carried a `-Wunused-variable` on a
  semi-major axis that was never used — the state vector there is built from the
  periapsis radius and speed. Removed, with a comment saying so.
  *One tool gap closed:* `tools/run_azahar_keys.ps1` had no SELECT key, so 6.4's
  primary input could not be exercised at all. `s` = `0x5D` (VK_APPS), read out of
  Azahar's own `qt-config.ini` (`button_select="code:16777301"` = `Qt::Key_Menu`)
  rather than guessed. Full detail: `code-vault/wiki/apsis/apsis-log.md` at 00:37.
  **Not verified:** the open-conic branch of rule 4 (`WARP_OPEN_MAX_S`) has host
  tests but has never run on the device — nothing in the world can reach escape
  velocity yet.
- `[x]` **6.5 — Manoeuvre nodes** with prograde/retrograde/normal handles and a
  predicted resulting orbit. **DONE 2026-08-19 01:34.** `source/sim/node.*` is the
  whole model: a `ManoeuvreNode` is `{active, t, dv_pro, dv_norm}` and nothing
  else, and `nodeResultOrbit` evaluates the craft's conic at `t`, adds the burn to
  the velocity **only** — position untouched, the standard impulsive
  approximation — and rebuilds elements from the new state. The basis
  (`nodeBurnBasis`) is **orthonormal**: prograde is v̂ and normal is v̂ rotated a
  quarter turn, signed to point away from the primary. It is deliberately *not*
  r̂/v̂, because on an eccentric orbit those two are not perpendicular and the two
  handles would fight each other everywhere except at the apsides.
  **On the word "normal":** this simulator is 2D, so there is no out-of-plane
  direction to be normal *to the plane* of. The second handle is normal to the
  **velocity**, in-plane — the axis KSP calls radial-in/out. That is the complete
  in-plane handle set and the only thing "normal" can mean here.
  `nodeAdjust` clamps the **magnitude** to `NODE_DV_MAX` (5,000 m/s) by scaling
  both components together, so hitting the limit preserves the burn direction
  instead of squaring it off against an axis.
  **Input is the touch screen, because every button was already taken** — A stages,
  B steps warp down, X is the translate modifier, Y toggles RCS, L/R zoom, SELECT
  steps warp up, the D-pad is throttle and steering, START exits. The left
  `NODE_TIME_COL` = 80 px slides the node around the orbit (a full-height drag is
  one revolution, taken from the live period); anywhere else sets the burn, x for
  prograde and −y for normal at `NODE_DV_FULL` = 200 m/s per full width; a tap
  outside the column places a node at the next apoapsis and a tap inside it clears
  one. Asymmetric on purpose: placing is the common action and gets the big target,
  clearing is destructive and gets the narrow one. Drags are **absolute from the
  gesture's anchor**, not accumulated, so lifting and re-placing the stylus refines
  rather than jumps. HUD **row 30** — the only free row, and only free in a
  non-`APSIS_RAILS_PROBE` build — reads `nd<ok> <dv> p<pro> n<norm> e<eta> v<verts>`.
  `worldNodeActive` and `worldNodeOk` are separate on purpose: a retrograde burn
  large enough to cancel the orbit is a legitimate node with a degenerate conic,
  and collapsing the two would report "no node" for one the player is mid-drag on.
  Host suite **1312 → 1381 assertions, 0 failed**.
  **Measured on the device**, eight delta-v rungs × 120 frames, the node placed and
  driven from `APSIS_NODE_PROBE` so the ladder is identical every run. The probe
  logs sim/node's answer beside a closed form computed in `world.c` from the
  injection constants alone — vis-viva for the energy, `r·v` for the angular
  momentum — sharing no code with the module under test:

  | dv m/s | node ap | closed-form ap | Δ | node pe | work50 | work99 | cmd50 | wall50 |
  |---|---|---|---|---|---|---|---|---|
  | 0 | 418,550 | 418,550 | **0** | 418,550 | 2.415 | 5.689 | 1.322 | 16.714 |
  | 25 | 446,834 | 446,834 | **0** | 418,550 | 2.420 | 5.701 | 1.325 | 16.714 |
  | 50 | 477,601 | 477,601 | **0** | 418,550 | 2.419 | 5.697 | 1.325 | 16.714 |
  | 100 | 547,956 | 547,956 | **0** | 418,550 | 2.420 | 5.701 | 1.325 | 16.714 |
  | 200 | 737,968 | 737,968 | **0** | 418,550 | 2.420 | 5.701 | 1.325 | 16.714 |
  | 400 | 1,603,506 | 1,603,506 | **0** | 418,550 | 2.413 | 5.694 | 1.318 | 16.714 |
  | 800 | *open* | *open* | — | 418,550 | 2.488 | 5.770 | 1.317 | 16.714 |
  | 1600 | *open* | *open* | — | 418,550 | 2.487 | 26.381 | 1.317 | 16.714 |

  The predicted apoapsis matches the independent closed form **to the metre on
  every closed rung**, and both agree the orbit is open at 800 and 1,600 m/s
  (circular speed at that radius is 1,542.2 m/s, escape is 2,180.9, so escape needs
  638.7 m/s of prograde). Periapsis stays at exactly the burn radius on all eight
  rungs, which is what a purely prograde burn from a circular orbit must do and is
  a check the timing columns cannot fake. The injection really is circular —
  `cur_ap` = `cur_pe` = 418,550 m on every row, logged for exactly that reason.
  *Cost:* the second conic is **+0.725 ms** — `work` p50 **1.690 → 2.415 ms** of the
  13.00 ms budget, measured against an A/B baseline built from the same source with
  the node probe left out, so the two runs differ only by the node. 762 extra
  vertices (`verts` 1,056 → 1,818) and **no extra draw call**: both conics are built
  into one contiguous run of the vertex buffer before the count is taken, so `draws`
  stays at 5. `wall` p50 is 16.714 ms (59.83 Hz) in both, and **no frame in 960
  exceeded 13.00 ms of work** in either. C9's segment cull works on the node conic
  too: at 400 m/s the 1.6 Mm apoapsis pushes 11 of the 127 segments off screen,
  `verts` drops 1,818 → 1,752, and 11 × 6 = 66 exactly.
  *Cost in flash:* text 368,284 → **372,236** (+3,952 B), data 7,664 unchanged,
  bss 111,528 → **113,752** (+2,224 B, the second 128-point sample buffer).
  **Red-checked on the device:** scaling the burn by 1.01 inside `nodeResultOrbit`
  makes the two columns disagree on every rung that has a burn — +295 m at 25 m/s,
  +32,455 m at 400 m/s — and leaves the 0 m/s rung identical, which is the correct
  behaviour for a check that compares a prediction against arithmetic. It does *not*
  go red on the two open rungs, where both columns say "no apoapsis" either way;
  that half of the ladder is checked by the periapsis column instead.
  *Two bugs found and fixed:* (1) the probe reopened its CSV with `"w"` on the frame
  after it closed it, so a completed 960-frame run left a **zero-byte file** — the
  same reopen-and-truncate failure the 6.3 sweep had, and it looks identical to "the
  probe never ran"; the open guard now tests the done flag too. (2) `nodeBurnBasis`
  could return a garbage normal on a numerically radial trajectory, where r̂ and v̂
  are parallel and the sign of the cross product is noise; it now returns false
  below `NODE_RADIAL_EPS` = 1e-12. Both are host-tested, and the second was
  red-checked by deleting the guard and watching the assertion fail.
  **Not verified — the stylus input path.** The desktop key harness posts touch
  events to Azahar's render child window, and the game does not see them: with a
  node-free build in orbit, taps at 3DS (200,120) and (40,120) left HUD row 30
  reading `nd --` at t=5 s, 10 s, 16 s and 21 s — i.e. no node was ever placed.
  Everything above about placing, dragging and clearing is therefore **unproven by
  anything but reading the code**; the numbers are unaffected, because the probe
  drives the node directly and never goes near `hidTouchRead`. Filed as **H20**.
  Full detail: `code-vault/wiki/apsis/apsis-log.md` at 01:34.
- `[x]` **6.6 — Multiple craft** and switching between them. **Done 2026-08-19
  02:10.** Most of it already existed: `WORLD_BODY_MAX` is 8, `s_body[]` /
  `s_bodyCount` / `s_active` were already there from 5.2, `activeBody()` was
  already the single point every HUD getter and every input path goes through,
  `s_rails[]` and the map LOD tier were already per-slot, `dropBody` already
  refuses to remove `s_active` and `DebrisInfo.active` already exempts it from
  both expiry and eviction. So the whole of 6.6 is **flipping `s_active` at
  runtime** — control, HUD, despawn exemption and map pinning all follow for
  free.
  - **The input is the L+R chord**, edge-triggered on whichever shoulder
    completes it. A chord because there is nothing else left: A stages, B steps
    warp down, X is the translate modifier, Y toggles RCS, L and R zoom, SELECT
    steps warp up, the D-pad is throttle and steering, START exits, and since
    6.5 the touch panel is the manoeuvre node's. **L+R is the one combination
    that already means nothing** — the two contributions to `zoom` are +1 and
    −1, so holding both nets to zero and the camera sits still. Every other
    chord would have had to steal from a control that does something. *This is a
    one-line change and it is the kind of thing that is cheap to overturn — it
    is on the end-of-phases list for that reason.*
  - **The switch is ordered before the physics loop**, so the body that steps,
    stages, throttles and steers is the one just switched to — and, more to the
    point, **before `expireDebris()`**. A body that is off screen and above the
    atmosphere is one frame from being swept, and switching to it after the
    sweep would hand the player a craft that had already been deleted.
  - **The manoeuvre node is cleared on switch.** `s_node` is planned against
    `s_curOrbit`, which belongs to whichever body is active; carrying it across
    would leave a burn plotted against another craft's orbit and read as the
    planner having gone wrong. Cleared rather than reinterpreted, the same
    refuse-rather-than-guess rule 6.4 used for warp.
  - **HUD:** `N/M` on the end of row 28, 1-based — which of the N alive bodies
    is flown. No row was free; it belongs beside `bodies`, which says how many
    craft exist while this says which one everything is pointed at. The row
    reaches column 37 with it, inside the 40-column console.
  - **Measured on device, twice, identically.** Stage on A at t=6 to get two
    bodies, then L+R at t=10 and again at t=14: row 28 reads `bodies 2 grp 0 …
    [A] 1/2` → `bodies 2 grp 1 … [A] 2/2` → `bodies 2 grp 0 … [A] 1/2`. **`grp`
    moves with it**, which is the part that matters: `worldCraftGroup` reads the
    active body, so the flown craft really changed rather than a label. Row 29
    corroborates independently (`y0/1` → `y0/0` — the booster has no RCS
    blocks), as do `g9.807/rho1.2185` → `g9.806/rho1.2172`, the two bodies being
    at slightly different altitudes. It stays at `1/2` at t=16 and t=18 with the
    chord released, so it is edge-triggered and not free-running.
  - **Cost: nothing measurable.** `wall` p50 **16.714 ms** (59.83 Hz), `work`
    p50 **0.780**, p99 **2.864**, max **3.219** of the 13.00 ms budget, **0 of
    1,520 frames over budget**. Two runs of the same build agree to **0.000 ms
    on `work` p50** and 0.006 ms on the single worst frame — that is the noise
    floor, and the change (two bitwise tests per frame) is far below it. `draws`
    4 and `verts` 188 throughout. *These are pad-altitude numbers and are not
    comparable to 6.5's orbital baseline.* Flash: text 372,236 → **372,468**
    (+232 B), data 7,664 unchanged, bss 113,752 → **113,760** (+8 B).
  - **Red-checked on device.** Neutering the one line that advances `s_active`
    and re-running the identical sequence leaves `grp 0 … 1/2` on all three
    frames, so the check goes red exactly where the bug would be. Host suite
    **1381 passed, 0 failed** (`world.c` is device-only, so this confirms no
    regression rather than covering the change).
  - **Not verified:** that switching clears an *active* node. Placing one needs
    the stylus, which the desktop harness still cannot drive (H20) — so the
    `nodeClear` call was only ever exercised with no node present. `nodeClear`
    itself is host-tested. Folded into **H21**.

**⇒ PHASE 6 GATE — playtest.** Reach a stable orbit. Warp. Plan a burn. This is
the first build that is recognisably the game.

---

## Phase 7 — The build editor

**Outcome:** you can build your own rocket with the stylus.
**Why this late:** it is the **highest performance risk in the project** — high
part count, full UI, stylus drag, and no welding possible because the whole point
is that the parts are separate. SFS itself crashes here on mobile. It gets built
only once the frame budget is proven everywhere else.

- `[x]` **7.1 — Bottom-screen part palette** and top-screen build canvas.
- `[x]` **7.2 — Stylus placement, attach-node snapping, drag, rotate, mirror.**
  *(Resistive touch is genuinely* better *than a phone here — it is precise.)*
- `[x]` **7.3 — Staging configuration UI.**
- `[x]` **7.4 — Save / load craft** to SD. Amortised or behind a loading screen —
  never a hitch.
- `[x]` **7.5 — Editor-specific culling** (C20 dirty-rect skip, palette virtual
  scrolling — only visible palette entries generate geometry).
- `[x]` **7.6 — Editor stress test.** Worst case: **150 parts, full palette open,
  dragging.** Measured against the same 13.0 ms target.

  `CRAFT_PART_MAX` had to go **96 → 160** before the test could exist at all, which
  cost **bss 144,752 → 190,640 B** (+45,888) and **text 400,348 → 400,676** (+328);
  `CRAFTFILE_MAX_BYTES` is now derived from the cap rather than typed (12,352 →
  20,544), and `scene/editor.c`'s `PartSprite ps[]` moved off the 32 KB main-thread
  stack. Measured stack usage after the raise: `aeroGroupCrossSection` 3,912 B,
  `burnAndPush` 3,320 B, deepest call chain ≈ 4.3 KB.

  Two 150-part craft, both built through the editor's own `editorFindSnap` +
  `editorPlace` path (nothing hand-placed), measured in Azahar, Old 3DS:

  | craft | parts on screen | work p50 | work p99 | worst frame | over 13.0 ms |
  |---|---|---|---|---|---|
  | 251 m stack (realistic) | 5 of 150 | **0.983** | 1.174 | 7.940 (load) | **0** |
  | 5 m cluster (max draw) | 150 of 150 | **1.021** | 1.213 | 3.471 (load) | **0** |

  Dragging with a live ghost over a 150-part craft, split out of the same run:
  **p50 1.242 ms, max 1.385 ms** across 270 frames — 9.6% of the 13.0 ms budget.
  The one frame worth naming is the **load**: `craftFileParse` runs on the MAIN
  thread inside `craftStorePoll`, so applying a 150-part save costs **7.940 ms** on
  the chained craft (reproduced twice — 7.939 and 7.940, a noise floor of ~0.001 ms).
  Inside budget, and it is the number that grows if the cap is ever raised again.

**⇒ PHASE 7 GATE — playtest.** Build a big ugly rocket on purpose and try to make
it stutter.

---

## Phase 8 — The solar system

**Outcome:** somewhere to go.

- `[x]` **8.1 — Body data:** Sun, Mercury, Venus, Earth + Moon, Mars + Phobos +
  Deimos, at 1:20 scale, each with terrain formula, atmosphere, gravity, SOI.
  **DONE 2026-08-19 08:10.** `source/sim/bodies.*` is the whole system as a
  `static const` table in .rodata — no parser, because bodies are game content
  with no editor, unlike `data/parts.txt` (the rejected alternative and its
  reasoning are in the header). Radii and orbital distances are written as real
  kilometres and divided by `APSIS_SCALE` at compile time; **surface gravity is
  kept REAL**, so mu divides by 400 and everything in the sky runs sqrt(20) =
  4.47x faster — Earth's year is 81.7 days and the Moon's month 6.1 days.
  **The scale rule was read off the existing world, not invented:** world.c has
  flown a 318,550 m planet at 9.81 m/s² since 3.1, and that is 6,371,000 / 20
  exactly. Earth's row reproduces its radius, gravity, terrain seed and 3.4
  atmosphere bit for bit, and `tests/test_bodies.c` holds an independent copy of
  each literal and asserts it. Elements come from the JPL J2000 tables via
  `orbitSolveKepler`, so the planets start where they really were rather than in
  a line. **Terrain needed no new API** — `terrainInit(t, radius, seed)` already
  derives relief from the radius, so one seed per body is the whole formula
  (measured: Earth 12,367 m of relief, Moon 3,050 m, Phobos 19.1 m).
  **`Atmosphere` gained `rho0`**, defaulted to `AERO_RHO0`'s 1.225 so nothing
  before 8.1 moved, because with eight bodies a single global surface density
  would have made a Mars entry brake like an Earth entry (Venus 65, Earth 1.225,
  Mars 0.020 kg/m³). 68 new host assertions, **1811 passed / 0 failed**.
  Device A/B in Azahar, two runs each, identical to the millisecond both times:
  one body `work` p50 0.756 / p99 2.848 / max 2.926, eight bodies p50 **0.892** /
  p99 2.985 / max 3.063 — **+0.136 ms flat across the whole distribution**, i.e.
  19.4 µs per extra body per frame, 1.0% of the 13.0 ms budget, zero frames over.
  `verts` 182 and `draws` 4 in both, because the map still emits nothing: the
  probe sweep (`mapprobe.csv`, 1,201 frames, six new columns) shows all eight
  bodies classified every frame but every one of them off-screen at every zoom
  MPP_FAR allows. **C13's dot tier does fire** — on Phobos and Deimos, measured,
  contradicting the first draft of the comment that said it could not — and the
  off-screen test then discards it. The zoom that would reach the Moon is 8.2's,
  where a transfer has to be visible before it can be planned.
- `[x]` **8.2 — Interplanetary transfers** and SOI hand-off in flight. The gap 8.1
  left was that everything in flight was welded to Earth: one singleton `s_terrain`
  and `s_atmo`, a compile-time `WORLD_MU`, a `CraftBody` mu derived from a hard-coded
  `CRAFTBODY_G`, a camera bound to Earth's radius, and no SOI test on the craft at
  all. Five new pieces: `sim/soi` (`soiTransition` — a bare-state boundary test, exit
  checked before entry, at most one transition per call, nothing mutated);
  `craftBodySetPrimary` (swaps the borrowed terrain/atmosphere/mu **first**, sets the
  state second — that order is the whole correctness of the function);
  `adoptPrimary` + `handOffSOI` in `scene/world.c`; a camera range derived from
  `primaryOuterRadius()` instead of the old `MPP_FAR 12000.0`; and HUD row 27's
  `@<primary> <enters>/<exits>`. `s_terrain`/`s_atmo` are re-inited **in place** so
  every borrowed pointer stays valid. The hand-off runs after `stepOrRail` and after
  `expireDebris`, looped up to `SOI_HANDOFF_MAX 4` because one warped frame can cross
  two boundaries. **Measured 2026-08-19 08:20** (`APSIS_SOI_PROBE`, craft injected on
  rails 1.05 SOI outward from the Moon, 100 m/s in and 30 m/s cross-track, warp forced
  to level 7 = 10,000×, `soiprobe.csv`, 2,823 frames): **Earth → Moon at frame 10,
  sim t 1833.333 s** — `prim` 3→4, `ent` 0→1, altitude re-based from 23,131 km above
  Earth to 3,204 km above the Moon; and **Moon → Earth at frame 326, sim t 54,500 s**
  — `prim` 4→3, `ext` 0→1. On both, `dpos` and `dvel` printed **0.000000** at `%.6f`,
  so soi.h's "exact in position and velocity" is a measurement and not a claim, and
  `ref` stayed 0 — `railsCapture` never refused the re-capture, which is why the probe
  carries cross-track velocity at all (a craft aimed at the Moon's centre is purely
  radial about it and would have measured the refusal instead). Cost: the entry frame
  `work_ms` **2.630** against neighbours 1.458 / 1.435, the exit frame **2.528**
  against 1.418 / 1.263 — about **+1.2 ms**, 9% of the 13.0 ms budget, and the run's
  worst frame anywhere was 3.609 ms. The zoom fix is measured separately
  (`APSIS_MAP_PROBE` re-run, `mapprobe.csv`, 1,201 frames): **`map_v` > 0 in 157
  frames, peak 264 verts, 7 body dots and 2 SOI rings drawn at mpp 421,027**, where
  8.1's identical sweep recorded `map_v` 0 in all 1,201. Host suite 1824 passed / 0
  failed; shipping binary text 404,228, bss 190,664 — the probes are all
  `#ifdef`-gated and ship nothing. Warp overshoot is real and is **not** fixed here:
  at 100,000× a frame is ~1,667 s ≈ 1,300 km near the Moon against a 3,300 km sphere,
  so the boundary is crossed late; the error is in the acceleration history, not in
  position or velocity, and root-finding the crossing time is a Phase 9 question.
- `[x]` **8.3 — Landing detection, landed state, surface persistence.** A THIRD
  simulation mode beside Box2D and 6.1's rails. `sim/landing.{h,c}` is the whole
  decision: a craft parks when its lowest hull point is within **0.50 m** of terrain,
  its ground speed is **≤ 0.50 m/s**, its spin is **≤ 0.10 rad/s** and nothing is
  commanded — all four held continuously for **0.50 s**. The dwell is what rejects a
  bounce; every one of the four numbers is derived from something already measured in
  the game (0.50 m/s is 1/30 px per frame at `MPP_NEAR` 0.05; 0.10 rad/s is
  deliberately looser than the default craft's own uncommanded 0.063 rad/s roll).
  `SurfaceFix` stores the park as a polar radius + bearing about the primary's centre
  and is the AUTHORITY for where a parked craft is — `stepOrRail` draws from it and
  both exits (`unpark`, the lift-off branch) hand it back into Box2D through
  `craftBodySetState`, exactly as `railsRelease` hands a conic back. The release test
  is asymmetric on purpose: a parked craft's clearance, speed and spin are frozen
  readings, so `commanded` is the only live input that can unpark it. **No second crash
  model** — 5.3's damage already sees an impact as an acceleration.
  `sim/warp.h` gained a `parked` flag (a rule between 2 and 3): a parked craft has no
  conic, so rules 3 and 4 have nothing to reason about and it goes straight to the top
  rung. It sits AFTER `commanded`, so the frame the player throttles up is the frame
  the clock comes back to real time. `handOffSOI` CLEARS the landing on every body — a
  fix is a bearing about the OLD primary, and evaluating it about the new one would put
  an Earth-landed craft 318,550 m from the Moon's centre.
  **Two real bugs found and fixed inside 8.3, both of which made landing on an airless
  body impossible.** (i) `adoptPrimary` set the rails floor to `s_atmo.height` alone, so
  an airless body's floor was altitude **zero** and a craft descending onto lunar
  terrain above +0 m stayed on rails and flew through the mountain; it is now
  `max(atmosphere height, terrainMaxHeight)` — Earth bit-identical (50,000 > 12,367), the
  Moon becomes 3,050. (ii) `warpLimitNow`'s `safe_r` was `PRIMARY_R + PRIMARY_ATMO_H`,
  the same fault: every lunar orbit with periapsis above the reference radius was
  declared clear of the air and handed 100,000×, i.e. 1,667 s a frame through a 3,050 m
  peak. Both now read the same floor. Earth unchanged, so 8.1's and 8.2's numbers stand.
  MEASURED (Azahar, Old 3DS, world scene, default craft spawned at clearance
  **+0.005 m**): touchdown on **frame 31** — thirty frames of 1/60 s, i.e. exactly the
  0.50 s dwell — HUD row 21 reading `clr +0.005m AWAKE I 63559  LAND1/0`. Parked frames
  cost **0.886 ms** p50 of work (n=456 across two separate windows, identical in both)
  against **0.969 ms** for the same craft resting in Box2D but not yet parked: **−0.083 ms**,
  0.6% of the 13.00 ms budget. The touchdown frame itself was **3.090 ms** against a
  **3.009 ms** median for its own 30-frame spike cadence — **+0.081 ms**, inside that
  cadence's own 2.977–3.118 spread, so it is not distinguishable from noise. Warp while
  parked reached level **8** (100,000×, HUD `x1 0/8`); with the `parked` rule disabled and
  the binary rebuilt, the same landed craft read **0/7** — the check goes red. Under
  throttle the HUD read `0/0`, so rule 2 still outranks parked on device. Lift-off
  measured: D-pad throttle up gave `clr+18.928m ... --  1/1` with mass 8,500 → 8,321 kg.
  Host suite **1871 passed / 0 failed** (41 new landing assertions, red-checked two
  independent ways: removing the dwell reset broke 4 cases, widening the release test
  broke 3). Binary text 404,228 → **405,780** (+1,552), data 7,720 unchanged, bss
  190,664 → **190,944** (+280). NOT VERIFIED: nothing here has run on real hardware
  (H28–H31); no landing has been made on the Moon or any airless body, so the two
  rails-floor fixes above are proven by construction and by Earth staying bit-identical,
  not by a lunar touchdown.
- `[x]` **8.4 — Reentry heating** (visual + damage). `sim/heating.{h,c}` is a HEAT
  BALANCE, not an aerothermodynamics model: the craft is dumping `drag × speed` watts
  into the air, `HEAT_INTO_CRAFT` **0.02** of that comes back into the skin, and the skin
  radiates a fraction `HEAT_COOL` **0.05** of its own temperature per second, so
  `dT/dt = 0.02 · drag · speed / (mass · 9.0) − 0.05 · T` and the equilibrium is literally
  `rate / cool`. `settle()` **cools first and then heats**, which is not cosmetic:
  heating first makes the discrete fixed point `rate · (1 − cool·dt) / cool`, measured at
  **888.090 K** against the header's closed form **888.889 K** on the reference entry
  before the order was swapped. Glow starts at `HEAT_GLOW_T` **300 K** and the craft
  fails at `HEAT_FAIL_T` **1800 K**; `settle` tests BURNUP before IGNITE, because a frame
  violent enough to cross both at once is a destruction, not a light coming on.
  `gfx/heatdraw.{h,c}` is one quad per body, six vertices, appended to the SAME
  contiguous span as the plumes and the parts — so C19 survives and the glow adds **no
  draw call**. NO NEW ART: it modulates `ATLAS_PLUME`, which is already a soft
  orange-to-yellow falloff, so `data/parts_atlas.bin` is untouched. It is aligned to the
  **velocity and not to the craft**, because a craft with no attitude authority left is
  exactly the craft that reenters hot, and a fireball spinning with a tumbling rocket
  reads as a bug even to a player who could not say why. Burn-up raises ONE event and
  acts through 5.3's break machinery via a one-frame `s_heatBreak[]` handshake — there is
  no second destruction path — and `heatInherit` carries `temp` and `peak` to the child
  while clearing `failed`, so a hot craft disintegrates one joint per frame instead of
  stopping after the first. `heatBreakSlot` picks the highest-numbered non-root slot,
  which by craft.h's parent-is-lower-index invariant is a leaf, so a craft sheds
  extremities first. Cooling on rails and while parked uses the WARPED dt, so warping an
  hour away really does leave the craft cold.
  MEASURED (Azahar, Old 3DS, world scene, default 5-part 8,500 kg craft,
  `APSIS_HEAT_PROBE` seeding an entry at 45 km OFF RAILS and pinning the camera to the
  craft — the shipping camera does not follow it, so without the pin a screenshot of the
  glow would have been a screenshot of empty sky). **Shallow entry** (`HEAT_PROBE_VFRAC`
  1.0 = 1,654.7 m/s at the interface, 15° below the horizon, 5,094 frames): temperature
  climbed monotonically with drag from **0.1 K** to a peak of **851.7 K** at 19,209 m and
  1,024.7 m/s, then fell as the craft slowed. Glow ignited on frame **1,346** at
  **300.3 K** — frame 1,345 read exactly 300.0 K and drew **0** vertices, which is
  `heatingGlow` returning zero AT the threshold, i.e. the layer fades in rather than
  pops. On that frame `verts` stepped **72 → 78** (+6, one quad) and `draws` stayed at
  **4**. Frame cost: work p50 **1.307 ms** dark against **1.321 ms** glowing, and per
  30-frame spike-cadence phase the delta was **+0.015 ms** on 27 of the 30 phases —
  **0.12% of the 13.00 ms budget**. No burn-up and no break: `b0`, `brk 0`, one body
  throughout. **Steep entry** (`HEAT_PROBE_VFRAC` 1.3 = 2,151.2 m/s, 30°): burn-up fired
  on frame **1,644** at **1,800.7 K**, 18,837 m, 405,678 N of drag, and the craft came
  apart over four consecutive frames — bodies **1 → 2 → 3 → 4 → 5**, heat vertices
  **6 → 12 → 18 → 24 → 30**, peak **2,279.4 K**, glow saturated at **1.0000** — with `brk`
  staying at **0** the whole time, which is the column that proves this was the HEAT path
  and not 5.3's drag-load path. The break-up frames cost **1.468 / 1.488 / 1.523 /
  1.562 ms** against a 1.317 ms quiet median: the worst is **+0.245 ms**, no hitch. Five
  glowing bodies p50 **1.483 ms**, and that includes four extra Box2D bodies and four
  extra part transforms, so it is an upper bound on the glow's share. Screenshot `t018`
  of that run: a saturated white-yellow fireball standing off ahead of the debris along
  the flight path, HUD `*2064K`, `pk2064 b9`, `bodies 5`, `brk 0`, `draws 4`, overdraw
  2.16×, work 1.59 of 13.00 ms.
  RED CHECKS: the shallow run IS the negative control — same binary, same code path, peak
  851.7 K, and the destruction did not fire (`b0`, one body); the cull reads red for
  1,346 frames before ignition (`hv 0`) and green after (`hv 6`), with `verts` stepping
  by exactly 6 on the crossing frame. Host suite **1,929 passed / 0 failed** (58 new
  heating assertions, red-checked two independent ways beforehand — deleting the cooling
  term broke 11 cases, ordering IGNITE before BURNUP broke 1). Binary text 405,780 →
  **408,732** (+2,952), data 7,720 unchanged, bss 190,944 → **191,080** (+136); the
  shipping binary rebuilt after the probe runs measures identical, so the probe costs the
  shipping build nothing. KNOWN AND ACCEPTED: (i) `s_burnups` counts BURNUP EVENTS, not
  bodies destroyed — the steep run reported **9** for four splits, because `heatInherit`
  deliberately re-arms the child and the parent is re-armed after a cut lands, so both
  re-cross 1800 K on the following frame; it stops climbing once every body is a single
  part, which is the property that matters. (ii) A body on rails is cooled with its
  velocity frozen at capture, which does not matter in practice because the 20 s cooling
  constant makes the glow invisible inside a minute. NOT VERIFIED: nothing here has run
  on real hardware (H32–H35), and no entry has been flown at any body other than Earth.
- `[x]` **8.5 — Mission log / achievements** per body. `source/sim/mission.{h,c}` — the
  achievement table and the log are ONE object, deliberately, because separating them is
  how they drift: the log would say the craft landed on the Moon and the table would not,
  and there would be no way to tell which was right. Four flags per body, `MISSION_ARRIVED`
  / `ORBIT` / `LANDED` / `LEFT`, earned ONCE and never lost — and `missionEarn`'s return
  value IS the log trigger, so there is no second decision about whether an event is worth
  recording and the two cannot disagree. That also means world.c may drive it every frame
  with no "have I told them yet" test at the call site, which is exactly what it does. A
  FLYBY IS DERIVED, not stored: `ARRIVED | LEFT` without an orbit or a landing already IS a
  flyby, so a fifth flag would be a fact that could contradict the other four. The struct is
  plain old data with fixed-size arrays and no pointers because 8.6 is the persistent save
  and this is the part of the world that most obviously has to survive a power cycle —
  `bodies.h`'s enum comment already names the mission log as a reason its indices are
  append-only. The log is a 16-entry ring; `missionRecent` clamps to the number of entries
  that actually exist, without which a two-line log would hand out fourteen zeroed entries
  reading as events at the Sun at t = 0.

  FOUR EARN POINTS IN `scene/world.c`, each chosen so there is no second path that could
  miss it. ARRIVED is inside `adoptPrimary`, which IS the definition of "the craft is at
  this body now" — `worldInit` and `handOffSOI` both reach the scene through it. LEFT is in
  `handOffSOI` BEFORE `adoptPrimary` overwrites `s_primary`, because reaching that line is
  what leaving means. ORBIT is in the success branch of `railsCapture` in `stepOrRail`, and
  carries two load-bearing conditions: `orbitIsClosed`, because rails carry any coasting
  body and without it a hyperbolic flyby would be credited with an orbit (and could then
  never produce a flyby at all); and periapsis clear of `PRIMARY_R + s_railsPolicy.atmo_top`
  — THE SAME NUMBER 6.4's warp safety clamp uses — so "in orbit" means exactly what "safe
  to warp" means everywhere else rather than being a second opinion. LANDED is on
  `LANDING_TOUCHDOWN` and, like ORBIT, only for `b == s_active`: a spent booster that
  survives its own fall is not a landing the player made, and crediting it would mean a Moon
  landing could be earned by dropping litter on the way past. `s_touchdowns` still counts
  every body, because that counter is an instrument and this is an achievement.

  HUD: row 15, columns 29–39, ` M<flags><score>/<max>` — four letters for the CURRENT
  primary and the score across the system. That span because rows 16–30 are all spoken for,
  row 30 is the last row and belongs to the manoeuvre node, and rows 1–14 are the metrics
  overlay; row 15 is the CSV path, which ends at column 28 and is written once at start-up.
  The ceiling comes from `worldMissionMax()` and not a literal, so adding a row to
  `bodies.h` cannot leave a stale number on screen.

  MEASURED IN AZAHAR. `APSIS_MISSION_PROBE` exists because MISSION_ORBIT is earned inside
  `railsCapture` and NEITHER existing probe can reach that branch — 6.4's and 8.2's both
  write `s_rails[0].on = true` at init, so the capture never runs — and the default craft
  cannot fly there either. It injects a coasting state and leaves rails OFF, so the shipping
  capture runs for real. **VFRAC 1.0** (circular, 100 km): `cap 1`, flags **`AO--`**, score
  **2** — earned on the first stepped frame. **RED CHECK 1, VFRAC 1.45** (above escape):
  the capture still happens (`cap 1`) and the score stays **1** with flags `A---` — that
  isolates `orbitIsClosed` and nothing else. **RED CHECK 2, VFRAC 0.70** (periapsis about
  0.32 of the injection radius, i.e. underground): again `cap 1`, score **1**, flags `A---`
  — that isolates the periapsis test. Built together with 8.2's SOI probe (which defers
  8.5's injection so the run is "8.2's flight, 8.5's log"), a real **Earth → Moon → Earth**
  pass earned, in order: frame 0 Earth `A---` score 1; frame 10 primary **Moon**, score
  **3** (Earth took LEFT, the Moon took ARRIVED, `ent 1`); frame 326 primary back to
  **Earth** with **`A--D`**, score **4** (the Moon took LEFT, `exi 1`); frame 2,371 flags
  **`AO-D`**, score **5**, `cap` 0→3 — ORBIT earned on a genuine re-capture. The Moon's
  final record is `A--D`: arrived and departed, never orbited or landed, which IS the
  derived flyby. Screenshot at t=40 s reads ` MAO-D 5/32`, matching the CSV row exactly, so
  the picture and the log corroborate rather than each being believed alone.
  FRAME COST: A/B against the pre-8.5 binary over the same 2,940 frames — work p50
  **0.891 → 0.887 ms**, `cmdlist` 0.440 → 0.438, `draws` 4 in both. Per 30-frame cadence
  phase the median delta is **positive on only 2 of 30 phases**, mean **−0.0016 ms**: the
  cost is below the measurement floor, and its sign being negative is what says so. Nothing
  is earned per frame — every call site is an event — so the only per-frame work is the
  readout. Host **2,008 passed / 0 failed** (79 new assertions, red-checked two independent
  ways: removing `missionRecent`'s clamp → 3 failures, making `missionEarn` always return
  true → 4). Binary text 408,732 → **409,900** (+1,168), data 7,720 unchanged, bss 190,944
  → **191,352** (+272 = `sizeof(MissionLog)` exactly). NOT VERIFIED: nothing here has run
  on real hardware (H36–H38); LANDED has only been seen at Earth, where sitting on the pad
  earns it within seconds; and `gfx`/`phys` remain outside `Makefile.host`'s glob.
- `[x]` **8.6 — Persistent world save.** `source/sim/worldsave.{h,c}` — a text snapshot of
  the whole scene (clock, primary, active index, warp level, mission log, manoeuvre node,
  the ten event tallies, and per body: group, age, COM position and velocity, rotation,
  spin, throttle, rails, landed, surface fix, heat and every tank level), with the craft
  DESIGN embedded rather than referenced — a save that pointed at `craft.txt` would
  describe a different rocket the moment the player edited it. Numbers are written `%.17g`
  (double) and `%.9g` (float) so the round trip is bit-exact, not merely close.
  `source/scene/worldstore.{h,c}` puts it on the SD card at `sdmc:/apsis/world.sav`,
  mirroring `craftstore` — a per-operation worker thread, mkdir-as-fopen-failure retry.
  DELIBERATELY NOT SAVED: camera, terrain and atmosphere caches, `s_arc`, the rails and
  heat POLICIES, mu, the as-built stage count, and the warp ceiling — every one of them is
  either derived from the primary on the first frame or is a constant of the build.
  WHEN: on scene exit only (`worldExit`), and restored before the first frame is drawn.
  8.6 measured its own SD cost on the device — `worldStoreSave` **65.457 ms**,
  `worldStoreLoad` **50.541 ms** — three to four frames of a 16.71 ms budget, which no
  amount of threading fits inside one; both moments have no frame to hitch.
  BUG FOUND AND FIXED (load ordering): `worldStoreLoad` empties the craft it is handed
  when there is nothing to read, which is right — it is what stops half a file being
  flown — but `worldInit` built the pad rocket first and then offered that same live
  `s_ship` to the load. With no `world.sav` on the card the load failed and blanked the
  craft every body had borrowed a pointer to; the first device probe read `parts,0`,
  `applied,0`. The load now runs FIRST and `buildFreshWorld` is the fallback.
  BUG FOUND AND FIXED (heat policy): the two-boot test restored the world correctly and
  then the rocket came apart into **five bodies with `b9`** inside two seconds.
  `s_heatPolicy = heatingDefaultPolicy()` lived inside `buildFreshWorld`, which the
  restore path does not call, so a restored world flew with a zeroed policy — a
  destruction limit of **0 K** — and the 0.000863 K the save had faithfully carried was
  already over it. `brk 0` in the same HUD row is what proved no joint had failed and the
  heat model was the culprit. The policy now belongs to `worldInit`, before either path.
  MEASURED, device probe `APSIS_WORLDSAVE_PROBE` at frame 300 of a real ascent (fuel had
  drained 3600 → 3530.032 kg, altitude 66.2 m, so the snapshot is of a flying world and
  not of `.bss`): format round trip `capture 0.016 / write 0.719 / parse 0.407` ms,
  `ser_same 1` over 921 bytes of a 47,168-byte cap; SD round trip `sd_same 1`; scene round
  trip `apply_ms 3.232`, `apply_discrete_same 1`, max Δpos **0.000001 m**, Δvel, Δrot and
  Δfuel all **0.000000**, `apply_mu 995460945525` (Earth's, so `craftBodySetPrimary` set it
  rather than `craftBodyInit`'s hard-coded 9.81).
  PROBE RED CHECK: removing `craftBodySetPrimary` from `applyWorld` moved those columns to
  Δpos **0.473601 m**, Δvel **0.197789 m/s**, Δrot **0.022998 rad** and altitude 66.2 →
  55.5 m, while Δfuel — a different code path — correctly stayed 0.000000. The probe
  discriminates rather than passing by luck.
  TWO-BOOT TEST, shipping binary, the thing the feature actually claims: boot 1 flew to
  99.2 m and exited with START; `world.sav` appeared, 922 bytes, `time 7.767`, one body at
  r 318,649.159 (99.2 m up), v (14.613, 11.002) = 18.29 m/s, throttle 1, two tanks at
  3470.977 kg. Boot 2 came up at **alt 99 m, v +18.0, thr 100%, fuel 96%, m 8177 kg,
  `bodies 1 brk 0 dsp 0 [A] 1/1`, `b0`** — the saved state, still climbing under power. The
  SAME save file on the pre-fix binary read `bodies 5 ... b9`, so the fix has a before and
  an after on identical input. CONTROL: with `world.sav` deleted the same binary boots on
  the pad — `alt 55m`, `thr 0%`, `fuel 100%`, `m 8500`, `LAND1/0`.
  Host **2,171 passed / 0 failed** (+163 new assertions), red-checked two independent ways:
  making the writer emit every tank as `0.0` → the round-trip check failed; dropping
  `consistent()`'s body-count cap → the write-time rejection failed. Binary text 409,900 →
  **431,076** (+21,176), data 7,720 unchanged, bss 191,352 → **245,432** (+54,080 =
  `sizeof(WorldSave)` plus the 47,168-byte text buffer).
  NOT VERIFIED: nothing here has run on real hardware (H39–H43); there is no free button
  for a manual save, so powering off without pressing START loses the session; and
  `worldstore`'s async `BeginSave/Poll/Busy/Wait` half has no caller.

**⇒ PHASE 8 GATE — playtest.** Fly Earth → Moon and land.

---

## Phase 9 — Total optimisation sweep

**Outcome:** every item in the culling ledger closed, with a measured before/after.

- `[x]` **9.1 — Close every open item in Part III.** Each one gets a
  before/after frame-time measurement in the log. An item that turns out not to
  help is marked `[-]` with its measured number, not silently dropped. **DONE
  2026-08-19.** Eight items were open coming in. Six closed with device evidence
  (C1, C12, C13, C16, C18, C21) and two are dropped `[-]` **with their numbers**, not
  silently: **C14** (0.063358 ms/frame, 0.49% of budget, and forcing it would change
  the simulation) and **C7** (see 9.2). One bug in my own apparatus was found and fixed
  doing this: the C1 proof I first built compared `bod_dot` against `map_dots`, and
  `world.c:3926–3927` logs **the same field into both columns** — it could not have gone
  red. The real counter (`bodies_dot_culled`, `source/gfx/mapdraw.h`) replaced it.
- `[-]` **9.2 — Occluded-part culling (C7).** **DROPPED 2026-08-19 with the
  measurement** — all four parts in `data/parts.txt` are 2.0 m wide, nothing encloses
  anything, so the predicate could never return true. Full reasoning at C7 above.
- `[x]` **9.3 — Overdraw audit.** Drive the overdraw factor down layer by layer.
  **DONE 2026-08-19.** `APSIS_OVERDRAW_PROBE` writes `sdmc:/apsis/overdraw.csv`, one
  row per refresh window with a column per layer. 127 windows, frames 30–3,810 of a
  scripted launch. Mean px/frame, against a 96,000 px screen:

  | layer | peak | mean | share |
  |---|---|---|---|
  | stars | 96,000 | 96,000 | **47.9%** |
  | atmo | 57,325 | 56,266 | **28.1%** |
  | terrain | 48,000 | 48,000 | **23.9%** |
  | traj | 960 | 166 | 0.08% |
  | parts | 336 | 89 | 0.04% |
  | plumes | 129 | 12 | 0.006% |
  | map / heat / ui / other | 0 | 0 | 0% |
  | **TOTAL** | 202,750 | **200,533** | |

  **Overdraw factor 2.09× screen mean, 2.11× peak.** Nothing was driven down as a
  result and that is the finding: at 2.09× with a p99 work time of 3.26 ms there is no
  fill problem to fix, and every candidate saving is a visual change (fewer star
  layers, a thinner atmosphere band) which is not mine to make. Three caveats stated
  rather than buried: the stars figure is honest (the field really is up to six
  screen-covering textured quads); the **terrain figure is a hardcoded half-screen
  estimate** (`world.c:3595`), so 23.9% of this table is an assumption, not a
  measurement; and `map` and `heat` read 0 only because the scripted ascent never
  zoomed to map range and never re-entered.
- `[x]` **9.4 — Memory audit.** Peak linear heap, peak VRAM, fragmentation over a
  long session. Must fit the O3DS 64 MB / 6 MB budget with margin. **DONE 2026-08-19,
  after two wrong answers.** Result over the 30-minute soak: linear **2,579,712 B
  (2.460 MB) used of the 33,554,432 B (32.000 MB) linear heap**, which is itself carved
  out of the O3DS's 64 MB FCRAM; VRAM **768,000 B (0.732 MB) of 6,291,456 B
  (6.000 MB)**; largest free linear block 28.710 MB of 29.540 MB free =
  **fragmentation ratio 0.972**, unchanged for the whole thirty minutes. Peak equals
  current for every figure — the game allocates once at init and never again.

  The two wrong answers are the point of this entry. **Attempt 1** took a baseline at
  the first refresh and reported used = growth-since-baseline, which for a game that
  allocates entirely up front is **four columns of zeroes across 3,810 frames**.
  **Attempt 2** moved the baseline to the top of `main()` and got `lin_origin 0,
  vram_origin 0` — `linearSpaceFree()` returns 0 before the first `linearAlloc`,
  because libctru's linear allocator has no free list until then, and the
  `(cur <= baseline)` guard clamped everything back to zero. Both were caught only
  because the raw `linear_free`/`vram_free` columns were logged alongside the derived
  ones instead of the zero being trusted. The shipped form is
  `used = envGetLinearHeapSize() - linearSpaceFree()` and `OS_VRAM_SIZE -
  vramSpaceFree()`. **Red-checked**, because free+used=total is an arithmetic identity
  that would hold even against a constant: `APSIS_MEMRED_PROBE` `linearAlloc`s
  1 MiB at init, and the meter read **3,628,288 vs the plain build's 2,579,712 —
  delta +1,048,576, exactly the 1,048,576 expected**.
- `[x]` **9.5 — Long-session soak.** 30 minutes unattended. Zero leaks, zero
  growth in frame time, zero new dropped frames at the end vs the start. **PASSED
  2026-08-19.** 108,701 rows, 108,581 after warmup. First tenth vs last tenth (10,858
  frames each): `work_ms` p50 **0.952 → 0.957** (+0.005), p99 **3.254 → 3.260**
  (+0.006), max 3.313 → 3.261, **dropped frames 0 → 0**. Whole run p50 0.956, p99
  3.257, max 3.313, **0 dropped of 108,581**. Every memory column delta is exactly
  **+0**: `linear_used` 2,579,712 → 2,579,712, `vram_used` 768,000 → 768,000,
  `frag_block` 30,105,068 → 30,105,068. Caveat: the soak was **idle on the pad** after
  boot, so it proves there is no leak and no drift in the steady state; it does not
  exercise staging, reentry or a save.
- `[ ]` **9.6 — Final worst-case run on real hardware**, p99 reported. Hardware-only —
  deferred to the end of the project by instruction; see `HARDWARE-TESTS.md` H47.

**⇒ PHASE 9 GATE — playtest.** The performance sign-off.

---

## Phase 10 — Identity, art and audio

**Outcome:** it looks and sounds like a finished product. Full spec in
`BRANDING.md`.

**Standing art rule — every asset in APSIS is original.** Nothing is taken from
Spaceflight Simulator, Kerbal Space Program or any other game: no sprites, no
audio, no fonts, no part data. The SFS *aesthetic* is studied and rebuilt — flat
fills, baked cylinder ramps, hard silhouettes, two-tone functional colour — from
our own palette, by our own generator scripts. Same "nothing borrowed" constraint
as Blocksmith.

- `[x]` **10.1 — Icon assets** (48×48 and 24×24 SMDH) via `tools/gen_icon.py`.
  *Verify:* the 24×24 still reads as "a bright point on an orbit above a world".
  **DONE 2026-08-19.** Generator is deterministic and re-runnable; both sizes ship in
  the SMDH. Open, and his call, not mine: `BRANDING.md` specifies a *reduced* 24×24
  drawn as its own artwork, and what the tooling actually ships is a plain 48→24
  downscale. Side by side the downscale reads better — the reduction rule loses the
  orbit arc — so the downscale is what is in the build. See problem (50).
- `[x]` **10.2 — CIA banner** (256×128) via `tools/gen_banner.py`, + banner audio.
  **DONE 2026-08-19.**
- `[x]` **10.3 — Title screen and menus. DONE 2026-08-19.** `scene/title.c`: the APSIS
  wordmark, "ORBITAL FLIGHT SIMULATOR" in ORBIT teal, a FLY / BUILD / QUIT list with a
  selection bar, the hint row "A SELECT   START QUIT", and a 96-star field. `main.c` now
  runs a **scene loop** rather than one scene chosen at boot: title → world or editor,
  START back to title, START again to quit. Measured in Azahar: title p50 **0.579 ms**,
  p99 **1.667 ms**, max **1.668 ms** — against a 13.0 ms budget. Round-tripping
  title→world→title→quit re-initialises the atlas, the text layer and the shader cleanly,
  so the teardown is genuinely re-entrant.

  Two things this turned up. First, `title.c` submitted its draws without telling the
  instrument, so the 0.4 readout said **"draws 0 verts 0" over a visibly full screen**
  (`scratchpad/shots10/t004_none.png`); fixed by two `metricsCountDrawLayer` calls, one
  per bind. Second, `frames.csv` **frame numbering now restarts at 1 on every scene
  entry** — one file, one header, several segments — which is a consequence of the loop
  and not corruption; see problem (52).
- `[x]` **10.4 — Final part art pass** — extend `tools/gen_atlas.py` to the full
  part catalogue in the APSIS palette. Re-runnable and deterministic. **DONE 2026-08-19,
  and it produced no pixel change**: the atlas the generator emits for the shipped
  catalogue is byte-identical to the one already in the tree, because 4.2 already drew
  every part from the APSIS palette. Recorded rather than hidden — a pass that changes
  nothing is a result, and problem (51) is exactly that.
- `[x]` **10.5 — Bitmap font**, digits designed first (`0/O`, `1/7`, `5/6/8` must
  be unambiguous at 8 px). **DONE 2026-08-19.** 6×8 cells, one texture, `gfx/text.c` +
  a generated `gen/font_uv.h`. The font is a **second texture**, so every string has to
  be one contiguous span of vertices drawn after one `textBind()` — painter's algorithm,
  no depth buffer. Legible at every scale used in the title screen and the tutorial line.
- `[x]` **10.6 — Audio:** engine rumble, staging, ignition, UI, failure.
  Budgeted against the 1.0 ms audio allocation. **DONE 2026-08-19.** Six voices in
  `audio/audio.c` behind `audioInit / audioPlay / audioEngine / audioUpdate / audioExit`:
  a looping engine rumble whose gain and playback rate track throttle and whose level
  falls to a vacuum floor as ambient pressure drops, plus one-shots for ignition, stage,
  UI tick, UI confirm and failure. `world.c` drives the flight cues, `editor.c` the two
  UI cues. `ndspInit` failing because no DSP firmware is dumped is **expected** and
  `audioInit` still returns true — the game runs silent rather than not at all, which is
  also why every measurement below is a *wiring* measurement.

  **Two bugs caught before they shipped.** (a) `audioEngine`'s third argument is
  documented as ambient density **normalised 0..1**, and the obvious call site hands over
  `craftBodyRho()`, which is real kg/m³ — that would have been 53× too loud at Venus's
  surface and a sixtieth of it at Mars's. The call uses `atmosphereDensity()` instead.
  (b) The ignition edge was first written against **throttle**, so a throttle pushed up on
  dry tanks would have banged with no rocket behind it; it is driven by **thrust** now
  (`s_prevThrust`).

  **Verified on device, not from the diff.** Sound leaves no picture, so
  `APSIS_AUDIO_PROBE` counts two different things: CALLS, incremented at the very top of
  `audioPlay`/`audioEngine` **before** the availability gate, which is what tests the
  wiring; and QUEUED, incremented after `ndspChnWaveBufAdd`, which counts buffers that
  really reached the hardware. The split exists because Azahar has no DSP — a counter
  behind that gate would read 0 for "nothing is wired" and 0 for "no DSP", which is the
  one ambiguity a probe must not have. Measured in Azahar:

  | cue | evidence | reading |
  |---|---|---|
  | engine | ascent, row 2 `a0 e697 t1.00 p0.91` | 697 calls, throttle 1.00, **pressure 0.91 — inside 0..1**, HUD `rho0.907` agrees |
  | ignition | same run, `c1/...` | fires **exactly once**, on the frame thrust goes positive |
  | stage | same run, `c1/1/...` after A | **exactly once** per press |
  | UI tick | editor, X pressed once | `call_ui_tick 1` |
  | UI confirm | editor, L (save) completed | `call_ui_ok 1` |
  | failure | — | **NOT verified on device**, see below and H49 |

  The control that makes this a real check: in a world-only run `call_ui_tick` and
  `call_ui_ok` stay **0**, and in an editor-only run `call_ignition` and `call_stage` stay
  **0**. The counters do not move for cues that cannot fire, so a moving counter means the
  call site really ran.

  **The failure cue is wired but unproven on device.** It fires on a joint break or a new
  burn-up, and reaching either needs a flight that survives long enough to be torn apart:
  four attempts got to 23 s of burn (`engine_calls 1408`, pressure down to 0.666) without
  a breakup, and three more runs were cut short when the harness's keystrokes went to
  another Azahar (see 10.7's note). Queued as **H49**.
- `[x]` **10.7 — Tutorial / first-launch flow. DONE 2026-08-19.** `sim/tutorial.c`: five
  steps — throttle up, wait for lift, tilt over, drop the empty stage, zoom out — each
  with a 0.75 s minimum dwell **checked before its condition**, so a condition met during
  the dwell is not banked and cashed in the instant the dwell expires. Shown once: the
  marker file `sdmc:/apsis/flown.txt` suppresses it forever after. Verified in Azahar: all
  five steps ran in order and in the right words, the line was gone by t=43 s, and
  `flown.txt` was written containing `1`.

  **Two measured faults, both fixed.** (a) Writing `flown.txt` inline in `worldUpdate` on
  the completion frame cost **58.961 ms of work against a 13.0 ms budget** (`frames.csv`
  frame 1870; the frames either side were 1.560 ms). The write moved to `worldExit`. The
  trade is stated rather than hidden: a console powered off mid-flight replays the
  tutorial — the same position 8.6's world save takes. (b) STAR white on the daytime sky
  was **barely legible** — confirmed by cropping and enlarging the actual frame
  (`scratchpad/shots10/crop_t018_none.png`), not assumed — so the line is drawn twice, a
  1 px VOID shadow first and the text over it in the same span and bind. One pixel and not
  two: at a 6×8 cell a 2 px shadow closes the gaps inside E, R and 8. `TUT_MAX_VERTS`
  doubled to pay for it.

**⇒ PHASE 10 GATE — playtest.**

---

## Phase 11 — Ship

- `[x]` **11.1 — `.cia` build** via `bannertool` + `makerom` (the RSF and workflow
  are already proven on the model-kit project). **DONE 2026-08-19.** Three new files:
  `cia/apsis.rsf`, `tools/make_cia.sh`, and a `cia:` target in the Makefile that depends
  on `all` so it can never package a stale `.elf`. The RSF is adapted from
  `model-making/modelkit.rsf` exactly as the plan says; the permission, syscall, service
  and dependency lists are left untouched, because trimming them is how you build a title
  that installs and then crashes. Four things changed and each is commented at the point
  of change: identity (`APSIS` / `CTR-P-APSS` / UniqueId **0xA5915**, distinct from every
  other title on this machine — model-making 0xF3DBA, Blocksmith 0xB10CC, Hotswap
  0xF7A50, Verdant Pass 0xF7B00); the **RomFs block removed**, because APSIS has no
  `romfs/` directory — every asset it reads is linked into the executable and everything
  it writes goes to `sdmc:/apsis/` — and a RomFs block pointing at a directory that does
  not exist is a makerom error, not a no-op; `SaveDataSize` left at 0KB as a **decision**
  rather than a leftover, since 7.4's craft file and 8.6's world save go through
  `DirectSdmcWrite` and not the savedata archive; and the banner audio is real
  (`gfx/banner.wav` from 10.2) rather than the silent placeholder the sibling script has
  to generate. The icon is the SMDH the normal build already produced, so the `.3dsx` and
  the `.cia` describe the game identically instead of merely similarly.

  **Built and verified, not just built.** `apsis.cia`, **753,088 B**. A file existing
  proves nothing, so `scratchpad/ciacheck.py` parses it: TMD title ID
  **000400000A591500**, the ticket's title ID **the same**, the NCCH's program ID **the
  same again**, product code `CTR-P-APSS`, exheader application title `APSIS`, SMDH magic
  present with "APSIS" / "Build rockets. Reach orbit. Land on other worlds." / "steve",
  and both icons non-blank (24×24 17 distinct colours, 48×48 8). Checking the TMD alone
  would not have been enough — the ticket and TMD can be right while the RSF's identity
  never reaches the container the console actually runs. **Red-checked** by running the
  same parser over `model-making/modelkit.cia`, which reads back 000400000F3DBA00 /
  CTR-P-MDLK / `Model Ki`: it is reading the file, not printing constants.

  **What is NOT proven: that it installs or boots.** Azahar refuses to boot a `.cia`
  handed to it on the command line — it drops straight back to the game list, screenshot
  `scratchpad/shots11cia/t009_none.png` — so the entire install path is untested. That
  screenshot does show the game list rendering the APSIS SMDH icon correctly, which is
  the only visual confirmation available here. Queued as **H50**.
- `[ ]` **11.2 — Final hardware pass** on a real Old 3DS. **HARDWARE-ONLY, deferred to
  the single end-of-run batch** by steve's 2026-08-18 09:29 instruction, like 9.6 before
  it. This IS the batch: `HARDWARE-TESTS.md` now holds **H1–H50**.
- `[x]` **11.3 — README, QR code, release notes.** **README and release notes DONE
  2026-08-19; the QR code is blocked, see below.** `README.md` covers what APSIS is, both
  install routes with the title ID to check for a collision first, the **complete** control
  scheme per scene read off the source rather than from memory (including the ones an
  earlier pass got wrong: SELECT warps **up** and B warps **down**, X **held** is the RCS
  translate modifier, Y toggles RCS, L+R together switches the flown craft, and manoeuvre
  nodes are entirely on the touchscreen), the part table, the solar system with the 1:20
  rule and the two SOI caveats, every file the game writes to `sdmc:/apsis/`, the build
  commands for both the console and the host suite, the measured performance, and a plain
  statement that none of it has run on hardware. `RELEASE-NOTES.md` covers the same ground
  for a reader who is downloading rather than building, and lists what is deliberate
  (no camera follow, no manual save button, one unnamed craft slot, the default rocket's
  roll and its 3.8 km drag limit) rather than leaving him to discover it.

  **The QR code is not generated, and inventing one would have been worse than not.** A
  release QR encodes the download URL; APSIS has no repository and no release, so there
  is no URL. A plausible-looking guess would scan perfectly and lead nowhere. What exists
  instead is `tools/gen_qr.py`, which takes the real URL as an argument and writes
  `gfx/qr.png` — error-correction level H, a 6-module quiet zone, 12 px per module,
  deterministic so a regenerated QR can be diffed against the shipped one. **Self-tested,
  both ways:** a dummy URL produced a 33×33-module 540×540 px image that OpenCV's
  `QRCodeDetector` decoded back to the exact input string, and a non-URL argument was
  refused with exit code 1.
- `[ ]` **11.4 — Release.** **NOT DONE, and deliberately not started.** Releasing means
  creating a public repository and publishing binaries under steve's name, which is his
  decision and not an implementation detail of the plan. Everything a release needs is
  built and sitting in the tree: `apsis.cia`, `apsis.3dsx`, `README.md`,
  `RELEASE-NOTES.md`, and `tools/gen_qr.py` waiting on a URL. `sfs` is not a git
  repository yet.

---

## Phase 12 — What playing it actually showed (2026-08-19)

Phase 11 finished the build. Phase 12 exists because reviewing the finished build
against what a player would meet turned up four things that a passing test suite had
no way to catch, plus the repository work 11.4 had deliberately left alone.

- `[x]` **12.1 — The camera follows the craft.** It used to sit where the terrain
  and the zoom put it, so a launch flew off the top of the screen within seconds.
  `sim/camera.c` gained `cameraFollow(Camera*, wvec2 prev, wvec2 now)`, which moves
  the eye by the craft's **delta** rather than snapping it to the craft's position —
  the difference matters, because snapping would silently throw away a pan every
  frame and make the circle pad useless. The accumulated offset is then clamped into
  a slack circle (`CAM_FOLLOW_SLACK 0.30` of the shorter screen axis), and the
  existing terrain floor and `r_max` clamp are re-applied afterwards so following can
  never push the eye inside a hill or outside the zoom range.
  **Measured, host:** over five seconds of a 20 m/s² climb the followed camera ends
  **0.0 px** off centre and the un-followed one **5,000 px**. The un-followed arm is
  the control that proves the check can go red.
  **Measured, Azahar:** `shots-p12/t028_i.png` holds the rocket centred at 4,646 m
  with its trajectory line drawn; `t054_c.png` still frames it at 21,914 m.
- `[x]` **12.3 — A manual save in flight, and an editor that asks before overwriting.**
  START used to leave the flight scene outright. That was also the *only* thing that
  saved, so the game's one save action and its one quit action were the same
  keypress — there was no way to bank a flight and keep flying, and no way to quit
  without banking one.
  START now opens a pause menu in `scene/world.c` (RESUME / SAVE / QUIT TO TITLE)
  behind `worldPauseOpen()` / `worldPaused()` / `worldWantsExit()`, with `main.c`
  driving the exit. `worldUpdate` returns early while paused, so the simulation is
  frozen and the ~50 ms write costs no dropped frame. The confirmation line reports
  `worldStoreSave`'s **actual return value** — "SAVED" or "SAVE FAILED" — rather than
  the fact that a write was attempted.
  In `scene/editor.c`, L on an occupied slot now arms `s_saveConfirmArmed` and draws
  *OVERWRITE SAVED CRAFT?* / *L CONFIRM   B CANCEL*; a second L saves, B cancels. On
  an empty slot L still saves immediately, because there is nothing to lose. The
  prompt is a separate `C3D_DrawArrays` between `textBind()` and a restored
  `atlasBind()`, since the font is a second texture and every glyph has to be one
  contiguous span.
  **Measured, Azahar:** `shots-p12/t054_c.png` shows the pause menu rendered,
  `t062_A.png` shows "SAVED" with SAVE highlighted, and `world.sav` appeared on the
  emulator SD. `shots-p12f/t016_L.png` and `t031_L.png` show the overwrite prompt;
  `t028_none.png` shows it gone after B with no write; `t034_L.png` shows it gone
  after the second L, and `craft.txt` was written at 17:20:27, mid-run. Frame cost
  unchanged: fps 59.83, work 1.03–1.45 ms against the 13.0 ms budget.
- `[x]` **12.4 — Repository docs.** `LICENSE` (MIT, matching the form used by the
  model-kit project on this machine), `CHANGELOG.md` (Keep a Changelog + SemVer,
  1.0.0, opening with the fact that nothing here has run on real hardware),
  `.gitignore` (build output, linked binaries, shot folders, CSVs — each with a
  comment saying why) and `.gitattributes` (`* text=auto eol=lf`, because this is a
  devkitARM tree whose sources are compiled under MSYS2 and whose asset pipeline is
  POSIX shell and Python). README gained the pause menu, the overwrite prompt, the
  licence section and the corrected test count.
- `[x]` **12.2 — The default craft's roll, and the 3.8 km break-up.** Split by the
  evidence, which did not agree with the report.

  **The roll is fixed, and it took two attempts.** `craftBodyZeroSpin` kills the
  angular velocity and leaves the linear velocity alone; `world.c` calls it for any
  craft whose lowest hull point is within `touch_clear` (0.50 m) of the terrain.
  Ground contact is the ONLY condition, and the throttle deliberately is not one —
  the first version gated on `!craftBodyCommanded` as well, on the reasonable theory
  that the pad was the culprit, and the measurement killed it: the pad then read a
  clean **+0.0 °/s** while the craft still left the ground at **−1.4 °/s** and held
  −1.4 unchanged from t=8 s to t=55 s. Constant spin under thrust means thrust
  imparts no torque; the whole of it is one impulse at the instant the hull breaks
  contact, which happens with the throttle already open and is therefore exactly the
  moment a throttle-zero rule cannot reach.
  **Measured after:** **0.0 °/s** at t=4, 6, 8, 15, 25, 45 and 55 s, through to
  21,995 m and 1,011 m/s, `brk 0` throughout, `st+0` and `gim +0.0` the whole way.
  Host suite still 2,216 passed, 0 failed. **What it costs:** a craft cannot begin to
  topple while it is still touching the ground — steve's call, taken 2026-08-19.
  **The break-up does not reproduce.** A host probe integrated the whole ascent
  through the game's own `sim/aero.c` and `sim/damage.c`: worst joint load anywhere
  **98,069.8 N** at liftoff against the 4,000,000 N `joint_strength` — a 41× margin —
  with a hypothetical broadside peak of **5.6 %** and q_max **81,767.9 Pa** at
  12,053 m. Azahar agrees: `brk 0` and `bodies 1` at full throttle all the way to
  21.9 km. Neither model contains an angular term, and `phys/craftbody.c` is not
  host-buildable, so if it exists at all it is on the Box2D side.
  **The roll is real, small, and not a runaway.** Measured spin, with `st+0` (no
  steer) and `gim +0.0` (no gimbal) throughout: **−0.4 °/s** sitting on the pad,
  **+1.0 °/s** at t=7 s just after throttle-up, +1.0 at 17 s, +1.0 at 46 s, **+1.1**
  at 54 s. So roughly 1 °/s is imparted around liftoff and then conserved, because
  nothing damps it — about 60° of visible tilt over a minute's ascent.
  **The choice of fix was his, not mine**, because every candidate — spawn the body
  at rest, add a launch clamp, add angular damping, hold the spin at zero on the
  ground — changes how the rocket feels to fly. He picked the ground-contact hold on
  2026-08-19, and picked again when the first measurement showed the kick arrives
  under throttle.
- `[x]` **12.5 — Repository.** `git init`, `core.autocrlf` turned off locally and the
  index rebuilt through `.gitattributes` so the first commit is 332 files and 4.1 MB
  with no CRLF churn. Secret scan clean — the one grep hit was the word "secretly" in
  a comment at `source/scene/spike.c:40`. **Public**, by his decision:
  <https://github.com/stevenjc2009-byte/apsis>.
- `[x]` **12.6 — Release v1.0.0.** Tagged `v1.0.0` and published with `apsis.cia`
  (754,624 B) and `apsis.3dsx` (625,540 B) attached.
  **The QR is real and was proven twice.** `tools/gen_qr.py` was run on the actual
  asset URL and produced a version-8, 49×49-module, 732×732 px `gfx/qr.png`; OpenCV's
  `QRCodeDetector` decoded it back to that exact string. Then the URL itself was
  fetched: **HTTP 200, 754,624 bytes, MD5 `de01d627…` identical to the local
  `apsis.cia`**. Decoding the image alone would only have proved the generator works;
  fetching the URL is what proves the QR leads somewhere.

---

# Part V — Standing gotchas (inherited, do not rediscover)

From the model-kit and Blocksmith projects on this machine:

- **Build only from devkitPro's MSYS2 bash.** Git Bash cannot run the toolchain.
- **Paths must be space-free** or `make` dies.
- **`-O3`, not `-O2`**, in the Makefile.
- **Single-render-target black screen trap** — see step 0.2.
- **Azahar's GPU timer is fake.** `C3D_GetDrawingTime()` returns a constant there.
  Every GPU claim needs real hardware.
- **59.83 Hz = 16.71 ms.** Sub-vsync CPU savings are invisible on screen and only
  show in the numbers — which is exactly why the CSV exists.
- **ARM11 has no integer divide instruction.** Avoid division in hot loops.
- **No NEON.** VFPv2 only, 16 double registers.
- **Watch for accidental double promotion:** unsuffixed literals (`1.0` not
  `1.0f`), `sqrt` instead of `sqrtf`, `printf("%f")`. Compile with
  `-Wdouble-promotion` to catch it. *(Note: this rule is deliberately inverted for
  the orbital layer, which uses doubles on purpose — see step 2.1.)*
- **Test on a real pad, not a keyboard** — no keyboard key reaches the console.
