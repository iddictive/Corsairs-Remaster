---
id: HP-01
title: Verify low hull HP loss as a game-balance issue
status: implemented
owner: hull-health-and-hud
updated_at: 2026-12-14
source: Sentinel_08adcbdbf6748191bc0543c745c4a26e
evidence: Owner clarified the game does debit hull HP, but the overall amount feels too low; no numerical sample in the current logs.
---

`BIShipIcon::GetProgressShipHP` draws current hull HP as a fraction of its maximum. A visible hit effect alone is not a hull debit receipt. For acceptance compare numeric HP on the same test entity before and after a fixed abstract damage event in a disposable game fixture, and verify the HUD update. Treat a small positive debit as the reported case; a zero debit or stale bar is only a negative control. Compare generic game HP loss against the game's own balance target, not a physical model. Do not use the played save as a test fixture or retune gameplay damage without an observed debit. This check does not change or validate flight or physical impact modeling.
