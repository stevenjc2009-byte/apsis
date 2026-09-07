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

  > **That moment has arrived (2026-09-06).** The sentence above named its own expiry
  > condition and the condition is now met. `data/parts.txt` holds **48 parts**
  > (`grep -c "^part " data/parts.txt`) spanning **1.0 m to 6.0 m**: `engine_huge` is
  > `size 6.0 4.0`; `tank_wide`, `tank_large`, `nose_cone_wide` and `adapter_wide` are
  > all 4.0 m; `probe_core`, `battery_small`, `docking_port`, `tank_slim_small` and
  > `fin_small` are all 1.0 m. A 1.0 m part behind a 6.0 m one IS enclosure, so the
  > predicate can now return true and the stated reason for the drop no longer holds.
  >
  > This note retires the **justification**, not the decision. Nobody has measured
  > whether occlusion culling earns its cost on the current catalogue — there is no
  > measurement in either direction — and reinstating C7 is the project owner's call,
  > not a documentation edit's. The same correction is recorded at item 9.2, where the
  > drop was originally made.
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
  (`source/sim/plume.c:26`), the per-engine screen test is `sh.visible`
  (`source/gfx/plumedraw.c:40` [target not found — no `sh.visible` in this file; closest
  candidates are `fl.outer.visible` at line 119 and the `viewportAccepts(...)` call at
  line 140]), and the whole-body early-out is at
  `source/gfx/plumedraw.c:94`. Measured consequence: the plume layer is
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
  (`source/phys/craftbody.c:223`) and by nothing else — it is written on a shape change
  and read every frame — and the per-frame path is the single call
  `aeroDrag(&cb->cross, vloc, rho)` at `source/phys/craftbody.c:818`. There is no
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
  constant at `source/scene/world.c:7164`. It is the right shape for finding the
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

  > **The save path moved.** v1.1.0's four-named-worlds feature put each slot in its own
  > directory: `source/scene/worldstore.c`'s `slotPath()` (line 30) now builds
  > `"sdmc:/apsis/worlds/w%d/world.sav"` from `slotsActive() + 1`, not the single fixed
  > path above. The old constant, `WORLDSTORE_PATH` in `source/scene/worldstore.h` (line
  > 66), is still defined but dead — `grep -rn WORLDSTORE_PATH source/` finds only its own
  > definition, no callers.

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
  `world.c:7842-7843` logs **the same field into both columns** — it could not have gone
  red. The real counter (`bodies_dot_culled`, `source/gfx/mapdraw.h`) replaced it.
