---
id: WDM-WEATHER-01
title: Synchronized multi-zone WorldMap <-> 3D Sea weather, mini-waves, rain curtains, and coastal/island fogs
status: implemented
owner: weather-and-worldmap
updated_at: 2026-12-16
---

## Architecture & Implemented Baseline
1. **Single Meteorology Owner (`storm_weather::Engine` via `WEATHER_BASE`)**:
   - `12` deterministic cohort weather cells (`cohortHours = 16.0`) evolve continuously over calendar hours across the shared `[-1150..+1150]` `SeamlessSea` / `WorldMap` coordinate frame.
   - Each cell carries independent `coverage`, `rain`, `storm`, `mist`, `windAngle`, and `windBoost` (separating brisk dry trade-wind ridges, tropical rain squalls, full thunderstorms, and advection mist banks).
2. **Multi-Zone Ocean Surface & Mini-Waves (`WdmSea` + `worldmap.fx`)**:
   - `48x48` sea grid (`2401` vertices) samples `GetWeatherAt(x, z)` and `GetWindAt(x, z)` to shade clear trade-wind turquoise water vs. overcast slate squalls and steel-indigo storm cores (`WdmSeaDraw1`, `WdmSeaDraw2`), while vertex alpha modulates animated ripple energy (`WdmSeaDraw3`).
   - `PresetAnimated` drifts the 32-frame ripple UVs along the local prevailing wind vector, and `64` open-water `Wave001.tga` mini-wave whitecaps spawn in breezy/stormy corridors (`wSpeed >= 6.2` or `storm >= 0.08`), align crests perpendicular to wind, and dissipate on shoreline contact (`ObstacleTest`).
   - Sun glints (`WdmSeaDrawFlare`) scale down automatically under cloud decks and precipitation.
3. **Atmospheric Layers (`WdmWeatherRegions`)**:
   - Low-lying horizontal/tilted mist banks (`y = 2.4..6.0`, `csmoke.tga`) wrap around all `ActiveAtlas()->Regions()` island/Mainland harbor anchors (modulated by dawn/night coastal cooling, wind calm, and passing `mist`/`rain` fronts) plus open-sea advection fog sheets inside active `front.mist` zones.
   - Wind-slanted vertical rain curtains (`y = 1.0..22.0`, `rain.tga` via `WdmRain`) fall beneath precipitating cells (`front.rain > 0.12`), topped by convective `WdmClouds` decks (`y = 23.0..25.2`) and distributed `WdmLightning` strikes (`front.storm >= 0.45`).
4. **Orography & Seasonal Cape Verde Hurricane Corridors (`storm_weather::evaluateOrography`, `Engine::front/sample`)**:
   - **Orographic Windward/Leeward Weighting**: Enhances windward cloud uplift and convective showers along 11 high-relief Caribbean cordilleras (`Cuba`, `Hispaniola`, `Jamaica`, `Puerto Rico`, `Guadeloupe`, `Dominica`, `Martinique`, `Mainland` Venezuela / Santa Marta–Darién / Central America) while applying leeward rain-shadow wind calming and coastal mist retention across 6 sheltered basins (`Beliz`, `Maracaibo`, `Guadeloupe` Basse-Terre, `Hispaniola` Gonâve/Port-au-Prince, `Cuba` Santiago, `PortoBello`/Darién) synchronously across `3D Sea` and `WorldMap`.
   - **Seasonal Cape Verde Hurricane Corridors & Cyclonic Swirl**: During `June–November` (peaking `August–October`), Atlantic easterly tropical waves and hurricane cells enter via the Lesser Antilles and track ESE -> WNW (`~285°–300°`) across the Greater Antilles toward Belize and the Yucatan Channel with counter-clockwise Northern-Hemisphere tangential wind inflow, eyewall wind boosts, and inner-eye calm pockets.
