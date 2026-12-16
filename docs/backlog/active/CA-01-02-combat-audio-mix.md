---
id: CA-01-02
title: Combat audio postmix balance, salvo masking, and phase A/V sync
status: implemented
owner: native-audio
updated_at: 2026-12-14
source: Sentinel_9504a5508b00819196dd1ab7f13e920a
evidence: docs/destruction-atmosphere-handoff.md#handoff-20261129
---

# Goal

Resolve remaining live combat audio mix and phase-alignment gaps ([handoff details](../../destruction-atmosphere-handoff.md#handoff-20261129)):
- `CA-01`: Consistent postmix loudness and punch without heavy-salvo masking, preserving `Shtorm`.
- `CA-02`: Seamless `launch -> motor` handoff, deduplicated contacts (`ship_sink`, `interceptionFragment`), clean pause/scene-exit cleanup, plus **nuclear shockwave front vs audio synchronization** (`phonk_ordnance.cpp:3780` currently fires 3D impact audio at `t = 0` with no acoustic arrival crack/boom tied to `nuclearPressureFront(blast.yield, blast.age)` crossing the camera/listener).

## Acceptance Criteria

- [ ] CA-02: review the weak sonic boom on «Орешек» separately from motor noise and the impact boom. Compare a second flyby at matched camera distance, first isolated then in the final mix. Check weight, timing and tail, not just peak volume; check the visible cue separately in CV-04.
- [ ] Live postmix comparison between single-shot and dense multi-ship battle passes listening acceptance without clipping or dropped tails.
- [ ] Distant nuclear shockwave audio arrival matches visual `nuclearPressureFront` reaching the camera/listener cleanly (without silent visual waves or mismatched timing).
