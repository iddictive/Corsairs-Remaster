---
id: CW-01
title: Refine sea ripples and reflections without tiling or patchy glares
status: verify
owner: sea-renderer
updated_at: 2026-12-12
source: owner-live-test-20261203
evidence: experiments/native-metal/sea_shaders.hpp (~6.2-6.4 ms GPU budget)
---

# Goal

Refine sea ripples and reflections in `experiments/native-metal/sea_shaders.hpp` to eliminate both periodic tile repetition and patchy light/grey dropouts in open sea and along shorelines while staying within GPU budget (~6.2–6.4 ms).

## Acceptance Criteria

- [ ] Same daylight shore at normal and maximum zoom: no bright seam, magnified blocks or missing reflected ships. Haze over land and its reflection should agree.
- [ ] Orbit the moving ship at normal and high speed: stable shadow and waterline, continuous wake, sparse breaking crests but no foam blanket in calm water.
- [ ] Keep the same patch of deck and sea in view as the fort exits the frame. Its shadow must not switch off.
- [ ] At 04:05 check the coast against the sky and black canvas at grazing angles. No glowing green hills, white sheen or dotted road on unlit water.
- [ ] Storm02/03: compare nearby ships and the obscured island at normal and maximum zoom. No isolated mirrored island. Follow a waterspout past a headland without crossing land.
- [ ] A/B `STORM_METAL_CAPTURE_PNG` GPU captures across open sea and shoreline showing non-tiling organic ripples without patchy bright/grey dropouts.
- [ ] Measured frame pacing in `tools/benchmark_sea_frame_pacing.py` shows no GPU/CPU regression.

For surface comparisons use `--scenario storm_mayhem --installed --sample-sec 10 --duration 30 --capture-frame 510` in addition to the 15 s pacing run. The default frame 320 falls inside the dive (180–360); check that the run reached the surface and wrote the frame. For night use `--scenario calm --hour 4` on the same save.

## Pending in-game comparison

Metal component follow-up: the same lit patch at 93% of far clip gave main/reflection red 12/66 before and 12/12 after, and 0/0 beyond the horizon. The sky control stays opaque. The synthetic ship sample now survives both 8× and 60× magnification with forward and reverse depth. Run `ffp_lighting_gpu-probe` for draw-target parity and `water_optics-probe` for tint versus foam coverage; neither exercises the full scene.

`water_optics-probe` reproduces the storm regression on `4a6afb3d`: at 9 km the reflected patch retained 0.464 contrast in dense fog. It now has zero contrast, while the 250 m control remains visible. Check the same save while panning across the screen-to-cubemap transition.
