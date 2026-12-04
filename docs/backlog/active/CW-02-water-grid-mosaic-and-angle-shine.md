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

Diagnose and fix visible square grid popping/morphing (`SeaMorphGrid` / CDLOD block step in `sea_geomorph.h`, `sea.cpp`) while flying over water, plus the diagonal scrolling wave deformation pattern and residual plasticine sheen at grazing angles (`sea_shaders.hpp`).

## Acceptance Criteria

- [ ] Smooth CDLOD geomorph transitions while moving rapidly in flight camera (no visible updating tile squares ahead of camera).
- [ ] Natural multi-scale ocean normals/foam at steep grazing view angles with no creeping periodic pattern.
- [ ] Before/after `STORM_METAL_CAPTURE_PNG` verification on calm + rough sea frames (`tools/benchmark_sea_frame_pacing.py`).
