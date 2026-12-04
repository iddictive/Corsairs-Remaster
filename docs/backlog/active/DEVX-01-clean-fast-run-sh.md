---
id: DEVX-01
title: Rework run.sh into a fast, human-clean CLI without diagnostic slop
status: backlog
owner: devx-tooling
updated_at: 2026-12-04
source: owner-request-20261204
evidence: experiments/native-metal/run.sh runs 15+ uncached Python scripts per stage and dumps raw JSON/probe logs
---

# Goal

Turn [experiments/native-metal/run.sh](../../../experiments/native-metal/run.sh) (and its sibling stage scripts) into a clean, fast, human-friendly developer CLI: stop printing noisy multi-screen `Porto Bello` / `Belize` / `PASS` / raw 70-line `route_nodes` JSON dumps on normal runs, skip unchanged asset-prep stages cleanly, and simplify flags instead of requiring `--stage-only` hacks.

## Acceptance Criteria

- [ ] **Human CLI UX (see `cli-output-ux-personal`):** clean default progress/summary output (grouped stage status + final built/installed/launched outcome, elapsed time, and zero raw `route_nodes` JSON or 4× repeated `Metal gameplay: 0 files pending` spam); keep full probe/JSON details strictly behind `--verbose` / `-v` or log files on failure.
- [ ] **Ergonomic subcommands:** clean explicit verbs (e.g. `stage` / `build` / `install` / `launch` / `dev`) with sensible defaults so updating `/Applications` doesn't feel like an obscure `--stage-only` workaround.
- [ ] **Speed / incremental caching:** fingerprint immutable/unchanged inputs (Puerto Rico nav/BSP, Porto Bello patches, Belize shadows, movies, phonk music, materials, branding, `prepare_metal_inputs`) into a stamp/manifest check and skip unchanged asset stages cleanly, cutting no-op stage+install runs down to fast delta work while keeping `--force` / hash invalidation safe.
- [ ] **Consolidation:** unify fragmented inline Python heredocs and redundant `sync_metal_gameplay.py check` + `apply` invocations where safe without weakening delivery-state or signature guarantees.
- [ ] Negative check: corrupted/modified runtime files or a mismatching input still trigger exact re-staging and print a concise, actionable error pointing to the failing step log.
