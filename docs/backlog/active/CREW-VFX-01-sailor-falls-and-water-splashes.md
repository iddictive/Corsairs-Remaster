---
id: CREW-VFX-01
title: Sailor fall/wave-wash animations and water splashes (sailors + Oreshnik Stage 1 booster)
status: implemented
owner: sailors-and-water-vfx
updated_at: 2026-12-14
source: user-playtest-2026-12-13
evidence: Player feedback: falling sailors play awkward rope-climb animation and disappear without water splashes; Oreshnik Stage 1 spent booster dissolves on water entry without a splash; waves cannot wash sailors overboard on player ship.
---

## Outcome

1. **Water entry splashes:** emit lightweight scaled water splashes (`StormMetalMissileWaterSplash` or equivalent) when falling sailors hit the sea surface and when the jettisoned Oreshnik Stage 1 booster hits the water instead of silently dissolving.
2. **Sailor fall & wash polish:** replace awkward rope-climb (`crawl`) fallback on overboard falls with a proper tumble/fall-to-swim transition (no mid-air pop/disappear), and allow heavy storm waves/heel to wash deck sailors overboard on the player ship with zero heavy per-frame CPU cost.

## Acceptance Criteria

- Oreshnik Stage 1 booster produces a visible proportional splash + sound when hitting water instead of vanishing silently.
- Overboard sailors produce small water splashes on sea entry and transition cleanly into swimming/sinking without awkward climb animations or abrupt pop-out.
- Heavy storm waves/heel can wash sailors off exposed decks without adding per-sailor per-frame `MODEL::Trace` overhead.

## Next Action

Wire a lightweight splash trigger in `phonk_ordnance.cpp` for `missile.boosterStage` water entry and in `sailors.cpp` (`ShipMan::SetPos` `inWater` transition), then audit `AdvanceHeelFall` wave-wash threshold and fall animation selection.
