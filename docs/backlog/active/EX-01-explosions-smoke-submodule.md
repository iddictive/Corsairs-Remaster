---
id: EX-01
title: Extract explosions, shockwaves, fire, and smoke math into a dedicated submodule
status: backlog
owner: ordnance-architecture
updated_at: 2026-12-03
source: owner-request-20261203
evidence: Analogous to third_party/ballistic-missiles (`iddictive/ballistic-missiles`)
---

# Goal

Extract pure visual/physical procedures for explosions, shockwaves, fire, and smoke into a dedicated standalone repository connected as a submodule, leaving only a thin Metal/Storm integration layer in `Corsairs`.

## Acceptance Criteria

- [ ] Standalone submodule owns pure procedural fields, spatial smoke coalescence (merging overlapping multi-hundred salvo volumes smoothly to saturation instead of N separate sprites), and unit/render tests.
- [ ] `Corsairs` contains no duplicated pure explosion math or parameters outside thin Metal adapters.
- [ ] Visual parity + FPS verified on heavy salvo scenarios.
