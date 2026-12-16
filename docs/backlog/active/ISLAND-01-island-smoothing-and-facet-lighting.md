---
id: ISLAND-01
title: Fix jagged island geometry faceting and harsh adjacent triangle light/shadow steps
status: implemented
owner: island-rendering
updated_at: 2026-12-14
source: player-voice-feedback-20261204
evidence: Adjacent island triangles show flat polygonal seams and extreme dark vs bright lighting jumps
---

# Goal

Find and fix the root cause of faceted low-poly island appearance and harsh adjacent dark/bright triangle transitions on cliffs and hillsides.

## Acceptance Criteria

- [ ] Audit vertex normals, seam smoothing, baked lightmaps, and `STORM_METAL_ISLAND_GEOMETRY` across `island_geometry.hpp` and `geom_static.cpp`.
- [ ] Smooth terrain shading across contiguous hillsides without washing out crisp rock crevices or breaking ship/shadow projections.
- [ ] Visual before/after `STORM_METAL_CAPTURE_PNG` proof next to island coastlines at multiple sun angles.
