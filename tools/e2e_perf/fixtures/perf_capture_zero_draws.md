# Corsairs In-Game Perf Capture

- Frames: **292** over **5.01 s**
- Avg FPS: **58.6** | Avg frame: **17.06 ms** | P50: **16.10 ms** | P95: **30.54 ms** | P99: **41.20 ms** | Max: **51.93 ms**

## Frame Phases (ms / frame)

| Phase | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script (Compiler+frame) | 0.18 | 0.10 | 0.16 | 1.20 | 15.76 | 1.1% |
| Execute (total) | 7.54 | 6.20 | 20.78 | 31.10 | 41.93 | 44.2% |
| Realize (total + Metal encode) | 9.33 | 9.10 | 10.49 | 11.40 | 12.55 | 54.7% |

## Execute Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| TOUCH | 1.0 | 1.216 | 1.521 | 7.1% |

## Realize Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| SEA | 1.0 | 2.834 | 4.204 | 16.6% |

## GPU / Metal (292 frames)

- Avg draws/frame: **0.0** (max 0) | Avg verts/frame: **0** | Avg upload: **0.00 MB/frame**
- Avg GPU cmd time: **13.70 ms** (p50 13.10 ms, p95 22.10 ms, p99 28.40 ms, max 32.94 ms, samples=291)
- Avg GPU waitMs: **0.07 ms** (max 4.06 ms) | Avg drawableMs: **0.00 ms** (max 0.00 ms) | Avg syncs: **0.00**
- Legacy3D draws/frame: **0.0** | LegacyShadow draws/frame: **0.0**
- Avg ClusterImpacts: **42.5** (max 66) | Avg MissileVfx heads: **0.0** | puffs: **0.0**