- `[-]` **9.2 — Occluded-part culling (C7).** **DROPPED 2026-08-19 with the
  measurement** — all four parts in `data/parts.txt` are 2.0 m wide, nothing encloses
  anything, so the predicate could never return true. Full reasoning at C7 above.

  > **The justification has expired.** `data/parts.txt` now defines 48 parts
  > (`grep -c "^part " data/parts.txt` → 48) with widths from 1.0 m to 6.0 m, not a
  > uniform 2.0 m: `engine_huge` is `size 6.0 4.0`; `tank_wide`, `tank_large`,
  > `nose_cone_wide` and `adapter_wide` are all `size 4.0 …`; `probe_core`,
  > `battery_small`, `docking_port`, `tank_slim_small` and `fin_small` are all 1.0 m
  > wide. Parts of different sizes stacking on each other is now geometrically
  > possible, so the "could never return true" reasoning no longer holds. That is not
  > the same as C7 being worth reinstating — nobody has measured whether occlusion
  > culling pays for itself on the current catalogue, and that measurement, and the
  > decision, are still open.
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
  estimate** (`world.c:7164`), so 23.9% of this table is an assumption, not a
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

  > **The menu itself has since changed.** `scene/title.c`'s list is now `{ "PLAY",
  > "OPTIONS", "QUIT" }` (`title.c:204`), not FLY / BUILD / QUIT. The code's own comment at
  > `title.c:103-104` explains why: PLAY goes to the VAB (the build editor) until the world-slot
  > flow lands, and FLY went away with the old menu, coming back as "open a saved world"
  > when the slots do.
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
  it. This IS the batch: `HARDWARE-TESTS.md` now holds **H1–H60**.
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
  a comment at `source/scene/spike.c:39`. **Public**, by his decision:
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

## Phase 16 — The part library, and the rule that a rocket needs a pilot (2026-08-23)

Phases 13 through 15 landed against the master development prompt and are recorded in
`CHANGELOG.md` and the code-vault rather than here; this section exists because P16 is a
DESIGN change and not only an implementation one, and the design is steve's, given by
voice on 2026-08-23:

> "some more parts such as structural pieces working and deployable landing legs,
> parachutes, more nose cones, different size fuel tanks, different looking engines
> because they all look the same. I want them to look more like the space flight
> simulator engines... And bigger engines, smaller engines, RCS thrusters, command
> pods... so rockets cannot launch unless they have a command pod."

### 16.1 — Seventeen parts, 14 → 31 — DONE

Every one of them is a line in `data/parts.txt` and nothing else. That file's philosophy
holds: **no `kind` field**, one number per capability that both says what a part is and
says how much of it there is. The pod's `crew 1` is that rule applied to command, and it
is the only new key the parser learned.

The two new tanks obey the file's tank law — 50 kg structure and 450 kg fuel per square
metre of drawn size — because a tank whose masses are typed rather than derived is a tank
that will disagree with the other six the first time anyone retunes the law.

### 16.2 — Flank attach nodes on the tank family — DONE

Fins and radial separators are worth nothing without somewhere to mount. Every node in
the game sat on the centreline before this, so `left` and `right` were added at half-width
and mid-height to all five tanks. Save-safe by construction: `sim/craftfile.c` stores
node OFFSETS and not indices, so no existing craft file changed meaning.

### 16.3 — The browser's seven categories — DONE

`fuel, command, propulsion, utility, aerodynamics, separation, structural`, the master
spec's own words and its own order. It was four, one of which (`command`) was empty and
therefore never drawn.

### 16.4 — The atlas, 512 → 1024 wide — DONE

The 128-wide parts strip was full and `tools/gen_atlas.py`'s packer said so. WIDTH and not
height: `ATLAS_H` is the divisor in every V calculation in `gfx/atlas.h`, and growing it
would have moved the star tile, whose 1:1 texel-to-pixel mapping is the one thing in that
file that cannot absorb a rescale. 768–1024 is deliberately left empty so the next part
family costs no resize at all.

### 16.5 — Six engines that look like six engines — DONE

Measured off the reference sprites rather than invented: flare is exit ÷ throat, and the
three archetypes are a ribbed bell with one offset turbopump, a dark squat bell with
symmetric plumbing, and a bright wide ribless vacuum bell starting at the bottom 56% of
the sprite. `ribbed_bell` gained a brightness parameter and `ENGINE_TIERS` a pump count,
which is what turns one drawing routine into three silhouettes.

### 16.6 — The command-pod launch gate — DONE

`partIsCommand()` asks it of a part, `craftHasCommand()` (in **sim/**, not in the scene)
asks it of a craft, and `scene/editor.c` refuses the LAUNCH tap on the answer. The rule
lives in the sim layer because an editor refusal is only checkable on a handheld and a
predicate is checkable on a PC — and because the editor is the first thing to ask this
question, not the last.

`craftHasCommand` walks SLOTS and not the attachment graph. A pod on an island the editor
left detached still counts: the question is "is there a pilot on this thing", not "is
there a pilot on the main stack".

**This deliberately repealed Phase 15's "an empty canvas is not an error".** LAUNCH on a
blank canvas used to save a header-only file and fly the built-in demo stack. An empty
canvas has no pod, so it is precisely the case the rule refuses. The demo stack is still
reachable the way it always was — by flying a world that has never had a craft saved into
it. The gate does not touch the save path; a podless craft can still be saved with L,
because steve asked for a launch rule and losing a half-built rocket is not one.

The refusal is two lines of text and not the amber toast bar, for the reason
`NOPOD_TEXT_MAX` gives in `scene/editor.c`: amber already means five other things on that
screen, and a refusal that does not name the missing part is not a refusal.

### 16.7 — the VAB: deferred here, and BUILT in Phase 17

His sentence was "There is an actual VAB, an actual launch pad". **The launchpad half is
built and photographed** — a craft assembled in the builder now stands on the drawn slab
beside the service tower. **The VAB half was not built in this phase.** It was left open
because "a VAB" could mean a building on the launch site or a rework of what the builder
screen IS, and that is a scope decision, not an implementation detail.

**He answered it in Phase 17**: a building on the launch site, made of solid matter. See
Phase 17 below. This section stays as written because it records why nothing was built
here, and because the answer he gave is only meaningful next to the question that was
actually asked.

---

## Phase 17 — a SOLID VAB, speed-gated DESTRUCTION, and the flight audit

**What he asked for**, verbatim: *"Can you build me an actual VAB that has a solid object?
If I fly a rocket into it, it will crash, break, and be destroyed. Also, another thing, I
want destruction. So if I'm in a rocket and I crash or something, I don't want the parts
just to fall apart. I want them to explode and be destroyed depending on the speed. If
it's just a little bump, don't explode them. But if I'm actually crashing into it, then,
yes, explode the vehicle. Um, so Also, just quickly do a quick audit over the flying
system, the orbiting system, the trajectories, the landing, make sure the entry and re
entry heating are a thing at the correct altitudes and the correct speeds. Make sure
parachutes actually function, deploy, have an animation, and wobble. Make sure there's air
resistance and the basic stuff."*

Three things, and they are genuinely three: a building that is matter, a destruction rule
that reads the speed, and an audit that reports rather than changes.

### 17.1 — the building is matter, not scenery

`source/sim/vab.{h,c}` holds the outline and nothing else — eight points in the pad frame
(`s` = arc metres screen-right of the datum, `h` = metres above the local surface),
`VAB_LOW_S -30`, `VAB_STEP_S -48`, `VAB_FAR_S -74`, `VAB_LOW_H 26`, `VAB_HIGH_H 44`,
`VAB_BURY 1.6`. It is a stepped silhouette: a tall high bay on the far side, a lower
assembly bay nearer the pad. It sits at NEGATIVE `s`, which is the opposite side of the
pad from the service tower, so it is not under the ascent line.

Three things about a static chain go wrong invisibly, and all three are pinned in
`tests/test_vab.c` against the same planet `scene/world.c` builds:

- **Winding.** Box2D's chain normal is `(e.y, -e.x)`, so walking the outline
  COUNTER-CLOCKWISE in physics (x, y) puts every normal outside. Get it backwards and the
  building does not error — it quietly swallows the rocket. The test checks the signed
  area is positive.
- **Planting.** Each vertex is placed at ITS OWN longitude's terrain radius. Plant the
  whole outline at the datum's radius and it is a chord: the building floats at one end
  and is buried at the other, on a planet this size by metres.
- **Clearance.** A building on the ascent line is a wall, not a landmark. The test asserts
  the outline stays clear of the pad and the tower.

`source/phys/craftbody.c` builds the chain into a body's world as a static body, and only
while the craft is within `VAB_NEAR_M` (140 m) of the site, widened by the craft's own
radius. The gate is asked about the craft's CENTRE, and a long stack's nose reaches
further than its centre does — too tight and a fast craft tunnels past a building that
does not exist yet; too loose and every craft on the planet pays for a static chain it
will never touch.

### 17.2 — destruction reads the speed

`source/sim/impact.{h,c}` is the whole rule, and it is in **sim/** so it is host-testable:

- Under **`IMPACT_BUMP_MPS` 4.0 m/s** — nothing. Not a scratch. A normal landing is here.
- **4 to 12 m/s** — joins shed, the craft comes apart and lies there. This is the
  pre-existing heavy-landing behaviour, deliberately kept, because it is exactly the "just
  fall apart" he contrasted destruction against.
- At or above **`IMPACT_DESTROY_MPS` 12.0 m/s** — DESTROYED. The parts are gone the frame
  it happens, replaced by a fireball. `impactSeverity` ramps linearly from 12 to
  **`IMPACT_FULL_MPS` 45.0** and clamps, so a harder crash is a visibly bigger explosion.

Every comparison is written negated, so a NaN closing speed falls through to the safe
answer instead of exploding a craft that is sitting still.

`source/sim/explosion.{h,c}` is the fireball pool — `EXPLOSION_MAX 6`, `EXPLOSION_LIFE
1.10 s`, radius growing as `sqrt(age)`, a four-stop ramp from white-hot through orange to
smoke. The pool EVICTS the oldest rather than refusing a new one: a refusal is a crash
with no explosion, which on screen reads as the destruction being broken.

Two things in `scene/world.c` had to change for any of it to be visible:

1. **`destroyCrashed` no longer rebuilds the world on the frame the craft dies.** A new
   static `s_respawn` holds the pad rebuild back for `EXPLOSION_LIFE` with the camera left
   at the crash site. Every body is torn down immediately, so the parts really are gone —
   that is the difference he drew between exploding and falling apart. The first cut
   rebuilt on the same frame and the explosion was never drawn once; `scratchpad/p17j`
   shows the craft falling at t=41 and re-seated on the pad at t=42.
2. **`boomEmit` is two triangle fans, not one quad.** `BOOM_SEGS 14` with a per-segment
   bite table so the edge is ragged, plus a lighter inner core pass. The one-quad version
   drew a flat orange RECTANGLE standing on the pad (`scratchpad/p17k/t041`) — it was
   "working" by every test that existed and was only caught by looking at it.

### 17.3 — the audit, and one defect it found

The audit was asked for as a check, so it is reported and not acted on, except for one
thing that was plainly broken.

- **Air resistance** is real and per-part (`phys/craftbody.c:653,673-674` [target not
  found — lines 653/673-674 are now unrelated engine-gimbal code; the per-part cross-
  section build has since moved to `aeroGroupCrossSection` in `source/sim/aero.c`, and
  the per-craft force application is in `craftbody.c`'s `applyFields`, drag section
  around lines 811-826]), not a single hull-level fudge.
- **Re-entry heating** does destroy — `HEAT_BURNUP` fires at `temp >= fail_t`. It is
  driven by power-per-mass rather than by a fixed altitude or speed, which is the answer
  to "the correct altitudes and the correct speeds": there is no threshold table, there is
  a heat balance, and the altitude and speed at which it bites fall out of it. The
  atmosphere heights are deliberately UNSCALED against the 1:20 inner system.
- **Parachutes** function, deploy, and sway — and **the canopy was drawing beside the
  rocket like a flag**, which is the one thing that was fixed. `chuteEmit` took "up" to be
  planet-frame (0, 1), which is the local vertical at exactly ONE longitude and nowhere
  else; at the pad's longitude that direction points along the ground. It now hangs from
  `vert = wvAngle(s_bodyOrigin[b])` — the radial direction, the same one `cameraUp`
  projects to screen up — plus the sway angle. `scratchpad/p17t/t044` is the flag;
  `p17u/t045` and `t048` are the fix.

Eight further findings — an unguarded divide in `orbit.c`, a heating read that
under-reports because the momentum clamp lands before it, two clamps that can sum to
twice the bound, a 4x area snap at drogue-to-full, no overspeed rip — are recorded in the
code-vault log and left alone. They were found while auditing, and finding a thing is not
authority to change it.

### 17.4 — what is proven, and what is not

Proven by looking: **`scratchpad/p18k/t089`** — a rocket flown off the pad and dropped
onto the assembly bay, a bright fireball sitting ON the roof corner, the craft gone. The
flight terminated at the roof and not at ground level, and at 30 m and 25 m/s the only
path to that is a contact. **`p17u/t045`** and **`t048`** — the canopy overhead, inflated,
on risers, at two different sway angles over a tilted hull.

Not proven: nothing has run on hardware (H56-H60 in `HARDWARE-TESTS.md`), the 4 and 12 m/s
BOUNDARIES are pinned only in `tests/test_impact.c` and not on screen, and Azahar's GPU
timer is a stub so the vertex cost of the fireball is unmeasured on device.

---

## Phase 18 — the electrical spine, the flip button and the trash band (2026-08-24)

steve's overnight brief of 2026-08-24 is one long request covering parts, art, physics, UI,
settings, the updater, EVA and a bug audit. It is too large to be a phase, so it is being
worked as P18 through P24. P18 is the part of it that is INVISIBLE — the simulation layer
everything later stands on — plus the two controls he added two minutes afterwards.

### 18.1 — electricity in the part format — DONE

`source/sim/part.h` gains `charge_max` (JOULES), `solar_output`, `rtg_output`, `power_draw`
(WATTS) and `probe`. Same rule as every capability in that file: the number IS the flag, and
zero means "not one of those". `partIsBattery`, `partIsSolar`, `partIsRtg`,
`partDrawsPower`, `partIsProbe` and `partPeakOutput` read them. `partIsCommand` was widened
to `crew > 0 || probe > 0`, which is what makes an unmanned satellite legal to launch.

### 18.2 — `source/sim/electric.{h,c}` — DONE

The bank: capacity, charge, generation, draw, and a per-stage-group split so a jettisoned
stage takes its own batteries with it. Solar output falls off with distance from the sun
(`ELECTRIC_SOLAR_REF_DIST`) and is floored at `ELECTRIC_DARK_FRACTION` on the night side
rather than at zero. Host-tested in `tests/test_electric.c`.

### 18.3 — the flip bit — DONE

`craft.h` gains `flip`, carried through eighteen hull and node sites, `editorFlip`,
`editorMirror` and craftfile VERSION 2. THE DEFECT THIS FOUND IS THE LESSON OF THE PHASE:
the whole sim side was green across sixteen host checks and the button still did nothing on
screen, because `PartSprite` had no flip field and `partDrawBuild` never looked at one. The
render half is a swap of the quad's `u0` and `u1` — mirroring the GEOMETRY instead would
reverse the winding, and the pipeline culls back faces, so a flipped part would simply stop
being drawn.

### 18.4 — the trash band — DONE

Drag a part to the bottom `CANVAS_GROUND_Y` pixels of the canvas and the band lights hazard
amber; release and the part is gone. Stylus only, because on an Old 3DS this scene already
spends A, B, X, Y, L, R, SELECT and the whole D-pad, and START belongs to `main.c`.

### 18.5 — the atlas takes the last of the texture — DONE

`PARTS_W` 384 -> 640, `ATLAS_STAR_X` 512 -> 768. The star tile MOVED rather than shrank: it
is drawn at 1:1 texel-to-pixel and that is the one mapping in the atlas that cannot absorb a
rescale. There is no reserve left; the next family needs a TALLER atlas, and `ATLAS_H` is
the divisor in every V calculation in `gfx/atlas.h`.

---

## Phase 19 — the parts catalogue, 31 -> 48 (2026-08-24) — DONE

Seventeen parts and an eighth browser category, answering the catalogue half of the brief.
Full detail is in the code-vault log entry of 2026-08-24 06:40; the two things worth having
here are the decisions, because both are the kind that get re-litigated:

**The 2 m and 4 m tank families were NOT renamed** into a tidy size matrix. Part ids are
what `sim/craftfile.c` writes into a save, so renaming them silently breaks every craft on
the card. Both of those widths already had three or more rungs; the 1 m width had none, and
that gap was the whole job.

**The browser rail could not simply take an eighth entry.** `RAIL_Y` 8 plus seven entries at
pitch 34 minus `RAIL_GAP` 6 is 240 — the top screen EXACTLY. An eighth at that pitch starts
at y 246 and is never drawn, and the failure is silent. `RAIL_ENTRY_H` is now 24 and
`RAIL_GAP` 4, giving pitch 28 and a total of 228.

Verified: 48 sprites packing into 184 rows, `--check` byte-identical, `tests: 3248 passed, 0
failed`, a clean device build, the sprite art looked at family by family at 6x, and an
Azahar run showing all eight rail entries drawn and the ELECTRICAL grid open with its five
parts wearing their new art.

---

## Phase 20 — flight systems (2026-08-24) — DONE

Electricity, the flight instrument panel, and the three things in the brief that were meant
to move and did not. Full detail in the code-vault log; the parts worth keeping here are the
four bugs, because every one of them was invisible from the code and only fell out of a
screenshot.

**The flight bottom screen is a C3D target, not a console.** The forward note below said it
was a text console and that the job was a layout problem. It was wrong: `scene/flighthud.c`
draws quads and glyphs against the atlas and the font sheet exactly as the editor does, so
gauges were possible and the readout is not competing for console rows. Recorded because the
mistaken version of that sentence is what nearly turned this into a much smaller feature.

**BUG — a parked craft never runs its mechanisms.** `worldStepBody` tests `s_landed[].landed`
FIRST and returns from inside that branch without calling `craftBodyStep`, which is correct
for the solver and fatal for anything inside that step which is a clock rather than a force.
The gear fraction and the parachute state machine are both in there, so a rocket on the pad
accepted SELECT+X, set `legs_out`, and then held `leg_frac` at 0.0 for ever. Fixed with
`craftBodyStepGear` (`phys/craftbody.c`), called from the parked branch on UNWARPED dt —
a mechanism is something the player watches, unlike heat, which is a process they wait out.
Rails bodies deliberately do NOT get it: `craftbody.h` says a rails body holds its pose until
it is handed back, and changing that is a design question, not a bug fix.

**BUG — the SELECT chords were order-sensitive.** Both read "SELECT is held AND the other key
went down this frame", which quietly demanded SELECT strictly first. Measured through the
harness: X-then-SELECT reads `1028` (`KEY_X|KEY_SELECT`) and fires; SELECT-then-X reads `4`,
SELECT alone. `SEL_CHORD` in `world.c` now fires on whichever key COMPLETES the pair, and
`main.c`'s pause-menu suppression matches it.

**BUG — the HUD dirty digest did not include the gear.** `hudDigest` gates the whole bottom
redraw, and a craft parked on the pad moves nothing else in it — so `p20legs9` has the struts
fully out on the top screen and `GEAR UP` in the footer of the SAME frame. Any new field the
footer prints must go into that digest or it will never appear on a parked craft. Docking
state was added to the same word when it was written, for the same reason.

**BUG — the separation puff fanned the wrong way.** Found and fixed during the particle work;
the debris spread against the seam normal instead of along it.

**Docking feedback, not docking mechanism.** The magnet, the soft weld and the link table all
worked already and were left alone. What was missing was any way to know: the footer now
reads `DOCKING - HOLD STILL` while the ports are being pulled and `DOCKED` for five seconds
after the weld, and only for the player's own craft. Undocking stays on staging, which is
what already cuts the seam.

**Not changed, and reported instead: the Sun, Jupiter and Saturn are not landable.** All the
other bodies are, and always were. Those three have a `kill_radius` by documented design —
they have no surface — so making them landable is a design fork and his call, not a bug.

Verified: `tests: 3309 passed, 0 failed`; a clean device build; and on Azahar, `p20legsA`
toggling the gear both ways with the top screen and the footer agreeing at every step —
struts absent / `GEAR UP`, struts out / `GEAR DOWN`, struts absent / `GEAR UP`. NOT verified:
the flame's per-frame flicker, which is real in the sim and sub-pixel at flight zoom, and the
docking TRIGGER, which needs two craft in orbit and is beyond what the key harness can fly.

---

## Phase 21 — the builder screen looks like a product (2026-08-24) — DONE

**What he asked for:** *"refine the builder. So the buttons look better. The UI looks
better… Make it look like from a project to an actual released game… like a game that's
been on the Apple App Store."*

**The one new primitive.** `uiDrawButton` in `gfx/uidraw.{h,c}` — a fill plus four one-pixel
bars, light along two sides and dark along the other two, with `pressed` swapping which two
get which. 30 vertices. It is a primitive and not `uiDrawRect` + `uiDrawOutline` at each call
site because an outline is one colour on all four sides and a bevel is two, and written out
per button the light would eventually come from a different direction in different corners of
the same screen — which is exactly what makes a UI look homemade. The edge colours are
DERIVED from the fill (lightened/darkened by `bevel`), not passed, so every button in the
project is lit by the same lamp and a new one cannot get it subtly wrong. Both derivations go
through a clamp: a fill near white would otherwise produce a highlight above 1.0, which
`vertexPackRGBA` wraps rather than saturates, so the light edge would come out DARK on
exactly the brightest buttons.

**Pressed state.** `s_btnHeld` in `scene/editor.c`, an enum of the four chrome buttons, set
at each button's press site and cleared in `dragEnd()`. It exists because these buttons act
on PRESS, not on release — the press is over in one frame, so without a latch there is
nothing left to draw depressed while the stylus is still down. The plate also dims by 0.06 as
well as inverting the bevel: two one-pixel bars on a 240 px screen, under the player's own
hand, are not reliably visible, so the fill change is what actually carries "you are touching
this" and the bevel is what makes it look like a button in the first place. Glyphs sink one
pixel with the plate.

**LAUNCH is the one accented control.** Solid Orbit teal (`#3FD0C9`) with a VOID label,
against the neutral bevelled chrome everything else uses. Decided rather than asked: a
primary action drawn identically to the zoom buttons is a primary action nobody finds. Only
BRANDING.md colours were used, so this is a re-emphasis inside the existing palette and not a
new look.

