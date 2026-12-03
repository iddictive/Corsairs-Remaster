# Corsairs In-Game Perf Capture

- Frames: **666** over **12.00 s**
- Avg FPS: **55.7** | Avg frame: **17.96 ms** | P50: **16.78 ms** | P95: **28.97 ms** | P99: **36.03 ms** | Max: **49.66 ms**

## Frame Phases (ms / frame)

| Phase | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script (Compiler+frame) | 0.18 | 0.09 | 0.17 | 2.72 | 4.38 | 1.0% |
| Execute (total) | 6.63 | 5.52 | 16.47 | 24.84 | 35.13 | 36.9% |
| Realize (total + Metal encode) | 11.14 | 11.04 | 13.38 | 14.34 | 25.54 | 62.0% |
| Controls | 0.01 | 0.01 | 0.01 | 0.01 | 0.02 | 0.0% |
| EntityLifecycle | 0.00 | 0.00 | 0.00 | 0.00 | 0.00 | 0.0% |

## Execute Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| SEA_AI | 1.0 | 2.464 | 31.990 | 13.7% |
| TOUCH | 1.0 | 1.720 | 4.290 | 9.6% |
| SHIP | 24.0 | 0.945 | 8.118 | 5.3% |
| SAIL | 1.0 | 0.340 | 2.474 | 1.9% |
| AIFort | 1.0 | 0.177 | 2.617 | 1.0% |
| SeaTown | 1.0 | 0.120 | 2.169 | 0.7% |
| Sharks | 1.0 | 0.117 | 2.934 | 0.7% |
| ROPE | 1.0 | 0.093 | 2.305 | 0.5% |
| SEA | 1.0 | 0.091 | 2.374 | 0.5% |
| Grass | 27.0 | 0.079 | 2.528 | 0.4% |
| TOUCH_MASTS | 1.0 | 0.071 | 7.274 | 0.4% |
| WdmStaticResources | 1.0 | 0.062 | 2.385 | 0.3% |
| BATTLE_INTERFACE | 1.0 | 0.062 | 2.008 | 0.3% |
| FLAG | 1.0 | 0.047 | 2.236 | 0.3% |
| WorldMapSeaTraffic | 1.0 | 0.045 | 3.985 | 0.2% |
| SHIP_CAMERA | 1.0 | 0.044 | 1.859 | 0.2% |
| SHIP_CUT_FRAGMENTS | 1.0 | 0.038 | 1.893 | 0.2% |
| Blots | 24.0 | 0.021 | 1.956 | 0.1% |

## Realize Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| SEA | 1.0 | 2.997 | 6.265 | 16.7% |
| Sailors | 1.0 | 1.084 | 7.206 | 6.0% |
| CoastFoam | 27.0 | 1.073 | 3.317 | 6.0% |
| SAIL | 1.0 | 0.976 | 3.918 | 5.4% |
| SHIP | 24.0 | 0.784 | 10.168 | 4.4% |
| Grass | 27.0 | 0.702 | 3.438 | 3.9% |
| ISLAND | 1.0 | 0.670 | 3.251 | 3.7% |
| SeaTown | 1.0 | 0.618 | 3.426 | 3.4% |
| SEAFOAM | 1.0 | 0.389 | 3.076 | 2.2% |
| ROPE | 1.0 | 0.361 | 2.827 | 2.0% |
| BATTLE_INTERFACE | 1.0 | 0.212 | 2.966 | 1.2% |
| SKY | 1.0 | 0.113 | 3.743 | 0.6% |
| ILogAndActions | 1.0 | 0.095 | 4.491 | 0.5% |
| ShipTracks | 1.0 | 0.074 | 2.383 | 0.4% |
| VANT | 1.0 | 0.065 | 2.598 | 0.4% |
| FLAG | 1.0 | 0.055 | 2.215 | 0.3% |
| SUNGLOW | 1.0 | 0.049 | 1.745 | 0.3% |
| SHIP_CUT_FRAGMENTS | 1.0 | 0.048 | 16.694 | 0.3% |

## GPU / Metal (666 frames)

- Avg draws/frame: **823154.3** (max 1402279) | Avg verts/frame: **3864526703** | Avg upload: **9620.47 MB/frame**
- Avg GPU cmd time: **7.00 ms** (p50 6.66 ms, p95 10.48 ms, p99 12.58 ms, max 15.99 ms, samples=666)
- Avg GPU waitMs: **0.00 ms** (max 0.00 ms) | Avg drawableMs: **16.85 ms** (max 25.88 ms) | Avg syncs: **0.00**
- Legacy3D draws/frame: **0.0** | LegacyShadow draws/frame: **0.0**
- Avg ClusterImpacts: **0.0** (max 0) | Avg MissileVfx heads: **0.0** | puffs: **0.0**
