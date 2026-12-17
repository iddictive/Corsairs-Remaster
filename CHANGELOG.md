# Changelog

## 2026-12-17 · Native Metal WorldMap Ocean, Squadron Continuity, Closed-Loop Economy & Naval AI

### Native Metal Procedural WorldMap Ocean & Rain Veils
- Replaced the legacy 8-FPS 32-frame animated texture flipbook (`WdmSeaDraw3`), 8-Hz vertex color stepping, and rectangular `Wave001.tga` billboards with a continuous 60–120+ FPS native Metal procedural ocean pipeline (`worldmap_ocean_vs`/`worldmap_ocean_fs` on a `96x96` grid): 4-octave wind-aligned trochoidal wave normals with organic FBM ripples, cached coastal turquoise shoal/lagoon bathymetry around all islands and Mainland coastlines (`EnsureShoalBathymetry`), diurnal solar/lunar specular glints, Fresnel sky reflections, and procedural wind/storm whitecaps.
- Upgraded `WdmRain` (`worldmap_rain_veil_fs`, `world_map_weather.hpp`) with top-down camera pitch foreshortening and soft elliptical precipitation falloff, eliminating bright diagonal white streaks under high-altitude map views.

### WorldMap <-> 3D Sea Encounters, Allied Squadron Formation & Phonk Persistence
- Fixed WorldMap encounter locking and 3D Sea pursuit spawning (`wdm_player_ship.cpp`, `worldmap_reload.c`, `sea.c`, `sea_traffic.c`): escaping ships against a strong player squadron remain targetable (`actionRadius * sqrt(5.1..6.0)`), `WdmTryResidentSea` preserves live encounter descriptors until `WdmStartFade`, port-adjacent unmounted fleets (`trafficVoyage == 0`) force-complete minimum crew assembly on interception, and pursued/intercepting ships always spawn or relocate into depth-verified navigable water (`AI_MESSAGE_TEST_SPAWN_POSITION`) at tactical engagement range (`820..1580 m`, `1280..1980 m` for paired NPC battles) across both resident and cold sea entries.
- Upgraded `AIGroup::Relocate` (`ai_group.cpp`) and `SeaTraffic_Residency` (`sea_traffic.c`) so all live player companions regroup into a collision-free, depth-tested escort echelon (`185..360 m` astern, `±140..220 m` abeam) with zeroed residual inertia and refreshed `AITASK_DEFEND` orders on every WorldMap -> Sea transition, plus automatic SeamlessSea straggler catch-up (`> 3200 m` out of combat).
- Added full Phonk & sea-camera state persistence (`SeaPhonk_SnapshotToCharacter`, `SeaPhonk_SuspendForMap`, `SeaPhonk_RestoreFromCharacter` in `sea_phonk.c`) preserving active Phonk mode, selected weapon (`6` laser / `7` missiles / `8` harpoon / `0` cannons), submarine mode, rangefinder, missile/warhead/cluster/air-defense settings, `SeaCameras.DartViewEnabled` (`KEY_9`), `SeaPhonk_Frame` handlers, and Phonk music across both `Sea_ResidentSuspend`/`Sea_ResidentResume` and cold `DeleteSeaEnvironment`/`SeaLogin` transitions.

