# Agent instructions for Corsairs

## Gameplay source ownership

**The only place to edit gameplay scripts, headers and INI files is `src/gameplay/`.**

Never edit files directly in:
- `experiments/native-metal/.cache/runtime/` — generated runtime copy (CRLF/CP1251), gitignored
- `/Applications/Corsairs Iddictive Remaster.app/Contents/Resources/` — installed app copy
- `experiments/native-metal/inputs/gameplay/` — frozen historical snapshot

After editing `src/gameplay/`, deliver changes with:
```sh
cd tools && python3 sync_metal_gameplay.py apply
```

The delivery pipeline converts encoding (UTF-8 → CP1251 where declared in
`manifest.json`) and line endings (LF → CRLF for .c/.h/.ini/.txt), validates
delivery-state hashes, updates both the dev cache and the installed app, and
re-signs the app bundle. Zero pending in both targets is the only acceptable
end state.

Do not update delivery-state JSON files by hand. If sync fails with
"Unknown delivered-file edit", it means someone edited a runtime copy directly —
find the actual change, port it to `src/gameplay/`, and re-run sync.

## Build and stage

See `docs/DEVELOPMENT.md` for the full workflow. Key commands:
```sh
python3 tools/prepare_metal_inputs.py --check
experiments/native-metal/build.sh                    # canonical arm64 engine-1 compile (do not assume cmake on PATH)
experiments/native-metal/run.sh --stage-only         # engine + full staging + install to /Applications
python3 tools/sync_metal_gameplay.py apply           # script-only delivery
python3 tools/sync_metal_gameplay.py apply --path PROGRAM/store/initGoods.c  # single file
```
Never run `run.sh --stage-only` or overwrite `/Applications/Corsairs Iddictive Remaster.app` while the game is running. Use the same read-only preflight as the installer: `python3 tools/delivery_state.py --wait-for-idle 0`. A busy result means wait for the player to exit, never send signals to the game.

## Apogee submodule & ordnance verification

Pure missile flight profiles, procedural 3D geometry, warheads, mass/staging/kinetic physics, coasting drag/gravity, evasion, air-intercept, reentry heating, guidance, and trail-timing headers are owned by the `third_party/apogee` submodule (`iddictive/Apogee`).
Forwarding headers in `experiments/native-metal/engine/src/libs/ship/src/` (`phonk_missile_profiles.hpp`, `phonk_evasion_threats.hpp`, `phonk_air_intercept.hpp`, `phonk_air_intercept_batch.hpp`) and `experiments/native-metal/missile_trail_timing.hpp` must stay thin `#include <apogee/...>` shims; make missile physics, mass, warhead, and geometry changes in `third_party/apogee` (never duplicate them in `phonk_ordnance.cpp`/`.hpp`) and commit + push `third_party/apogee` (`origin/main`) before updating the parent repo.

Before compiling or installing `engine-1` after any trajectory, warhead, cluster-release, or air-intercept edit:
1. Run `third_party/apogee/tests/test_missiles.cpp` covering all 5 strike types × short/mid/long/max range (checking actual unguided landing miss, monotonic terminal dive, and negative cases).
2. Run `experiments/native-metal/phonk_ordnance_state_probe.cpp` to verify `coasting` vs `manualFlight` precedence, `waterPlunging` drag, and Oreshnik Stage-2 anchors, and audit every reader of any mutated flag in `phonk_ordnance.hpp` / `phonk_ordnance.cpp` (never leave `manualFlight` active when setting `coasting`, never overload combat fire `damageHits` for cold-water ricochets — use `waterDentHits`, and anchor all Oreshnik Stage-2 camera/smoke/breach/dent offsets to `oreshnikStage2NozzleZ()..noseTip` without `!continueVelocity` gates) plus duplicated gameplay defaults across `src/gameplay/PROGRAM/scripts/sea_phonk.c` and `src/gameplay/PROGRAM/interface/debuger.c`.
3. For air-intercept or solver edits, verify numerical convergence across the full target speed matrix (`640–3800 m/s`), never fixed-point iteration by eye.

## Shockwave submodule

Blast wave physics, sea impact waves, detonation phasing, focused-contact presets, and volumetric Metal explosion shaders are owned by the `third_party/shockwave` submodule (`iddictive/Shockwave`).
Forwarding headers in `experiments/native-metal/` (`phonk_ordnance_render.hpp`, `phonk_ordnance_shaders.hpp`, `phonk_nuclear_smoke_data.hpp`, `cluster_impact_render.hpp`, `cluster_impact_preload.hpp`, `cluster_impact_smoke_flow_data.hpp`), `experiments/native-metal/engine/src/libs/shared_headers/include/shared/` (`sea_nuclear_wave.hpp`, `sea_ai/phonk_warhead.hpp`, `sea_ai/focused_contact_art.hpp`), and `experiments/native-metal/engine/src/libs/sea/src/sea_impact_wave.hpp` must stay thin `#include <shockwave/...>` shims; make changes in `third_party/shockwave` and commit + push `third_party/shockwave` (`origin/main`) instead of leaving detached dirty edits or duplicating code here.

