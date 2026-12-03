"""Stdlib unittest suite for tools/e2e_perf (opaque-box 4-tier E2E harness)."""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from unittest import mock

_TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

from e2e_perf import (  # noqa: E402
    BASELINE_FRAME_TIMES_PATH,
    BASELINE_MEASUREMENTS_PATH,
    BASELINE_SAMPLE_PATH,
    DEFAULT_LIVE_USER_DIR,
    NATIVE_METAL_DIR,
    REPO_ROOT,
)
from e2e_perf.cases import CASES  # noqa: E402
from e2e_perf.hid_driver import WORKLOAD_SCRIPTS, HidDriver  # noqa: E402
from e2e_perf.metrics import (  # noqa: E402
    EXPECTED_RENDERER_TRACE_HEADER,
    compute_distribution,
    parse_cpu_frames_csv,
    parse_frame_times_csv,
    parse_perf_capture_md,
    parse_renderer_frames_csv,
    parse_sample_txt,
)
from e2e_perf.runner import (  # noqa: E402
    FIXTURES_DIR,
    SESSION_CONFIGS,
    SessionArtifacts,
    _is_sea_ready_logged,
    _select_frame_pacing_timing,
    evaluate_case,
    run_dry_run,
    run_live,
)
from e2e_perf.startup_root import (  # noqa: E402
    create_isolated_startup_root,
    generate_seadogs_autoload_wrapper,
)
from e2e_perf.verifiers import (  # noqa: E402
    load_baseline_hotspots,
    verify_binary_codesign_and_deps,
    verify_control_trace,
    verify_error_log,
    verify_frame_pacing,
    verify_gameplay_sync,
    verify_launch_log_metalfx,
    verify_metal_frame_trace,
    verify_metal_graphics_temporal_schema,
    verify_perf_capture_md,
    verify_sample_regressions,
    verify_telemetry_json,
)


def _write_trace_csv(path: Path, rows: list[str]) -> Path:
    path.write_text(",".join(EXPECTED_RENDERER_TRACE_HEADER) + "\n" + "\n".join(rows) + "\n", encoding="utf-8")
    return path


class TestCaseCatalogCompleteness(unittest.TestCase):
    def test_tier_and_feature_minimums(self) -> None:
        self.assertGreaterEqual(len(CASES), 111)
        ids = [c.id for c in CASES]
        self.assertEqual(len(ids), len(set(ids)), "Duplicate TestCaseSpec IDs detected")

        t1 = [c for c in CASES if c.tier == 1]
        t2 = [c for c in CASES if c.tier == 2]
        t3 = [c for c in CASES if c.tier == 3]
        t4 = [c for c in CASES if c.tier == 4]

        self.assertGreaterEqual(len(t1), 45)
        self.assertGreaterEqual(len(t2), 45)
        self.assertGreaterEqual(len(t3), 9)
        self.assertGreaterEqual(len(t4), 5)

        t1_by_feat = Counter(c.feature for c in t1)
        t2_by_feat = Counter(c.feature for c in t2)
        for feat in [f"F{i}" for i in range(1, 10)]:
            self.assertGreaterEqual(t1_by_feat[feat], 5, f"Tier 1 missing >=5 cases for {feat}")
            self.assertGreaterEqual(t2_by_feat[feat], 5, f"Tier 2 missing >=5 cases for {feat}")


