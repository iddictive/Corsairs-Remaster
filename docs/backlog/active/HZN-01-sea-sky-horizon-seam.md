---
id: HZN-01
title: Keep sea and sky tone continuous at the high-view horizon
status: implemented
owner: sea-and-atmosphere-rendering
updated_at: 2026-12-14
source: Sentinel_f67b264d08a48191b94d3a70adad8375
evidence: Owner screenshot shows a sharp full-width tone step at the sea/sky boundary; high view toward sun reported.
---

The existing [paired horizon isolation](../../evidence/horizon-band-20261114/README.md) proves a related offscreen band belongs to the main sea pass and disappears when local atmospheric transport on that pass is omitted. It does **not** establish that the new still has that exact cause. Both disabling atmospheric transport and copying the full local transport into the authored sky remain rejected.

Reproduce in a non-combat open-water frame: raised camera toward the light, unchanged weather while pitching through the horizon, then repeat facing away and at sea level. In each paired frame keep camera pose, weather, sun and exposure fixed. Compare matched samples just above and below the geometric horizon in several columns (avoid the sun disc and glints): water pass, linear composite, then final graded frame. Follow the first stage that introduces a coherent step, not a global luminance match. November's final PNG ablations are controls, not intermediate capture data. Prefer existing attachment outputs; if needed, take one isolated graphics frame outside the FPS benchmark. Preserve reflection, foreground fog and normal cloud/sun response. The smoke angle transition is a separate [CV-04 check](CV-01-04-combat-vfx-continuity.md).