### Living Caribbean Routes, Closed-Loop Financial Model & Naval/WorldMap AI
- Connected physical cargo shipments to immediate supply-demand store price elasticity (`Store_RepriceGoodForStock` in `storeutilite.c`) and a persistent colony financial ledger (`Colonies[].trafficEconomy` in `worldmap_encgen.c`): export/import customs duties and prize sales credit `Colonies[].money`, update `prosperity`, `tradeTurnover`, `piracyPressure`, and `escortDemand`, scale daily store recovery (`WdmRecoveryRefillFactor`), and weight merchant/raider/patrol route selection by real net margin and hazard.
- Upgraded WorldMap navigation and pursuit AI (`wdm_enemy_ship.cpp`, `wdm_merchant_ship.cpp`) with 2-tier multi-angle coastal whisker lookahead (`34` & `50` units), 28° dead-headwind tacking, lead-pursuit interception (`computeInterceptPoint`), and port-shelter merchant evasion (`computeEvasionPoint`).
- Upgraded 3D Sea convoy tactical AI (`WdmFleetSeaCheckSituation` in `sea.c`) so armed warship escorts (`Ship.Mode == "war"`) screen fleeing merchant hulls instead of mass-routing, and dynamically switch cannon ammunition (`GOOD_KNIPPELS`, `GOOD_GRAPES`, `GOOD_BOMBS`, `GOOD_BALLS`) by range, target sail integrity, and crew ratio.

## 2026-12-16 · Seamless Sea, Stylized Chart, Multi-Zone Weather, Ordnance & Updater

### Seamless Sea & 1:1 Caribbean Chart
- Unified 1:1 coordinate frame (`[-1150..+1150]`) across 3D `SeamlessSea` (`Mainland` + 18 island bodies), `WorldMap`, and the `N` paper map (`MapBest.c`, `world_map_resources.cpp`), with an engraved 17th-century parchment `map-seamless.tga.tx` (`2048x2048`) showing every harbor, cape, and heraldic shield without overlap.
- Eliminated detached harbor apron islands (including off Belize) and reinforced all 19 `SeamlessSeaChart` landmasses with watertight coastal walls and interior floors; scaled `2048x2048` depth-grid padding dynamically for the `Mainland` span and disabled legacy distance immersion under `SeaAtlas`.
- Transformed `.grs` jungle foliage through full 2D affine region poses across all 7 Mainland cities plus Cuba and Hispaniola, and added procedural inland forest coverage across Mainland hills.

### Synchronized Multi-Zone Weather (`WorldMap` <-> `3D Sea`)
- `WdmSea` (`48x48` mesh) and `WdmWeatherRegions` project all 12 `storm_weather::Engine` fronts onto the WorldMap with regional water tinting, wind-drifting ripple UVs, `Wave001.tga` open-water whitecaps, wind-slanted `WdmRain` curtains, convective `WdmClouds`, `WdmLightning`, open-sea fog, and coastal harbor mist.
- Added seasonal **Cape Verde hurricane & tropical-wave corridors** (`June–November`, peaking `August–October`) tracking ESE -> WNW from the Lesser Antilles across the Greater Antilles toward Belize and the Yucatan Channel with cyclonic counter-clockwise tangential wind inflow and hurricane eye/eyewall structure.
- Added **orographic windward uplift and leeward shelter** across high-relief Caribbean cordilleras (`Cuba`, `Hispaniola`, `Jamaica`, `Puerto Rico`, `Guadeloupe`, `Dominica`, `Martinique`, `Mainland`) and sheltered mist-retaining bays (`Beliz`, `Maracaibo`, `Guadeloupe` Basse-Terre, `Port-au-Prince`/Gonâve, `Santiago`, `PortoBello`).

### Ordnance, Combat Laser (`KEY_8`) & HUD
- Player-steered missiles feature parabolic gravity droop, 2nd-order `WASD` rotational inertia with physical `maxG` caps (`24G..95G`), retained control across overlays and the `N` map, live compass tracking with `"м/с"` speed and `"Перегрузка: X.XG"`, and a rotated missile marker on the `N` map.
- Restored and tuned the **Combat Laser** on free hotkey **`8`** (`Phonk_Laser`, `Sea.Phonk.Weapon = 6`, keeping missile/dart follow camera on **`9`** and harpoon on **`0`**) with HUD charge icon and live beam/contact telemetry, responsive class-scaled thermal hull/crew/sail cutting, unlimited beam-history compaction (`MaxCutRecords` stall fix), sustained discharge audio, and charred structural hull cleavage on crippled (`<= 25% HP`) and sinking `DEAD` wrecks.

