---
id: MSL-DENT-01
title: Rework missile hull dents and scrapes after water ricochet
status: implemented
owner: ordnance-and-apogee-geometry
updated_at: 2026-12-14
source: user-playtest-2026-12-13
evidence: Player playtest feedback after `b0e63b47`: current procedural missile dents and silver scrapes on water ricochet (`waterDentHits`) look bad ("выглядит как хуета какая-то").
---

## Outcome

Replace the current low-poly vertex-pinch dent and flat bare-metal scrape rendering for water-ricocheted missiles (`waterDentHits` in `experiments/native-metal/engine/src/libs/ship/src/phonk_ordnance.cpp` and procedural hull generation in `third_party/apogee/include/apogee/geometry.hpp`) with believable, clean mechanical deformation and surface wear.

## Acceptance Criteria

- Inspect live close-up chase frames of ricocheted missiles (Kinetic/Zircon/Kalibr/Oreshnik Stage 2) and confirm hull dents/scratches read as cohesive metallic crease/scuff detail rather than jagged vertex spikes or noisy flat gray patches.
- Negative check: water-ricochet damage must remain distinct from combat fire/charring (`damageHits`) and must not introduce detached glowing embers or Z-fighting/faceted silhouette tears.
- Keep `third_party/apogee` as the single source of truth for procedural missile geometry and pass `third_party/apogee/tests/test_missiles.cpp` + `experiments/native-metal/phonk_ordnance_state_probe.cpp`.

## Next Action

Capture a close-up chase frame of a water-ricocheted missile to diagnose the exact visual defect (vertex pinch vs normal discontinuity vs bare-metal albedo contrast), then redesign the dent/scrape representation in `third_party/apogee` and `phonk_ordnance.cpp`.
