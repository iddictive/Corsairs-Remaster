---
id: VFX-SPRAY-01
title: Realistic GPU water splash plumes on missile and cluster impacts
status: implemented
owner: metal-vfx
updated_at: 2026-12-14
source: player-voice-feedback-20261204
evidence: Distinct from radial water ripples (`sea_nuclear_wave.hpp`) and smoke volumes
---

# Goal

Build a lightweight, realistic GPU splash / water-plume mechanic for rockets and cluster submunitions hitting open water.

## Acceptance Criteria

- [ ] Vertical sculpted water plumes/droplets on water impacts (never flat 2D expanding circle decals on the surface).
- [ ] Visually distinct from shockwave rings (`sea_nuclear_wave.hpp`) and smoke clouds (`cluster_impact_render.hpp`).
- [ ] Negative check: land/ship hits do not spawn ocean water plumes; GPU frame cost under dense cluster salvo stays within combat frame budget.
