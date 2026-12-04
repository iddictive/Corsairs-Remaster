---
id: CW-02
title: Fix SeaMorphGrid mosaic artifacts in flight and angled plasticine wave sheen
status: backlog
owner: sea-renderer
updated_at: 2026-12-04
source: player-voice-feedback-20261204
evidence: Observed dynamically while flying over ocean mesh and viewing waves at grazing angles
---

# Goal

Diagnose and fix visible ocean LOD / geomorph instability and repetitive surface patterning:
1. **Concentric moving LOD bands in fast motion:** flying a rocket or sailing fast reveals multiple parallel/curved stepping detail bands ahead of the camera (`band -> normal gap -> band`) where detail zones visibly shift across the sea (`SeaMorphGrid` / CDLOD block step & shader mip/LOD transitions in `sea_geomorph.h`, `sea.cpp`, `sea_shaders.hpp`).
2. **High-altitude pixel grid / mosaic breakup:** ascending high makes the water surface fragment and shimmer into a crumbling pixelated mosaic grid.
3. **Grazing plasticine wave sheen:** residual diagonal repeating deformation and glossy plasticine highlights at shallow viewing angles (`sea_shaders.hpp`).

## Acceptance Criteria

- [ ] Smooth CDLOD geomorph & fragment mip/normal fade while flying fast along water (zero visible moving detail bands or band-gap stripes ahead of camera).
- [ ] Clean stable filtered sea shading at high camera altitudes (zero pixelated grid breakup / crumbling mosaic).
- [ ] Natural multi-scale ocean normals/foam at steep grazing view angles with no creeping periodic pattern.
- [ ] Before/after `STORM_METAL_CAPTURE_PNG` verification across low/fast flight, high altitude, and grazing angles (`tools/benchmark_sea_frame_pacing.py`).
