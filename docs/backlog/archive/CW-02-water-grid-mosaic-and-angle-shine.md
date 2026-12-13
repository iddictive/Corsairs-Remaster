---
id: CW-02
title: Fix SeaMorphGrid mosaic artifacts in flight and angled plasticine wave sheen
status: verify
owner: sea-renderer
updated_at: 2026-12-12
source: player-voice-feedback-20261204
evidence: Observed dynamically while flying over ocean mesh and viewing waves at grazing angles
---

# Goal

Diagnose and fix visible ocean LOD / geomorph instability and repetitive surface patterning:
1. **Concentric moving LOD bands in fast motion:** flying a rocket or sailing fast reveals multiple parallel/curved stepping detail bands ahead of the camera (`band -> normal gap -> band`) where detail zones visibly shift across the sea (`SeaMorphGrid` / CDLOD block step & shader mip/LOD transitions in `sea_geomorph.h`, `sea.cpp`, `sea_shaders.hpp`).
2. **High-altitude pixel grid / mosaic breakup:** ascending high makes the water surface fragment and shimmer into a crumbling pixelated mosaic grid.
3. **Grazing plasticine wave sheen:** residual diagonal repeating deformation and glossy plasticine highlights at shallow viewing angles (`sea_shaders.hpp`).

## Acceptance Criteria

- [ ] Compare the same patch of calm water and light breeze through multiple phases. Check slopes separately from fine ripples and final reflections: no regular rows or loss of small highlights.

[CPU replay](../../evidence/sea-wake-20261212/replay.py) previously found calm slope correlations of 0.021 / 0.840 / 0.027 at 56 / 64 / 72 m along the second layer axis. Light breeze shifts the peak to 85.3 m. These are not screen-space periods.

**Installed with [CW-01](CW-01-water-ripples-realism.md).** `sea.cpp` and both crest lookups in `sea_shaders.hpp` now use the same `sea_lattice.hpp`. The saved five-phase comparison at 64 m dropped from 0.827–0.841 to |r| ≤0.008; at 85.3 m from 0.754–0.782 to |r| ≤0.020. CPU/Metal positions differed by at most 0.000977 texel. Near-field sampling cost rose about 4 ns/sample; fully faded layers skip sampling. `water_optics-probe` reported zero CPU/GPU failures. This verifies the slope fix only; highlights, moving bands and altitude remain open.

- [ ] Smooth CDLOD geomorph & fragment mip/normal fade while flying fast along water (zero visible moving detail bands or band-gap stripes ahead of camera).
- [ ] Clean stable filtered sea shading at high camera altitudes (zero pixelated grid breakup / crumbling mosaic).
- [ ] Natural multi-scale ocean normals/foam at steep grazing view angles with no creeping periodic pattern.
- [ ] Before/after `STORM_METAL_CAPTURE_PNG` verification across low/fast flight, high altitude, and grazing angles (`tools/benchmark_sea_frame_pacing.py`).
