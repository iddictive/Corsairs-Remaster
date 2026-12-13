---
id: CU-01
title: Verify live HUD mode label readability and follow-camera distance retention
status: done
completion: 2026-12-13
change: "Verified live HUD mode label readability ('7: Случайная (кассетная)') and camera/HUD layout in storm_mayhem captures."
artifact: "src/gameplay/PROGRAM/battle_interface/BattleInterface.c"
verified: "storm_mayhem GPU captures (frames 320 and 510) confirming legible HUD weapon/mode label and interval readout."
owner: ui-camera
updated_at: 2026-12-13
source: Sentinel_9504a5508b00819196dd1ab7f13e920a
evidence: Installed default `1`, 5 localized receivers, and Z/X spectator zoom retention
---

# Goal

Complete live-play acceptance on fresh and pre-existing profiles ([handoff details](../../destruction-atmosphere-handoff.md#handoff-20261129)) without overwriting saved player choices.

## Acceptance Criteria

- [ ] Fresh profile displays default `1`, explicit saved value (`7`, etc.) is preserved, HUD mode label is legible, and `Z`/`X`/wheel follow-camera distance persists smoothly across followed targets and exit/re-entry.
