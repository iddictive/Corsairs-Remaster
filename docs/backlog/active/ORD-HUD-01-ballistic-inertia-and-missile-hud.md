---
id: ORD-HUD-01
title: Ballistic missile gravity droop, 2nd-order WASD inertia, persistent menu/map flight, and reactive missile HUD
status: implemented
owner: ordnance-and-battle-ui
updated_at: 2026-12-16
---

## Implemented Mechanics & Telemetry
1. **Parabolic Manual Gravity Droop (`phonk_ordnance.hpp/.cpp`)**:
   - Player-controlled `manualFlight` (`playerManualFlight`), LMB aim lead (`droopAngle`), and free-aim sky/horizon trajectories (`sampleVirtualSkyTarget`) apply continuous physical downward gravity sag (`manualGravityDroop`: `Oreshnik 3.2 m/s²`, `Shtorm 3.4 m/s²`, `Kalibr 2.6 m/s²`, `Zircon 2.2 m/s²`, `Kinzhal 3.0 m/s²`), while guided ship/surface/AA intercepts remain exact.
   - Verified substep-invariant in `phonk_ordnance_state_probe.cpp`.
2. **2nd-Order Rotational WASD Inertia (`steerManualMissileInertial`)**:
   - Angular velocities `(manualYawVel, manualPitchVel)` accelerate smoothly on input, clamp turn rate by physical airframe G-limits (`manualTurnMaxG`: `Kalibr 24G`, `Oreshnik 28G`, `Shtorm 38G`, `Zircon 45G`, `Pantsir 75G`, `Kinzhal 80G`, `Patriot 95G`), decay exponentially on key release so turns carry physical momentum, add subtle AoA nose lead in `missileVisualAxis`, and publish smoothed `currentGLoad`.
3. **Persistent Flight Across Menus & `N` Paper Map (`sea_cameras.cpp`, `MapBest.c`)**:
   - `SEA_CAMERAS` separates `pausedOrOverlay` (`Esc`/`F2`/`K` interfaces, missile settings, and `N` paper map) from flight termination so opening menus or the `N` map never calls `ClearMissileControl()` or snaps the camera back to the launching ship.
   - `MapBest.c` centers on the active missile and renders `interfaces\maps\missile_marker.tga` rotated along the projected `(dx, dz)` velocity vector on the 1:1 synchronized `map-seamless.tga.tx` chart.
4. **Reactive Missile Battle HUD (`battle_navigator.h/.cpp`)**:
   - When `Sea.Phonk.MissileView.active` is live, compass & minimap track missile `(x, z, ay)`, dynamically switch local island minimap textures across all `19` `SeamlessSea` bodies via `SelectIslandForPosition`, plot the player's launching ship as an allied radar contact, keep wind speed (`m_xWindSpeed`) intact on the left, and display live speed (`"%.0f м/с"`) + overload (`"Перегрузка: %.1fG"`).
