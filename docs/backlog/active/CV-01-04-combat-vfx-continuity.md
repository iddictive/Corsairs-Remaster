---
id: CV-01-04
title: Combat VFX continuity, shoreline fire/smoke art, and trail/contact attribution
status: backlog
owner: vfx-presentation
updated_at: 2026-12-12
source: Sentinel_9504a5508b00819196dd1ab7f13e920a
evidence: docs/destruction-atmosphere-handoff.md#handoff-20261129
---

# Goal

Unify and verify unaccepted live combat VFX presentation across sessions ([handoff details](../../destruction-atmosphere-handoff.md#handoff-20261129)):
- `CV-01`: Attribute occasional missing/mixed opening & contact effects (end-to-end event -> renderer frame witness).
- `CV-02`: Shoreline/water fire close-up detail consistency across main, compatibility, and particle paths.
- `CV-03`: Post-contact rising plume continuity & slow-motion lifetime without sudden cutoff.
- `CV-04`: Separate contact cue / mesh / trail / expiry (remove accidental bright diagonal or focused accent).

## Acceptance Criteria

- [ ] Night lighting: compare the same view before, during and after the flash. Check trails, smoke, steam, nearby hull and sea together. Cold smoke must lose the flash and recede in fog; the hot core can remain emissive. Repeat in daylight. Volumes receive `sceneSmoke`; sprites in `missile_trail_vfx.hpp` use a separate tint. A volume-only check misses this.
- [ ] Inspect white steam and grey smoke rising together, near and far. Separate intended layers from doubled plumes; isolate atlas detail, render resolution and upsampling at equal screen coverage. No blocky edges or abrupt detail switches.
- [ ] Compare several nuclear water impacts at the same age and scale. Distinguish repeated wave patterns from repeated plume silhouettes. Keep fronts continuous without stamped detail.
- [ ] CV-04: check whether the weak «Орешек» sonic boom cue is also visual. Compare the condensation effect with audio muted before changing its size or duration (see CA-02).
- [ ] Live combat captures in both Normal and Performance modes pass player inspection without altering missile flight kinematics.
