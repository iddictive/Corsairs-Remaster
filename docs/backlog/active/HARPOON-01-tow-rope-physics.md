---
id: HARPOON-01
title: Fix harpoon infinite rope stretch and enable genuine mid-flight towing
status: implemented
owner: ship-ordnance
updated_at: 2026-12-14
source: owner-live-test-20261203
evidence: experiments/native-metal/engine/src/libs/ship/src/phonk_ordnance.cpp
---

# Goal

Replace the elastic infinitely-stretching harpoon cable with realistic rope length constraint, tension impulse, and ship-towing mechanics so struck ships can be pulled and accelerated cleanly (`phonk_ordnance.cpp`, `phonk_harpoon_contact.hpp`).

## Acceptance Criteria

- [ ] Cable maintains bounded physical length with smooth tension/damping rather than infinite stretching.
- [ ] Flying/towing imparts believable momentum and angular pull to lighter targets without physics instability or explosion on slack/taut transitions.