class TestMetricsAndParsers(unittest.TestCase):
    def test_nearest_rank_distribution(self) -> None:
        vals = [float(i) for i in range(1, 101)]
        dist = compute_distribution(vals)
        self.assertEqual(dist["count"], 100)
        self.assertEqual(dist["p95"], 95.0)
        self.assertEqual(dist["p99"], 99.0)
        self.assertAlmostEqual(dist["mean"], 50.5, places=6)
        self.assertAlmostEqual(dist["fps"], 1000.0 / 50.5, places=6)

        for bad in ([], [1.0, float("nan")], [1.0, float("inf")]):
            with self.assertRaises(ValueError):
                compute_distribution(bad)

    def test_renderer_frames_interval_union_and_cadence(self) -> None:
        parsed = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_good.csv", warmup=1)
        self.assertTrue(parsed["all_commands_completed"])
        self.assertEqual(parsed["warm_frames"], 4)
        # Frame 1 has [100.008, 100.012] and [100.010, 100.013] -> union 5.0 ms (not 7.0 ms!)
        self.assertAlmostEqual(parsed["gpu_union_ms"]["max"], 5.0, places=3)
        self.assertAlmostEqual(parsed["gpu_union_ms"]["min"], 4.0, places=3)
        self.assertEqual(parsed["pass_minima"]["sea_draws"], 1)
        self.assertEqual(parsed["pass_minima"]["sails"], 16)
        self.assertEqual(parsed["non_monotonic_completions"], 0)
        self.assertIsNotNone(parsed["cadence_ms"])
        self.assertEqual(parsed["cadence_ms"]["count"], 3)
        self.assertAlmostEqual(parsed["cadence_ms"]["mean"], 7.6666667, places=4)
        self.assertAlmostEqual(parsed["cadence_ms"]["p95"], 8.0, places=4)

    def test_renderer_frames_active_sea_only_and_non_monotonic(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e_sea_filter_") as td:
            csv_path = _write_trace_csv(
                Path(td) / "trace.csv",
                [
                    # Frame 0: MainMenu InterfaceBackScene (sea_draws=1, sails=0)
                    "frame,0,100,10000,1,1000,0,0,1024,0.1,0.0,,,,1,0,0",
                    "command,0,,,,,,,,,,100.000,100.005,4,,,",
                    # Frame 1: LoadGame fader (sea_draws=0, sails=0)
                    "frame,1,10,1000,1,1000,0,0,1024,0.1,0.0,,,,0,0,0",
                    "command,1,,,,,,,,,,100.010,100.050,4,,,",
                    # Frames 2..4: Active sea gameplay (sea_draws=1, sails=16)
                    "frame,2,420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6",
                    "command,2,,,,,,,,,,100.100,100.104,4,,,",
                    "frame,3,421,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6",
                    "command,3,,,,,,,,,,100.108,100.112,4,,,",
                    # Non-monotonic completion timestamp on frame 4 (100.110 <= 100.112)
                    "frame,4,422,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6",
                    "command,4,,,,,,,,,,100.106,100.110,4,,,",
                    # Trailing shutdown frame with sea_draws=0
                    "frame,5,5,500,1,0,0,0,1024,0.1,0.0,,,,0,0,0",
                    "command,5,,,,,,,,,,100.120,100.121,4,,,",
                ],
            )
            parsed = parse_renderer_frames_csv(csv_path, warmup=0, active_sea_only=True)
            self.assertEqual(parsed["warm_frames"], 3)
            self.assertEqual(parsed["pass_minima"]["sea_draws"], 1)
            self.assertEqual(parsed["pass_minima"]["sails"], 16)
            self.assertEqual(parsed["non_monotonic_completions"], 1)
            self.assertEqual(parsed["cadence_ms"]["count"], 1)
            self.assertAlmostEqual(parsed["cadence_ms"]["mean"], 8.0, places=4)

    def test_cpu_frames_warmup_filtering(self) -> None:
        parsed = parse_cpu_frames_csv(FIXTURES_DIR / "cpu_frames_sample.csv", warmup=1)
        self.assertEqual(parsed["warm_frames"], 5)
        self.assertAlmostEqual(parsed["cpu_wall_ms"]["min"], 7.5, places=3)
        self.assertAlmostEqual(parsed["cpu_wall_ms"]["max"], 8.2, places=3)

    def test_measurements_json_parity_against_frame_times(self) -> None:
        self.assertTrue(BASELINE_MEASUREMENTS_PATH.is_file())
        self.assertTrue(BASELINE_FRAME_TIMES_PATH.is_file())
        recorded = json.loads(BASELINE_MEASUREMENTS_PATH.read_text(encoding="utf-8"))
        expected = recorded["measurements"]["dawn-preserved-weather"]["after"]["all"]
        computed = parse_frame_times_csv(
            BASELINE_FRAME_TIMES_PATH,
            scene="dawn-preserved-weather",
            version="after",
        )
        self.assertEqual(computed["count"], expected["frames"])
        self.assertAlmostEqual(computed["mean"], expected["mean_ms"], places=3)
        self.assertAlmostEqual(computed["median"], expected["median_ms"], places=3)
        self.assertAlmostEqual(computed["p95"], expected["p95_ms"], places=3)
        self.assertAlmostEqual(computed["p99"], expected["p99_ms"], places=3)

    def test_optional_cached_sea_fleet_benchmark_parity(self) -> None:
        run_dir = NATIVE_METAL_DIR / ".cache/diagnostics/sea-fleet-benchmark/20261109-215854"
        if not (run_dir / "summary.json").is_file():
            self.skipTest(".cache sea-fleet-benchmark fixture absent")
        summary = json.loads((run_dir / "summary.json").read_text(encoding="utf-8"))
        cpu = parse_cpu_frames_csv(run_dir / "cpu-frames.csv", warmup=summary["warmup_frames"])
        tr = parse_renderer_frames_csv(run_dir / "renderer-frames.csv", warmup=summary["warmup_frames"])
        self.assertAlmostEqual(cpu["cpu_wall_ms"]["mean"], summary["cpu_core_wall_mean_ms"], places=4)
        self.assertAlmostEqual(cpu["cpu_wall_ms"]["p99"], summary["cpu_core_wall_ms"]["p99"], places=4)
        self.assertAlmostEqual(tr["gpu_union_ms"]["p95"], summary["gpu_execution_union_ms"]["p95"], places=4)
        self.assertAlmostEqual(tr["cadence_ms"]["mean"], summary["main_completion_cadence_mean_ms"], places=4)

    def test_perf_capture_md_schemas_m1_and_legacy(self) -> None:
        zero_draws = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_zero_draws.md")
        self.assertTrue(zero_draws["draws_zero_anomaly"])
        self.assertAlmostEqual(zero_draws["median_ms"], 16.10, places=2)
        self.assertEqual(zero_draws["gpu"]["gpu_cmd_samples"], 291)
        self.assertFalse(verify_perf_capture_md(zero_draws, check_zero_draws_anomaly=True).passed)

        good = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_good_extended.md")
        self.assertFalse(good["draws_zero_anomaly"])
        self.assertAlmostEqual(good["avg_fps"], 130.0, places=1)
        self.assertAlmostEqual(good["median_ms"], 7.50, places=2)
        self.assertAlmostEqual(good["p99_ms"], 11.40, places=2)
        self.assertEqual(good["gpu"]["gpu_cmd_samples"], 960)
        self.assertAlmostEqual(good["gpu"]["gpu_cmd_p95_ms"], 5.40, places=2)
        res = verify_perf_capture_md(
            good,
            max_avg_ms=8.33,
            min_fps=120.0,
            max_p95_ms=16.67,
            max_p99_ms=16.67,
            entity_checks=[{"phase": "realize", "class": "SEA", "max_avg_ms": 1.5}],
        )
        self.assertTrue(res.passed, res.failures)

        # Legacy Median: + (max ..., samples=...) and zero-draws without Avg GPU cmd time line
        with tempfile.TemporaryDirectory(prefix="e2e_legacy_md_") as td:
            legacy_md = Path(td) / "legacy.md"
            legacy_md.write_text(
                "# Corsairs In-Game Perf Capture\n\n"
                "- Frames: **200** over **2.00 s**\n"
                "- Avg FPS: **125.0** | Avg frame: **8.00 ms** | Median: **7.80 ms** | P95: **9.20 ms** | Max: **10.50 ms**\n\n"
                "## GPU / Metal (200 frames)\n\n"
                "- Avg draws/frame: **0.0** (max 0) | Avg verts/frame: **0** | Avg upload: **0.00 MB/frame**\n"
                "- Avg GPU cmd time: **3.20 ms** (max 5.10 ms, samples=200)\n",
                encoding="utf-8",
            )
            parsed_legacy = parse_perf_capture_md(legacy_md)
            self.assertAlmostEqual(parsed_legacy["median_ms"], 7.80, places=2)
            self.assertEqual(parsed_legacy["gpu"]["gpu_cmd_samples"], 200)
            self.assertTrue(parsed_legacy["draws_zero_anomaly"])

            no_gpu_cmd_md = Path(td) / "no_gpu_cmd.md"
            no_gpu_cmd_md.write_text(
                "# Corsairs In-Game Perf Capture\n\n"
                "- Frames: **150** over **1.20 s**\n"
                "- Avg FPS: **125.0** | Avg frame: **8.00 ms**\n\n"
                "## GPU / Metal (150 frames)\n\n"
                "- Avg draws/frame: **0.0** (max 0) | Avg verts/frame: **0** | Avg upload: **0.00 MB/frame**\n",
                encoding="utf-8",
            )
            self.assertTrue(parse_perf_capture_md(no_gpu_cmd_md)["draws_zero_anomaly"])

    def test_real_m1_calm_perf_capture_if_present(self) -> None:
        m1_md = REPO_ROOT / "docs" / "evidence" / "frame-pacing-20261201" / "calm-perf-capture.md"
        if not m1_md.is_file():
            self.skipTest("M1 calm-perf-capture.md not present")
        parsed = parse_perf_capture_md(m1_md)
        self.assertIsNotNone(parsed["median_ms"])
        self.assertIsNotNone(parsed["p95_ms"])
        self.assertIsNotNone(parsed["p99_ms"])
        self.assertGreater(parsed["gpu"].get("gpu_cmd_samples", 0), 0)
        self.assertIn("avg_gpu_cmd_ms", parsed["gpu"])
        self.assertIn("max_gpu_cmd_ms", parsed["gpu"])

    def test_sample_recursive_first_hit_and_com_apple_main_thread(self) -> None:
        parsed = parse_sample_txt(FIXTURES_DIR / "sample_recursive.txt")
        self.assertTrue(parsed["main_thread_found"])
        self.assertEqual(parsed["main_thread_samples"], 100)
        # First-hit must return 40 (not 40+20=60!)
        self.assertEqual(parsed["hotspots"]["Sailors::Realize"]["main_first_hit"], 40)
        # Idle thread (500 __workq_kernreturn) must be excluded from non_idle_samples
        self.assertEqual(parsed["idle_samples"], 500)
        self.assertEqual(parsed["non_idle_samples"], 115)
        self.assertEqual(parsed["hotspots"]["convex::clip"]["all_threads_first_hit"], 15)
        self.assertEqual(parsed["hotspots"]["mi_new"]["all_threads_self"], 10)

        with tempfile.TemporaryDirectory(prefix="e2e_sample_threads_") as td:
            # com.apple.main-thread listed AFTER idle Thread_1001
            apple_main = Path(td) / "apple_main.sample.txt"
            apple_main.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    500 Thread_1001\n"
                "      500 _pthread_wqthread  (in libsystem_pthread.dylib) + 100\n"
                "        500 __workq_kernreturn  (in libsystem_kernel.dylib) + 8\n"
                "    200 Thread_1002   DispatchQueue_1: com.apple.main-thread  (serial)\n"
                "      200 start  (in dyld) + 100\n"
                "        20 SEA::EnvMap_Render()  (in metal-engine) + 10\n"
                "        180 CoreImpl::Run()  (in metal-engine) + 10\n",
                encoding="utf-8",
            )
            p_apple = parse_sample_txt(apple_main)
            self.assertTrue(p_apple["main_thread_found"])
            self.assertEqual(p_apple["main_thread_samples"], 200)
            self.assertEqual(p_apple["hotspots"]["SEA::EnvMap_Render"]["main_first_hit"], 20)

            # Worker-only sample (no Main Thread / com.apple.main-thread) must NOT fall back to threads[0]
            no_main = Path(td) / "no_main.sample.txt"
            no_main.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    500 Thread_1001\n"
                "      500 _pthread_wqthread  (in libsystem_pthread.dylib) + 100\n"
                "        500 __workq_kernreturn  (in libsystem_kernel.dylib) + 8\n",
                encoding="utf-8",
            )
            p_no_main = parse_sample_txt(no_main)
            self.assertFalse(p_no_main["main_thread_found"])
            self.assertEqual(p_no_main["main_thread_samples"], 0)
            self.assertFalse(verify_sample_regressions(p_no_main, load_baseline_hotspots(), []).passed)

            # <5 samples rejection
            tiny = Path(td) / "tiny.sample.txt"
            tiny.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    2 Thread_1001: Main Thread   DispatchQueue_<multiple>\n"
                "      2 start  (in dyld) + 100\n",
                encoding="utf-8",
            )
            p_tiny = parse_sample_txt(tiny)
            self.assertFalse(verify_sample_regressions(p_tiny, load_baseline_hotspots(), []).passed)

    def test_optional_nov13_sample_baseline_counts(self) -> None:
        if not BASELINE_SAMPLE_PATH.is_file():
            self.skipTest(".cache Nov 13 sample baseline absent")
        parsed = parse_sample_txt(BASELINE_SAMPLE_PATH)
        self.assertTrue(parsed["main_thread_found"])
        self.assertEqual(parsed["main_thread_samples"], 1291)
        self.assertEqual(parsed["hotspots"]["SEA::EnvMap_Render"]["main_first_hit"], 86)
        self.assertEqual(parsed["hotspots"]["TOUCH::TouchIsland"]["main_first_hit"], 76)
        self.assertEqual(parsed["hotspots"]["Sailors::Realize"]["main_first_hit"], 54)


