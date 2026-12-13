---
id: VFX-QUALITY-01
title: Add a selectable visual-effect limit without replacing active effects
status: done
completion: 2026-12-13
change: "Removed remaining eviction/overwrite caps in Unlimited mode across StormMetalClusterImpact (backend.mm), MissileTrailVfx cohorts/flashes/heads (missile_trail_vfx.hpp), and PARTICLES::PS_CREATE_NAVAL_EFFECT (particles.cpp), unified via VisualEffectBudget."
artifact: "experiments/native-metal/engine/src/libs/shared_headers/include/shared/visual_effect_budget.hpp"
verified: "particle_budget_probe.py, particle_clock_probe.py, lighting_scene_probe.cpp, MissileTrailVfx unlimited 3000-puff/3000-flash/5000-head retention check, and storm_mayhem + tour live builds."
owner: visual-effects-renderer
updated_at: 2026-12-13
source: Sentinel_f410bcb5f4188191a2cf3cab2c737a54
evidence: "Sentinel_9b946f4897d88191917851d394f27bf4: the rule applies across visible effects, not just one class of particles."
---

# Goal

When many visual effects overlap, preserve the lifetime of effects already on screen. Lower settings can admit fewer new effects. Unlimited removes the artificial count ceiling, not camera culling or normal expiry.

## Installed 2026-12-12 · generic particles

Graphics → Лимит частиц applies after restart: 4,096 / 8,192 (default) / 16,384 / Без лимита. A full finite pool rejects new arrivals; it no longer replaces existing particles or fades them merely because the batch grew. Culling, expiry and GPU upload chunking remain in force.

Installed arm64 engine SHA-256 `92be10525089f16223f35cbdd63013f456116644d9ee966aad96e4483856789d` via the verified v5 transaction. The predecessor `0f8ab50d8036` is backed up. The 16:00 source receipt `ea5c539e18d6` matched before applying only the two generic renderer hunks, processor and budget header (candidate source `ef25baa1561a`). Each rebuilt archive changed one member. Engine and app signatures passed strict verification. Both delivery receipts and all five menu files matched their encoded bytes; the installed launcher adapter matched its reviewed source.

`particle_budget_probe.py` covered saturation, expiry and retention. The installed adapter in a temporary empty profile passed missing/legacy settings, all four choices, unchanged shadow quality, explicit overrides and rejection of 4. Menu row, Russian labels and read/save bindings were checked statically. No second instance was opened once the player was in game. The two broader source probes still have their pre-existing HEAD failures (legacy reset token and compact sprite marker).

## Installed 2026-12-12 · shared light and near haze

The neutral four-lamp case previously dropped an old light (3/4) on brighter arrivals. The renderer now renews live IDs before admitting newcomers; shadows and geometry may use smaller subsets. The probe keeps 4/4 through fade, frees one expired slot and covers 2/4/8/unlimited, duplicates and skipped frames. Unlimited retained 192 CPU entries; the generic scene catalogue still holds 64. In the actual port chapter, 192 emitted sprites reached GPU draws, **eight** were physical local lights selected by receivers, not 192 shadow lights.

The measured hot spot was magnified overlapping translucent flipbook cells. `particle_atlas_msl.hpp` and the shared Metal fragment path reuse weights and local density across two aligned 64×64 cells, preserving both samples and each alpha. Other sizes, reversed UVs, unsupported cells and distant presentation use independent sampling. A fixed-input Metal comparison across 25 cell pairs × 9 scales (3,686,400 samples) saw max RGB/alpha drift 0.00000339/0.00000492 on 0–1, zero coverage flips at 0.5/255 and no invalid values.

### Reproduce the measured chapter

From repo root, while the game is closed:

```sh
python3 -B tools/benchmark_sea_frame_pacing.py --scenario tour --installed --tour-stage control --sample-sec 0
python3 -B tools/benchmark_sea_frame_pacing.py --scenario tour --installed --tour-stage overlap --sample-sec 0
```

Same silent new-game tour, fresh private profile, native 2056×1329, 120 cap, Unlimited, seed 73421. Church → rainy street → jungle → Portobelo → the festival, then exit. The ordinary tour script is unchanged. Only the diagnostic camera advances 16 ms per tick; the frame and GPU timers are real. The festival tracks 479 ticks, 64 warm-up. Omit PNG readback ticks −2…+3. Compare the identical peak ticks 210–309 (88 samples) and full measured window 65–477 (365 samples). Each run captured 12 frames; no lost submissions across 72 haze layers, 248 decorative strips and 192 sprites at peak. All four early emitters lasted through tick 437 and retired at 438. Seven keyframes through 432 show all four centers above their local background (minimum peak-channel contrast 21/255). World motion prevents byte-identical captures: mean RGB difference at tick 240 was 0.98/255 and 3.85/255 across the two orders.

| Peak, offscreen | FPS | Frame p95 / p99 / max ms | GPU p95 ms |
| --- | ---: | --- | ---: |
| No haze, before → after | 120.0 → 120.1 | 8.58 / 11.98 / 11.98 → 8.69 / 9.55 / 9.55 | 5.32 → 5.48 |
| Haze, before → after | 88.4 → 120.0 | 12.09 / 12.57 / 12.57 → 8.55 / 8.74 / 8.74 | 12.15 → 8.59 |
| Reverse order, after → before | 118.9 → 90.4 | 8.68 / 9.28 / 9.28 → 11.91 / 12.01 / 12.01 | 8.70 → 12.00 |

Whole measured haze segment: 107.6 → 120.1 FPS, p95 11.70 → 8.64 ms; reverse 119.7 → 108.5 FPS. GPU numbers sum active command durations, not display refresh. Reports with screenshots, synchronized CSV and phase breakdown: `experiments/native-metal/.cache/diagnostics/tours/20261212-port-festival/{dense-before,dense-before-mist,pair-after,pair-after-mist,pair-replay,dense-replay}/index.html` and sibling `baseline.json`. These are generated evidence, not source inputs.

Before: engine `ae7836864cdb10ebcb8c5d57699c57cf4ef8cde1d5b1a7084f37a4b427847b7e` (isolated measurement, not the predecessor). After: source receipt `7e09ebf6b86a1bb1fbaa3ab07ae332a09a5319ca0a9384c03b0061b6b2d01471`; installed engine `47ff5aa605a9d2cb05aa1a156f92f7c2e56e1f160aea23752bf821bbdff6884c` exactly matches the tested candidate. A guarded engine-only transaction retained backup `92be10525089`. Strict engine and deep app signatures, both receipts, five menu resources, all helpers, shared headers and techniques matched. No personal profile or save was opened.

## Still open

- The decorative port result is not evidence for every game-specific effect, trail or event source. Do not infer that an untested gameplay scene is fixed.
- In an authorized isolated interactive session verify opening, keyboard navigation, all four choices, Apply, restart and a neighboring graphics setting. No full build from mixed WIP or replacement over an active game.
