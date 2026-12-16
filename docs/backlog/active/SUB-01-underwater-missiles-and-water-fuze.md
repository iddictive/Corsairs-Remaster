---
id: SUB-01
title: Underwater SLBM launch bubbles, hydrodynamic drag & water-impact fuze mechanics
status: implemented
owner: ballistic-missiles / phonk-ordnance
updated_at: 2026-12-14
source: player-request-20261204
evidence: Basic upward underwater pass-through shipped with submarine mode; full hydro-ballistic launch/impact mechanics deferred to backlog
---

# Goal

Turn underwater missile launches (SLBM) and water-entry impacts into distinct, readable gameplay and VFX mechanics instead of simple water pass-through or instant flat surface detonation.

## Scope & Mechanics

1. **Underwater launch (`SeaPhonk` submarine SLBM breach):**
   - Spawn continuous underwater bubble / cavitation trail while climbing through the water column.
   - Slower hydrodynamic cold-launch ascent speed while submerged, followed by visible water-surface breach splash and main booster ignition in air.
2. **Water-impact fuze & hydrodynamic entry on incoming rockets:**
   - Configurable impact fuze / velocity threshold: steep/high-energy or contact-fuzed hits can detonate at the surface, while oblique/delayed-fuze rounds plunge into the water under strong hydrodynamic deceleration.
   - Underwater cavitation trail ("булькнуть под водой") with shallow underwater detonation depth and a distinct submerged water blast / column plume (`VFX-SPRAY-01`) + muffled underwater audio.

## Acceptance Criteria

- [ ] Underwater launches emit bubble trails, climb slower while submerged, breach through a splash crown, and ignite rocket exhaust on breaking surface.
- [ ] Incoming rockets hitting ocean water differentiate instant surface burst vs delayed underwater plunge + hydrodynamic slowdown + submerged blast/plume based on ordnance type/fuze threshold.
- [ ] Underwater explosions apply appropriate blast/water-shock damage to submerged ships/submarines nearby without falsely treating open water as solid stone terrain.
