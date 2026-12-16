---
id: CAM-01
title: Keep follow-camera framing continuous at contact
status: implemented
owner: sea-camera-presentation
updated_at: 2026-12-14
source: Sentinel_b6942a86eb988191aec64b599a4aa2bc; Sentinel_451e8a6c32b48191a35aa0fd379f0162; Sentinel_3155865211888191967dc7f25cbfd8f4; Sentinel_9b3d75634ea081919aee719f70e63a51
evidence: Owner reports immediate return at water contact and a separate zoom-out/return at contact. Source gates identified; no matching render replay yet.
---

In the manual follow view the picture returns immediately to the ship when the tracked object enters the water. The player loses the contact and aftermath. The camera consumer is `SEA_CAMERAS::RealizeMissileView` in `experiments/native-metal/engine/src/libs/sea_cameras/src/sea_cameras.cpp`. Losing a valid view immediately clears the camera owner; its existing post-flight timer only applies while the source record is valid. Which guard fails on the reported frame is unverified.

Separate report: at contact the view briefly jumps far out and then returns. The camera swaps from tracking the object to framing the contact and can take a much wider distance from the size of the visible scene. That framing rule is applied before mode separation, but blending is only in the spectator branch; the held/manual view can apply the new framing directly. Retain this as a source-supported candidate, not proof of the exact branch in the player's run.

Acceptance: use a render-only dummy, once for a single water contact and once for a wide/group contact. Owner correction Sentinel_9b3d75634ea081919aee719f70e63a51: an automatic wide shot is appropriate for some in-game presentation types, not others. Do not remove it globally or make all angles manual-only. Keep close-framing cases close, preserve legitimate automatic overview cases, and make either change of framing and return continuous. Resolve the affected presentation mapping from the actual game frames; the correction does not enumerate all types. Manual exit and pause retain immediate behavior. Do not change movement, damage, control or contact mechanics. Tail artifacts remain in [CV-01..04](CV-01-04-combat-vfx-continuity.md).