class TestDeliberateFailureInjections(unittest.TestCase):
    def test_reject_slow_frame_pacing_and_missing_percentiles(self) -> None:
        slow = verify_frame_pacing(
            {"mean": 12.2, "fps": 1000.0 / 12.2, "p95": 15.0, "p99": 18.0},
            max_mean_ms=8.33,
            min_fps=120.0,
        )
        self.assertFalse(slow.passed)

        salvo_spike = verify_frame_pacing(
            {"mean": 7.8, "fps": 128.2, "p95": 12.0, "p99": 24.0},
            max_mean_ms=8.33,
            min_fps=120.0,
            max_p95_ms=16.67,
            max_p99_ms=16.67,
        )
        self.assertFalse(salvo_spike.passed)

        # Missing p95/p99 (None) MUST NOT coerce to 0.0
        missing_p95 = verify_frame_pacing(
            {"count": 200, "mean": 7.8, "fps": 128.2, "p95": None, "p99": None},
            max_mean_ms=8.33,
            min_fps=120.0,
            max_p95_ms=16.67,
            min_frames=30,
        )
        self.assertFalse(missing_p95.passed)
        self.assertIsNone(missing_p95.metrics["p95_ms"])

    def test_reject_bad_gpu_status_inverted_ts_missing_cmds_and_short_trace(self) -> None:
        bad_status = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_bad_status.csv")
        self.assertFalse(verify_metal_frame_trace(bad_status, min_frames=1).passed)
        with self.assertRaises(ValueError):
            parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_bad_status.csv", strict=True)

        bad_ts = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_inverted_ts.csv")
        self.assertFalse(verify_metal_frame_trace(bad_ts, min_frames=1).passed)

        # Short trace (< 30 frames) fails default min_frames=30
        good_5 = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_good.csv")
        self.assertFalse(verify_metal_frame_trace(good_5).passed)
        self.assertTrue(verify_metal_frame_trace(good_5, min_frames=5).passed)

        # Sparse commands (frames 1..39 missing GPU commands) must fail
        with tempfile.TemporaryDirectory(prefix="e2e_sparse_cmd_") as td:
            rows = ["frame,0,420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6", "command,0,,,,,,,,,,100.000,100.004,4,,,"]
            for f in range(1, 40):
                rows.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
            sparse = parse_renderer_frames_csv(_write_trace_csv(Path(td) / "sparse.csv", rows), active_sea_only=True)
            self.assertEqual(len(sparse["frames_missing_commands"]), 39)
            self.assertFalse(verify_metal_frame_trace(sparse).passed)

    def test_perf_capture_rejects_missing_entity_row(self) -> None:
        good = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_good_extended.md")
        res = verify_perf_capture_md(
            good,
            entity_checks=[{"phase": "realize", "class": "NON_EXISTENT_CLASS", "max_avg_ms": 2.0}],
        )
        self.assertFalse(res.passed)

    def test_error_log_allowlist_and_rejection(self) -> None:
        unexpected = (FIXTURES_DIR / "error_log_unexpected.txt").read_text(encoding="utf-8")
        self.assertFalse(verify_error_log(unexpected, allow_preexisting_lightning_warning=True).passed)

        spoofed = "FATAL CRASH: fLightningScale Load warning - variable: corrupted memory\n"
        self.assertFalse(verify_error_log(spoofed, allow_preexisting_lightning_warning=True).passed)

        only_lightning = "COMPILE ERROR in seadogs.c(167477): Load warning - variable: 'fLightningScaleX' not found\n"
        self.assertTrue(verify_error_log(only_lightning, allow_preexisting_lightning_warning=True).passed)

    def test_metalfx_log_verifiers(self) -> None:
        self.assertFalse(verify_launch_log_metalfx("", expected_mode=0).passed)
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX unavailable; retaining Native rendering\n",
                expected_mode=0,
            ).passed
        )
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX unavailable; retaining Native rendering\n",
                expected_mode=1,
            ).passed
        )
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Spatial mode 1: 1371x886 -> 2056x1329; HUD native\n"
                "[StormMetal] MetalFX encoding failed\n",
                expected_mode=1,
            ).passed
        )
        self.assertTrue(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Spatial mode 1: 1371x886 -> 2056x1329; HUD native\n",
                expected_mode=1,
            ).passed
        )
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Temporal mode 4: 640x480 -> 800x600\n",
                expected_mode="temporal",
                require_temporal=True,
            ).passed
        )
        self.assertTrue(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Temporal mode 4: 1371x886 -> 2056x1329; HUD native\n",
                expected_mode="temporal",
                require_temporal=True,
            ).passed
        )
        self.assertTrue(
            verify_launch_log_metalfx("Engine initialized native 2056x1329\n", expected_mode=0).passed
        )

    def test_telemetry_nan_and_camera_delta(self) -> None:
        nan_res = verify_telemetry_json(
            [{"frame": 10, "camera": {"view": [1.0] * 15 + [float("nan")], "worldOrigin": [0.0, 0.0, 0.0]}}],
            require_finite=True,
        )
        self.assertFalse(nan_res.passed)

        static_cam = [
            {"frame": 10, "camera": {"view": [1.0] * 16, "worldOrigin": [1.0, 2.0, 3.0]}},
            {"frame": 50, "camera": {"view": [1.0] * 16, "worldOrigin": [1.0, 2.0, 3.0]}},
        ]
        self.assertFalse(verify_telemetry_json(static_cam, require_camera_delta=True).passed)

        moved_cam = [
            {"frame": 10, "camera": {"view": [1.0] * 16, "worldOrigin": [1.0, 2.0, 3.0]}},
            {"frame": 50, "camera": {"view": [0.9] * 16, "worldOrigin": [10.0, 2.0, 3.0]}},
        ]
        self.assertTrue(verify_telemetry_json(moved_cam, require_camera_delta=True).passed)

    def test_control_trace_partial_rejection(self) -> None:
        text = (FIXTURES_DIR / "control_trace_partial.log").read_text(encoding="utf-8")
        self.assertTrue(verify_control_trace(text, required_actions=["Ship_SailUp", "Ship_TurnLeft"]).passed)
        self.assertFalse(verify_control_trace(text, required_actions=["Ship_SailUp", "Ship_Fire"]).passed)

    def test_zero_false_passes_across_all_live_cases_on_broken_and_degenerate_bundles(self) -> None:
        live_cases = [c for c in CASES if c.live_required and c.session_id not in ("static", "isolated")]
        self.assertGreaterEqual(len(live_cases), 60)
        baseline = load_baseline_hotspots()

        with tempfile.TemporaryDirectory(prefix="e2e_bundles_") as td:
            tmp = Path(td)
            # Bundle A: regressed pacing, 0 draws anomaly, missing telemetry/sample, bad error.log, MetalFX unavailable
            bad_md = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_zero_draws.md")
            bad_trace = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_bad_status.csv")
            sids = {c.session_id for c in live_cases} | {
                extra["session_id"]
                for c in live_cases
                for extra in c.params.get("additional_mode_checks", ())
            } | {
                c.params["parity_baseline_session"]
                for c in live_cases
                if "parity_baseline_session" in c.params
            }
            bundle_a = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="[StormMetal] MetalFX unavailable; retaining Native rendering\n",
                    error_log="RUNTIME ERROR: broken shader\n",
                    frame_trace=bad_trace,
                    perf_capture=bad_md,
                    sample_data=None,
                    telemetry_snapshots=[],
                )
                for sid in sids
            }
            passed_a = [c.id for c in live_cases if evaluate_case(c, sessions=bundle_a, baseline_hotspots=baseline).passed]
            self.assertEqual(passed_a, [], f"False passes on Bundle A: {passed_a}")

            # Bundle B: subtle degenerate bundle (1-frame trace, 2-frame perf-capture missing P95/P99 & entity rows,
            # 2-sample worker-only .sample.txt, empty launch.log, empty error.log, 1 telemetry snapshot)
            trace_1f = parse_renderer_frames_csv(
                _write_trace_csv(
                    tmp / "one_frame.csv",
                    [
                        "frame,0,420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6",
                        "command,0,,,,,,,,,,100.000,100.004,4,,,",
                    ],
                ),
                active_sea_only=True,
            )
            md_degen_path = tmp / "degen.md"
            md_degen_path.write_text(
                "# Corsairs In-Game Perf Capture\n\n"
                "- Frames: **2** over **0.01 s**\n"
                "- Avg FPS: **130.0** | Avg frame: **7.69 ms**\n\n"
                "## Execute Entities (Top by Avg ms/frame)\n"
                "| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |\n"
                "| --- | ---: | ---: | ---: | ---: |\n"
                "| DUMMY | 1.0 | 0.100 | 0.100 | 1.0% |\n",
                encoding="utf-8",
            )
            md_degen = parse_perf_capture_md(md_degen_path)
            smp_degen_path = tmp / "degen.sample.txt"
            smp_degen_path.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    2 Thread_1001\n"
                "      2 _pthread_wqthread  (in libsystem_pthread.dylib) + 100\n"
                "        2 __workq_kernreturn  (in libsystem_kernel.dylib) + 8\n",
                encoding="utf-8",
            )
            smp_degen = parse_sample_txt(smp_degen_path)
            bundle_b = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="",
                    error_log="",
                    frame_trace=trace_1f,
                    perf_capture=md_degen,
                    sample_data=smp_degen,
                    telemetry_snapshots=[{"frame": 1, "camera": {"view": [1.0] * 16, "worldOrigin": [0.0, 0.0, 0.0]}}],
                )
                for sid in sids
            }
            passed_b = [c.id for c in live_cases if evaluate_case(c, sessions=bundle_b, baseline_hotspots=baseline).passed]
            self.assertEqual(passed_b, [], f"False passes on Bundle B: {passed_b}")


