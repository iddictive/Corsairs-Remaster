---
id: CW-01
title: Refine sea ripples and reflections without tiling or patchy glares
status: backlog
owner: sea-renderer
updated_at: 2026-12-03
source: owner-live-test-20261203
evidence: experiments/native-metal/sea_shaders.hpp (~6.2-6.4 ms GPU budget)
---

# Goal

Refine sea ripples and reflections in `experiments/native-metal/sea_shaders.hpp` to eliminate both periodic tile repetition and patchy light/grey dropouts in open sea and along shorelines while staying within GPU budget (~6.2–6.4 ms).

## Acceptance Criteria

- [ ] A/B `STORM_METAL_CAPTURE_PNG` GPU captures across open sea and shoreline showing non-tiling organic ripples without patchy bright/grey dropouts.
- [ ] Measured frame pacing in `tools/benchmark_sea_frame_pacing.py` shows no GPU/CPU regression.
