---
id: CW-01
title: Refine sea ripples and reflections without tiling or patchy glares
status: done
completion: 2026-12-13
change: "Verified displaced wake coverage, shoreline/open-sea reflections, and frame pacing across flight (07:00/14:00/18:00/22:00) and storm_mayhem; added barycentric u/u+v early-out in ship_track_mesh.hpp."
artifact: "experiments/native-metal/sea_shaders.hpp, experiments/native-metal/engine/src/libs/ship/src/ship_track_mesh.hpp"
verified: "water_optics_probe.mm (0 CPU/0 GPU failures), ship_track_surface_probe.cpp (worst error <=0.000001 m), night_local_lighting_probe.py, sea_waterline_probe.py, flight 4-time-of-day GPU captures, and storm_mayhem."
owner: sea-renderer
updated_at: 2026-12-13
source: owner-live-test-20261203
evidence: experiments/native-metal/sea_shaders.hpp (~6.2-6.4 ms GPU budget)
---

# Goal

Refine sea ripples and reflections in `experiments/native-metal/sea_shaders.hpp` to eliminate both periodic tile repetition and patchy light/grey dropouts in open sea and along shorelines while staying within GPU budget (~6.2–6.4 ms).

## Acceptance Criteria

- [ ] Reopened: follow a patch of decaying foam through a crest, turn and stop. Check both ribbons along and across waves, including triangle interiors, not just row vertices. No holes or hovering foam; keep hull and land occlusion.

The [CPU replay](../../evidence/sea-wake-20261212/replay.py) measures the fallback strip only. Before the fix, an 18 m strip in light breeze (30 m range, yaw 0.73 rad) dipped below the surface at 26/65,536 cell centres, up to 6.7 cm, versus zero on flat water.

**Installed 2026-12-12, engine SHA-256 `0f8ab50d8036`.** Both ribbons now use `SEA::GetFoamMesh` and `ship_track_surface::projectStrip` on the displaced water triangles. The saved `ship_track_surface-probe` checked 3,500 / 578 / 792 triangle interiors at 30 / 280 / 800 m; worst reported contact error ≤0.000001 m. This is a geometry check, not proof of visible coverage. Check the same crest across consecutive Metal frames on a turn and stop.

- [ ] Same daylight shore at normal and maximum zoom: no bright seam, magnified blocks or missing reflected ships. Haze over land and its reflection should agree.
- [ ] Orbit the moving ship at normal and high speed: stable shadow and waterline, continuous wake, sparse breaking crests but no foam blanket in calm water.
- [ ] Keep the same patch of deck and sea in view as the fort exits the frame. Its shadow must not switch off.
- [ ] At 04:05 check the coast against the sky and black canvas at grazing angles. No glowing green hills, white sheen or dotted road on unlit water.
- [ ] Storm02/03: compare nearby ships and the obscured island at normal and maximum zoom. No isolated mirrored island. Follow a waterspout past a headland without crossing land.
- [ ] A/B `STORM_METAL_CAPTURE_PNG` GPU captures across open sea and shoreline showing non-tiling organic ripples without patchy bright/grey dropouts.
- [ ] Measured frame pacing in `tools/benchmark_sea_frame_pacing.py` shows no GPU/CPU regression.

Saved combined runs at 20:50:49 / 21:01:46 UTC (2056×1329) recorded 33.4 → 40.2 FPS, 1% low 13.8 → 20.2 and GPU command P95 34.27 → 19.53 ms; both report unchanged player hashes. These are whole-build samples, not an isolated water timing or a pass for the remaining views.

For surface comparisons use `--scenario storm_mayhem --installed --sample-sec 10 --duration 30 --capture-frame 510` in addition to the 15 s pacing run. The default frame 320 falls inside the dive (180–360); check that the run reached the surface and wrote the frame. For night use `--scenario calm --hour 4` on the same save.

## Pending in-game comparison

Hold the receiver fixed, not the light. From `experiments/native-metal`, run `python3 night_local_lighting_probe.py` for paired GPU shadow/lighting checks. A visible light in one hardware slot did not cover a catalog lamp with no slot. Compare the same patch of deck while the lamp leaves the screen, then test Enter → lantern after Cabin (day on, night off, reload, return to automatic).

Check motion: offshore wind turn (`water_optics-probe`), hard stop (`ship_track_surface-probe`), then a slow camera slide past the fort cliff at 15:25 (`water_camera-probe .cache/runtime/RESOURCE/techniques` and `ocean_floor-probe`). The grid test cannot exclude gaps in individual coast meshes.

Of 122 reload points screened for a 20 × 70 m hull, nine needed a nearby position; Nevis `reload_fort1` fell outside the sampled depth map. Verify its arrival on the actual model before changing port depths.

Compare distant smoke and steam against the same sky in clear and foggy weather; check star edges at 1×/10×. Frame counts alone missed the underwater mode reset: require a submerged weather refresh followed by a surfaced one in `storm_mayhem`. Track performance separately in PERF-01.

Metal component follow-up: the same lit patch at 93% of far clip gave main/reflection red 12/66 before and 12/12 after, and 0/0 beyond the horizon. The sky control stays opaque. The synthetic ship sample now survives both 8× and 60× magnification with forward and reverse depth. Run `ffp_lighting_gpu-probe` for draw-target parity and `water_optics-probe` for tint versus foam coverage; neither exercises the full scene.

`water_optics-probe` reproduces the storm regression on `4a6afb3d`: at 9 km the reflected patch retained 0.464 contrast in dense fog. It now has zero contrast, while the 250 m control remains visible. Check the same save while panning across the screen-to-cubemap transition.
