---
id: PERF-01
title: Eliminate combat FPS drops and record 5s CPU+GPU battle captures
status: in-progress
owner: perf-integrator
updated_at: 2026-12-12
source: 2026-11-29-cq-01-and-20261203
evidence: Built-in 5s profiler (`shared/perf_capture.hpp` -> `Logs/perf-capture-latest.md`)
---

# Goal

Identify and eliminate remaining frame-time spikes/FPS drops during dense multi-ship missile battles without degrading visual fidelity (`CQ-01` consolidated).

## Storm baseline after mode retention

Run `python3 tools/benchmark_sea_frame_pacing.py --scenario storm_mayhem --installed --sample-sec 10 --duration 15`, then repeat with `--duration 30 --capture-frame 510` (2056×1329). Values are FPS average / 5% low / 1% low and mean frame / GPU command time in ms.

| Run | 1979386a | 63fdc40a |
| --- | --- | --- |
| 15 s | 46.4 / 37.1 / 24.5 · 21.48 / 12.72 | 24.3 / 16.2 / 5.6 · 41.01 / 12.49 |
| 30 s | 43.6 / 32.8 / 24.2 · 22.88 / 15.24 | 35.5 / 28.5 / 18.0 · 28.09 / 20.42 |

The earlier script cleared sea state at weather refresh. Frame 510 now shows a different battle with multiple wrecks. Keep the mode check enabled; compare matched destruction counts before attributing the difference to rendering. In the 30 s capture, `SHIP_CUT_FRAGMENTS` rose from 1.95 to 5.20 ms/frame (212 ms peak call), `ShipTracks` from 0.21 to 2.00 ms. Samples show hull broadphase builds and visits. Separate these from sea shading and capture stalls.

## 2026-12-13 CPU broadphase & pacing pass

Added O(1) local AABB pre-check in `firstSurface` (`phonk_ordnance.cpp`), removed per-trace `Groups()` heap allocation in `SHIP_CUT_FRAGMENTS::Trace` (`ship_phonk_laser.cpp`), and added barycentric `u`/`u+v` early-out in `ship_track_surface::projectStrip` (`ship_track_mesh.hpp`).

`storm_mayhem` (15 s, 2056×1329, `--capture-frame 510`):
- Avg FPS: `30.09 -> 33.99` | 5% low FPS: `23.77 -> 27.06`
- Frame mean / p50 / p95: `33.11 / 29.78 / 42.00 ms -> 29.31 / 26.27 / 36.90 ms`
- `SHIP_CUT_FRAGMENTS`: `6.043 -> 3.681 ms/frame` (-39%)
- Remaining outlier spikes (`max 416.9 ms` script / `200.9 ms` exec) trace to `ApplyPhonkNuclearImpact` -> `Core::Event` -> StormScript `ATTRIBUTES::Copy()`.

## Acceptance Criteria

- [ ] Capture paired CPU+GPU+audio 5s traces (`Logs/perf-capture-latest.md` / `tools/benchmark_sea_frame_pacing.py`) in dense combat and high-speed contact scenarios.
- [ ] Eliminate arcade damage / hitch outliers (`arcade` contact eligibility check) and keep median/p95/p99 smooth under heavy salvos.
