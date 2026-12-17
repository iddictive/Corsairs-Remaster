# Corsairs Active Backlog

Canonical local backlog index (`~2 KB` active queue).
Do **not** dump completed logs or long historical readbacks here.
- **Active items:** [active/](active/) (`1 file = 1 task`, update frontmatter `status` in place; move to `archive/` once upon final closure).
- **Frozen Nov–03 Dec historical ledger:** [2026-11-tasks-ledger.md](archive/2026-11-tasks-ledger.md) (1,339 lines — read only when auditing pre-Dec04 baseline history).
- **VFX / Audio domain handoff:** [destruction-atmosphere-handoff.md](../destruction-atmosphere-handoff.md#handoff-20261129).

## Open Queue

| ID | Area | Status | Summary / Next Action | File |
| --- | --- | --- | --- | --- |
| `WRECK-01` | Ship / Ordnance | `implemented` | Above-waterline `DEAD` hulls take projectile/blast/laser cuts & demasting; submerged wrecks skipped and surface fire suppressed once awash | [WRECK-01](active/WRECK-01-wreck-destruction-and-split.md) |
| `VFX-SPRAY-01` | Metal VFX | `implemented` | Sculpted 3D vertical water splash columns & crowns wired across missile, booster, SLBM breach, and plunge impacts | [VFX-SPRAY-01](active/VFX-SPRAY-01-water-plume-splashes.md) |
| `SUB-01` | Ordnance / Submarine | `implemented` | Muffled cold-launch cavitation + surface breach plume/ignition + incidence/warhead water-fuze plunge & underwater detonation | [SUB-01](active/SUB-01-underwater-missiles-and-water-fuze.md) |
| `VISUAL-COMPARE-01` | Graphics QA | `blocked` | Blocked on verified original Windows renderer binary/capture (`Sentinel_beba2a5651b481918466219e8da4585e`) | [VISUAL-COMPARE-01](active/VISUAL-COMPARE-01-original-remaster.md) |
| `ISLAND-01` | Island Geom / Light | `implemented` | PN cliff smoothing (`0.42` cos threshold, `0.38` curvature) + softened static vertex-AO floor (`0.38..1.0`); `island-pn-probe` PASS | [ISLAND-01](active/ISLAND-01-island-smoothing-and-facet-lighting.md) |
| `DEVX-01` | DevX / Tooling | `done` | Clean SHA-256 fingerprinted `run.sh` (`launch`/`stage`/`build`/`install`/`run`/`dev`/`hmr`, `--seamless`, `-v`, `--force`) with zero backup spam | [DEVX-01](active/DEVX-01-clean-fast-run-sh.md) |
| `EX-01` | Ordnance Submodule | `done` | `third_party/shockwave` standalone explosion/shock/smoke library + `MissileTrailVfx` spatial coalescence (`test_explosions` PASS) | [EX-01](active/EX-01-explosions-smoke-submodule.md) |
| `HARPOON-01` | Ordnance Physics | `implemented` | Tight inextensible rope stretch cap (`<= 6%`), taut velocity damping, and horizontal lever-arm towing yaw torque | [HARPOON-01](active/HARPOON-01-tow-rope-physics.md) |
| `LASER-01` | Weapon / Ship | `implemented` | Restored on `KEY_8` (`Weapon == 6`, keeping camera on `KEY_9`) with HUD `-6` icon/status, `MaxCutRecords` beam-history compaction, class-scaled thermal DPS, and `WRECK-01` charred hull cleavage | [LASER-01](active/LASER-01-weapon-damage-and-mechanics.md) |
| `PERF-01` (`CQ-01`) | Perf / Profiling | `implemented` | Batched single-event `SeaPhonk_NuclearBatch` eliminating per-ship `ATTRIBUTES::Copy` spikes + AABB/strip fast paths | [PERF-01](active/PERF-01-combat-fps-and-profiling.md) |
| `CV-01..04` | VFX Continuity | `implemented` | Cold-smoke flash decay, bounded 3D plasma cylinder (`r < 0.80`), and monotonic exhaust `motorAge` + hit/burnout sputter | [CV-01..04](active/CV-01-04-combat-vfx-continuity.md) |
| `CA-01..02` | Audio / Mix | `implemented` | Extended `Oreshnik` hypersonic boom weight/reach (`4200 m`) + `nuclearPressureFront` listener arrival boom sync | [CA-01..02](active/CA-01-02-combat-audio-mix.md) |
| `CAM-01` | Camera | `implemented` | Continuous water-entry, water-ricochet, and plunge chase tracking + smooth `impactBlend` framing transition | [CAM-01](active/CAM-01-water-contact-view.md) |
| `HP-01` | Hull HP / HUD | `implemented` | Guarded `BIShipIcon::GetProgressShipHP` null/div0 & verified numeric HP debit (`GOOD_BOMBS=19.5`) -> HUD bar fraction | [HP-01](active/HP-01-hull-damage-feedback.md) |
| `HZN-01` | Metal water / atmosphere | `implemented` | Unified high-altitude dynamic/authored sea-sky horizon fog & reflection blend (`authored_horizon_edge_probe` PASS) | [HZN-01](active/HZN-01-sea-sky-horizon-seam.md) |
| `MSL-DENT-01` | Ordnance / Apogee | `implemented` | Longitudinal hydrodynamic belly troughs & brushed-alloy wear in `apogee::applyWaterRicochetWear` (`test_missiles` PASS) | [MSL-DENT-01](active/MSL-DENT-01-missile-hull-dents-and-scratches.md) |
| `CREW-VFX-01` | Sailors / VFX | `implemented` | Sailor 3D tumble, sea-entry splashes, `"flying"` swim action, storm wave-wash overboard, and Oreshnik Stage-1 `75s` fall + dual splash | [CREW-VFX-01](active/CREW-VFX-01-sailor-falls-and-water-splashes.md) |
| `ORD-HUD-01` | Ordnance / Battle UI | `implemented` | Parabolic manual gravity droop, 2nd-order WASD turn inertia & G-limits, menu/`N`-map flight persistence + `missile_marker.tga`, and live missile speed/G/radar HUD | [ORD-HUD-01](active/ORD-HUD-01-ballistic-inertia-and-missile-hud.md) |
| `WDM-WEATHER-01` | Weather / WorldMap | `implemented` | Synchronized multi-zone `WorldMap` <-> `3D Sea` weather: `48x48` tinted sea mesh, whitecaps, rain curtains, orographic uplift/bay mist, and seasonal Cape Verde hurricane corridors | [WDM-WEATHER-01](active/WDM-WEATHER-01-multizone-map-sea-weather.md) |

## Maintenance Rules
- Completed same-chat bugfixes need no backlog file here; record durable cross-chat items only.
- On closure: record `completion`, `change`, `artifact`, `verified` in item frontmatter, remove the row from this table, and move the file once to `docs/backlog/archive/`.
