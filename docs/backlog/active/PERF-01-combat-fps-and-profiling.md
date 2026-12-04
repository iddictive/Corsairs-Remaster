---
id: PERF-01
title: Eliminate combat FPS drops and record 5s CPU+GPU battle captures
status: in-progress
owner: perf-integrator
updated_at: 2026-12-03
source: 2026-11-29-cq-01-and-20261203
evidence: Built-in 5s profiler (`shared/perf_capture.hpp` -> `Logs/perf-capture-latest.md`)
---

# Goal

Identify and eliminate remaining frame-time spikes/FPS drops during dense multi-ship missile battles without degrading visual fidelity (`CQ-01` consolidated).

## Acceptance Criteria

- [ ] Capture paired CPU+GPU+audio 5s traces (`Logs/perf-capture-latest.md` / `tools/benchmark_sea_frame_pacing.py`) in dense combat and high-speed contact scenarios.
- [ ] Eliminate arcade damage / hitch outliers (`arcade` contact eligibility check) and keep median/p95/p99 smooth under heavy salvos.