After any explosion wave or shader edit in `ballistic-explosions`:
1. Run `third_party/shockwave/tests/test_explosions.cpp` (CPU physics/wave verification).
2. Run `third_party/shockwave/tests/test_metal_shaders.mm` against Metal/AppKit before rebuilding `engine-1`.

## Evidence and cache

`experiments/native-metal/.cache/` is disposable generated output — never commit it.
`experiments/native-metal/inputs/` is frozen build input — never modify it.
`docs/evidence/` is retained investigation evidence — read-only unless extending.

## Visual verification, Metal invariants & frame-time budget

- **Real-frame & stressed frame-pacing capture before shipping shader/water/terrain/physics/ordnance edits:** when modifying Metal shaders, ocean floor, physics, ordnance, reflections, or ship wakes, capture a live GPU frame directly from `back->gpu` via `STORM_METAL_CAPTURE_PNG=/abs/path.png` paired with `python3 tools/benchmark_sea_frame_pacing.py --scenario storm_mayhem --duration 15 --sample-sec 10 --installed` (or `--scenario all`, never rely on calm-only runs, background `screencapture`, or unsampled `--sample-sec 0` idle runs). Visually inspect the capture and compare `avg_fps`, `5%/1% low`, and `frame_ms` against the prior baseline; inspect `.sample.txt` whenever `frame_ms` regresses or exceeds `gpu_cmd_time_ms` by more than 5 ms.
- **Player graphics-config parity & exact-surface verification:** `tools/benchmark_sea_frame_pacing.py` overrides `metal_graphics` with its own CLI defaults (`--aa-mode 2` by default) and runs a 3rd-person camera (never exercising 1st-person `DrawManualAimOverlay` or `Ball_IslandHit` ground particles). For visual/AA/aim/particle fixes, pass `--match-player-graphics` (or match the exact reported AA mode) and never claim a 1st-person aim/drape or ground-impact bug is verified from a 3rd-person `storm_mayhem` pass alone — state explicitly what was verified vs unverified if no automated check covers that surface.
- **Ocean coast cache & per-frame trace invariants:** `storm_metal::updateOceanCoast` runs only on root `ISLAND::Realize` outside `bDrawReflections` (`IslandRegion` skips it; `ISLAND::~ISLAND()` owns cleanup via `clearOceanCoastIfTag`). Never call per-entity/per-sailor `MODEL::Trace` in hot per-frame loops without an O(1) bounding-box / heightfield pre-check (`oceanFloorHeight` / hull OBB / cached model world AABB).
- **Rebased `TransformView` & pitch-independent smoke lighting invariants:** `DX9RENDER::SetCamera` and `SetTransform(TransformView)` always zero out `TransformView` translation and store `-worldCameraPos` in `landShadow.worldOrigin` via `StormMetalSetWorldOrigin`. Any world-space camera math in `backend.mm` must compute `inverseViewForDraw(viewMatrix).columns[3].xyz - landShadow.worldOrigin`. Never rely solely on `mainSeaDraw` (`Sea2`/`Sea3`) to populate per-frame scene lighting (`sceneSmoke.incident`) — pitching the camera above the horizon culls water draws and snaps smoke to `(1,1,1)` unless `ensureSceneSmokeLighting()` runs before effect flushes.
- **Hull cleavage, `EnableHullSectionRelease`, & no-DX9-fallback invariants:** When `storm_hull_damage::EnableHullSectionRelease` is `false`, `SHIP::EnsureHullMaterial()` and `convex::reconnect()` MUST stay bypassed at their single owner so planar hull cleavage runs directly via `storm_ship_laser::prepare` without saturating workers/RAM. `ship_hull_cleave_policy.hpp` (`evaluateHullCleavage`) is the single cleavage policy owner — never let `AccumulateHullZoneStress` or any second path inflate live-hull damage (`keEquiv`) or split a live ship `> 25% HP` in bypass of `evaluateHullCleavage`. Never add pre-Metal/DX9 `strip(...)` fallbacks gated on `!missileVfx` (which is legitimately `false` when no puffs are visible or in reflection passes).
- **StormScript & `tools/` CLI invariants:** StormScript (`src/gameplay/**/*.c`) has no ternary operator (`? :`); use explicit `if/else`, and ensure `CreateWeatherEnvironment()` preserves explicit `requestedPreset` instead of clobbering `iCurWeatherNum`. Human-facing packaging/build scripts in `tools/` (`package_metal_release.py`, `export_metal_app.py`, `optimize_metal_assets.py`) must follow `cli-output-ux-personal` (phase counters + live `%`/ETA progress bars, quiet child output unless failing or `--verbose`).

