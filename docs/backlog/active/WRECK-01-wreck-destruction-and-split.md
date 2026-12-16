---
id: WRECK-01
title: Allow damaging, demasting, and re-splitting sinking ship wrecks
status: implemented
owner: ship-ordnance
updated_at: 2026-12-14
source: player-voice-feedback-20261204
evidence: Nuclear burn/sinking landed in 2d55da0c; interaction with already-sinking hulls remains open
---

# Goal

Allow cannonballs, missiles, and laser strikes to hit and visibly damage already-destroyed / sinking ship hulls (knocking down masts, secondary breakups, or splitting hulls via laser/nuclear hits) until the hull sinks below the waterline.

## Acceptance Criteria

- [ ] Projectiles/missiles/lasers register hits on sinking `DEAD` hulls while above waterline (`SHIP::ApplyHullProjectileImpact`, `ship_phonk_nuclear.cpp`, `phonk_ordnance.cpp`).
- [ ] Masts can be broken and hulls can split into `SHIP_CUT_FRAGMENTS` while sinking; cut halves remain optional floaters while intact nuked/dead hulls continue sinking and extinguish surface fire upon submerging.
- [ ] Negative check: already-submerged wrecks below waterline do not emit endless fire/explosions or block projectile paths below sea level.
