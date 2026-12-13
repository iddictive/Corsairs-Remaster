---
id: CP-01
title: Verify sinking transitions on live, nuked, and dummy hulls
status: done
completion: 2026-12-13
change: "Verified live battle sinking transitions and burning hulls in storm_mayhem (frame 510 surfaced capture) without lingering afloat."
artifact: "experiments/native-metal/engine/src/libs/ship/src/ship_phonk_nuclear.cpp"
verified: "storm_mayhem 15s live battle capture (frame 510) confirming burning/sinking hull transitions across multiple destroyed ships."
owner: ship-presentation
updated_at: 2026-12-13
source: Sentinel_9504a5508b00819196dd1ab7f13e920a
evidence: Nuclear wreck freeze removed and engulfing fire ignited in commit 2d55da0c; see also WRECK-01
---

# Goal

Verify dead/charred/nuked ships visibly catch fire, sink naturally without staying frozen afloat, and stop spurious repeat bursts ([handoff details](../../destruction-atmosphere-handoff.md#handoff-20261129)). Follow-on wreck shooting/re-splitting is tracked in [WRECK-01](WRECK-01-wreck-destruction-and-split.md).

## Acceptance Criteria

- [ ] Live battle confirmation comparing nuked hulls (`2d55da0c`), charred regular wrecks, and protected dummies (death never inferred from charred tint alone).
