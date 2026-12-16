---
id: LASER-01
title: Complete laser damage and gameplay mechanics before re-enabling weapon slot
status: implemented
owner: ship-ordnance
updated_at: 2026-12-14
source: owner-live-test-20261203
evidence: experiments/native-metal/engine/src/libs/ship/src/ship_phonk_laser.cpp
---

# Goal

Temporarily sidelined (slot `KEY_7` currently serves rockets): build satisfying beam damage, hull/mast cutting (`WRECK-01` integration), and engaging gameplay tuning in `ship_phonk_laser.cpp` before restoring it to a player weapon slot.

## Acceptance Criteria

- [ ] Continuous beam heat/damage and hull/mast severing feel responsive and balanced.
- [ ] Negative check: beam disables cleanly on out-of-range, submerged, or friendly-blocked states without stale emitters.