class TestIsolationAndRunner(unittest.TestCase):
    def test_seadogs_wrapper_and_isolated_root_cleanup(self) -> None:
        wrapped = generate_seadogs_autoload_wrapper(
            "void Main_LogoVideo() {\nLoadGameOptions();\n}\n"
            "void Main_Start() {\nLaunchMainMenu();\n}\n"
            "void OnLoad() {\nSaveStartGameParam();\n}\n",
            strict=True,
        )
        self.assertIn("InterfaceStates.SkipStartVideo = 1;", wrapped)
        self.assertIn("E2E_AutoLoadBoot", wrapped)
        self.assertIn('Trace("E2E_SEA_READY");', wrapped)
        self.assertIn(r'SAVE\e2e\puertorico_sea', wrapped)

        with create_isolated_startup_root(allow_synthetic_fallback=True, run_id="unittest") as iso:
            self.assertNotEqual(iso.userdata_dir.resolve(), (DEFAULT_LIVE_USER_DIR / "userdata").resolve())
            self.assertTrue(iso.seadogs_wrapper.is_file())
            self.assertFalse(iso.seadogs_wrapper.is_symlink())
            self.assertTrue(iso.save_file.is_file())
            root_path = iso.root
        self.assertFalse(root_path.exists())

    def test_hid_driver_dry_run_cleanup_and_partial_exception_release(self) -> None:
        hid = HidDriver(dry_run=True)
        with self.assertRaises(ValueError):
            hid.run_workload([("hold", "W", 0.1), ("bogus_action", "X", 0.0)])
        self.assertEqual(len(hid._held_keys), 0)
        self.assertFalse(hid._left_mouse_held)
        self.assertEqual([(e.target, e.state) for e in hid.events_log], [("W", "down"), ("W", "up")])

        hid2 = HidDriver(dry_run=True)
        hid2.run_workload(WORKLOAD_SCRIPTS["native_salvo_combat"])
        self.assertTrue(any(e.target == "VK_LBUTTON" and e.state == "down" for e in hid2.events_log))

        # Partial failure in release_all() must still release remaining keys and left mouse before re-raising
        hid3 = HidDriver(dry_run=True)
        hid3._held_keys = {"W", "D"}
        hid3._left_mouse_held = True
        calls: list[tuple[str, str]] = []
        first = True

        def flaky_post_key(k: str, is_down: bool) -> None:
            nonlocal first
            calls.append(("key", k))
            if first:
                first = False
                raise RuntimeError("simulated CGEventPost failure")

        def ok_post_mouse(is_down: bool) -> None:
            calls.append(("mouse", "VK_LBUTTON"))

        hid3._post_key = flaky_post_key  # type: ignore[method-assign]
        hid3._post_left_mouse = ok_post_mouse  # type: ignore[method-assign]
        with self.assertRaises(RuntimeError):
            hid3.release_all()
        self.assertEqual(len(hid3._held_keys), 0)
        self.assertFalse(hid3._left_mouse_held)
        self.assertEqual(sorted(c for c in calls if c[0] == "key"), [("key", "D"), ("key", "W")])
        self.assertIn(("mouse", "VK_LBUTTON"), calls)

    def test_dry_run_runner_report(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e_report_") as td:
            out_dir = Path(td)
            payload = run_dry_run(tier="all", run_unittest=False, out_dir=out_dir)
            self.assertEqual(payload["mode"], "dry-run")
            self.assertFalse(payload["performance_acceptance"])
            self.assertTrue(payload["overall_pass"], payload)
            self.assertEqual(payload["failed"], 0)
            self.assertEqual(payload["total"], len(CASES))
            self.assertTrue((out_dir / "report.json").is_file())
            self.assertTrue((out_dir / "report.md").is_file())

    def test_live_mode_refuses_when_engine_running_and_handles_zero_sessions(self) -> None:
        with mock.patch("e2e_perf.runner.is_engine_running", return_value=(True, ["12345 /Applications/Corsairs/metal-engine"])):
            with self.assertRaises(RuntimeError):
                run_live(tier="1")

        # Static-only --case under --live runs 0 live sessions -> performance_acceptance MUST be False
        with tempfile.TemporaryDirectory(prefix="e2e_zerosess_") as td:
            out_dir = Path(td)
            with mock.patch("e2e_perf.runner.is_engine_running", return_value=(False, [])), \
                 mock.patch("e2e_perf.runner.resolve_default_binary", return_value=Path("/bin/ls")):
                payload = run_live(tier="all", case_id="T1_F1_01_prepare_metal_inputs", out_dir=out_dir)
            self.assertEqual(payload["sessions_run"], [])
            self.assertFalse(payload["performance_acceptance"])

    def test_live_stub_zero_byte_trace_and_missing_p95_fail_cleanly_with_reports(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e_stub_") as td:
            tmp = Path(td)
            res_dir = tmp / "Resources"
            (res_dir / "PROGRAM").mkdir(parents=True)
            (res_dir / "RESOURCE").mkdir(parents=True)
            (res_dir / "PROGRAM" / "seadogs.c").write_text("void Main() {}", encoding="utf-8")
            save_file = tmp / "save"
            save_file.write_bytes(b"SAVE")

            # Stub 1: writes 0-byte STORM_METAL_FRAME_TRACE and exits 139
            stub_zero = tmp / "stub_zero.sh"
            stub_zero.write_text(
                "#!/bin/sh\n"
                ": > \"$STORM_METAL_FRAME_TRACE\"\n"
                "exit 139\n",
                encoding="utf-8",
            )
            stub_zero.chmod(0o755)
            out1 = tmp / "out1"
            with mock.patch("e2e_perf.runner.is_engine_running", return_value=(False, [])), \
                 mock.patch("e2e_perf.runner.resolve_resources_dir", return_value=res_dir), \
                 mock.patch("e2e_perf.runner.create_isolated_startup_root") as mock_iso:
                from e2e_perf.startup_root import create_isolated_startup_root as real_create

                mock_iso.side_effect = lambda **kw: real_create(
                    **{**kw, "save_source": save_file, "allow_synthetic_fallback": True}
                )
                payload1 = run_live(tier="4", binary=stub_zero, out_dir=out1)
            self.assertFalse(payload1["overall_pass"])
            self.assertFalse(payload1["performance_acceptance"])
            self.assertTrue((out1 / "report.json").is_file())
            self.assertTrue((out1 / "report.md").is_file())

            # Stub 2: writes perf-capture.md WITHOUT P95/P99 and exits 0 -> T1_F7_01 MUST FAIL
            stub_nop95 = tmp / "stub_nop95.sh"
            stub_nop95.write_text(
                "#!/bin/sh\n"
                "cat <<'EOF' > \"$STORM_PERF_OUTPUT\"\n"
                "# Corsairs In-Game Perf Capture\n\n"
                "- Frames: **120** over **1.00 s**\n"
                "- Avg FPS: **125.0** | Avg frame: **8.00 ms**\n"
                "EOF\n"
                "exit 0\n",
                encoding="utf-8",
            )
            stub_nop95.chmod(0o755)
            out2 = tmp / "out2"
            with mock.patch("e2e_perf.runner.is_engine_running", return_value=(False, [])), \
                 mock.patch("e2e_perf.runner.resolve_resources_dir", return_value=res_dir), \
                 mock.patch("e2e_perf.runner.create_isolated_startup_root") as mock_iso:
                mock_iso.side_effect = lambda **kw: real_create(
                    **{**kw, "save_source": save_file, "allow_synthetic_fallback": True}
                )
                payload2 = run_live(
                    tier="1",
                    case_id="T1_F7_01_salvo_p95_under_16_67ms",
                    binary=stub_nop95,
                    out_dir=out2,
                )
            self.assertFalse(payload2["overall_pass"])
            self.assertFalse(payload2["performance_acceptance"])
            self.assertEqual(payload2["failed"], 1)

    def test_codesign_guard_on_shallow_path_and_opaque_temporal_schema(self) -> None:
        res_ls = verify_binary_codesign_and_deps(Path("/bin/ls"))
        self.assertIsInstance(res_ls.passed, bool)

        res_tfx = verify_metal_graphics_temporal_schema()
        self.assertIsInstance(res_tfx.passed, bool)
        self.assertIn("upscaling_max", res_tfx.metrics)
        self.assertIn("has_temporal_schema", res_tfx.metrics)

    def test_iteration3_readiness_and_autocapture_headroom(self) -> None:
        # Pre-menu Ship_SailUp mappings x3 MUST NOT trigger readiness
        pre_menu_launch = "\n".join(
            [
                "CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26",
                "CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26",
                "CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26",
            ]
        )
        self.assertFalse(_is_sea_ready_logged("", pre_menu_launch))
        self.assertTrue(
            _is_sea_ready_logged("", pre_menu_launch + "\nCONTROL_TRACE map action=Ship_E2E_Ready system_code=4294967295")
        )
        self.assertTrue(_is_sea_ready_logged("E2E_SEA_READY\n", ""))

        wrapped = generate_seadogs_autoload_wrapper(
            "void Main_LogoVideo() {\nLoadGameOptions();\n}\n"
            "void Main_Start() {\nLaunchMainMenu();\n}\n"
            "void OnLoad() {\nSaveStartGameParam();\n}\n",
            strict=True,
        )
        self.assertIn('CI_CreateAndSetControls("", "Ship_E2E_Ready", -1, 0, false);', wrapped)

        # Autocapture headroom strictly exceeds 5s compile.log flush + workload + margin
        self.assertGreaterEqual(SESSION_CONFIGS["boot_smoke"].autocapture_sec, 8.0)
        self.assertGreaterEqual(SESSION_CONFIGS["weather_camera_tour"].autocapture_sec, 11.0)
        self.assertGreaterEqual(SESSION_CONFIGS["native_calm_sea"].autocapture_sec, 12.0)
        self.assertGreaterEqual(SESSION_CONFIGS["native_salvo_combat"].autocapture_sec, 12.0)
        self.assertGreaterEqual(SESSION_CONFIGS["native_island_grazing"].autocapture_sec, 12.0)
        for sid in ("metalfx_spatial_1", "metalfx_spatial_2", "metalfx_spatial_3", "metalfx_temporal_ui"):
            self.assertGreaterEqual(SESSION_CONFIGS[sid].autocapture_sec, 10.0)

        # Stub emitting MainMenu telemetry + 3x Ship_SailUp before Ship_E2E_Ready, then updated sea telemetry
        with tempfile.TemporaryDirectory(prefix="e2e_ready_stub_") as td:
            tmp = Path(td)
            res_dir = tmp / "Resources"
            (res_dir / "PROGRAM").mkdir(parents=True)
            (res_dir / "RESOURCE").mkdir(parents=True)
            (res_dir / "PROGRAM" / "seadogs.c").write_text("void Main() {}", encoding="utf-8")
            save_file = tmp / "save"
            save_file.write_bytes(b"SAVE")
            stub = tmp / "stub_ready.sh"
            stub.write_text(
                "#!/bin/sh\n"
                "echo 'CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26' >&2\n"
                "echo 'CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26' >&2\n"
                "echo 'CONTROL_TRACE map action=Ship_SailUp system_code=87 sdl_scancode=26' >&2\n"
                "cat <<'EOF' > \"$STORM_METAL_DEV_TELEMETRY\"\n"
                "{\"frame\": 1, \"camera\": {\"view\": [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1], \"worldOrigin\": [0,0,0]}}\n"
                "EOF\n"
                "sleep 0.6\n"
                "echo 'CONTROL_TRACE map action=Ship_E2E_Ready system_code=4294967295 sdl_scancode=-1' >&2\n"
                "cat <<'EOF' > \"$STORM_METAL_DEV_TELEMETRY\"\n"
                "{\"frame\": 42, \"camera\": {\"view\": [1,0,0,0,0,1,0,0,0,0,1,0,1,2,3,1], \"worldOrigin\": [10,0,20]}}\n"
                "EOF\n"
                "sleep 0.5\n"
                "exit 0\n",
                encoding="utf-8",
            )
            stub.chmod(0o755)
            out_dir = tmp / "out"
            with mock.patch("e2e_perf.runner.is_engine_running", return_value=(False, [])), \
                 mock.patch("e2e_perf.runner.resolve_resources_dir", return_value=res_dir), \
                 mock.patch("e2e_perf.runner.activate_app", return_value=True), \
                 mock.patch("e2e_perf.runner.HidDriver") as mock_hid, \
                 mock.patch("e2e_perf.runner.create_isolated_startup_root") as mock_iso:
                from e2e_perf.startup_root import create_isolated_startup_root as real_create

                mock_hid.return_value.__enter__.return_value = HidDriver(dry_run=True)
                mock_iso.side_effect = lambda **kw: real_create(
                    **{**kw, "save_source": save_file, "allow_synthetic_fallback": True}
                )
                run_live(
                    tier="1",
                    case_id="T1_F3_05_telemetry_camera_finite_during_reflection",
                    binary=stub,
                    out_dir=out_dir,
                )
            snaps = json.loads((out_dir / "sessions" / "native_calm_sea" / "telemetry-snapshots.json").read_text(encoding="utf-8"))
            self.assertGreaterEqual(len(snaps), 1)
            self.assertEqual(snaps[0]["frame"], 42)


class TestIteration3AdversarialProbes(unittest.TestCase):
    def test_probe_3a_zero_sea_draws_and_short_trace_never_fallback_to_perf_capture(self) -> None:
        good_md = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_good_extended.md")
        pacing_cases = [c for c in CASES if c.evaluator == "live_frame_pacing"]
        self.assertGreaterEqual(len(pacing_cases), 6)

        with tempfile.TemporaryDirectory(prefix="e2e_probe3a_") as td:
            tmp = Path(td)
            # 1. 50 frames all with sea_draws=0 -> warm_frames=0, cadence_ms=None
            zero_sea_rows = []
            for f in range(50):
                zero_sea_rows.append(f"frame,{f},100,1000,2,500,0,0,1024,0.1,0.0,,,,0,0,0")
                zero_sea_rows.append(f"command,{f},,,,,,,,,,{100.0 + f*0.008:.4f},{100.0 + f*0.008 + 0.003:.4f},4,,,")
            zero_sea_trace = parse_renderer_frames_csv(_write_trace_csv(tmp / "zero_sea.csv", zero_sea_rows), active_sea_only=True)
            self.assertEqual(zero_sea_trace["warm_frames"], 0)
            sids = {c.session_id for c in pacing_cases}
            sess_zero = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                    error_log="",
                    frame_trace=zero_sea_trace,
                    perf_capture=good_md,
                )
                for sid in sids
            }
            passed_zero = [c.id for c in pacing_cases if evaluate_case(c, sessions=sess_zero).passed]
            self.assertEqual(passed_zero, [], f"Zero-sea trace fell back to perf_capture: {passed_zero}")

            # 2. Short 5-frame trace + 960-frame perf_capture MUST fail instead of masking short trace
            short_trace = parse_renderer_frames_csv(FIXTURES_DIR / "renderer_frames_good.csv", active_sea_only=True)
            self.assertEqual(short_trace["warm_frames"], 5)
            sess_short = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                    error_log="",
                    frame_trace=short_trace,
                    perf_capture=good_md,
                )
                for sid in sids
            }
            passed_short = [c.id for c in pacing_cases if evaluate_case(c, sessions=sess_short).passed]
            self.assertEqual(passed_short, [], f"Short 5-frame trace hidden behind perf_capture: {passed_short}")

            # 3. Healthy 40-frame trace (slow seaWarmup cadence) + fast 130 FPS perf_capture uses perf_capture cleanly
            healthy_rows = []
            t = 100.0
            for f in range(40):
                dt = 0.025 if f < 10 else 0.0075
                healthy_rows.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                healthy_rows.append(f"command,{f},,,,,,,,,,{t:.4f},{t + 0.004:.4f},4,,,")
                t += dt
            healthy_trace = parse_renderer_frames_csv(_write_trace_csv(tmp / "healthy.csv", healthy_rows), active_sea_only=True)
            self.assertEqual(healthy_trace["warm_frames"], 40)
            res_calm = evaluate_case(
                next(c for c in pacing_cases if c.id == "T1_F1_06_native_2056x1329_calm_sea_frame_pacing"),
                sessions={
                    "native_calm_sea": SessionArtifacts(
                        session_id="native_calm_sea",
                        exit_code=0,
                        launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                        error_log="",
                        frame_trace=healthy_trace,
                        perf_capture=good_md,
                    )
                },
            )
            self.assertTrue(res_calm.passed, res_calm.failures)

    def test_probe_3b_3c_mid_voyage_sea_dropout_and_non_monotonic_completions(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e_probe3bc_") as td:
            tmp = Path(td)
            # Probe 3B: frames 0..4 loading, 5..39 active sea, frame 40 dropout (sea_draws=0), 41..79 active sea
            rows_3b = []
            for f in range(80):
                sea_draws = 0 if (f < 5 or f == 40) else 1
                sails = 16 if sea_draws else 0
                rows_3b.append(f"frame,{f},420,120000,3,1000,{sails},8,1024,0.1,0.0,,,,{sea_draws},0,6")
                rows_3b.append(f"command,{f},,,,,,,,,,{100.0 + f*0.007:.4f},{100.0 + f*0.007 + 0.003:.4f},4,,,")
            parsed_3b = parse_renderer_frames_csv(_write_trace_csv(tmp / "probe3b.csv", rows_3b), active_sea_only=True)
            self.assertEqual(parsed_3b["mid_sea_zero_frames"], 1)
            self.assertEqual(parsed_3b["warm_frames"], 74)
            res_3b = verify_metal_frame_trace(parsed_3b)
            self.assertFalse(res_3b.passed)
            self.assertTrue(any("mid-voyage sea_draws==0" in msg for msg in res_3b.failures), res_3b.failures)

            # Probe 3C: 29/60 non-monotonic GPU completions MUST fail verify_metal_frame_trace
            rows_3c = []
            for f in range(60):
                # Alternate backwards on 29 odd frames (1, 3, ..., 57)
                end_t = 100.0 + (f * 0.008) - (0.010 if (f % 2 == 1 and f < 59) else 0.0)
                start_t = end_t - 0.003
                rows_3c.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                rows_3c.append(f"command,{f},,,,,,,,,,{start_t:.4f},{end_t:.4f},4,,,")
            parsed_3c = parse_renderer_frames_csv(_write_trace_csv(tmp / "probe3c.csv", rows_3c), active_sea_only=True)
            self.assertEqual(parsed_3c["non_monotonic_completions"], 29)
            res_3c = verify_metal_frame_trace(parsed_3c)
            self.assertFalse(res_3c.passed)
            self.assertTrue(any("non_monotonic_completions" in msg for msg in res_3c.failures), res_3c.failures)

    def test_probe_3d_3f_idle_main_thread_and_mainmenu_sample_rejected(self) -> None:
        sample_cases = [c for c in CASES if c.evaluator == "live_sample_regression"]
        self.assertEqual(len(sample_cases), 16)
        baseline = load_baseline_hotspots()

        with tempfile.TemporaryDirectory(prefix="e2e_probe3df_") as td:
            tmp = Path(td)
            # Probe 3D: 200 samples 100% idle on Main Thread + 150 samples active on worker
            idle_sample_path = tmp / "idle_main.sample.txt"
            idle_sample_path.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    200 Thread_1001: Main Thread   DispatchQueue_<multiple>\n"
                "      200 start  (in dyld) + 100\n"
                "        200 __psynch_cvwait  (in libsystem_kernel.dylib) + 8\n"
                "    150 Thread_1002\n"
                "      150 _pthread_start  (in libsystem_pthread.dylib) + 136\n"
                "        150 MetalWorkerLoop  (in metal-engine) + 10\n",
                encoding="utf-8",
            )
            idle_sample = parse_sample_txt(idle_sample_path)
            self.assertEqual(idle_sample["main_thread_non_idle_samples"], 0)
            sess_idle = {
                "native_sample_profile": SessionArtifacts(
                    session_id="native_sample_profile",
                    exit_code=0,
                    launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                    error_log="",
                    sample_data=idle_sample,
                )
            }
            passed_idle = [c.id for c in sample_cases if evaluate_case(c, sessions=sess_idle, baseline_hotspots=baseline).passed]
            self.assertEqual(passed_idle, [], f"Idle Main Thread passed sample regressions: {passed_idle}")

            # Probe 3F: active Main Thread sample on MainMenu (sea_draws=0) + error.log failure
            active_menu_path = tmp / "active_menu.sample.txt"
            active_menu_path.write_text(
                "Process:         metal-engine [100]\n"
                "Call graph:\n"
                "    200 Thread_1001: Main Thread   DispatchQueue_<multiple>\n"
                "      200 start  (in dyld) + 100\n"
                "        200 MainMenu::Render()  (in metal-engine) + 10\n",
                encoding="utf-8",
            )
            active_menu_sample = parse_sample_txt(active_menu_path)
            zero_sea_rows = []
            for f in range(40):
                zero_sea_rows.append(f"frame,{f},100,1000,2,500,0,0,1024,0.1,0.0,,,,0,0,0")
                zero_sea_rows.append(f"command,{f},,,,,,,,,,{100.0 + f*0.008:.4f},{100.0 + f*0.008 + 0.003:.4f},4,,,")
            zero_sea_trace = parse_renderer_frames_csv(_write_trace_csv(tmp / "menu_only.csv", zero_sea_rows), active_sea_only=True)
            sess_menu = {
                "native_sample_profile": SessionArtifacts(
                    session_id="native_sample_profile",
                    exit_code=0,
                    launch_log="MainMenu running\n",
                    error_log="FATAL SCRIPT ERROR in seadogs.c\n",
                    frame_trace=zero_sea_trace,
                    sample_data=active_menu_sample,
                )
            }
            passed_menu = [c.id for c in sample_cases if evaluate_case(c, sessions=sess_menu, baseline_hotspots=baseline).passed]
            self.assertEqual(passed_menu, [], f"MainMenu-only capture passed sample regressions: {passed_menu}")

    def test_probe_3e_3g_3i_perf_capture_metalfx_and_bool_telemetry(self) -> None:
        # Probe 3E: 0.0 FPS / missing GPU perf-capture.md fails T1_F3_03, T1_F4_03, T1_F5_03, T1_F5_04
        with tempfile.TemporaryDirectory(prefix="e2e_probe3e_") as td:
            md_path = Path(td) / "zero_fps_no_gpu.md"
            md_path.write_text(
                "# Corsairs In-Game Perf Capture\n\n"
                "- Frames: **100** over **1.00 s**\n"
                "- Avg FPS: **0.0** | Avg frame: **0.00 ms**\n\n"
                "## Execute Entities (Top by Avg ms/frame)\n"
                "| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |\n"
                "| --- | ---: | ---: | ---: | ---: |\n"
                "| TOUCH | 1.0 | 0.100 | 0.200 | 1.0% |\n"
                "| SHIP | 1.0 | 0.100 | 0.200 | 1.0% |\n\n"
                "## Realize Entities (Top by Avg ms/frame)\n"
                "| Class | Calls/frame | Avg ms/frame | Max call (ms) | % of frame |\n"
                "| --- | ---: | ---: | ---: | ---: |\n"
                "| SEA | 1.0 | 0.100 | 0.200 | 1.0% |\n"
                "| ShipTracks | 1.0 | 0.100 | 0.200 | 1.0% |\n",
                encoding="utf-8",
            )
            parsed_zero = parse_perf_capture_md(md_path)
            for cid in (
                "T1_F3_03_sea_realize_perf_capture_budget",
                "T1_F4_03_touch_execute_perf_capture_budget",
                "T1_F5_03_shiptrack_perf_capture_budget",
                "T1_F5_04_shiptrack_full_sail_execute_stability",
            ):
                spec = next(c for c in CASES if c.id == cid)
                res = evaluate_case(
                    spec,
                    sessions={
                        spec.session_id: SessionArtifacts(
                            session_id=spec.session_id,
                            exit_code=0,
                            launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                            perf_capture=parsed_zero,
                        )
                    },
                )
                self.assertFalse(res.passed, f"{cid} passed with 0.0 FPS and missing GPU section")

        # Probe 3G: Temporal bogus failure string and Spatial+Temporal collision
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Temporal failed -> 2056x1329\n",
                expected_mode="temporal",
                require_temporal=True,
            ).passed
        )
        self.assertFalse(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Spatial mode 1: 1371x886 -> 2056x1329; HUD native\n"
                "[StormMetal] MetalFX Temporal: 1371x886 -> 2056x1329\n",
                expected_mode=1,
            ).passed
        )
        self.assertTrue(
            verify_launch_log_metalfx(
                "[StormMetal] MetalFX Temporal: 1371x886 -> 2056x1329; HUD native\n",
                expected_mode="temporal",
                require_temporal=True,
            ).passed
        )

        # Probe 3I: bool values in telemetry.json MUST be rejected
        bool_snap = [{"frame": 10, "camera": {"view": [True] * 16, "worldOrigin": [1.0, 2.0, 3.0]}}]
        self.assertFalse(verify_telemetry_json(bool_snap, require_finite=True).passed)
        self.assertFalse(verify_telemetry_json(bool_snap, require_finite=False).passed)

    def test_verify_gameplay_sync_contract(self) -> None:
        ok_proc = mock.Mock(
            returncode=0,
            stdout="Metal gameplay: 0 files pending; compiler ready\nInstalled Metal gameplay: 0 files pending\n",
            stderr="",
        )
        pending_proc = mock.Mock(
            returncode=0,
            stdout="Metal gameplay: 0 files pending; compiler build/stage pending\nInstalled Metal gameplay: 0 files pending\n",
            stderr="",
        )
        with mock.patch("e2e_perf.verifiers.subprocess.run", return_value=ok_proc):
            self.assertTrue(verify_gameplay_sync().passed)
        with mock.patch("e2e_perf.verifiers.subprocess.run", return_value=pending_proc):
            self.assertFalse(verify_gameplay_sync().passed)

    def test_iteration4_frame_pacing_rejects_broken_gpu_traces_and_bad_perf_capture(self) -> None:
        good_md = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_good_extended.md")
        pacing_cases = [c for c in CASES if c.evaluator == "live_frame_pacing"]
        self.assertGreaterEqual(len(pacing_cases), 6)
        sids = {c.session_id for c in pacing_cases}

        with tempfile.TemporaryDirectory(prefix="e2e_iter4_gpu_") as td:
            tmp = Path(td)

            # 1. status=5 incomplete GPU commands (20/60 frames) rejected both with & without perf_capture
            rows_status5 = []
            for f in range(60):
                rows_status5.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                st = 5 if f < 20 else 4
                t = 100.0 + f * 0.0075
                rows_status5.append(f"command,{f},,,,,,,,,,{t:.4f},{t + 0.003:.4f},{st},,,")
            tr_status5 = parse_renderer_frames_csv(_write_trace_csv(tmp / "status5.csv", rows_status5), active_sea_only=True)
            self.assertFalse(tr_status5["all_commands_completed"])
            for pc in (good_md, None):
                sess = {
                    sid: SessionArtifacts(
                        session_id=sid,
                        exit_code=0,
                        launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                        error_log="",
                        frame_trace=tr_status5,
                        perf_capture=pc,
                    )
                    for sid in sids
                }
                self.assertEqual([c.id for c in pacing_cases if evaluate_case(c, sessions=sess).passed], [])

            # 2. Sparse GPU commands (40/50 frames missing commands -> cadence count 9 < 30)
            rows_sparse = []
            for f in range(50):
                rows_sparse.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                if f < 10:
                    t = 100.0 + f * 0.0075
                    rows_sparse.append(f"command,{f},,,,,,,,,,{t:.4f},{t + 0.003:.4f},4,,,")
            tr_sparse = parse_renderer_frames_csv(_write_trace_csv(tmp / "sparse50.csv", rows_sparse), active_sea_only=True)
            self.assertEqual(len(tr_sparse["frames_missing_commands"]), 40)
            self.assertEqual(tr_sparse["cadence_ms"]["count"], 9)
            sess_sparse = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                    error_log="",
                    frame_trace=tr_sparse,
                    perf_capture=good_md,
                )
                for sid in sids
            }
            self.assertEqual([c.id for c in pacing_cases if evaluate_case(c, sessions=sess_sparse).passed], [])

            # 3. High non_monotonic_completions (29/60) rejected even with healthy perf_capture
            rows_nonmono = []
            for f in range(60):
                end_t = 100.0 + (f * 0.008) - (0.010 if (f % 2 == 1 and f < 59) else 0.0)
                start_t = end_t - 0.003
                rows_nonmono.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                rows_nonmono.append(f"command,{f},,,,,,,,,,{start_t:.4f},{end_t:.4f},4,,,")
            tr_nonmono = parse_renderer_frames_csv(_write_trace_csv(tmp / "nonmono60.csv", rows_nonmono), active_sea_only=True)
            self.assertEqual(tr_nonmono["non_monotonic_completions"], 29)
            sess_nonmono = {
                sid: SessionArtifacts(
                    session_id=sid,
                    exit_code=0,
                    launch_log="CONTROL_TRACE map action=Ship_E2E_Ready\n",
                    error_log="",
                    frame_trace=tr_nonmono,
                    perf_capture=good_md,
                )
                for sid in sids
            }
            self.assertEqual([c.id for c in pacing_cases if evaluate_case(c, sessions=sess_nonmono).passed], [])

            # 4. cadence["count"] < min_frames rejected directly
            synthetic_short_cadence = dict(tr_nonmono)
            synthetic_short_cadence["non_monotonic_completions"] = 0
            synthetic_short_cadence["cadence_ms"] = {
                "count": 12,
                "min": 7.0,
                "mean": 7.5,
                "median": 7.5,
                "p95": 8.0,
                "p99": 8.1,
                "max": 8.2,
                "fps": 133.3,
            }
            timing_sc, errs_sc = _select_frame_pacing_timing(
                SessionArtifacts(
                    session_id="native_calm_sea",
                    exit_code=0,
                    frame_trace=synthetic_short_cadence,
                    perf_capture=good_md,
                ),
                min_frames=30,
            )
            self.assertIsNone(timing_sc)
            self.assertTrue(errs_sc)

            # 5. perf_capture with avg_fps=0.0 or avg_ms=nan rejected in _select_frame_pacing_timing
            bad_pc = dict(good_md)
            bad_pc["avg_fps"] = 0.0
            timing_zero, errs_zero = _select_frame_pacing_timing(
                SessionArtifacts(session_id="native_calm_sea", exit_code=0, perf_capture=bad_pc),
                min_frames=30,
            )
            self.assertIsNone(timing_zero)
            self.assertTrue(errs_zero)

            nan_pc = dict(good_md)
            nan_pc["avg_ms"] = float("nan")
            timing_nan, errs_nan = _select_frame_pacing_timing(
                SessionArtifacts(session_id="native_calm_sea", exit_code=0, perf_capture=nan_pc),
                min_frames=30,
            )
            self.assertIsNone(timing_nan)
            self.assertTrue(errs_nan)

    def test_iteration4_verifiers_reject_nan_thresholds(self) -> None:
        good_md = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_good_extended.md")

        for field in ("p95_ms", "p99_ms"):
            bad = dict(good_md)
            bad[field] = float("nan")
            self.assertFalse(
                verify_perf_capture_md(bad, max_p95_ms=16.67, max_p99_ms=16.67).passed,
                f"{field}=nan silently passed verify_perf_capture_md",
            )

        bad_gpu = dict(good_md)
        bad_gpu["gpu"] = dict(good_md["gpu"])
        bad_gpu["gpu"]["avg_draws_per_frame"] = float("nan")
        self.assertFalse(verify_perf_capture_md(bad_gpu, require_gpu_draws=True).passed)

        bad_ent = dict(good_md)
        bad_ent["realize_entities"] = {"SEA": {"avg_ms_per_frame": float("nan")}}
        self.assertFalse(
            verify_perf_capture_md(
                bad_ent,
                entity_checks=[{"phase": "realize", "class": "SEA", "max_avg_ms": 2.0}],
            ).passed
        )

        with tempfile.TemporaryDirectory(prefix="e2e_nan_trace_") as td:
            rows = []
            for f in range(35):
                t = 100.0 + f * 0.0075
                rows.append(f"frame,{f},420,120000,3,1000,16,8,1024,0.1,0.0,,,,1,0,6")
                rows.append(f"command,{f},,,,,,,,,,{t:.4f},{t + 0.003:.4f},4,,,")
            base_trace = parse_renderer_frames_csv(_write_trace_csv(Path(td) / "ok.csv", rows), active_sea_only=True)
            self.assertTrue(verify_metal_frame_trace(base_trace, max_gpu_cmd_p95_ms=8.33).passed)

            for dist_key in ("gpu_union_ms", "cadence_ms", "frame_ms", "gpu_wait_ms", "draws"):
                bad_trace = dict(base_trace)
                bad_trace[dist_key] = {"count": 35, "min": 1.0, "mean": 1.0, "median": 1.0, "p95": float("nan"), "p99": 1.0, "max": 1.0, "fps": 1000.0}
                self.assertFalse(
                    verify_metal_frame_trace(
                        bad_trace,
                        max_gpu_cmd_p95_ms=8.33,
                        max_gpu_wait_p95_ms=1.0,
                        max_draws_p95=2000.0,
                    ).passed,
                    f"{dist_key}.p95=nan silently passed verify_metal_frame_trace",
                )

    def test_iteration4_run_live_session_terminates_child_on_hid_exception(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e_orphan_") as td:
            tmp = Path(td)
            res_dir = tmp / "Resources"
            (res_dir / "PROGRAM").mkdir(parents=True)
            (res_dir / "RESOURCE").mkdir(parents=True)
            (res_dir / "PROGRAM" / "seadogs.c").write_text("void Main() {}", encoding="utf-8")
            save_file = tmp / "save"
            save_file.write_bytes(b"SAVE")
            pid_file = tmp / "child.pid"

            stub = tmp / "stub_hang.sh"
            stub.write_text(
                "#!/bin/sh\n"
                f"echo $$ > {json.dumps(str(pid_file))}\n"
                "echo 'CONTROL_TRACE map action=Ship_E2E_Ready system_code=4294967295' >&2\n"
                "cat <<'EOF' > \"$STORM_METAL_DEV_TELEMETRY\"\n"
                "{\"frame\": 10, \"camera\": {\"view\": [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1], \"worldOrigin\": [1,2,3]}}\n"
                "EOF\n"
                "sleep 30\n",
                encoding="utf-8",
            )
            stub.chmod(0o755)

            out_dir = tmp / "out"
            with mock.patch("e2e_perf.runner.is_engine_running", return_value=(False, [])), \
                 mock.patch("e2e_perf.runner.resolve_resources_dir", return_value=res_dir), \
                 mock.patch("e2e_perf.runner.activate_app", return_value=True), \
                 mock.patch("e2e_perf.runner.HidDriver") as mock_hid, \
                 mock.patch("e2e_perf.runner.create_isolated_startup_root") as mock_iso:
                from e2e_perf.startup_root import create_isolated_startup_root as real_create

                mock_hid.return_value.__enter__.return_value.run_workload.side_effect = RuntimeError("Injected CoreGraphics failure")
                mock_iso.side_effect = lambda **kw: real_create(
                    **{**kw, "save_source": save_file, "allow_synthetic_fallback": True}
                )
                with self.assertRaises(RuntimeError):
                    run_live(
                        tier="1",
                        case_id="T1_F3_05_telemetry_camera_finite_during_reflection",
                        binary=stub,
                        out_dir=out_dir,
                    )

            self.assertTrue(pid_file.is_file())
            stub_pid = int(pid_file.read_text(encoding="utf-8").strip())
            with self.assertRaises(ProcessLookupError):
                os.kill(stub_pid, 0)

    def test_iteration4_build_launch_env_strips_ambient_storm_metal_vars(self) -> None:
        with create_isolated_startup_root(
            allow_synthetic_fallback=True,
            upscaling=0,
            modern_water=True,
            shadow_quality=1,
            antialiasing_mode=0,
            run_id="env_strip",
        ) as iso:
            ambient = {
                "PATH": "/usr/bin:/bin",
                "STORM_METAL_UPSCALING": "3",
                "STORM_METAL_MODERN_WATER": "0",
                "STORM_METAL_SHADOW_QUALITY": "0",
                "STORM_METAL_ANTIALIASING": "1",
                "STORM_METAL_AA_MODE": "3",
                "STORM_METAL_GPU_CAPTURE": "1",
                "DXVK_HUD": "fps",
            }
            native_env = iso.build_launch_env(upscaling_override=None, base_env=ambient)
            self.assertEqual(native_env["STORM_METAL_UPSCALING"], "0")
            self.assertEqual(native_env["STORM_METAL_MODERN_WATER"], "1")
            self.assertEqual(native_env["STORM_METAL_SHADOW_QUALITY"], "1")
            self.assertEqual(native_env["STORM_METAL_ANTIALIASING"], "0")
            self.assertEqual(native_env["STORM_METAL_AA_MODE"], "0")
            self.assertNotIn("STORM_METAL_GPU_CAPTURE", native_env)
            self.assertNotIn("DXVK_HUD", native_env)

            override_env = iso.build_launch_env(upscaling_override=2, base_env=ambient)
            self.assertEqual(override_env["STORM_METAL_UPSCALING"], "2")
            self.assertEqual(override_env["STORM_METAL_MODERN_WATER"], "1")
            self.assertEqual(override_env["STORM_METAL_SHADOW_QUALITY"], "1")

    def test_iteration4_dry_run_nonexistent_case_raises_and_exits_2(self) -> None:
        with self.assertRaises(ValueError):
            run_dry_run(case_id="NONEXISTENT_CASE", run_unittest=False)

        proc = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "e2e_perf" / "run_e2e.py"),
                "--dry-run",
                "--no-unittest",
                "--case",
                "NONEXISTENT_CASE",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 2, f"stdout={proc.stdout!r} stderr={proc.stderr!r}")



if __name__ == "__main__":
    unittest.main()
