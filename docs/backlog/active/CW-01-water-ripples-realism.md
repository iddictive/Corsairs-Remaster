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
- [ ] A/B `STORM_METAL_CAPTURE_PNG` GPU captures across open sea and shoreline showing non-tiling organic ripples without patchy bright/grey dropouts.
- [ ] Measured frame pacing in `tools/benchmark_sea_frame_pacing.py` shows no GPU/CPU regression.

## Pending in-game comparison

Metal component follow-up: the same lit patch at 93% of far clip gave main/reflection red 12/66 before and 12/12 after, and 0/0 beyond the horizon. The sky control stays opaque. The synthetic ship sample now survives both 8× and 60× magnification with forward and reverse depth. Run `ffp_lighting_gpu-probe` for draw-target parity and `water_optics-probe` for tint versus foam coverage; neither exercises the full scene.

`61d8cf19` and `e2d6a887` passed component checks (96 shadow views, synthetic zoom, 30–120 Hz hull motion through 516.4 knots). These do not establish frame pacing or visual acceptance. Compare with `7ea09f6c` on the same save when gameplay captures and sampled storm timings are available. Include a pan past the viewport edge where the source switches back to the cubemap.