### Menus, Packaging & Auto-Updater
- Added inline **Debug Menu** and **Return to Main Menu** (with confirmation dialog) directly inside the `Esc` pause menu main button column.
- Embedded `build-info.json` (`git_commit`, `git_base`, `git_tree`, 64 `ancestors`) across stage/install/sync/export so `game_updater.cpp` accurately recognizes up-to-date local builds, strips `com.apple.quarantine` on `update-corsairs.command`, performs a `< 1s` `git ls-remote` preflight check + blobless `--filter=blob:none` fetch in `update-corsairs.sh`, records `SeamlessSea` receipts in DMG exports, and defaults `package_metal_release.py` to fast multi-threaded `ULFO` (`LZFSE`) compression.

## 2026-12-07 · local Mac patch

- Hull contact foam stays visible along the waterline across waves and the ship wake remains visible in storms.
- Raindrops now fall continuously instead of hanging in midair.
- Mountains and ships cast sun shadows onto the water, removing direct sun glare inside shaded lagoons.
- Removed the bright haze band along the stormy horizon.
- Evening islands keep natural terrain contrast instead of washing out.
- Eliminated white anti-aliasing halos around thin rigging and sails.

## 2026-11-27 · local Mac patch

- Ordinary hits on shore and water now have a brief contact flash, moving flames and a separate rising smoke cloud. They no longer pull the scenery inward.
- Oversized fire no longer fills the view as easily. The smoke keeps its size, and decorative haze and distortion fade sooner over water without changing how the sea moves.
- If the primary effect cannot be shown at a confirmed water contact on the surface-effect route, the game now uses the normal splash.
- The separate large effect on water or land starts at the point of contact and grows into one connected plume.
- Common impact shaders begin preparing when the sea loads instead of compiling during the first hit.
- An already-destroyed ship returns to normal sinking if its active flight state stalls. Living ships still retry their interrupted motion.
- The game’s advanced selector now starts at level 1 for a fresh profile. Existing choices stay as saved.
- Fixed a source of intermittent gaps in the existing trail without changing its look.
- The follow camera remembers your Z/X or wheel zoom when switching objects or returning to the view in the same sea scene. Ordinary ship controls keep their bindings.
- Modern impact effects no longer fall back to old sprites just because an unrelated sprite atlas is unavailable.
- Sinking ships no longer keep exploding. The initial burst and one brief follow-up remain while the wreck is above water.
- «Кумулятивная» no longer draws a second flying object. It shows a short flame at contact instead. The selector and battle HUD use the same mode name.
- The spectator camera follows the moving group instead of jumping straight to the impact point.
- Friendly ships outside your squad use a separate harbor flag; your own ships keep their existing colors.
- Submerged wrecks stop generating aftershocks. Nearby wreck sounds no longer stack with the same-position explosion, and distant aftershocks fade sooner.

## Experimental Metal build — 2026-09-30

### Distribution

- Published the standalone Apple Silicon / macOS app, public source and pinned build inputs.
- Added the Google Drive app download to the release and project case.
- Player saves and settings remain outside the replaceable application.

### Startup and menu

- Replaced the shell app entry point with a native relocatable launcher.
- Signed nested runtime dependencies and the complete application bundle.
- Corrected the duplicated interface texture path that hid the custom main-menu logo.
- Adjusted social-button text placement, removed the duplicate lower banner, and made the existing version label open the project case.

### Included source

- Native Metal rendering and the reviewed engine/gameplay patch stack.
- Existing rendering and gameplay work is described in the project case and source; this entry does not claim every patch was first implemented on this date.
- The content baseline remains GPK 1.3.2 AT + ReConstruction 1.4.1.

### Validation

Native archive extraction, relocated launcher staging, dependency closure and strict app signature checks passed. The player reached the menu, sea, deck and prison scenes after the startup correction. Broader gameplay and cross-machine validation remain open.
