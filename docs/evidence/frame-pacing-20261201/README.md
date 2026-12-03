# Sea Frame-Pacing Benchmark Baseline

- Generated: `2026-12-01T13:29:43Z`
- Resolution: `2056x1329` (native `resolution=4`)
- Player save/config SHA-256 unchanged: `True`

## Scenario Summary

| Scenario | Frames | Avg FPS | CPU Mean (ms) | CPU P50 (ms) | CPU P95 (ms) | CPU P99 (ms) | CPU Max (ms) | GPU Cmd Mean (ms) | GPU Cmd P95 (ms) | GPU Cmd P99 (ms) | Draws/f | Upload (MB/f) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| calm | 666 | 55.7 | 17.96 | 16.78 | 28.97 | 36.03 | 49.66 | 7.00 | 10.48 | 12.58 | 1857.3 | 21.42 |
| salvo | 272 | 22.7 | 44.09 | 35.51 | 82.28 | 93.16 | 111.39 | 7.60 | 11.79 | 14.21 | 2224.7 | 24.22 |

## calm — Main Thread & Worker Hotspots

- Main Thread total samples: **1349** (`Thread_68683886: Main Thread   DispatchQueue_<multiple>`)

| Hotspot | Samples | % Main Thread |
| --- | ---: | ---: |
| `CoreImpl::Run` | 1347 | 99.85% |
| `CoreImpl::ProcessRealize` | 836 | 61.97% |
| `CoreImpl::ProcessExecute` | 497 | 36.84% |
| `storm_metal::Draw` | 424 | 31.43% |
| `GEOM::Draw` | 274 | 20.31% |
| `SEA::Realize` | 233 | 17.27% |
| `TOUCH::TouchIsland` | 127 | 9.41% |
| `SHIP::Realize` | 127 | 9.41% |
| `SEA::EnvMap_Render` | 126 | 9.34% |
| `ISLAND::IsIntersectIsland` | 126 | 9.34% |
| `storm_metal::residentBuffer` | 73 | 5.41% |
| `Sailors::Realize` | 71 | 5.26% |
| `SHIP::Execute` | 71 | 5.26% |
| `SAIL::Realize` | 71 | 5.26% |
| `ISLAND::Realize` | 47 | 3.48% |
| `ROPE::Realize` | 29 | 2.15% |
| `SAIL::Execute` | 26 | 1.93% |
| `storm_metal::Present` | 3 | 0.22% |

- Worker threads matched: **21** (total samples: **3960**)

| Worker Hotspot | Samples |
| --- | ---: |
| `GEOM::PollHullRebuild` | 2610 |
| `storm_geom_hull::prepare` | 2610 |
| `convex::prepare` | 2218 |
| `convex::reconnect` | 2085 |
| `convex::touching` | 1998 |
| `convex::clip` | 1406 |
| `linearSplit` | 906 |
| `mi_new` | 296 |
| `_platform_memmove` | 192 |

## salvo — Main Thread & Worker Hotspots

- Main Thread total samples: **1396** (`Thread_68686153: Main Thread   DispatchQueue_<multiple>`)

| Hotspot | Samples | % Main Thread |
| --- | ---: | ---: |
| `CoreImpl::Run` | 1394 | 99.86% |
| `CoreImpl::ProcessRealize` | 539 | 38.61% |
| `CoreImpl::ProcessExecute` | 491 | 35.17% |
| `storm_metal::Draw` | 214 | 15.33% |
| `GEOM::Draw` | 167 | 11.96% |
| `AIBalls::Execute` | 111 | 7.95% |
| `SEA::Realize` | 106 | 7.59% |
| `SHIP::Realize` | 74 | 5.30% |
| `TOUCH::TouchIsland` | 73 | 5.23% |
| `ISLAND::IsIntersectIsland` | 73 | 5.23% |
| `SEA::EnvMap_Render` | 58 | 4.15% |
| `Sailors::Realize` | 52 | 3.72% |
| `SHIP::Execute` | 34 | 2.44% |
| `SAIL::Realize` | 33 | 2.36% |
| `storm_metal::residentBuffer` | 29 | 2.08% |
| `ISLAND::Realize` | 26 | 1.86% |
| `ROPE::Realize` | 14 | 1.00% |
| `SAIL::Execute` | 11 | 0.79% |
| `ShipTrack::Execute` | 2 | 0.14% |
| `storm_metal::Present` | 2 | 0.14% |

- Worker threads matched: **8** (total samples: **4113**)

| Worker Hotspot | Samples |
| --- | ---: |
| `GEOM::PollHullRebuild` | 2714 |
| `storm_geom_hull::prepare` | 2714 |
| `convex::prepare` | 2361 |
| `convex::reconnect` | 2251 |
| `convex::touching` | 2152 |
| `convex::clip` | 1607 |
| `linearSplit` | 1019 |
| `mi_new` | 269 |
| `_platform_memmove` | 221 |
