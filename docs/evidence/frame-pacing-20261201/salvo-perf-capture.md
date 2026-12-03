# Corsairs In-Game Perf Capture

- Frames: **272** over **12.02 s**
- Avg FPS: **22.7** | Avg frame: **44.09 ms** | P50: **35.51 ms** | P95: **82.28 ms** | P99: **93.16 ms** | Max: **111.39 ms**

## Frame Phases (ms / frame)

| Phase | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script (Compiler+frame) | 10.73 | 0.38 | 43.69 | 45.96 | 85.47 | 24.3% |
| Execute (total) | 15.69 | 13.19 | 31.86 | 40.06 | 49.42 | 35.6% |
| Realize (total + Metal encode) | 17.65 | 17.86 | 20.94 | 23.23 | 27.93 | 40.0% |
| Controls | 0.01 | 0.01 | 0.01 | 0.01 | 1.53 | 0.0% |
| EntityLifecycle | 0.00 | 0.00 | 0.00 | 0.08 | 0.10 | 0.0% |

## Execute Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| SEA_AI | 1.0 | 6.161 | 37.731 | 14.0% |
| AIBalls | 1.0 | 4.111 | 11.384 | 9.3% |
| TOUCH | 1.0 | 2.211 | 4.556 | 5.0% |
| SHIP | 24.0 | 0.934 | 2.422 | 2.1% |
| SAIL | 1.0 | 0.367 | 2.196 | 0.8% |
| AIFort | 1.0 | 0.222 | 2.178 | 0.5% |
| Sharks | 1.0 | 0.203 | 2.617 | 0.5% |
| WdmStaticResources | 1.0 | 0.172 | 3.503 | 0.4% |
| SEA | 1.0 | 0.158 | 2.643 | 0.4% |
| MAST | 5.5 | 0.142 | 1.777 | 0.3% |
| SeaTown | 1.0 | 0.136 | 2.250 | 0.3% |
| WorldMapSeaTraffic | 1.0 | 0.132 | 11.971 | 0.3% |
| ROPE | 1.0 | 0.100 | 2.196 | 0.2% |
| BATTLE_INTERFACE | 1.0 | 0.090 | 2.453 | 0.2% |
| Grass | 27.0 | 0.072 | 1.920 | 0.2% |
| SHIP_CAMERA | 1.0 | 0.048 | 2.010 | 0.1% |
| TOUCH_MASTS | 1.0 | 0.042 | 0.059 | 0.1% |
| SHIP_CUT_FRAGMENTS | 1.0 | 0.032 | 0.043 | 0.1% |

## Realize Entities (Top by Avg ms/frame)

| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |
| --- | ---: | ---: | ---: | ---: |
| PARTICLES | 1.0 | 4.167 | 13.015 | 9.5% |
| SEA | 1.0 | 3.334 | 12.974 | 7.6% |
| Sailors | 1.0 | 1.664 | 4.278 | 3.8% |
| SHIP | 24.0 | 1.344 | 4.141 | 3.0% |
| SAIL | 1.0 | 1.173 | 3.462 | 2.7% |
| CoastFoam | 27.0 | 1.154 | 2.880 | 2.6% |
| ISLAND | 1.0 | 0.774 | 3.595 | 1.8% |
| Grass | 27.0 | 0.744 | 2.839 | 1.7% |
| SeaTown | 1.0 | 0.648 | 2.956 | 1.5% |
| SEAFOAM | 1.0 | 0.430 | 3.323 | 1.0% |
| ROPE | 1.0 | 0.387 | 2.443 | 0.9% |
| BATTLE_INTERFACE | 1.0 | 0.192 | 2.354 | 0.4% |
| ShipTracks | 1.0 | 0.135 | 3.028 | 0.3% |
| SUNGLOW | 1.0 | 0.106 | 2.155 | 0.2% |
| ILogAndActions | 1.0 | 0.102 | 1.786 | 0.2% |
| SKY | 1.0 | 0.088 | 2.341 | 0.2% |
| MAST | 5.5 | 0.048 | 2.284 | 0.1% |
| VANT | 1.0 | 0.048 | 0.096 | 0.1% |

## GPU / Metal (272 frames)

- Avg draws/frame: **450723.4** (max 733179) | Avg verts/frame: **1945814068** | Avg upload: **4971.67 MB/frame**
- Avg GPU cmd time: **7.60 ms** (p50 6.73 ms, p95 11.79 ms, p99 14.21 ms, max 15.28 ms, samples=272)
- Avg GPU waitMs: **0.00 ms** (max 0.00 ms) | Avg drawableMs: **7.22 ms** (max 11.48 ms) | Avg syncs: **0.00**
- Legacy3D draws/frame: **0.0** | LegacyShadow draws/frame: **0.0**
- Avg ClusterImpacts: **0.0** (max 0) | Avg MissileVfx heads: **0.0** | puffs: **0.0**