**The canvas-framing bug, found by looking.** `p20legs3_bot_t046_none.png` showed a loaded
craft as the pod's nose alone at the very bottom edge, everything else off-screen. Cause: the
view opens with craft (0,0) at `CANVAS_ORIGIN_Y` 48 px (≈4 m up the screen) and craft space
puts +y along the rocket's own up, so every part below the pod is at negative y and hangs off
the bottom. Fixed by `frameCraftInView()`, which fits `craftBounds` into the free canvas
window — inside the stage panel, the zoom column, the ground band and the LAUNCH button — and
picks the zoom to match, clamped to `CANVAS_PPM_MIN`/`MAX`. Called from the craft-store POLL
and not from the R press, because on the press `s_craft` still holds the previous craft;
framing there would frame the old one. Load only, never on an edit: reframing under a
dragging hand is the one thing a build screen must not do.

**The toast/LAUNCH collision, found by the same looking.** `drawToast` sat flush in the
top-right corner — "the one corner of the canvas nothing else uses", which stopped being true
in P15 when LAUNCH moved there. The overlap showed on the press that matters most: refusing a
pod-less launch fires `TOAST_FAIL`, so the amber bar was drawn across the top strip of the
plate being held down. Moved to hang off LAUNCH's bottom edge, sharing its right margin, and
derived from `LAUNCH_MARGIN`/`LAUNCH_H` so resizing the button carries the bar with it.

Verified on Azahar, all four by screenshot, each with a control arm in the same frame:
`p21ui_bot_t046_none` — the whole five-part craft framed and centred where `p20legs3` had
shown the nose alone; `btncmp.png` — zoom minus held, light edge moved top→bottom and glyph
sunk, while the plus in the SAME frame stays released; `flipcmp.png` — the same for FLIP;
`p21ui2_bot_t086_none` — the four SELECT rows as bevelled plates with the amber outline still
marking the selected one; `p21ui2_bot_t102` — LAUNCH depressed under the no-pod refusal; and
`p21toast_bot_t052` — the same refusal after the fix, amber bar clear of the plate. Device
build clean after every edit.

---

## Phase 22 — settings, and an updater that answers (2026-08-24) — DONE

**What he asked for:** *"don't forget the whole options thing. How I want you to add basic
settings, like graphics or visual audio, all this kind of stuff. Also, refine the update
because all the text is clipping on the update section. Make sure the update is on button. I
can click check for update. It'll come back, and it will say, like, yes, there's an update
available or no there isn't."*

**OPTIONS opened the updater, and the volume was a squatter on its bottom screen.** Two
unrelated things sharing one door, with the volume slider bolted onto the panel because there
was nowhere else for it. OPTIONS now opens a settings list; the updater is one row on it.

**The list is a VIEW of scene/title.c, not a scene.** A scene would have to be threaded
through seven dispatch sites in main.c to gain nothing — this screen has no simulation, no
camera and no lifetime beyond the menu it was opened from.

**Five rows, every one of them wired.** config.h's opening rule is that a switch with
nothing behind it is worse than no switch, so: VOLUME (`configSetVolume`, applied to the
mixer on the frame it changes), PARTICLES (`configParticles`, already read by the plume, the
staging puff and the reentry sparks), TRAJECTORY (new — `configTrajectory`), METRICS
(`configMetrics`), and UPDATES, which opens the panel. Every change is written to
`sdmc:/apsis/config.txt` immediately.

TRAJECTORY is gated at the DRAW and not at the solve. `sampleTrajectory` also feeds the Ap/Pe
readouts and the manoeuvre-node maths, so skipping the solve would have turned a view setting
into a gameplay one. Gating the draw drops the line layer's fill and nothing else. Doing it
exposed a latent bug: `s_mkScr.soi_initial` was never cleared alongside `ap_label` and
`pe_label`, which only mattered on frames where the marker build is skipped — rare before,
every frame now. Left unset the font pass would keep drawing the last hand-off letter at a
stale position. Cleared.

**The clipping he reported was three collisions, not one**, and all three were visible in a
single screenshot (`p22upd_top_t044_none.png`):

1. The title's CREDIT lines sit at y 92 and 106, inside the panel body — and the body is a
   RECT in the atlas span while the credit is FONT in the span after it. Near-opaque or not,
   a panel cannot cover something painted on top of it. The credit read straight through the
   header and the rule. Fixed by not drawing it while a panel is open; more alpha would never
   have helped.
2. The header is scale 2, so 24 px tall starting 8 px into the panel, and the rule sat 26 px
   down. It went through the letters. `PANEL_RULE_DY` is now 36 — derived from the header's
   cell height.
3. `PANEL_ROW_STEP` was 11 against a `FONT_LINE_PX` of 12, so consecutive rows overlapped by
   a pixel. Now 13.

A fourth was found while fixing them: at three message lines the third would land on the
progress percentage. The message is capped to ONE line whenever a bar is on screen, which
makes the collision impossible by construction rather than by hoping every DOWNLOADING
message stays short.

**The check is a button now.** `CHECK FOR UPDATE` is a plate on the touch screen; the same
plate reads `INSTALL NOW` when there is something to install, `RESTART NOW` once it is in,
`PLEASE WAIT` (flat, unpressable) while the worker owns the job, and `UNAVAILABLE` on a
.3dsx. `BACK` is a button too. Both feed the SAME switch the A key feeds, so there is exactly
one description of what each state does. The answer he asked for is the header plus the two
version rows: UP TO DATE / UPDATE AVAILABLE, INSTALLED 1.4.0, NEWEST v1.4.0.

**And the panel's bottom screen was frozen.** `screenMarkBottomDirty()` sat AFTER the early
return into `panelUpdate`, so with the panel open the touch screen kept whatever frame it had
when the panel opened. Invisible while that screen held a slider that only moved on touch;
immediately visible once it held a state-driven label — the first run of the new buttons
showed the top screen reading UP TO DATE over a bottom screen still reading PLEASE WAIT. The
mark moved above the branch.

Verified on Azahar: `p22set_t028_A` — the five rows drawn, VOLUME highlighted with its teal
edge, 80% between a minus and a plus, ON/ON/OFF/OPEN down the list, and the top screen
carrying the heading and the help line for the highlighted row. `p22set3_bot_t072_none` — the
live CHECK FOR UPDATE plate. `p22set3_top_t096_none` — after TAPPING it, UP TO DATE with
INSTALLED 1.4.0 and NEWEST v1.4.0, no text crossing anything. Host suite `tests: 3309 passed,
0 failed`; device build clean. NOT verified: the DOWNLOADING and INSTALLING states and their
progress bar, because reaching them needs a GitHub release newer than this build — the states
themselves are drawn by the same three call sites as the ones that were exercised.

---

## Phase 23 — the astronaut (2026-08-24) — DONE

**What he asked for:** *"maybe add some sort of astronaut leaving the command pod so you can
walk around and stuff."*

**An astronaut is a LONGITUDE, not a physics body.** `source/sim/eva.h` / `.c` is a new
host-testable module holding four numbers: whether anyone is outside, their angle about the
primary, which way they face, and a stride phase. Every frame the draw seats them on
`terrainRadiusAt(theta)`, exactly the way the launchpad is seated. They were NOT given a
Box2D body, and the header says why: a body needs a fixture, a contact filter against
terrain that is regenerated per frame, and a mass that would let a stray craft collision
launch a person into orbit. Nothing in the brief needs any of that — he asked to walk
around. The cost of the choice is that an astronaut cannot be knocked over or crushed.

**Which is what makes it testable.** `Makefile.host` globs `source/sim/*.c`, so the sign
convention, the exit offset, the boarding radius and the stride all landed under
`tests/test_eva.c` — **41 checks**, and it went red twice on real problems before it went
green. Once because walking to exactly `EVA_BOARD_M` at a float `dt` overshoots seven metres
by a few hundred nanometres and `> BOARD_M` then refuses (the boundary test now SETS the
longitude, with a control check a centimetre outside so it cannot pass by there being no
radius at all); once because the wrap test placed the craft at `2*pi - 0.001`, which IS
`-0.001` — the same longitude as the astronaut. Two points that were one point.

**The sign convention is written down because it is not guessable.** Screen-right is
DECREASING theta, so walking right SUBTRACTS from the angle. It is in the header, in the
test names, and folded into `evaProject` so the figure's facing and its motion cannot
disagree.

**SELECT+B, chosen by elimination.** Every key on an Old 3DS is bound. Only X, Y and B
already carry a SELECT chord and can therefore have their solo meaning suppressed, and A was
refused outright: A both stages and deploys the chute, and gating the most important control
in the game behind *as long as you are not also touching SELECT* is a way to lose a rocket.
Warp-down on B is now gated on SELECT not being held, exactly as warp-up on Y already was,
and `source/main.c`'s chord suppression gained `KEY_B` — without that, releasing the chord
opened the pause menu and the hatch never opened. That is the same failure the legs chord had
before the suppression block existed.

**The hatch only opens on a landed, crewed craft.** `worldCraftLanded()` and a scan for a
part with `crew > 0` — crew, deliberately, and not `partIsCommand`: a probe core commands a
rocket and has nobody in it. A refused press is not silent; it sets a 90-frame flag that puts
`NO CREW ABOARD - CANNOT WALK` or `TOO FAR FROM THE HATCH` in the footer, in Alert.

**Every rocket control is dead while they are outside**, behind one `flying` flag read at the
top of the input block — throttle, steer, translate, stage, RCS, legs and chute. Not
tidiness: the astronaut only ever leaves a LANDED craft, so a throttle press from outside
would light the engines of the rocket they are standing beside. The one control NOT gated on
`flying` is the chord itself, because that is what ends the EVA.

**Three new FlightHud fields, and all three are in `hudDigest`.** The digest is the
bottom-screen dirty test; the P20 landing-gear bug was a field the footer printed that the
digest never hashed, so on a parked craft — which is the only place an EVA can happen, where
nothing else in the digest is moving — the footer would never have changed. `eva_on`,
`eva_board` and `eva_denied` went into the flags word as bits 256, 512 and 1024.

**Two art defects were found by looking at the first run's screenshots and fixed.** At
`step == 0` both legs sat at the same s, so a standing astronaut read as a pedestal; and both
arms started at s = 0, inside a torso spanning ±0.12H, so they were invisible in every frame
of `p23eva`. The legs gained a constant splay and the arms hang from shoulders set ±0.03H
outboard, swinging opposite their own leg, the near one a shade down so it stays visible when
it crosses the chest. The splay is 0.075H and not 0.055H for a measured reason: at four taps
of zoom the whole figure is about seventeen pixels tall, and 0.055H put the leg centres two
pixels apart, which the boots then re-merged.

**Verified.** Host suite `tests: 3350 passed, 0 failed` (3309 + 41, and red twice first);
device build clean with `-Wdouble-promotion` at zero. On Azahar, the whole cycle:
`p23eva_bot_t076` the footer live in teal; `p23eva_top_t098` the astronaut standing beside
the rocket; `t118` walked right with the camera following and the legs split into a stride;
`t138` walked left with the whole figure FLIPPED, visor and backpack swapped; `t150` boarded,
figure gone, footer back to `SUN 100%`, camera back on the rocket with no jump. The pose fixes
were re-photographed in `p23pose`. **NOT verified:** an EVA on any body other than Earth, and
an EVA from a craft landed on a slope — every run was from the pad.

---

## Phase 24 — the bug audit (2026-09-03/04) — first wave landed

Four sub-agents were dispatched in parallel, each with a read allowlist, a hard ban on
reading `scene/world.c` whole (7,919 lines), and a checklist of the bug families this
codebase has actually produced before. Every finding was re-read in the source by hand
before anything was touched; the ones below are the ones that survived that.

**The best find was not theirs.** It came out of BUILDING the check for three of their
findings. `scratchpad/p24quit` quits the builder to the title and then re-enters world 1:
`t052` is the pause menu, so the first input landed; `t090` is the world list, so the second
input landed; `t106` is **the title menu again**. The builder never drew a frame. Grep then
showed `s_wantTitle` is SET at `editor.c:1651` by QUIT TO TITLE and cleared nowhere in the
process — `main.c` reads `editorWantsTitle()` on the frame after `editorUpdate`, sees a
request left over from the previous visit, and bounces straight back out. **The first quit
out of the builder poisoned the builder for the rest of the run.** Nothing in the three
findings I was testing would have surfaced it.

