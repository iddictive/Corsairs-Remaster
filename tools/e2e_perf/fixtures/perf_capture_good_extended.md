# Corsairs In-Game Perf Capture

- Frames: **960** over **7.38 s**
- Avg FPS: **130.0** | Avg frame: **7.69 ms** | P50: **7.50 ms** | P95: **9.10 ms** | P99: **11.40 ms** | Max: **13.20 ms**

## Frame Phases (ms / frame)

| Phase | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script (Compiler+frame) | 0.12 | 0.08 | 0.20 | 0.35 | 0.90 | 1.6% |
| Execute (total) | 2.40 | 2.10 | 3.10 | 4.20 | 5.10 | 31.2% |
| Realize (total + Metal encode) | 4.90 | 4.60 | 5.80 | 6.90 | 8.20 | 63.7% |

## Execute Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| TOUCH | 1.0 | 0.250 | 0.510 | 3.3% |
| SHIP | 4.0 | 0.410 | 0.890 | 5.3% |

## Realize Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| SEA | 1.0 | 1.150 | 1.800 | 15.0% |
| ShipTracks | 1.0 | 0.180 | 0.300 | 2.3% |

## GPU / Metal (960 frames)

- Avg draws/frame: **450.0** (max 520) | Avg verts/frame: **980000** | Avg upload: **1.20 MB/frame**
- Avg GPU cmd time: **4.10 ms** (p50 3.90 ms, p95 5.40 ms, p99 5.90 ms, max 6.20 ms, samples=960)
- Avg GPU waitMs: **0.02 ms** (max 0.25 ms) | Avg drawableMs: **0.50 ms** (max 1.20 ms) | Avg syncs: **0.00**
- Legacy3D draws/frame: **0.0** | LegacyShadow draws/frame: **0.0**
- Avg ClusterImpacts: **0.0** (max 0) | Avg MissileVfx heads: **0.0** | puffs: **0.0**
