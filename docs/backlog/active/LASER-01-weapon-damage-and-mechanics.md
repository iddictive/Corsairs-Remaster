---
id: LASER-01
title: Complete laser damage and gameplay mechanics before re-enabling weapon slot
status: implemented
owner: ship-ordnance
updated_at: 2026-12-16
source: owner-live-test-20261203
evidence: experiments/native-metal/engine/src/libs/ship/src/ship_phonk_laser.cpp
---

# Goal

Restore the Phonk Combat Laser (`Sea.Phonk.Weapon == 6`) to free player weapon slot `KEY_8` (`Phonk_Laser`) with responsive thermal damage, unlimited continuous cutting, battle HUD feedback, and `WRECK-01` / `ship_hull_cleave_policy.hpp` structural cleavage integration.

## Implemented Mechanics

1. **Controls, Persistence & Battle HUD (`phonk_ordnance.cpp`, `sea_phonk.c`, `controls.c`, `sea.c`, `BattleInterface.c`)**:
   - Bound `Phonk_Laser` to free `KEY_8` across `Sailing3Pers`, `Sailing1Pers`, and `BattleInterfaceControls` (`KEY_7` remains missiles, `KEY_9` remains missile/dart follow camera `DartImpactCamera`, `KEY_0` remains harpoon).
   - Allowed `state.weapon == 6` in `phonk_ordnance.cpp` and preserved `SeaPhonk.Weapon == 6` across sea loads/transitions in `sea.c`.
   - Wired Battle HUD charge icon `-6` (`chargePicture = 41` in `battle_navigator.cpp`), `"8: Боевой лазер"`, and live range/emission/target-cutting telemetry in `BattleInterface.c`.
2. **Continuous Thermal Cutting, Compaction & Cleavage (`ship_phonk_laser.hpp/.cpp`, `sea_phonk.c`)**:
   - Fixed the `!materialReady` `MaxCutRecords` (`512` samples) saturation stall via `compactLegacyBeamHistory`, evicting oldest finite beam-bore records once the async worker is idle while keeping all planar hull cleavage splits permanent and synchronized with `Ship.PhonkLaserCuts` and live `GEOM` bindings.
   - Tuned 64 cm charred kerf (`beamCutRadius = 0.32m`, `beamDepthPerSecond = 56 m/s`, `beamClothDose = 2.6`), class-scaled thermal hull DPS (`620 + 0.045 * maxHP` HP/s), gun-deck crew casualties, Zeno-paradox finish floor (`6% maxHP`), periodic discharge audio pulses (`phonk_laser_fire`), and `AccumulateHullZoneStress` charred cleavage on crippled (`<= 25% HP`) and above-waterline `DEAD` wrecks (`WRECK-01`).

## Acceptance Criteria

- [x] Continuous beam heat/damage and hull/mast severing feel responsive and balanced across ship classes without stalling after 512 beam samples.
- [x] Negative check: beam disables cleanly on out-of-range, submerged, manual-missile, or friendly-blocked states without stale emitters, and never cleaves healthy live ships above `25% HP`.