### What was fixed

1. **`scene/editor.c` — the scene never reset itself.** `editorInit` now clears
   `s_wantTitle`, the drag (`dragEnd()`), `s_menuOpen`, `s_menuSel`, `s_penDown`,
   `s_selSlot`, `s_selPart`, `s_stageRow`, `s_saveConfirmArmed`, `s_toast`, `s_toastKind`
   and `s_ioLoading`. Before this, every one of them survived a scene change: re-entering
   the builder could open with the pause menu already up, a part still stuck to the pen, or
   a stale toast.
2. **`scene/editor.c` — the overwrite confirmation was invisible.** Arming it draws a
   prompt and changes nothing else on that frame, so the C20 canvas digest saw no change,
   the bottom target was never redrawn, and `OVERWRITE SAVED CRAFT?` stayed unseen until
   something unrelated moved. `CanvasState` gained a `saveArmed` field. A confirmation
   nobody can see is worse than none, because the second L press then saves.
3. **`scene/editor.c` — R (load) now disarms that confirmation.** Arming with L then
   pressing R left the flag set across the load, so the prompt reappeared over a craft
   nobody had armed a save against.
4. **`scene/editor.c` — QUIT TO TITLE now closes the pause menu on its way out**, so the
   last frames of the scene do not draw the overlay over a craft already leaving.
5. **`sim/craftfile.c` — the group field had no ceiling.** Only `group < 0` was refused.
   `craft.h:243` has flight finding every island by scanning `0..CRAFT_GROUP_MAX-1`, so a
   part filed under group 8 parsed, loaded and DREW in the editor, then never got a body at
   launch: a part the player can see and cannot fly, with nothing printed anywhere. Every
   in-game path that assigns a group already refused past the ceiling (`placement.c` twice,
   `docking.c`); the file loader was the one path taking the number from outside.
   **Test written first, watched go red:** `tests: 3350 passed, 6 failed`, three checks
   failing on `a group at the island ceiling is refused`. Green after the fix at
   `tests: 3356 passed, 0 failed`.
6. **`scene/world.c` — the flight HUD digest went one bucket stale.** Three of the twenty
   digest fields truncated a value that `flighthud.c` PRINTS rounded. TWR ticking
   1.234 -> 1.236 at a held throttle prints 1.23 -> 1.24 while `(int)(twr*100)` stays 123
   both times, so the footer kept the old digit until something else moved. A `hudRound`
   helper (round half away from zero, matching `%.1f`, and written out rather than
   `lroundf` because altitude is signed) now covers the km branch of altitude, TWR, and the
   tonnes branch of mass. The metre, m/s, kg and kelvin rows are printed with `%d` and are
   deliberately still truncated, because truncation is what matches them.
7. **`scene/world.c` — the HUD dirty test cached across a scene change.** `have` was a
   function static inside `gatherHud`; the bottom render target is shared with the title
   screen, which draws its menu on it. Fly from the pad, quit, fly the same craft again, and
   the first digest of the new flight is bit-identical to the last of the old one — same
   body, parts, full tanks, zero throttle, zero altitude. `memcmp` saw no change, so the
   screen was never marked dirty and the flight ran under a picture of the title menu. Now a
   file static, `s_hudDigestHave`, cleared by `worldInit`.
