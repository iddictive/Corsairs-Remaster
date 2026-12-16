---
id: CV-01-04
title: Combat VFX continuity, shoreline fire/smoke art, and trail/contact attribution
status: implemented
owner: vfx-presentation
updated_at: 2026-12-14
source: Sentinel_9504a5508b00819196dd1ab7f13e920a
evidence: docs/destruction-atmosphere-handoff.md#handoff-20261129
---

# Goal

Unify and verify unaccepted live combat VFX presentation across sessions ([handoff details](../../destruction-atmosphere-handoff.md#handoff-20261129)):
- `CV-01`: Attribute occasional missing/mixed opening & contact effects (end-to-end event -> renderer frame witness).
- `CV-02`: Shoreline/water fire close-up detail consistency across main, compatibility, and particle paths.
- `CV-03`: Post-contact rising plume continuity & slow-motion lifetime without sudden cutoff.
- `CV-04`: Separate contact cue / mesh / trail / expiry (remove accidental bright diagonal or focused accent).
  - Dec 13, visual report: a flat rectangle appears mostly **behind** the in-game model as it falls in manual view. It is not a ring. Trace the visible layer in a rendered frame before changing it. Sentinel_32bf2d84db4c8191a6336c112af51a10.
  - Dec 13, separate visual report: in manual view the fire looks frozen after the powered visual phase ends. A hit also makes the visible flame cut out in one frame, before the model stops moving. Verify flame, smoke and silhouette separately on damage and at the end of the powered visual phase; do not infer an underlying movement change from the flame or change behavior to fix presentation. Sentinel_e304df6315f88191a74d49d92b28c7f3; Sentinel_36ba13df779081919a8a13d1b7ea81ad.
  - Dec 13, close dark trail becomes markedly lighter when pitching the camera upward. The attached still shows the separate horizon cut, not a before/after of the smoke. Compare the same neutral smoke volume and background in a pitch-up/down pass, fixed camera position, time, lighting and smoke age. Compare the composited output and the rendered smoke layer so visible background does not masquerade as changing smoke. Sentinel_f67b264d08a48191b94d3a70adad8375.
  - These symptoms are open. Do not close them on delivery of the separate geometry flicker patch.

## Acceptance Criteria

- [ ] Night lighting: compare the same view before, during and after the flash. Check trails, smoke, steam, nearby hull and sea together. Cold smoke must lose the flash and recede in fog; the hot core can remain emissive. Repeat in daylight. Volumes receive `sceneSmoke`; sprites in `missile_trail_vfx.hpp` use a separate tint. A volume-only check misses this.
- [ ] Inspect white steam and grey smoke rising together, near and far. Separate intended layers from doubled plumes; isolate atlas detail, render resolution and upsampling at equal screen coverage. No blocky edges or abrupt detail switches.
- [ ] Compare several nuclear water impacts at the same age and scale. Distinguish repeated wave patterns from repeated plume silhouettes. Keep fronts continuous without stamped detail.
- [ ] CV-04: check whether the weak «Орешек» sonic boom cue is also visual. Compare the condensation effect with audio muted before changing its size or duration (see CA-02).
- [ ] Live combat captures in both Normal and Performance modes pass player inspection without altering missile flight kinematics.