8. **`scene/world.c` — docking merge lost the charge.** The merge copied `fuel.remaining[]`
   across for the absorbed group and not `power.charge[]`, out of an identically-shaped
   table (`sim/electric.h`: one float per craft slot, "shaped exactly like sim/fuel.h, on
   purpose"). A half that had been drifting in shadow on its probe core came back aboard
   with the survivor's stale copy of those slots — whatever they held at the moment of the
   SPLIT: a flat battery reading full, or a charged one reading dead.
9. **`phys/craftbody.c` + `.h` — the docking weld rebuilt the world sixty times a second.**
   `dockingStep` wrote velocity through `craftBodySetState`, which also replants the body's
   physics frame and rebuilds its terrain chain — and, over the pad, the VAB collider — per
   body, per frame, for the whole length of the magnetic pull. New `craftBodySetMotion(cb,
   v, spin)` writes velocity and spin only, in whatever frame the body already has.
   `craftBodySetState` stays heavy on purpose: it is for the moments a craft ARRIVES
   somewhere. Frame maintenance during flight is `craftBodyStep`'s job and it already does
   it on its own schedule.

### Verified

Host suite `tests: 3356 passed, 0 failed`, device build clean. The quit-to-title fix has
both arms: `scratchpad/p24quit` `t106` is the title menu (RED, bug present) and
`scratchpad/p24quit2` `t106` and `t112` are the builder canvas with the LAUNCH button, the
zoom pair and the ground band (GREEN, bug gone). The craft-file ceiling has both arms too,
quoted above.

**NOT verified, and honestly so:** fixes 6, 7, 8 and 9 are compiled and host-green but have
no visual proof. 6 and 7 need a second flight of the same craft after a quit; 8 and 9 need
two craft docked in orbit, which the input harness cannot practically set up — an orbital
rendezvous by scripted key presses at 25% emulator speed is not a check that could be
trusted even if it ran.

> **6 and 7 are verified now.** The second-flight run those two needed got built for a
> different reason (below) and covers them: `scratchpad/p24relaunch_green` `t202_none`
> bottom screen is the live HUD of a SECOND flight in the same process — Earth, PARTS 3,
> FUEL 100%, THROTTLE 0%, ALT 49 m — drawn over the flight scene and not over a leftover
> picture of the title menu. 8 and 9 (the docking merge) remain unproven for the reason
> stated above, which has not changed.

### Wave 3 — the audit's own siblings, and the save proven on disk

Three more sub-agents, on the orbital layer, the craftbody physics layer, and the
title/settings/`main.c` layer, each with an explicit read allowlist. Every finding re-read
by hand before anything was touched; two of the three agents' best material was a list of
things that turned out to be correctly guarded, which is recorded in the vault so the next
wave does not re-flag them.

10. **`scene/world.c` — `s_wantExit` set by QUIT TO TITLE, cleared nowhere.** `main.c` owns
    the loop, so the flight scene cannot tear itself down; QUIT raises a request and
    `main.c` breaks on it next frame. Its outer `while (scene >= 0)` then re-enters
    `worldInit` in the same process with every static as the last flight left it. **The
    second launch of a session read the first flight's request on frame one and bounced
    back to the title. For the rest of the process.** This is `s_wantTitle` in `editor.c`
    exactly — the reason wave 3 went looking for siblings at all. `s_paused` was the second
    half, hidden behind the first: QUIT leaves the menu open, so with only the flag fixed
    the next flight would have begun under an overlay nobody opened. `worldInit` now clears
    `s_wantExit`, `s_paused`, `s_pauseSel`, `s_savedFlash` and `s_savedOk` as one block.

11. **`phys/craftbody.c`, `compileGroup` — the old body was destroyed before the new one was
    built.** Its own comment said the caller could "decide whether a failure here is fatal",
    and neither caller decided. A failed `craftBodyRebuild` therefore left `cb->body` NULL
    on a `CraftBody` still in `s_body[]`, still drawn, still read for the HUD — and
    `craftBodyOrigin`, `craftBodyDrawRot`, `craftBodyComState`, `craftBodyAltitude`,
    `craftBodyGroundClearance` and `craftBodyMass` all call into Box2D with no NULL check.
    A decoupler firing on a stack whose surviving half welds to a polygon Box2D refuses was
    a null dereference on the next draw, not a refused separation. Fixed by REORDERING —
    build into a local, add the polygon, then destroy the old one and swap — so a failure
    changes nothing at all. Six NULL checks in six accessors would have papered over it.

12. **`scene/world.c:1863-1868` and `:2040-2048` — an orphaned Box2D world.** Both read
    `if (!craftBodySplit(...) || !craftBodyRebuild(src))` and rolled back by reassigning
    part groups. `craftBodySplit` cleans up after its own failures; it does not undo a split
    that SUCCEEDED. When the split worked and the rebuild did not, `dst` held a live world
    and body, `s_bodyCount` was never incremented, and `worldExit` only walks up to
    `s_bodyCount`. The `||` was hiding two failures that need different cleanup; both sites
    are now two arms and the rebuild arm calls `craftBodyExit(dst)` first.

13. **`phys/craftbody.c`, `craftBodyInit` — false returned with the world still live.** If
    `buildGround` left `cb->ground` NULL the function returned false with the world and body
    allocated, contradicting the header's "false means it built nothing" promise that all
    three callers rely on. Unreachable today (`WIN_POINTS` is a fixed 48 against a Terrain
    with a positive radius); closed so the path is honest before a terrain gains a failure
    mode.

### Verified — wave 3

Both arms of 10, on the emulator, same step list, only the build differing.
**RED** (`scratchpad/p24relaunch_red`): `t072_none` is the first flight on the pad;
`t168_none` is the builder on the second visit, holding the loaded craft with LAUNCH live;
`t194_none` is **the APSIS title screen**. **GREEN** (`scratchpad/p24relaunch_green`):
`t202_none` is the rocket back on the pad, FPS 59.83, with the live flight HUD under it and
no pause overlay — which proves the `s_paused` half as well as the `s_wantExit` half.

**And the save format proven ON DISK.** That run wrote
`sdmc:/apsis/worlds/w1/world.sav`, 734 bytes, beginning `apsis-world 3` and carrying a
`charge 3` line. Until this file existed the version bump and the battery persistence were
host-green and nothing more. It also proves `worldstore.c`'s write-aside-then-rename on a
real FAT filesystem for the first time: the directory holds `craft.txt` and `world.sav` and
no `.tmp`.

### Found in wave 3, deliberately NOT fixed

- **`sim/orbit.c:99-170`, `orbitSolveKepler`** — caps at 24 elliptic / 64 hyperbolic
  iterations and returns whatever it last computed, with no way for a caller to learn it did
  not converge; all three callers treat the answer as converged. Adding that signal changes
  the signature and every caller's error handling, which is an architectural decision rather
  than a bug fix.
- **`sim/orbit.c:329`, `orbitFromState`** — a `mu <= 0` would make `h_floor` NaN and silently
  disable the radial-degeneracy guard, since every NaN comparison is false. `mu` is always
  `bodyMu()`, positive by construction, on every traced path.
- **`sim/terrain_chunk.c:136-173`, `terrainCacheArc`** — its returned chunk pointers alias
  and are overwritten under the caller once one call asks for more than `TCHUNK_SLOTS` (32)
  distinct chunks. The function has no callers anywhere in the tree.

### Wave 4 — the gfx layer, the sim gameplay layer, and the editor

14. **`sim/staging.c:77-94`, `stagingSplitAt` — the group-id ceiling, missing on the only
    path that mints an id in FLIGHT.** `sim/placement.c` guards it twice, `sim/craftfile.c`
    guards it on load, and craftfile.c's own P24 comment lists the sites that guard it and
    does not list this one. Ids are never recycled on purpose, so the EIGHTH separation of a
    flight computes 8 — `CRAFT_GROUP_MAX` — whether or not the earlier boosters have long
    since been evicted. Nothing crashed, which is exactly why it was invisible:
    `scene/world.c` builds bodies with `for (g = 1; g < CRAFT_GROUP_MAX)`, so the subtree
    moved into an id no body is ever built for. **A stage the player watched fire and then
    never saw again** — drawn by nothing, simulated by nothing, reported nowhere. Now a
    refusal, not a clamp: both callers already treat a negative return as "this separation
    does not happen" and put the part groups back, so the player gets a dud decoupler on a
    rocket that is still whole. Clamping to 7 would have welded the new stage to whatever was
    already flying under that id, across whatever distance was between them.

15. **`gfx/trajdraw.h:88-89` — the apoapsis and periapsis labels were nine digits wide.**
    `"AP %.0f KM"` into `char[16]` leaves nine digits, and nine digits of kilometres runs out
    just past Neptune's orbit at this scale. `snprintf` truncates rather than overflows, so
    this was never a crash — the label quietly loses its `" KM"` and then its last digits,
    which a player reads as a SMALLER apoapsis rather than as a broken string. Widened to 24.

### Verified — wave 4

Fix 14 has both arms, on real output, from a new section in `tests/test_staging.c` that
builds an eight-decoupler stack and fires it dry. **RED**, before the fix:

```
FAIL  the cut that would mint CRAFT_GROUP_MAX is REFUSED  (got 8, want -1)
FAIL  ...and nothing moved while it was refused  (got 1, want 3)
FAIL  no part is filed under an id no body is ever built for  (got 2, want 0)
FAIL  ...and still believes it can stage
```

`got 8` is the bug stating itself, and `got 2` is the payoff check — two parts sitting in
group 8. The seven cuts before it are asserted BY VALUE (1 through 7), so a guard that
refuses too early fails there instead of passing the ceiling case for the wrong reason.
**GREEN**, after: `tests: 3393 passed, 0 failed`. Device rebuilt clean from `make clean`,
because `gfx/trajdraw.h` changed a struct size and the Makefile has no header dependencies.

Fix 15 is a buffer width with no visual proof, and is stated as such: the orbit that would
show it takes a burn well past Neptune to set up.

**Addendum, written 2026-09-07 — two wave-4 fixes that were missing from this section.**
Noticed while the wave 5-7 sections below were being back-ported from the vault log: the
log's wave-4 entry records four pieces of work and this section only ever carried two of
them. Recorded here rather than renumbered, so items 14 and 15 keep the numbers anything
else may already cite.

- **`editor.c` second-visit state.** `s_catPartCount`, `saveArmed` and `ghostRot` all
  survived leaving and re-entering the builder, so the second visit began with the first
  visit's category count, a save button still armed from last time, and a ghost part
  carrying the previous rotation. Reset on entry.
- **`dockingCanCapture` and coincident ports.** This one IS written up below, as Wave 5 item
  17, because that is where its RED/GREEN proof lives in the log — the vault documents it
  under both waves and it is placed once, next to its evidence.

---

### Wave 5 — the save-file parsers, and what a card is allowed to fail at

Five parallel sub-agents swept the parts of the tree waves 1-4 had not reached: the two text
parsers that read files off the SD card, the four world/craft slot files, `sim/docking.c`'s
remaining functions, and eleven `sim/` gameplay modules. Every finding below is either fixed
with a red-then-green proof, or reported without a fix and labelled as such.

16. **`sim/worldsave.c` + `sim/craftfile.c` — both save parsers accepted `nan`, `inf` and
    `9e999`.** Both formats validate a number with `strtod` plus an end-pointer check, which
    rejects `1.5x` and the empty string and nothing else — `strtod` is C99-conformant, so
    `nan`, `inf`, `infinity` and an overflowing literal like `9e999` (returns `HUGE_VAL`) all
    consume their whole token and pass. Test written first, a control arm loads an untouched
    save, then each of `nan`/`inf`/`-inf`/`9e999` is substituted into the `time` line in
    place. RED, verbatim:
    ```
    FAIL a save saying the sim time is nan is refused (!ok)
    FAIL and the world was left exactly what worldSaveClear defines as empty
    FAIL and the failure said why
    ```
    `asDouble` now ends `if (!isfinite(v)) return false;`; `asFloatV` checks again AFTER the
    cast to float, since `1e300` is a finite double and `+inf` as a float; `craftfile.c`'s
    `asFloat` got the same guard. Rejected rather than clamped: a NaN reaching the orbital
    integrator does not error, the craft simply vanishes, and clamping would silently move the
    player's rocket somewhere they did not put it. Green: `tests: 3417 passed, 0 failed`.

17. **`sim/docking.c`, `dockingCanCapture` — the coincident-capture branch could not run.**
    The early return for two ports at zero separation sat below the two facing checks; at
    zero separation `sep` is the zero vector, so both facing dots are exactly `0.0f` and both
    strict `> 0.0f` tests refuse — a pair that had closed the whole way was rejected as though
    it were back to back. Not exotic: the soft weld damps the residual gap toward zero on
    purpose. RED: `FAIL two coincident ports capture` / `FAIL ...and coincident capture is
    symmetric too`, `tests: 3394 passed, 2 failed`. Fix moves the early return above the facing
    checks (a zero vector carries no direction to have an opinion about), with a `near_away`
    guard added beside it — two ports a millimetre apart with the axis reversed — which passed
    in the RED run, proving the move did not loosen the facing rule for anything actually apart.

18. **`gfx/screen.c` — a fresh bottom target with no frames owed, and a pixel format left
    half-restored on failure.** `s_bottomDirty` is set once at process load and
    `screenInitBottomTarget` never re-seeded it, so a second scene visit got a brand-new target
    with the dirty counter wherever it had decayed to; now re-seeded to `BOTTOM_REDRAW_FRAMES`
    on every successful create. Masked today only by luck — `title.c:768` marks dirty on its
    own update. Second: the failure path restored double buffering but not the format switch
    to BGR8 made just before the create, so a failed create left the console printing 3-byte
    pixels into a 2-byte framebuffer, over the error message explaining why the game would not
    start. `gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES)` added before the existing
    `gfxSetDoubleBuffering` call.

19. **`scene/slots.c` — three ways to lose a world.** Not host-testable (`<3ds.h>`), so all
    three are build-verified only. `slotsName`'s `fread(out, 1, len - 1, f)` wraps to
    `SIZE_MAX` when `len == 0`, turning a bounded read into an unbounded one; guarded, though
    no caller passes 0 today. `slotsCreate` returned `true` unconditionally after `fwrite`, so
    a card filling between `fopen` and `fwrite` left a zero-length `name.txt` while
    `slotsExists()` kept claiming the slot was in use — both `fwrite`'s count and `fclose`'s
    result are now checked, `fclose` separately because that is where a buffered stream's
    write actually reaches the card, and the file is removed on failure. `slotsMigrateLegacy`
    discarded the result of `remove(dest); rename(legacy[i], dest);` in a `void` function with
    no error path, so a rename failing for any reason destroyed the destination and stranded
    the legacy file under a name nothing reads any more — both halves of the save gone from a
    one-shot housekeeping path that reports nothing. Now tries the rename FIRST and only clears
    the destination if the move says it is in the way.

### Verified — wave 5

Host `tests: 3417 passed, 0 failed`. Device `built ... apsis.3dsx`, zero warnings, after
touching `slots.c`, `worldsave.c`, `craftfile.c`, `docking.c`, `screen.c`, `editor.c`. Throttle
and ascent proven for the first time on the emulator (`scratchpad/p24throttle`) — the earlier
runs had been pressing the circle pad and reading `THROTTLE 0%` as a bug, when throttle is
D-pad up: `t100` reads `Earth / PARTS 3 / FUEL 50% / THROTTLE 100% / ALT 1493 m / V/S +105 m/s
/ TWR 2.04`, and `t155` shows burnout and a correct ballistic fall with no chute fitted,
`THROTTLE 100% / ALT 1113 m / V/S -136 m/s / TWR 0.00 / SKIN 221 K` (SKIN is kelvin ABOVE
ambient, a delta not an absolute — read before reporting).

### Found in wave 5, deliberately NOT fixed

- `sim/craft.c:154-160`, `craft.c:198-200`, `sim/placement.c:372-377` walk parent chains with
  no iteration bound. Verified NOT reachable from disk: `craftfile.c:286-309` validates
  `parent < slot` and rejects `parent == -1` on a non-root, and the editor builds valid trees
  by construction. A bound on a walk that cannot loop is a cost with no payer.
- `scene/worldstore.c:73-80` and `scene/craftstore.c:142-149` still do `remove(path)` before
  `rename(tmp, path)`, leaving a window where neither file exists, by the code's own comment.
  Closing it properly needs a different scheme on FAT and is a design call.
- `scene/slots.c:13` — the active slot is read on the worker thread via `slotsActive()` with no
  barrier. Whether it is exploitable depends on where `worldStoreWait()`/`craftStoreWait()` are
  called from; not established, so not touched.
- `scene/flighthud.c:218-266` casts possibly non-finite floats to `int`, UB. Largely mitigated
  now that the parsers refuse non-finite input at the boundary.
- `scene/title.c:395-405` leaks the VBO plus `atlasInit()`/`textInit()` if
  `screenInitBottomTarget()` then fails. Unreachable: `main.c:267-278` treats a scene-init
  failure as fatal and exits.

---

### Wave 6 — the NaN spelling, the save-replace window, and the vertex budget that stopped matching its arrays

Ten parallel audit agents, settled one item at a time. The through-line is one spelling:
`x <= 0.0f` is FALSE for a NaN — every comparison against NaN is false — so a guard written
that way lets through the one value it exists to catch. Several modules already knew this and
were spelled `!(x > 0.0f)` with a "NaN-safe" comment beside them; this wave found the ones left
the loose way, sitting within twenty lines of a correct sibling.

20. **`sim/mechanics.c` — three NaN holes in the parachute and landing-leg maths.**
    `mechChuteArea`'s `if (f <= 0.0f) return 0.0f;` let a NaN `inflate` through to be SQUARED
    into the area; `mechChuteDrag`'s matching `if (area <= 0.0f || rho <= 0.0f)` mattered most
    on the RHO half, since air density comes from the atmosphere model, not the canopy, so a
    healthy chute could still be handed one. Worst of the three: `mechLegStep`'s
    `if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;` failed both tests on a NaN, and because
    its result is fed back to the caller and returned next frame, one bad frame made the leg
    NaN forever — it neither retracted nor extended again and the contact path could not
    detect a landing. Nine new checks in `tests/test_mechanics.c`, six red before the fix:
    ```
    FAIL  a NaN inflation is no area at all  (area == 0.0f)
    FAIL  a NaN air density is no drag  (f.x == 0.0f && f.y == 0.0f)
    FAIL  a NaN leg fraction comes back finite  (!isnan(out))
    FAIL  and a recovered leg still finishes deploying  (got nan, want 1.000000, ...)
    tests: 3420 passed, 6 failed
    ```
    Recovery lands on 0 rather than the current value, deliberately — the one starting point
    every travel path can reach from. Green: **3426 passed, 0 failed**.

21. **`sim/node.c`, `nodeTimeAtTrue` — an infinite manoeuvre time from entirely finite
    inputs.** The whole-period jump `k = ceil((after - t) / period); t += k * period` can
    overflow the SUBTRACTION when `o->t0` and `after` are both finite, legal timestamps far
    apart on the double range (the sim clock moves under time warp), giving an infinite `k`
    and `t`; the mop-up loop then does nothing because infinity is never less than anything,
    and the function returns TRUE with `*out_t` infinite. Guard added after the loop, red-armed
    by disabling it: `FAIL an overflowing period jump is refused rather than returned (!ok ||
    isfinite(t))`, `tests: 3426 passed, 1 failed`. Restored: **3427 passed, 0 failed**.

### Refuted with evidence, wave 6 — nothing changed

- **`orbit.c`'s elliptic Kepler branch does not need a trust-region clamp.** The hyperbolic
  branch clamps its Newton step to +/-1 with a comment about overflowing `cosh`; the elliptic
  branch three lines earlier clamps nothing, and its derivative collapses toward zero near
  e=1. But `tests/test_orbit.c` had only swept e up to 0.891 — the near-escape band a player's
  own prograde burn produces was untested. Extended to 0.93 through 0.9999: worst residual
  **elliptic 8.882e-16, hyperbolic 1.421e-14** — machine precision. Confirmed able to go red by
  cutting the Newton loop from 24 iterations to 3 (worst elliptic residual **4.704e-01**).
  `orbit.c` left alone; the extended sweep stays as the standing proof.
- **A zero-mass weld cannot happen.** Traced the mass all the way back: `sim/part.c:140-141`
  already refuses a non-positive `dry_mass` at the parser boundary in the NaN-safe spelling;
  `sim/fuel.c:128-134` zeroes rather than overshoots negative; `phys/craftbody.c:126-139`'s
  `weldSetMass` is only reached after `weldHull` returns `hn >= 3`. Nothing changed.
- **The star-tile UV clamp is deliberate and already documented** in `gfx/atlas.h:138-142` as a
  half-texel error on a 1 px star that "has not been looked at on a screen". Code and comment
  agree; left alone, and NOT verified visually.

22. **`scene/worldstore.c` and `scene/craftstore.c` — two more `remove()`-before-`rename()`
    windows.** Both wrote the new save to a temp file, verified it, then
    `remove(path); rename(tmp, path);` — between the two calls the previous save was already
    gone and the replacement still under a temporary name, so any failure in that window lost
    BOTH halves, despite a comment in both files promising the previous save was untouched.
    Both now try the move first and only clear the destination if it is in the way, since FAT's
    rename already refuses to overwrite.

23. **`scene/flighthud.c` — the fuel and electricity screen was undefined behaviour on a
    NaN.** `flightHudText` casts six flight-state floats straight to `int` (`(int)h->altitude`,
    speed, vspeed, mass, heat, and the `x*100+0.5` percentage forms), UB on a non-finite value
    and a garbage integer on ARM — on precisely the screen steve asked for to "monitor the
    fuel, the electricity". `flightHudPanels` had the same problem the other way, a NaN
    fraction becoming a NaN gauge width. Fixed at the boundary: both entry points now sanitise
    a local copy (`hudSanitised`, twelve fields through `isfinite`, plus a NULL check), so
    every present and future reader is covered by one guard. Zero is the substitute for all
    twelve fields, since each is a magnitude or a 0..1 fraction whose zero already reads as
    "nothing".

24. **`net/updater.c` — 21 state writes now go through a barriered setter.** The comment
    already promised the worker fills `s_msg`/`s_latest`/`s_assetUrl` before moving `s_state`,
    but `volatile` only orders accesses to the volatile object itself, not the plain stores
    into those three buffers — nothing stopped the main thread seeing `UPDATE_AVAILABLE` beside
    last check's asset URL. Every write now goes through `setState()`, which puts a `__dsb()`
    ahead of the store, the same discipline `debug/metrics.c` and `scene/craftstore.c` already
    use.

25. **`debug/metrics.c` — the draw-layer guard only checked one end.** The comment promised to
    catch "a stray cast" and tested only the upper bound, so a cast of -1 indexed the layer
    arrays backwards. Now an unsigned comparison on both sides, because devkitARM can give the
    enum an unsigned underlying type under `-fshort-enums`, at which point `layer < 0` is a
    compiler-known-always-false comparison and this tree is kept at zero warnings.

26. **`scene/slots.c` — the active slot is now `volatile`.** Written on the main thread, read
    on the save worker; an aligned word store on ARM11 cannot tear, but the compiler could
    hoist the read out of the worker's loop and pin it to whichever slot was active when the
    worker started, so a save begun before a slot change would finish writing into the OLD
    slot's directory.

27. **`gfx/atlas.c` — two `_Static_assert`s the star tile was relying on by luck.**
    `paintStarTile` writes a fixed-size block at `(ATLAS_STAR_X, ATLAS_STAR_Y)` with no bounds
    check of its own, safe only because `768 + 256 == 1024 == ATLAS_W` and
    `0 + 256 == 256 == ATLAS_H` happen to hold today. Both relationships are now asserted at
    compile time.

28. **`scene/world.c` — a vertex budget that had stopped matching its own arrays.** Everything
    on both screens draws out of ONE shared vertex buffer sized `MAX_VERTS`; an over-run has
    never crashed (`push()` bounds each write) but silently starves whatever draws last — the
    bottom-screen flight HUD, exactly the panel steve asked for. Two things had gone wrong,
    quietly cancelling out against a shrinking margin: `MAX_PARTS` (16, a "Phase 4" relic)
    still sized `PART_MAX_VERTS` and `PLUME_MAX_VERTS` while the arrays those budgets cover are
    sized `CRAFT_PART_MAX` (160) — ten times the parts, the same budget; and THREE drawers had
    no term in the sum at all: `sepfxEmit`, `evaEmit`, and the HUD's own
    `flightHudPanels`/`flightHudText`. `MAX_PARTS` was deleted (no other user in the tree); the
    two derived budgets now read `6 * CRAFT_PART_MAX`; the new terms are each derived from a
    real constant — `SEPFX_MAX_VERTS` (192, from `sim/sepfx.h`), `EVA_MAX_VERTS` (78, the
    actual count of `evaBar`/`evaQuad` calls), `HUD_PANEL_MAX_VERTS` (132, thirteen
    unconditional rect/outline calls), `HUD_TEXT_MAX_VERTS` (3,318, from `flighthud.c`'s real
    `char buf[48]` ceiling). MEASURED: **20,812 vertices (406.5 KB) -> 26,260 vertices
    (512.9 KB)**, +5,448 verts (~+107 KB). Two smaller fixes rode along: `padPushQuad` and
    `evaPushQuad` gained a whole-quad guard (`if (s_used + 6 > MAX_VERTS) return;`) rather than
    relying on `push()`'s per-vertex check, which can tear a partial quad; and both had the
    loose `(unsigned)(area < 0.0f ? 0.0f : area)` cast, false for NaN, now `!(area > 0.0f)`.
    `buildFreshWorld` also never reset `s_landed[0]`, `s_fix[0]`, `s_bodyOrigin[0]` or
    `s_bodyRot[0]`, reachable when `applyWorld` fails after writing `s_landed[0] = true` and the
    recovery calls `buildFreshWorld`.

### Refuted with evidence, wave 6 — `gfx/text.c`

Flagged for casting possibly non-finite `scale`/`x`/`y` to int and for a missing NULL check on
its string argument — real as described, and settled by walking all 102 call-site expressions
across `title.c`, `editor.c`, `world.c` and `flighthud.c`: every `scale` is a compile-time
constant, the only live-state `x`/`y` (the trajectory marker labels) are already guarded three
times over between `sim/trajectory.c` and `sim/camera.c`, and every string argument is a
literal, a table entry, or already null-checked at its one nullable source. Nothing changed;
recorded so the next audit does not spend the same hours on it.

### Verified — wave 6

Host `make -f Makefile.host test` -> **`tests: 3612 passed, 0 failed`**, zero warnings. Device
build clean, zero warnings under `-Wdouble-promotion`, across `world.c, atmosphere.c, damage.c,
docking.c, gravity.c, rcs.c, uilayout.c, weld.c, worldsave.c, craftbody.c`.

---

### Wave 7 — the same NaN spelling again, a discarded return, and a save destroyed by its own recovery

Wave 7 is the continuation of wave 6, into the modules wave 6 did not reach: `sim/fuel.c`,
`sim/engine.c`, `sim/aero.c`, `sim/craft.c`, `sim/camera.c`, `sim/orbit.c`,
`sim/trajectory.c`, `sim/thrust.c`, the rest of `gfx/`, `scene/world.c`, `scene/worldstore.c`,
`scene/slots.c`, `scene/config.c`, `scene/title.c`, `scene/editor.c`, `net/updater.c`,
`phys/craftbody.c` and `phys/b2c.cpp`. The house spelling stayed `!(x > 0.0f)`, with one
nuance the wave had to learn: it is correct only for a field that must also reject zero — an
optional capability field where zero is legitimate (a part with no battery) keeps the plain
`< 0.0f` form, because the spelling follows the meaning of the field, not a rule applied by
grep.

29. **`sim/fuel.c`, `sim/engine.c`, `sim/aero.c`, `sim/craft.c` — the NaN holes on the thrust
    path.** `craftGroupFuelBurn`'s `if (kg <= 0.0f)`, `craftGroupMassFlow`, the engine's
    throttle `clamp01`, `aeroDrag`'s `rho <= 0.0f || vsq <= 0.0f`, and the two density
    helpers — the whole chain from a throttle input to a force on a Box2D body, which does not
    recover from a NaN impulse. Thirteen checks red before the fix:
    ```
    FAIL  a NaN burn request returns zero  (got nan, want 0.000000)
    FAIL  ...and leaves the engine's tank bit-for-bit untouched
    FAIL  a NaN air density gives zero drag, not NaN  (got -nan(ind))
    tests: 3436 passed, 13 failed
    ```
    After: **`tests: 3449 passed, 0 failed`**. One check nearly passed for the wrong reason — a
    reused, already-poisoned `CraftFuel` short-circuited before the function under test was
    ever reached — caught by giving it a fresh struct.

30. **`gfx/plumedraw.c`, `gfx/text.c`, `gfx/uidraw.c`, `gfx/trajdraw.c`.** `flameQuad`'s guard
    made NaN-safe; `textDraw` now REFUSES (returns 0) on a non-finite x or y instead of casting
    it, UB on ARM that yields a garbage integer rather than trapping; four `uidraw` guards
    flipped; `trajdraw`'s three `*_on` flags now come from `emitRing`'s actual return value
    instead of being asserted true.

31. **`gfx/uidraw.c:122` and `gfx/plumedraw.c:80` — two inverse-polarity guards the first gfx
    pass missed.** A later full sweep of the twelve `gfx/` files found the family had mostly
    already been corrected and two were not. `uiDrawButton`'s `if (t <= 0.0f) return n;` became
    `if (!(t > 0.0f)) return n;` — a NaN `thick` used to skip the "no bevel" early return and
    write NaN straight into the shared vertex buffer, corrupting whatever geometry batched
    after it; not reachable today, all five call sites pass a literal. `plumeDrawBuild`'s
    `if (throttle < PLUME_MIN_THROTTLE)` became `if (!(throttle >= PLUME_MIN_THROTTLE))` — a
    NaN throttle used to silently skip the documented "cheapest reject first" gate and run a
    full per-engine pass instead of returning; `throttle` IS sim-derived (`craftBodyThrottle()`)
    but `flameQuad`'s own finiteness guard a few lines later already blocked the NaN from the
    vertex buffer, so this closes wasted work rather than a stomp.

32. **`scene/world.c:4249` — a `craftBodyRebuild` return thrown away at the docking merge.**
    The only one of the file's six `craftBodyRebuild` call sites that discarded the answer. It
    cannot roll back — the incoming section's offsets are already rewritten into the survivor's
    frame and the freed group id is already retired — so completing it is the only
    self-consistent thing left; what the discarded `false` cost was the chance to NOTICE, not
    the ability to recover. A single retry was added, placed AFTER `dropBody` (which hands a
    whole Box2D world back to the heap, so the retry runs in materially different conditions),
    with the pointer trap noted: `dropBody` swap-lasts, so `&s_body[ki == last ? di : ki]` is
    what stays correct rather than lucky.

33. **`scene/world.c` — an SOI trajectory label drawn with no ring under it.** The label loop
    gated on an empty-string test alone, but `gfx/trajdraw.h` says a label draws only when its
    OWN flag says so — `soi_initial` is written non-empty whenever there is a target at all, on
    screen or not, three lines before any culling runs. The SOI caption was drawn every frame
    it had a target, anchored to an unchecked projection. The string test stays alongside the
    flag test; both now have to hold.

34. **`scene/worldstore.{c,h}` + `scene/world.c` — a save destroyed by its own recovery.**
    `worldStoreLoad` answers `false` for two different situations — no save, or a save that
    cannot be used (truncated, corrupt, describing groups that no longer compile) — and
    `world.c` correctly sent both to `buildFreshWorld`. The bug is at session end: `worldExit`
    calls `worldStoreSave` unconditionally, writing the fresh pad world straight over the file
    that failed to parse — one bad load and the player's world is gone permanently, with
    nothing printed. New `worldStorePreserveUnusable()` renames the slot's `world.sav` to
    `world.sav.bad` before the fresh save lands, checked at the call site (since
    `worldStoreLoad`'s own failure guarantee has already zeroed `s_save`). A failed rename is
    ignored (leaves the old behaviour, no worse); only ONE `.bad` per slot is kept. Same shape
    as the wave-5/6 remove-before-rename family — try the move first. **NOT YET PROVEN ON A
    SCREEN**: the settling check is a corrupt `world.sav`, a boot, an exit, and confirming
    `world.sav.bad` exists beside a fresh save; queued, not yet run.

35. **`scene/flighthud.c` and `scene/spike.c` — two colours drifted off `BRANDING.md`.**
    flighthud's ALERT was `0.902/0.263/0.208`, now `0.898/0.282/0.302` = `#E5484D` — the
    bus-dark warning wash, the weak-TWR text, the EVA-denied message and the "BUS DARK - NO
    CONTROL" footer. `spike.c`'s Burn was `1.0/0.72/0.28`, now `1.0/0.604/0.235` = `#FF9A3C`
    (benchmark scene only). Both checked against their surrounding comments first; neither
    claimed the drift was deliberate.

36. **`scene/title.c` — three defects.** Version rows overrunning their panel are now
    truncated to `PANEL_MSG_COLS` (46) rather than wrapped, because the row's first space sits
    right after the label and wrapping would push the whole version number onto the next line
    and off the panel. Tapping an empty slot now clears `s_deleteArmed`. `titleInit()` unwinds
    the atlas, font and VBO in reverse order on each failure path instead of leaking whichever
    it had already taken.

37. **`phys/craftbody.c` + `phys/b2c.cpp`.** `isfinite()` guards added to `craftBodySetState`,
    `craftBodySetMotion` and `craftBodySetThrottle` — these REFUSE rather than substitute, since
    a substituted position teleports the craft and a refused one keeps its last good state.
    `weldSetMass`'s `<= 0.0f` flipped to the house spelling. `b2cWorldCreate` now uses
    `new (std::nothrow)`, since a throwing `new` in a C++ TU called from C has nowhere to go.
    `craftBodySplit` now `memset`s `dst` as its first statement, matching `craftBodyInit`, so
    its two early-return refusals stop leaving the destination half-built.

38. **`phys/craftbody.c`, `weldSetMass` — the guard's own comment named the fields it did not
    check.** The mass fix above left a comment stating a NaN mass sailed through "along with
    whatever NaN COM and inertia came with it" — and the code did not act on it. A finite
    `w.mass` says nothing about `w.com` or `w.inertia`, which come from separate accumulators
    and, for the COM, a division BY the mass total. `b2Body::SetMassData` stores the centre and
    inertia verbatim, so a NaN centre makes every torque arm NaN and a NaN inertia makes the
    angular solve NaN — the craft's rotation is gone, indistinguishable from the controls
    dying, with nothing raised anywhere. Fixed with
    `if (!isfinite(w.com.x) || !isfinite(w.com.y) || !isfinite(w.inertia)) return;`, on the
    same "skip this update, fly on stale-but-real weight" reasoning as the mass guard. The
    lesson kept alongside it: a fix comment that enumerates the values it is worried about is a
    checklist, and this one listed three fields nobody had re-read.

39. **`phys/craftbody.c` — three more NaN holes, the last stretch of pipe before Box2D.**
    `craftBodySetSteer` (line 1191) and `craftBodySetTranslate` (line 1212) both clamped with
    `if (s < -1.0f) s = -1.0f; if (s > 1.0f) s = 1.0f;`, both comparisons false for NaN, so the
    clamp let a NaN through untouched into `cb->steer`/the translate fields; both now
    `if (!isfinite(s)) return;`, matching `craftBodySetThrottle`'s already-fixed pattern.
    `pushRcs` (line 761) had the inverse shape, `if (level[i] <= 0.0f) continue;`, which let a
    NaN level through to be handed to `b2cBodyApplyForceLocal` as a live RCS force every step;
    now `if (!(level[i] > 0.0f)) continue;`. None of the three reachable today — the steer and
    translate call sites pass a literal D-pad value or a scaled circle-pad reading, and
    `rcsSolve` only ever writes `0.0f` or `1.0f` into `level[]`.

40. **`sim/thrust.c`, `thrustGimbalAngle` — a reported bug with a second, unreported defect
    hiding above it.** Reported as the clamp shape (`if (command < -1.0f) ... if (command >
    1.0f) ...`, both false for NaN); reading the reported lines turned up a second defect one
    line above them, `if (range_rad <= 0.0f) return 0.0f;`, also false for NaN, so a NaN RANGE
    fell through to `command * range_rad` too. The first attempted fix, `!(range_rad > 0.0f)`,
    caught the NaN but not an infinite range (`+inf > 0` is true), which still multiplied out
    to an infinite angle; shipped as `if (!isfinite(range_rad) || range_rad <= 0.0f) return
    0.0f;` followed by `if (!isfinite(command)) return 0.0f;`. The return value drives
    `thrustDirection`, which rotates the thrust unit vector and is handed to
    `b2cBodyApplyForceLocal` every thrusting substep — a NaN force is stored verbatim and the
    rocket simply stops being drawable, with nothing raised anywhere. Nine new checks in
    `tests/test_thrust.c`, all red before the fix:
    ```
    FAIL  a NaN command comes back finite  (isfinite(thrustGimbalAngle(nan_f, range)))
    FAIL  a NaN gimbal range comes back finite  (isfinite(thrustGimbalAngle(1.0f, nan_f)))
    FAIL  an infinite command centres rather than saturating  (got 0.100000, want 0.000000, ...)
    FAIL  an infinite gimbal range comes back finite  (isfinite(thrustGimbalAngle(1.0f, inf_f)))
    tests: 3712 passed, 9 failed
    ```
    Restored: **`tests: 3721 passed, 0 failed`**. A deliberate behaviour change, stated so it is
    not discovered later as a surprise: an infinite `command` used to saturate to full
    deflection and now centres at 0.0 — one rule for all non-finite input rather than two.

41. **`scene/editor.c` — a stale drag surviving the SELECT menu.** `dragEnd()` moved to the
    `KEY_SELECT` PRESS handler, the single unbypassable choke point, rather than the close
    sites — `selMenuUpdate` has THREE exits (KEY_B, case 0 RESUME, case 3 TITLE), not the two
    the file's own comment claimed, which is exactly why the original fix had missed one.

42. **`main.c` — a non-finite altitude no longer casts.** `(int)worldAltitudeM()` now renders
    `"----"` instead of casting a possibly non-finite double, `APSIS_HUD_DEBUG` builds only;
    that build was compiled with the flag to prove the changed line goes through a compiler.

43. **`scene/slots.c` — a legacy migration that could never finish.** `slotsMigrateLegacy()`
    moves `craft.txt` and `world.sav` independently but was guarded at the top by
    `if (slotsHasCraft(0)) return;`, which tests only whether the craft arrived, with each
    rename's result discarded. A migration that moves craft.txt and fails silently on
    world.sav leaves the function returning immediately on every later boot, forever — the
    world.sav bytes stranded at the old path nothing reads any more, the in-progress flight
    functionally gone. The guard is now per-file, inside the loop, so a half-done migration
    finishes on a later boot; the existence check IS the retry mechanism.

44. **`scene/config.c` — settings destroyed by `fopen`.** `configWrite()` opened
    `CONFIG_PATH` with `"wb"`, which truncates the previous good file to zero bytes on the
    OPEN, before one byte of the replacement exists; a failed write or close then removed the
    empty remnant. A full card during a volume change lost all four settings, including three
    never touched that session, with nothing shown. Now write-aside-then-swap, following
    `craftstore.c`'s `ioWrite()`.

45. **`net/updater.c` — the updater could outlive the OS's request to close.**
    `applyCommonOptions` set a connect timeout and a low-speed watchdog but never
    `CURLOPT_TIMEOUT`, and `updaterExit()` reaps with an unbounded `threadJoin`, so a download
    that is slow but ALIVE satisfies the low-speed floor forever and blocks teardown. Two
    ceilings added, both sized from measurements: `UPDATER_TIMEOUT_CHECK_S` 60s (a check
    fetches at most 128 KB); `UPDATER_TIMEOUT_INSTALL_S` 600s (`apsis.cia` measures 1,573,824
    bytes, needing ~300s at a pessimistic 5 KB/s, above the 64 B/s low-speed floor). NOT
    verified against a real slow connection.

46. **`scene/title.c` — six unsynchronised cross-thread reads became one snapshot.**
    `titleDraw()` read the updater's state six separate times while drawing one frame, so the
    progress bar, percentage and message could each describe a different moment. Now
    snapshotted once at the top of the frame into locals plus two bounded `snprintf` copies; a
    seventh read (the progress-bar rect width) not originally flagged was found and folded in.

47. **`scene/editor.c` — a truncated tile label now falls back to the last whole word.**
    Emulator photographs showed FUEL-category tiles reading **"SMALL TAN"**, **"MEDIUM TA"**
    and **"LARGE TAN"** — the documented glyph-cut rule working exactly as written, and still
    reading as a rendering fault. Now, only when the glyph cut actually fired, the label backs
    up to the last whole word ("SMALL TAN" -> "SMALL"), never when the space is at index 0
    (which would blank the tile), and a single long word keeps the glyph cut. Filed as a
    defect rather than polish because steve has already called clipped text a fault on the
    update screen, and this is the same appearance.

48. **`sim/camera.c` — three copies of `r <= 0.0`, and a guard nobody had tested with a
    NaN.** `cameraUp`, `cameraPan`'s centre lift, and `cameraFollow`'s final clamp all used the
    loose spelling against `camera.h`'s own documented +y fallback for "no defined up".
    `cameraFollow`'s copy was the worst: control reaches that clamp with the position ALREADY
    NaN, so a plain spelling fix is not enough — both `r < lo` and `r > r_max` are false, so the
    clamp examines the NaN, agrees, and writes it straight back to `c->pos`. It now actively
    pushes a non-finite position to the inner limit; dead centre is still left alone.
    `cameraPan` also gained an `isfinite(th)` guard, since a finite radius at a NaN angle still
    multiplies back out to a NaN position. RED, together with `sim/orbit.c` below:
    ```
    FAIL  a NaN VELOCITY component still gives finite elements
    FAIL  a NaN camera position still has a finite up vector
    FAIL  ...and it is the documented +y fallback (x)  (got nan, want 0.000000000)
    FAIL  panning from a NaN position recovers to a finite one
    FAIL  following from a NaN position does not store a NaN back
    tests: 3544 passed, 6 failed
    ```
    Green: **`tests: 3550 passed, 0 failed`**.

49. **`sim/orbit.c` — the reported fix was insufficient as reported.** An audit agent's
    diagnosis named `v2 = wvLen2(v)` as the guard site; reading the function showed the
    eccentricity vector uses `wvScale(v, rv)` — the vector `v` directly — so a NaN component
    reaches `o.e` without ever passing through `v2`. The whole vector is sanitised at the top
    instead, to zero rather than a clamped magnitude, since a craft at rest is a radial fall
    this function already handles completely. Covered by the same red/green run as item 48.

50. **`sim/trajectory.c` + `gfx/trajdraw.c` — a clip test that reported NaN geometry as
    visible.** `trajSegmentVisible`'s Liang-Barsky test has all four slab comparisons come out
    false for a NaN component, falling through to `return t0 <= t1`, still true. Fixed with a
    single upfront `isfinite` gate, fail-closed. RED: four FAILs at `tests: 3550 passed, 4
    failed`; green: `tests: 3554 passed, 0 failed`. `gfx/trajdraw.c` got a matching per-point
    skip — not required for buffer safety, but without it one bad sample poisons `prev` and
    drops two segments instead of one. Build-verified only.

51. **`scene/world.c` — `padBar` and `evaBar` both spelled the length guard `len <= 0.0f`**
    while `legBar`, the third identical function, already carried the correct form with the
    same comment text above it — the fix that never travelled to its siblings. `padBar`'s
    callers pass compile-time literals (unreachable); `evaBar`'s four callers derive from
    `s_eva.step`, a live animation phase (not unreachable).

52. **`scene/world.c`, `buildFreshWorld` — four session counters and a manoeuvre node left
    stale.** The function resets eight counters and had skipped `s_touchdowns`, `s_liftoffs`,
    `s_soiEnters` and `s_soiExits`, all read by the HUD — reachable the ordinary way: fly,
    land, return to the builder, launch again, and the second flight reports the first
    flight's numbers. `s_node` is the same omission with a bigger consequence: written
    wholesale only by `applyWorld`, and never touched by `buildFreshWorld` or `worldInit`, so a
    manoeuvre node planned on a previous flight stayed live and drew a planned burn for an
    orbit that no longer existed, on a rocket still on the pad.

53. **`scene/world.c`, `buildFreshWorld` — a SECOND call site that skipped the resets the
    first one performs.** `buildFreshWorld` had one call site, inside `worldInit()`, until this
    wave added a second: `destroyCrashed()`, the mid-session respawn handler inside
    `worldUpdate()`, which runs with no `worldInit()` in between. Two statics were left stale
    on that path. `dockingSceneReset()` was missing beside the existing `dockingLinksClear()` —
    the persisted link table was cleared but not the in-progress `s_dockWeld`/`s_dockJoined`,
    and since `dockingBodyOfGroup()` matches purely on the `.group` id with no generation or
    epoch, a respawn followed by ordinary staging recreating the same group numbers could blend
    the velocity and spin of two unrelated bodies through `craftBodySetMotion` — the exact
    corruption the code's own comment already calls "far worse", fixed once for the
    return-to-title path and missed here. And `evaReset(&s_eva)` — called at the other three
    places a flight can begin — was missing too, so a player OUTSIDE the craft when it was
    destroyed kept `s_eva.on` set, leaving the camera tracking a phantom astronaut with no
    self-correction and no way back into the new craft short of quitting to the title. Fixed by
    adding `dockingSceneReset();` beside the existing clear (not instead of it — the two are
    complementary, verified by reading `dockingSceneReset`'s body first) and
    `evaReset(&s_eva); s_evaFollowSeeded = false; s_evaDenied = 0;`. **NOT yet fired in-game**:
    proven to compile and traced through real call sites, but nothing has yet crashed a craft
    hard enough to hit `destroyCrashed()` on hardware or in the emulator.

54. **`sim/aero.c` — three real defects found while measuring drag against seven physical
    behaviours.** A new 57-check suite (drag opposing velocity, v-squared scaling, density
    falling monotonically with altitude, zero velocity giving zero not NaN, linear
    cross-section scaling, reentry heating matching drag*speed rather than an additive
    control, and finiteness under abuse) turned up three finiteness holes beyond wave 7's own
    NaN sweep. `unionSpans`'s comparisons are false for NaN, so a NaN part offset or rotation
    behaved as "no update" in one direction and poisoned the cached cross-section in the
    other — measured `axial=nan lateral=nan cd_axial=0 cd_lateral=0`, fixed with an `isfinite()`
    skip-this-part guard in `aeroGroupCrossSection`; not reachable today, `craftfile.c`'s
    `asFloat()` already rejects non-finite offsets at load. `aeroDrag`'s `vel / |vel|` gives
    `inf / inf` = NaN component-wise for an infinite velocity, which the existing NaN-only guard
    did not catch (measured `(-nan(ind), -nan(ind))`); fixed by adding `isinf(vsq)` to the
    guard. **This one is live** — reachable whenever the craft's own velocity goes infinite,
    which an integrator blow-up can produce. The same defect in `aeroCentreOfPressure` was
    fixed identically. `tests: 3712 passed, 0 failed`, confirmed twice, plus a standalone
    harness compiling only `aero.c` + `atmosphere.c` + `heating.c`.

55. **`sim/aero.c` — `aeroDensity`'s `rho0` field was the one the earlier NaN hardening
    missed.** `atmosphere.c` guards `height`, `scale_height`, `camera_radius`,
    `ground_radius` and `radius`, but `rho0` is the only `Atmosphere` field consumed OUTSIDE
    `atmosphere.c` — `aeroDensity` multiplies it in at the very end
    (`return (float)(a->rho0 * atmosphereDensity(a, (double)altitude));`), so every guard that
    file added returned a finite curve value and the multiply turned it back to NaN. An audit
    scoped to a file cannot see a field that leaves it. Fixed with
    `if (!isfinite(a->rho0)) return 0.0f;`. Invisible in play only by luck — the single
    caller's own `!(rho > 0.0f)` guard happened to catch the NaN one call downstream.

56. **`sim/gravity.c` — a correct guard held in place only by its own comment.**
    `gravityAccel`'s guard is spelled `!(r > 0.0)`, with a comment stating the spelling exists
    so a NaN radius fails the test — but `tests/test_aero.c` covered `r = 0.0` and `r = -1.0`
    and never `r = NaN`, the one case the guard exists for. Added the missing check. RED
    (reverting `gravity.c` to `r <= 0.0` alongside deleting the `rho0` guard above):
    ```
    FAIL  a NaN radius is guarded too  (got nan, want 0.000000000, ...)
    FAIL  a NaN r returns 0, not a NaN  (gravityAccel(mu, (double)NAN) == 0.0)
    FAIL  a NaN a->rho0 returns a finite density, not a NaN  (isfinite(aeroDensity(&a, 100.0f)))
    tests: 3721 passed, 4 failed
    ```
    Restored: **`tests: 3725 passed, 0 failed`**. The new `rho0` checks ship with a positive
    control (an untouched atmosphere must still read above 0.5 kg/m3 near the ground), so an
    unconditional `return 0.0f;` could not have passed both checks.

57. **`scene/world.c` — `MARKER_LABEL_MAX_VERTS` undercounted, and the marker RINGS had no
    budget term at all.** The constant was `(15+15+1)*2*6`, priced for `char[16]` labels that
    had since been widened to `char[24]` in an earlier pass and never repriced — a 192-vertex
    undercount. Separately, the three trajectory marker rings (Ap, Pe, SOI — 48 verts each)
    draw into the same shared buffer and were counted nowhere; only their text labels had a
    term. A new `MARKER_RING_MAX_VERTS` now prices them, and three `_Static_assert`s were
    added, each individually red-armed with its error captured before restoration. Neither
    could corrupt memory (`push()` hard-bounds every write) — the failure mode was silent
    starvation of whatever draws later in the shared span, which is the flight HUD.

58. **`scene/editor.c` — `RAIL_W` 68 -> 72.** A captured frame showed `AERODYNAMIC` reading
    as clipped against both walls of its category-rail button. Measured off the real frame
    first: `AERODYNAMIC glyphs=11 nominal=66px inked x 4.3..71.2 button 4.0..72.0` — nothing
    was actually clipped, eleven glyphs at 6px is 66px of ink in a 68px button, sitting one
    pixel from each wall. Widened anyway, because a word touching both walls of its box reads
    as clipped whether or not the renderer is at fault. The number that had to not move — the
    column count — was checked, not assumed: `uiPaletteCols` is
    `floor((w - gap) / (cell + gap))`; at `RAIL_W 68`, `w = 312`, `floor(304/74) = 4`; at
    `RAIL_W 72`, `w = 308`, `floor(300/74) = 4`. Four columns either way. `RAIL_W 76` was
    rejected even though it centres the label more tidily, because `floor(296/74)` lands
    exactly on the integer boundary `4.0` — one float rounding from silently dropping a whole
    column with no error raised. Confirmed later by two captured frames: COMMAND and UTILITY
    both render four columns with every renamed label in full and visible margin either side
    of `AERODYNAMIC`.

59. **`scene/world.c` — `PLASMA_MAX_VERTS` was sized on a sentence that was never true, and
    the fireball quad had no budget term at all.** The comment "the worst case is one glowing
    body per frame" sized the constant, but the draw loop runs once per body with each glow
    gated independently — several bodies glowing at once is not exotic, it is what
    `heatInherit` produces on purpose when a fiery breakup splits a craft. The 8.4 fireball
    quad was not undercounted, it was ABSENT from the sum entirely — up to
    `WORLD_BODY_MAX * 6` vertices spent every breakup frame with nothing charged for it. Both
    are now sized against `WORLD_BODY_MAX`, the same repair `PART_MAX_VERTS`/`PLUME_MAX_VERTS`
    received in wave 6. Total cost 174 vertices (~3.5 KB). Not a memory-safety bug (every
    builder bounds against the caller's `max`) — the cost was silent starvation of the flight
    HUD, drawn last, during exactly the frames a breakup makes it matter most.

60. **`scene/editor.c` — three more stale-budget and stale-state finds from a full
    line-by-line re-read.** `editorInit` set `s_stagesDirty = true` and stopped, but the dirty
    flag only promises a rebuild, it does not empty the list — so in the window before the
    first update completes, `s_stages` still described the PREVIOUS visit's craft;
    `s_stages.count = 0` now sits beside the dirty flag. `legPreviewQuad` was the only emitter
    (of roughly thirty) in the file checking capacity against the fixed `MAX_VERTS_ATLAS`
    instead of `MAX_VERTS - s_used`, the real remaining room, so it could return early —
    dropping some landing-gear preview ghosts and not others — while every other emitter on
    the same frame still had space; never corruption, since `push()` bounds on the real
    `MAX_VERTS`. And `uiPaletteCols` documents 0 as a valid return for an invalid layout, which
    every caller except the D-pad grid-navigation handler already checked before dividing —
    that caller feeds `s_gridSel % cols`, undefined behaviour on an actual zero. Guarded,
    though today's layout constants give `cols == 3` so nothing reaches it; falls back to 1
    rather than dropping the press.

61. **`data/parts.txt` — eight tile-label renames to resolve truncation collisions.** The
    builder's tile-label rule (`source/scene/editor.c:3255-3292`) cuts at 9 glyphs and, once a
    cut fires, backs up to the last whole word — so an adjective-first name like `Small Chute`
    loses the noun it needs. Renamed noun-first: `docking_port` Docking Port -> Dock Port,
    `docking_port_large` Docking Port L -> Dock Ring, `parachute_small` Small Chute -> Chute,
    `parachute_large` Large Chute -> Big Chute, `legs_small` Small Legs -> Legs, `legs_large`
    Large Legs -> Big Legs, `battery_large` Battery Bank -> Batt Bank, `probe_core_large`
    Probe Core L -> Probe Bus. `label` is display-only (`sim/part.c:308`; saves reference part
    ids), so every rename is save-compatible. `SLIM` (three tanks) and `SOLAR` (two panels)
    remain first-word collisions separated only by their size lines, left alone deliberately
    since size is the only real difference between them. Confirmed later by two captured
    frames: COMMAND reads `COMMAND 2X2, LANDER, HEAVY 4X3, PROBE, PROBE BUS`; UTILITY reads
    `RCS BLOCK, CHUTE 2X1, LEGS, DOCK PORT, BIG CHUTE, BIG LEGS 3X1, RCS, DROGUE, DOCK RING` —
    every renamed label in full, none truncated.

### Verified — wave 7

Host suite reached **`tests: 3554 passed, 0 failed`** by the end of the NaN/camera/orbit/
trajectory sweep, and **`tests: 3725 passed, 0 failed`** after the gravity/aeroDensity pass.
Device build clean, zero warnings under `-Wdouble-promotion`. Real flight readouts on the
emulator, read rather than inferred: on the pad, `FUEL 100% / THROTTLE 0% / ALT 48 m / SPD 0
m/s / TWR 0.00 / MASS 2.8 t / SKIN 0 K / SUN 100%` — no negative, huge, NaN or infinite value
on the screen steve asked for — with `FPS 59.83-60.77`, `FRAME 16.46-16.71 ms`, `WORK
2.22-2.42 ms`. The FUEL grid shows exactly ten tanks with no restart or duplication,
confirming the wave-6 `MAX_VERTS` fix stays fixed.

### NOT verified, wave 7

- The `worldStorePreserveUnusable()` fix (item 34) and the `buildFreshWorld` second-caller fix
  (item 53) have not been fired against a real corrupt save or a real mid-session respawn, on
  device or emulator.
- Several of the world.c budget/state fixes (items 51, 52, 57, 59, 60) are compiled and
  reasoned through real call sites but have no visual proof beyond the tile-label and RAIL_W
  frames captured for items 58 and 61.
- `net/updater.c`'s new timeout ceilings (item 45) are not verified against a real slow
  connection.

---

## Phases 23 to 24 — what remains of the overnight brief

Stated here so the shape is on record before the work starts, and so anything dropped is
visibly dropped rather than quietly forgotten.

**Phase 21 — the editor UI overhaul.** Buttons with a bevel and a pressed state, layout
polish, and rounding `textDraw`'s x and y to whole pixels (`gfx/text.c:236-245`), which is
the one live suspect for the blurry font he reported. His answer on the font itself was
LEAVE IT ALONE, so this is sub-pixel placement only, not a new sheet.

**Phase 22 — title, settings and the updater.** A settings scene for graphics, visual and
audio. The title's fourth menu row does not fit without shrinking `BTN_STEP` / `BTN_H` or
moving `BTN_HINT_Y` 226, and a new scene touches seven hardcoded dispatch sites in
`main.c`. The updater needs its clipping fixed (`scene/title.c:840-854` and `1076`
[target not conclusively located — the file has grown past 1,300 lines and no single
current block is an unambiguous match; closest candidates are the P22 panel-layout
comment at lines 153-165, which reads as already fixed, and the P24 wave-7 "textDraw has
no clip rectangle" comment at lines 1300-1319, which documents a truncation workaround
rather than a fix]), an
explicit CHECK FOR UPDATE button that reports yes or no, and copy that distinguishes
DOWNLOADING from INSTALLING.

**Phase 23 — EVA.** An astronaut who leaves a crewed pod and walks around. Note the pod must
be crewed: a probe core commands but carries nobody, which is why `partIsProbe` exists
separately from `partIsCommand`.

**Phase 24 — the bug audit, and the final verification pass.**

**BLOCKED, and not to be worked around: the hardware batch H1-H60.** There is no physical
3DS on this machine. Every phase above is verified on Azahar and by host tests, and Azahar
is not a 3DS — it has a stub GPU timer, it runs at 25% speed, and it does not have the
console's 128 MB ceiling or its real touch panel. `HARDWARE-TESTS.md` is his to run.
