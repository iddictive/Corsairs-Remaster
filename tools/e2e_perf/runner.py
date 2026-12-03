"""Execution engine for dry-run/self-test and live 4-tier opaque-box E2E runs."""

from __future__ import annotations

import json
import math
import shutil
import subprocess
import tempfile
import time
import unittest
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import (
    BASELINE_FRAME_TIMES_PATH,
    BASELINE_MEASUREMENTS_PATH,
    DEFAULT_E2E_OUT_ROOT,
    NATIVE_HEIGHT,
    NATIVE_WIDTH,
    __version__,
)
from .cases import CASES, TestCaseSpec, select_cases
from .hid_driver import WORKLOAD_SCRIPTS, HidDriver, activate_app
from .metrics import (
    compute_distribution,
    parse_frame_times_csv,
    parse_perf_capture_md,
    parse_renderer_frames_csv,
    parse_sample_txt,
)
from .startup_root import (
    IsolatedStartupRoot,
    create_isolated_startup_root,
    is_engine_running,
    resolve_default_binary,
    resolve_resources_dir,
    settings as graphics_settings,
)
from .verifiers import (
    VerificationResult,
    load_baseline_hotspots,
    verify_binary_codesign_and_deps,
    verify_control_trace,
    verify_error_log,
    verify_frame_pacing,
    verify_gameplay_sync,
    verify_launch_log_metalfx,
    verify_metal_frame_trace,
    verify_metal_graphics_env_precedence,
    verify_metal_graphics_legacy_upgrade_no_clobber,
    verify_metal_graphics_negative_inputs,
    verify_metal_graphics_resolution_matrix,
    verify_metal_graphics_temporal_schema,
    verify_metal_graphics_upscaling_schema,
    verify_perf_capture_md,
    verify_prepare_metal_inputs,
    verify_public_launcher_isolated,
    verify_renderer_consumer_probe,
    verify_sample_regressions,
    verify_target_save_present,
    verify_telemetry_json,
)

FIXTURES_DIR = Path(__file__).resolve().parent / "fixtures"
TESTS_DIR = Path(__file__).resolve().parent / "tests"


@dataclass(frozen=True)
class SessionConfig:
    session_id: str
    workload: str
    autocapture_sec: float = 6.0
    perf_stress: bool = False
    upscaling: int = 0
    antialiasing_mode: int = 0
    shadow_quality: int = 1
    dynamic_sky: bool = False
    capture_sample: bool = False
    sample_duration_s: int = 8
    timeout_s: float = 90.0
    upscaling_override: int | None = None
    extra_env: dict[str, str] = field(default_factory=dict)


def _resolve_temporal_session_upscaling() -> tuple[int, int | None, dict[str, str]]:
    """Probe metal_graphics_settings dynamically for Temporal MetalFX settings."""
    temporal_mode = getattr(graphics_settings, "TEMPORAL_UPSCALING_MODE", None)
    if isinstance(temporal_mode, int):
        return temporal_mode, temporal_mode, {}
    if graphics_settings.UPSCALING_MAX > 3:
        return graphics_settings.UPSCALING_MAX, graphics_settings.UPSCALING_MAX, {}
    # Not yet exposed in metal_graphics_settings; run with max valid mode without inventing env vars
    return graphics_settings.UPSCALING_MAX, graphics_settings.UPSCALING_MAX, {}


_TEMPORAL_UPSCALING, _TEMPORAL_OVERRIDE, _TEMPORAL_EXTRA_ENV = _resolve_temporal_session_upscaling()


SESSION_CONFIGS: dict[str, SessionConfig] = {
    "boot_smoke": SessionConfig(
        session_id="boot_smoke",
        workload="boot_smoke",
        autocapture_sec=8.0,
        timeout_s=60.0,
    ),
    "native_calm_sea": SessionConfig(
        session_id="native_calm_sea",
        workload="native_calm_sea",
        autocapture_sec=12.0,
        timeout_s=90.0,
    ),
    "native_salvo_combat": SessionConfig(
        session_id="native_salvo_combat",
        workload="native_salvo_combat",
        autocapture_sec=12.0,
        perf_stress=True,
        timeout_s=95.0,
    ),
    "native_island_grazing": SessionConfig(
        session_id="native_island_grazing",
        workload="native_island_grazing",
        autocapture_sec=13.0,
        timeout_s=90.0,
    ),
    "native_sample_profile": SessionConfig(
        session_id="native_sample_profile",
        workload="native_salvo_combat",
        autocapture_sec=13.0,
        perf_stress=True,
        capture_sample=True,
        sample_duration_s=8,
        timeout_s=110.0,
    ),
    "native_2056_msaa4_shadow2": SessionConfig(
        session_id="native_2056_msaa4_shadow2",
        workload="native_calm_sea",
        autocapture_sec=12.0,
        antialiasing_mode=2,
        shadow_quality=2,
        timeout_s=90.0,
    ),
    "metalfx_spatial_1": SessionConfig(
        session_id="metalfx_spatial_1",
        workload="native_calm_sea",
        autocapture_sec=12.0,
        upscaling=1,
        upscaling_override=1,
        timeout_s=90.0,
    ),
    "metalfx_spatial_2": SessionConfig(
        session_id="metalfx_spatial_2",
        workload="native_calm_sea",
        autocapture_sec=12.0,
        upscaling=2,
        upscaling_override=2,
        timeout_s=90.0,
    ),
    "metalfx_spatial_3": SessionConfig(
        session_id="metalfx_spatial_3",
        workload="native_calm_sea",
        autocapture_sec=12.0,
        upscaling=3,
        upscaling_override=3,
        dynamic_sky=True,
        timeout_s=90.0,
    ),
    "metalfx_temporal_ui": SessionConfig(
        session_id="metalfx_temporal_ui",
        workload="native_salvo_combat",
        autocapture_sec=12.0,
        perf_stress=True,
        upscaling=_TEMPORAL_UPSCALING,
        upscaling_override=_TEMPORAL_OVERRIDE,
        extra_env=dict(_TEMPORAL_EXTRA_ENV),
        timeout_s=90.0,
    ),
    "weather_camera_tour": SessionConfig(
        session_id="weather_camera_tour",
        workload="weather_camera_tour",
        autocapture_sec=12.0,
        dynamic_sky=True,
        timeout_s=90.0,
    ),
}


@dataclass
class SessionArtifacts:
    session_id: str
    exit_code: int
    launch_log: str = ""
    error_log: str = ""
    frame_trace: dict[str, Any] | None = None
    frame_trace_error: str | None = None
    perf_capture: dict[str, Any] | None = None
    sample_data: dict[str, Any] | None = None
    telemetry_snapshots: list[dict[str, Any]] = field(default_factory=list)
    error_message: str | None = None


def _eval_measurements_json_parity() -> VerificationResult:
    if not BASELINE_MEASUREMENTS_PATH.is_file() or not BASELINE_FRAME_TIMES_PATH.is_file():
        return VerificationResult(
            passed=False,
            summary="missing baseline measurements.json or frame-times.csv",
            failures=["missing baseline evidence files"],
        )
    recorded = json.loads(BASELINE_MEASUREMENTS_PATH.read_text(encoding="utf-8"))
    failures: list[str] = []
    for scene in ("dawn-preserved-weather", "night-legacy-weather", "day-legacy-weather"):
        for version in ("before", "after"):
            expected = recorded["measurements"][scene][version]["all"]
            computed = parse_frame_times_csv(BASELINE_FRAME_TIMES_PATH, scene=scene, version=version)
            if computed["count"] != expected["frames"]:
                failures.append(f"{scene}/{version} frame count {computed['count']} != {expected['frames']}")
            if abs(computed["mean"] - expected["mean_ms"]) > 1e-3:
                failures.append(f"{scene}/{version} mean {computed['mean']} != {expected['mean_ms']}")
            if abs(computed["median"] - expected["median_ms"]) > 1e-3:
                failures.append(f"{scene}/{version} median {computed['median']} != {expected['median_ms']}")
            if abs(computed["p95"] - expected["p95_ms"]) > 1e-3:
                failures.append(f"{scene}/{version} p95 {computed['p95']} != {expected['p95_ms']}")
            if abs(computed["p99"] - expected["p99_ms"]) > 1e-3:
                failures.append(f"{scene}/{version} p99 {computed['p99']} != {expected['p99_ms']}")
            if computed["frames_at_least_20ms"] != expected["frames_at_least_20ms"]:
                failures.append(
                    f"{scene}/{version} >=20ms {computed['frames_at_least_20ms']} != {expected['frames_at_least_20ms']}"
                )
    return VerificationResult(
        passed=len(failures) == 0,
        summary="nearest-rank distribution matches measurements.json across all 6 scene/version populations"
        if not failures
        else "; ".join(failures),
        failures=failures,
    )


def _eval_isolated_startup_root_assembly() -> VerificationResult:
    failures: list[str] = []
    with create_isolated_startup_root(
        upscaling=0,
        resolution=4,
        width=NATIVE_WIDTH,
        height=NATIVE_HEIGHT,
        allow_synthetic_fallback=True,
        run_id="dryrun",
    ) as iso:
        root = iso.root
        if not iso.seadogs_wrapper.is_file() or "E2E_AutoLoadBoot" not in iso.seadogs_wrapper.read_text(errors="replace"):
            failures.append("temp seadogs.c missing E2E_AutoLoadBoot wrapper")
        if iso.seadogs_wrapper.is_symlink():
            failures.append("temp seadogs.c must be a real file, not a symlink to app bundle")
        if not iso.save_file.is_file() or iso.save_file.parent.name != "e2e":
            failures.append("ASCII SAVE/e2e/puertorico_sea copy missing")
        ini = (root / "engine.ini").read_text(encoding="utf-8")
        for expected in ("screen_x = 2056", "screen_y = 1329", "max_fps = 120", "run_in_background = 1", "vsync = 1"):
            if expected not in ini:
                failures.append(f"isolated engine.ini missing {expected!r}")
        env = iso.build_launch_env(autocapture_sec=5.0, perf_exit=True)
        if env.get("STORM_QUIET_CLIENT") != "0" or env.get("STORM_METAL_PROFILE") != "1":
            failures.append("launch env missing STORM_QUIET_CLIENT=0 / STORM_METAL_PROFILE=1")
        if env.get("STORM_USERDATA") != str(iso.userdata_dir.resolve()):
            failures.append("STORM_USERDATA not pointed at isolated temp userdata")
        if iso.frame_trace_path.exists():
            failures.append("STORM_METAL_FRAME_TRACE path must not pre-exist (fopen wx)")
        # Exercise HidDriver dry-run
        with HidDriver(dry_run=True) as hid:
            hid.run_workload(WORKLOAD_SCRIPTS["native_calm_sea"])
            if not hid.events_log:
                failures.append("HidDriver dry-run logged zero events")
        saved_path = root
    if saved_path.exists():
        failures.append(f"temp startup root failed to clean up: {saved_path}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary="isolated temp startup root & HID dry-run verified and cleaned up"
        if not failures
        else "; ".join(failures),
        failures=failures,
    )


def _eval_negative_case(spec: TestCaseSpec) -> VerificationResult:
    ev = spec.evaluator
    p = spec.params
    if ev == "negative_frame_pacing_reject":
        dist = {
            "mean": p.get("mean_ms", 12.2),
            "fps": 1000.0 / p.get("mean_ms", 12.2),
            "p95": p.get("p95_ms", p.get("mean_ms", 12.2)),
            "p99": p.get("p99_ms", p.get("mean_ms", 12.2)),
        }
        res = verify_frame_pacing(
            dist,
            max_mean_ms=p.get("max_mean_ms"),
            min_fps=p.get("min_fps"),
            max_p95_ms=p.get("max_p95_ms"),
            max_p99_ms=p.get("max_p99_ms"),
        )
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary=f"correctly rejected bad pacing ({res.failures[0]})" if ok else "failed to reject bad pacing",
            failures=[] if ok else ["verifier accepted out-of-budget frame pacing"],
        )

    if ev == "negative_empty_nan_timings":
        rejected = 0
        for bad in ([], [8.0, float("nan")], [8.0, float("inf")]):
            try:
                compute_distribution(bad)
            except ValueError:
                rejected += 1
        ok = rejected == 3
        return VerificationResult(
            passed=ok,
            summary="rejected empty, NaN, and Inf timing vectors" if ok else "failed to reject empty/NaN/Inf",
            failures=[] if ok else ["compute_distribution accepted invalid inputs"],
        )

    if ev == "negative_bad_gpu_command":
        kind = p.get("kind", "status_5")
        fixture = FIXTURES_DIR / (
            "renderer_frames_bad_status.csv" if kind == "status_5" else "renderer_frames_inverted_ts.csv"
        )
        parsed = parse_renderer_frames_csv(fixture, warmup=0, strict=False)
        res = verify_metal_frame_trace(parsed)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary=f"correctly rejected {kind}: {res.failures}" if ok else f"accepted invalid {kind}",
            failures=[] if ok else [f"accepted invalid command trace ({kind})"],
        )

    if ev == "negative_bad_csv_header":
        with tempfile.TemporaryDirectory(prefix="e2e_badhdr_") as td:
            bad_csv = Path(td) / "bad.csv"
            bad_csv.write_text("wrong,header,cols\n1,2,3\n", encoding="utf-8")
            try:
                parse_renderer_frames_csv(bad_csv)
            except ValueError:
                return VerificationResult(passed=True, summary="correctly rejected malformed CSV header")
            return VerificationResult(
                passed=False,
                summary="accepted malformed CSV header",
                failures=["parse_renderer_frames_csv accepted malformed header"],
            )

    if ev == "negative_perf_zero_draws":
        parsed = parse_perf_capture_md(FIXTURES_DIR / "perf_capture_zero_draws.md")
        res = verify_perf_capture_md(parsed, check_zero_draws_anomaly=True)
        ok = not res.passed and parsed["draws_zero_anomaly"] is True
        return VerificationResult(
            passed=ok,
            summary="correctly detected Avg draws/frame == 0.0 anomaly" if ok else "missed zero-draws anomaly",
            failures=[] if ok else ["missed zero-draws anomaly"],
        )

    if ev == "negative_missing_scene_passes":
        zero_key = p["zero_key"]
        fixture = FIXTURES_DIR / "renderer_frames_good.csv"
        parsed = parse_renderer_frames_csv(fixture, warmup=0)
        parsed["pass_minima"][zero_key] = 0
        res = verify_metal_frame_trace(parsed, min_sea_draws=1, min_sails=1, min_sky_current=1)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary=f"correctly rejected {zero_key} == 0" if ok else f"accepted {zero_key} == 0",
            failures=[] if ok else [f"accepted {zero_key} == 0"],
        )

    if ev == "negative_sample_regression":
        sym = p["symbol"]
        parsed = parse_sample_txt(FIXTURES_DIR / "sample_regressed.txt")
        baseline = load_baseline_hotspots()
        metric = "all_threads_first_hit" if sym in ("convex::clip", "storm_ship_laser::linearSplit") else (
            "all_threads_self" if sym == "_platform_memmove" else "main_pct"
        )
        res = verify_sample_regressions(
            parsed,
            baseline,
            [{"symbol": sym, "metric": metric, "max_ratio_of_baseline": 0.70, "max_abs": 10.0}],
        )
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary=f"correctly rejected regressed {sym}" if ok else f"accepted regressed {sym}",
            failures=[] if ok else [f"accepted regressed {sym}"],
        )

    if ev == "negative_sample_recursive_dedup":
        parsed = parse_sample_txt(FIXTURES_DIR / "sample_recursive.txt")
        sailors_cnt = parsed["hotspots"]["Sailors::Realize"]["main_first_hit"]
        # Root call has 40 samples and recursively calls itself for 20; first-hit MUST be 40, not 60.
        ok = sailors_cnt == 40
        return VerificationResult(
            passed=ok,
            summary=f"first-hit recursive count == {sailors_cnt} (expected 40, not 60)",
            failures=[] if ok else [f"recursive double-count bug: got {sailors_cnt}, expected 40"],
        )

    if ev == "negative_nan_camera":
        bad_snap = {
            "frame": 12,
            "camera": {
                "view": [1.0] * 15 + [float("nan")],
                "worldOrigin": [10.0, 20.0, 30.0],
            },
        }
        res = verify_telemetry_json([bad_snap], require_finite=True)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary="correctly rejected NaN camera telemetry" if ok else "accepted NaN camera telemetry",
            failures=[] if ok else ["accepted NaN camera telemetry"],
        )

    if ev == "negative_error_log_reject":
        err_text = (FIXTURES_DIR / "error_log_unexpected.txt").read_text(encoding="utf-8")
        res = verify_error_log(err_text, allow_preexisting_lightning_warning=True)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary="correctly rejected unexpected error.log entry",
            failures=[] if ok else ["accepted unexpected error.log line"],
        )

    if ev == "negative_error_log_lightning_allow":
        err_text = (
            "COMPILE ERROR in seadogs.c(167477): Load warning - variable: 'fLightningScaleX' not found\n"
            "COMPILE ERROR in seadogs.c(167478): Load warning - variable: 'fLightningScaleY' not found\n"
        )
        res = verify_error_log(err_text, allow_preexisting_lightning_warning=True)
        return VerificationResult(
            passed=res.passed,
            summary="allowed documented fLightningScaleX/Y warning only",
            failures=res.failures,
        )

    if ev == "negative_missing_control_trace":
        trace_text = (FIXTURES_DIR / "control_trace_partial.log").read_text(encoding="utf-8")
        res = verify_control_trace(trace_text, required_actions=["Ship_SailUp", "Ship_Fire"])
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary="correctly rejected missing Ship_Fire CONTROL_TRACE transition",
            failures=[] if ok else ["accepted incomplete CONTROL_TRACE"],
        )

    if ev == "negative_metalfx_unavailable":
        log_text = "[StormMetal] MetalFX unavailable; retaining Native rendering\n"
        res = verify_launch_log_metalfx(log_text, expected_mode=1)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary="correctly rejected MetalFX unavailable fallback",
            failures=[] if ok else ["accepted MetalFX unavailable fallback"],
        )

    if ev == "negative_metalfx_encoding_fail":
        log_text = (
            "[StormMetal] MetalFX Spatial mode 1: 1371x886 -> 2056x1329; HUD native\n"
            "[StormMetal] MetalFX encoding failed\n"
        )
        res = verify_launch_log_metalfx(log_text, expected_mode=1)
        ok = not res.passed
        return VerificationResult(
            passed=ok,
            summary="correctly rejected MetalFX encoding failure",
            failures=[] if ok else ["accepted MetalFX encoding failure"],
        )

    return VerificationResult(
        passed=False,
        summary=f"unknown negative evaluator {ev!r}",
        failures=[f"unknown negative evaluator {ev!r}"],
    )


def _is_sea_ready_logged(compile_txt: str, launch_txt: str) -> bool:
    """Return True strictly when post-OnLoad() sea readiness markers are observed."""
    return (
        "E2E_SEA_READY" in compile_txt
        or "E2E_SEA_READY" in launch_txt
        or "CONTROL_TRACE map action=Ship_E2E_Ready" in launch_txt
    )


def _perf_capture_to_timing(perf_capture: dict[str, Any]) -> tuple[dict[str, Any] | None, list[str]]:
    if perf_capture.get("draws_zero_anomaly"):
        return None, ["perf-capture.md GPU section shows Avg draws/frame == 0.0 with GPU samples > 0"]
    avg_fps_raw = perf_capture.get("avg_fps")
    avg_ms_raw = perf_capture.get("avg_ms")
    try:
        avg_fps = float(avg_fps_raw) if avg_fps_raw is not None else 0.0
        avg_ms = float(avg_ms_raw) if avg_ms_raw is not None else 0.0
    except (TypeError, ValueError):
        return None, [f"perf-capture.md non-numeric avg_fps={avg_fps_raw!r} avg_ms={avg_ms_raw!r}"]
    if not (math.isfinite(avg_fps) and avg_fps > 0.0 and math.isfinite(avg_ms) and avg_ms > 0.0):
        return None, [f"perf-capture.md invalid avg_fps {avg_fps!r} or avg_ms {avg_ms!r} <= 0.0"]
    return (
        {
            "count": perf_capture["frames"],
            "mean": avg_ms,
            "fps": avg_fps,
            "p95": perf_capture.get("p95_ms"),
            "p99": perf_capture.get("p99_ms"),
        },
        [],
    )


def _select_frame_pacing_timing(
    art: SessionArtifacts,
    min_frames: int = 30,
) -> tuple[dict[str, Any] | None, list[str]]:
    """Select active sea-window timing distribution without masking broken traces."""
    if art.frame_trace is not None:
        warm_frames = int(art.frame_trace.get("warm_frames", 0))
        cadence = art.frame_trace.get("cadence_ms")
        if warm_frames == 0:
            return None, ["no active sea frames (sea_draws==0)"]
        if not art.frame_trace.get("all_commands_completed", False):
            return None, [
                f"incomplete/failed GPU commands: {art.frame_trace.get('failed_commands', [])[:3]}"
            ]
        missing_cmds = art.frame_trace.get("frames_missing_commands", [])
        if len(missing_cmds) > 0:
            return None, [
                f"{len(missing_cmds)} frames missing GPU commands in renderer-frames.csv"
            ]
        non_mono = int(art.frame_trace.get("non_monotonic_completions", 0))
        mono_limit = max(2, warm_frames // 20)
        if non_mono > mono_limit:
            return None, [
                f"non_monotonic_completions {non_mono} exceeds max_non_monotonic_completions={mono_limit}"
            ]
        if cadence is None:
            return None, ["missing GPU command cadence in renderer-frames.csv"]
        if warm_frames < min_frames:
            return None, [f"renderer-frames.csv warm_frames {warm_frames} < min_frames {min_frames}"]
        if int(cadence.get("count", 0)) < min_frames:
            return None, [
                f"renderer-frames.csv cadence_ms count {cadence.get('count', 0)} < min_frames {min_frames}"
            ]
        if int(art.frame_trace.get("mid_sea_zero_frames", 0)) > 0:
            return None, [
                f"mid-voyage sea_draws==0 dropout frames {art.frame_trace['mid_sea_zero_frames']} > 0"
            ]
        if art.perf_capture is not None:
            timing, err = _perf_capture_to_timing(art.perf_capture)
            if err:
                return None, err
            if (
                art.perf_capture.get("p95_ms") is not None
                and art.perf_capture.get("p99_ms") is not None
            ):
                return timing, []
        return cadence, []

    if art.frame_trace_error:
        return None, [art.frame_trace_error]
    if art.perf_capture is not None:
        return _perf_capture_to_timing(art.perf_capture)
    return None, ["missing timing distribution (no renderer-frames.csv or perf-capture.md)"]


def evaluate_case(
    spec: TestCaseSpec,
    *,
    sessions: dict[str, SessionArtifacts],
    binary: Path | None = None,
    baseline_hotspots: dict[str, Any] | None = None,
) -> VerificationResult:
    """Evaluate any TestCaseSpec against static/isolated checks or live session artifacts."""
    ev = spec.evaluator

    # Static / isolated / negative evaluators
    if ev == "prepare_metal_inputs":
        return verify_prepare_metal_inputs()
    if ev == "gameplay_sync":
        return verify_gameplay_sync()
    if ev == "renderer_consumer_probe":
        return verify_renderer_consumer_probe()
    if ev == "binary_codesign_and_deps":
        resolved = resolve_default_binary(binary)
        if resolved is None:
            return VerificationResult(passed=False, summary="metal-engine binary not found", failures=["binary missing"])
        return verify_binary_codesign_and_deps(resolved)
    if ev == "target_save_present":
        return verify_target_save_present()
    if ev == "measurements_json_parity":
        return _eval_measurements_json_parity()
    if ev == "metal_graphics_resolution_matrix":
        return verify_metal_graphics_resolution_matrix()
    if ev == "metal_graphics_upscaling_schema":
        return verify_metal_graphics_upscaling_schema()
    if ev == "metal_graphics_temporal_schema":
        return verify_metal_graphics_temporal_schema()
    if ev == "metal_graphics_negative_inputs":
        return verify_metal_graphics_negative_inputs()
    if ev == "metal_graphics_legacy_upgrade":
        return verify_metal_graphics_legacy_upgrade_no_clobber()
    if ev == "metal_graphics_env_precedence":
        return verify_metal_graphics_env_precedence()
    if ev == "public_launcher_isolated":
        return verify_public_launcher_isolated()
    if ev == "isolated_startup_root_assembly":
        return _eval_isolated_startup_root_assembly()
    if ev.startswith("negative_"):
        return _eval_negative_case(spec)

    # Live session evaluators
    art = sessions.get(spec.session_id)
    if art is None:
        return VerificationResult(
            passed=False,
            summary=f"missing live session artifacts for {spec.session_id}",
            failures=[f"missing live session artifacts for {spec.session_id}"],
        )
    if art.error_message:
        return VerificationResult(
            passed=False,
            summary=f"session {spec.session_id} failed: {art.error_message}",
            failures=[art.error_message],
        )
    if art.exit_code != 0:
        return VerificationResult(
            passed=False,
            summary=f"session {spec.session_id} exited {art.exit_code}",
            failures=[f"non-zero engine exit code {art.exit_code}"],
        )

    p = spec.params
    if ev == "live_frame_pacing":
        min_frames = p.get("min_frames", 30)
        timing, timing_failures = _select_frame_pacing_timing(art, min_frames=min_frames)
        if timing_failures:
            return VerificationResult(
                passed=False,
                summary=timing_failures[0],
                failures=timing_failures,
            )
        return verify_frame_pacing(
            timing,
            max_mean_ms=p.get("max_mean_ms"),
            min_fps=p.get("min_fps"),
            max_p95_ms=p.get("max_p95_ms"),
            max_p99_ms=p.get("max_p99_ms"),
            min_frames=min_frames,
        )

    if ev == "live_metal_trace":
        if art.frame_trace is None:
            reason = art.frame_trace_error or "missing renderer-frames.csv"
            return VerificationResult(passed=False, summary=reason, failures=[reason])
        return verify_metal_frame_trace(
            art.frame_trace,
            min_sea_draws=p.get("min_sea_draws", 1),
            min_sails=p.get("min_sails", 1),
            min_sky_current=p.get("min_sky_current", 0),
            min_animated=p.get("min_animated", 0),
            min_frames=p.get("min_frames", 30),
            max_missing_commands=p.get("max_missing_commands", 0),
            require_cadence=p.get("require_cadence", True),
            max_gpu_cmd_p95_ms=p.get("max_gpu_cmd_p95_ms"),
            max_gpu_wait_p95_ms=p.get("max_gpu_wait_p95_ms"),
            max_drawable_wait_p95_ms=p.get("max_drawable_wait_p95_ms"),
            max_buffers_p95=p.get("max_buffers_p95"),
            max_upload_bytes_p95=p.get("max_upload_bytes_p95"),
            max_draws_p95=p.get("max_draws_p95"),
        )

    if ev == "live_perf_capture":
        if art.perf_capture is None:
            return VerificationResult(passed=False, summary="missing perf-capture.md", failures=["missing perf-capture.md"])
        return verify_perf_capture_md(
            art.perf_capture,
            max_avg_ms=p.get("max_avg_ms"),
            min_fps=p.get("min_fps"),
            max_p95_ms=p.get("max_p95_ms"),
            max_p99_ms=p.get("max_p99_ms"),
            min_frames=p.get("min_frames", 30),
            check_zero_draws_anomaly=p.get("check_zero_draws_anomaly", True),
            require_gpu_draws=p.get("require_gpu_draws", False),
            entity_checks=p.get("entity_checks", ()),
        )

    if ev == "live_sample_regression":
        if art.sample_data is None:
            return VerificationResult(passed=False, summary="missing .sample.txt", failures=["missing .sample.txt"])
        sub_failures: list[str] = []
        if not art.launch_log.strip():
            sub_failures.append("empty launch.log: engine produced no runtime output")
        err_res = verify_error_log(art.error_log, allow_preexisting_lightning_warning=True)
        if not err_res.passed:
            sub_failures.extend(err_res.failures)
        if art.frame_trace is not None:
            warm = int(art.frame_trace.get("warm_frames", 0))
            sea_min = int(art.frame_trace.get("pass_minima", {}).get("sea_draws", 0))
            if warm < 30:
                sub_failures.append(f"frame_trace warm_frames {warm} < 30 during sample capture")
            if sea_min < 1:
                sub_failures.append(f"frame_trace sea_draws min {sea_min} < 1 (MainMenu-only sample)")
        elif art.frame_trace_error:
            sub_failures.append(art.frame_trace_error)
        res = verify_sample_regressions(
            art.sample_data,
            baseline_hotspots,
            p.get("checks", ()),
            min_main_samples=p.get("min_main_samples", 100),
            min_non_idle_samples=p.get("min_non_idle_samples", 100),
            min_main_non_idle_samples=p.get("min_main_non_idle_samples", 50),
        )
        if not res.passed:
            sub_failures.extend(res.failures)
        return VerificationResult(
            passed=len(sub_failures) == 0,
            summary=res.summary if not sub_failures else "; ".join(sub_failures),
            metrics=res.metrics,
            failures=sub_failures,
        )

    if ev == "live_telemetry_camera":
        return verify_telemetry_json(
            art.telemetry_snapshots,
            require_finite=p.get("require_finite", True),
            require_camera_delta=p.get("require_camera_delta", False),
        )

    if ev == "live_control_trace":
        return verify_control_trace(art.launch_log, required_actions=p.get("required_actions", ()))

    if ev == "live_error_log":
        if not art.launch_log.strip():
            return VerificationResult(
                passed=False,
                summary="empty launch.log: engine produced no runtime output",
                failures=["empty launch.log: engine produced no runtime output"],
            )
        return verify_error_log(art.error_log, allow_preexisting_lightning_warning=True)

    if ev == "live_metalfx_log":
        res = verify_launch_log_metalfx(
            art.launch_log,
            expected_mode=p["expected_mode"],
            require_temporal=p.get("require_temporal", False),
        )
        sub_failures = list(res.failures)
        for extra in p.get("additional_mode_checks", ()):
            extra_sid = extra["session_id"]
            extra_art = sessions.get(extra_sid)
            if extra_art is None:
                sub_failures.append(f"missing live session artifacts for {extra_sid}")
            elif extra_art.error_message:
                sub_failures.append(f"session {extra_sid} failed: {extra_art.error_message}")
            elif extra_art.exit_code != 0:
                sub_failures.append(f"session {extra_sid} exited {extra_art.exit_code}")
            else:
                extra_res = verify_launch_log_metalfx(
                    extra_art.launch_log,
                    expected_mode=extra["expected_mode"],
                    require_temporal=extra.get("require_temporal", False),
                )
                if not extra_res.passed:
                    sub_failures.extend(f"[{extra_sid}] {f}" for f in extra_res.failures)
        return VerificationResult(
            passed=len(sub_failures) == 0,
            summary=res.summary if not sub_failures else "; ".join(sub_failures),
            metrics=res.metrics,
            failures=sub_failures,
        )

    if ev == "live_scenario_composite":
        sub_failures: list[str] = []
        sub_metrics: dict[str, Any] = {}
        if not art.launch_log.strip():
            sub_failures.append("empty launch.log: engine produced no runtime output")
        # Error log always checked
        err_res = verify_error_log(art.error_log, allow_preexisting_lightning_warning=True)
        if not err_res.passed:
            sub_failures.extend(err_res.failures)
        if art.frame_trace is None:
            sub_failures.append(art.frame_trace_error or "missing renderer-frames.csv")
        else:
            tr_res = verify_metal_frame_trace(
                art.frame_trace,
                min_sea_draws=p.get("min_sea_draws", 1),
                min_sails=p.get("min_sails", 1),
                min_sky_current=p.get("min_sky_current", 0),
                min_frames=p.get("min_frames", 30),
                max_missing_commands=p.get("max_missing_commands", 0),
                require_cadence=p.get("require_cadence", True),
                max_buffers_p95=p.get("max_buffers_p95"),
            )
            sub_metrics["trace"] = tr_res.metrics
            if not tr_res.passed:
                sub_failures.extend(tr_res.failures)
        if any(k in p for k in ("max_mean_ms", "min_fps", "max_p95_ms", "max_p99_ms")):
            min_frames = p.get("min_frames", 30)
            timing, timing_failures = _select_frame_pacing_timing(art, min_frames=min_frames)
            if timing_failures:
                sub_failures.extend(timing_failures)
            else:
                fp_res = verify_frame_pacing(
                    timing,
                    max_mean_ms=p.get("max_mean_ms"),
                    min_fps=p.get("min_fps"),
                    max_p95_ms=p.get("max_p95_ms"),
                    max_p99_ms=p.get("max_p99_ms"),
                    min_frames=min_frames,
                )
                sub_metrics["pacing"] = fp_res.metrics
                if not fp_res.passed:
                    sub_failures.extend(fp_res.failures)
        if p.get("required_actions"):
            ct_res = verify_control_trace(art.launch_log, required_actions=p["required_actions"])
            if not ct_res.passed:
                sub_failures.extend(ct_res.failures)
        if p.get("require_finite", True) or p.get("require_camera_delta"):
            tel_res = verify_telemetry_json(
                art.telemetry_snapshots,
                require_finite=p.get("require_finite", True),
                require_camera_delta=p.get("require_camera_delta", False),
            )
            sub_metrics["telemetry"] = tel_res.metrics
            if not tel_res.passed:
                sub_failures.extend(tel_res.failures)
        if "expected_metalfx_mode" in p:
            mfx_res = verify_launch_log_metalfx(
                art.launch_log,
                expected_mode=p["expected_metalfx_mode"],
                require_temporal=p.get("require_temporal", False),
            )
            sub_metrics["metalfx"] = mfx_res.metrics
            if not mfx_res.passed:
                sub_failures.extend(mfx_res.failures)
        if "parity_baseline_session" in p:
            base_sid = p["parity_baseline_session"]
            base_art = sessions.get(base_sid)
            if base_art is None:
                sub_failures.append(f"missing parity baseline session {base_sid}")
            elif base_art.error_message:
                sub_failures.append(f"parity baseline {base_sid} failed: {base_art.error_message}")
            elif base_art.exit_code != 0:
                sub_failures.append(f"parity baseline {base_sid} exited {base_art.exit_code}")
            else:
                base_mfx = verify_launch_log_metalfx(
                    base_art.launch_log,
                    expected_mode=p.get("parity_baseline_mode", 0),
                )
                if not base_mfx.passed:
                    sub_failures.extend(f"[{base_sid}] {f}" for f in base_mfx.failures)
                if base_art.frame_trace is None:
                    sub_failures.append(f"[{base_sid}] {base_art.frame_trace_error or 'missing renderer-frames.csv'}")
                else:
                    base_tr = verify_metal_frame_trace(
                        base_art.frame_trace,
                        min_sea_draws=p.get("min_sea_draws", 1),
                        min_sails=p.get("min_sails", 1),
                        min_sky_current=0,
                        min_frames=p.get("min_frames", 30),
                        max_missing_commands=p.get("max_missing_commands", 0),
                        require_cadence=p.get("require_cadence", True),
                    )
                    if not base_tr.passed:
                        sub_failures.extend(f"[{base_sid}] {f}" for f in base_tr.failures)
                base_err = verify_error_log(base_art.error_log, allow_preexisting_lightning_warning=True)
                if not base_err.passed:
                    sub_failures.extend(f"[{base_sid}] {f}" for f in base_err.failures)
        return VerificationResult(
            passed=len(sub_failures) == 0,
            summary=f"composite({spec.session_id}) passed" if not sub_failures else "; ".join(sub_failures),
            metrics=sub_metrics,
            failures=sub_failures,
        )

    return VerificationResult(
        passed=False,
        summary=f"unknown evaluator {ev!r}",
        failures=[f"unknown evaluator {ev!r}"],
    )


def _run_live_session(
    cfg: SessionConfig,
    *,
    binary: Path,
    session_out_dir: Path,
) -> SessionArtifacts:
    """Execute one isolated live session with metal-engine and collect artifacts."""
    session_out_dir.mkdir(parents=True, exist_ok=True)
    resources_dir = resolve_resources_dir(binary)
    with create_isolated_startup_root(
        resources_dir=resources_dir,
        upscaling=cfg.upscaling,
        antialiasing_mode=cfg.antialiasing_mode,
        shadow_quality=cfg.shadow_quality,
        dynamic_sky=cfg.dynamic_sky,
        allow_synthetic_fallback=False,
        run_id=cfg.session_id,
    ) as iso:
        env = iso.build_launch_env(
            autocapture_sec=cfg.autocapture_sec,
            perf_exit=True,
            perf_stress=cfg.perf_stress,
            upscaling_override=cfg.upscaling_override,
            extra_env=cfg.extra_env,
        )
        snapshots: list[dict[str, Any]] = []
        sample_proc: subprocess.Popen[str] | None = None
        sample_file = session_out_dir / f"{cfg.session_id}.sample.txt"
        sample_log = session_out_dir / f"{cfg.session_id}.sample.log"

        with iso.launch_log_path.open("w", encoding="utf-8") as log_fd:
            proc = subprocess.Popen(
                [str(binary)],
                cwd=str(iso.root),
                env=env,
                stdout=log_fd,
                stderr=subprocess.STDOUT,
                text=True,
            )
            sample_fd = None
            timed_out_msg: str | None = None
            exit_code = -1
            try:
                # Wait up to 35s for unambiguous post-OnLoad() sea readiness (not MainMenu)
                deadline = time.monotonic() + 35.0
                loaded = False
                sea_ready = False
                pre_ready_tel_sig: tuple[int, int] | None = None
                compile_log_path = iso.logs_dir / "compile.log"
                while time.monotonic() < deadline:
                    if proc.poll() is not None:
                        break
                    launch_txt = ""
                    if iso.launch_log_path.is_file():
                        try:
                            launch_txt = iso.launch_log_path.read_text(encoding="utf-8", errors="replace")
                        except OSError:
                            launch_txt = ""
                    compile_txt = ""
                    if compile_log_path.is_file():
                        try:
                            compile_txt = compile_log_path.read_text(encoding="utf-8", errors="replace")
                        except OSError:
                            compile_txt = ""
                    if not sea_ready:
                        sea_ready = _is_sea_ready_logged(compile_txt, launch_txt)
                    if not sea_ready:
                        if iso.telemetry_path.is_file():
                            try:
                                st = iso.telemetry_path.stat()
                                pre_snap = json.loads(iso.telemetry_path.read_text(encoding="utf-8"))
                                pre_ready_tel_sig = (st.st_mtime_ns, int(pre_snap.get("frame", 0)))
                            except (OSError, json.JSONDecodeError, TypeError, ValueError):
                                pass
                    elif iso.telemetry_path.is_file():
                        try:
                            st = iso.telemetry_path.stat()
                            snap = json.loads(iso.telemetry_path.read_text(encoding="utf-8"))
                            frame_num = int(snap.get("frame", 0))
                            cur_sig = (st.st_mtime_ns, frame_num)
                            if (
                                frame_num > 0
                                and snap.get("camera", {}).get("view")
                                and (pre_ready_tel_sig is None or cur_sig != pre_ready_tel_sig)
                            ):
                                snapshots.append(snap)
                                loaded = True
                                break
                        except (OSError, json.JSONDecodeError, TypeError, ValueError):
                            pass
                    time.sleep(0.25)

                if loaded and proc.poll() is None:
                    activate_app(pid=proc.pid, dry_run=False)
                    if cfg.capture_sample:
                        sample_fd = sample_log.open("w", encoding="utf-8")
                        sample_proc = subprocess.Popen(
                            ["/usr/bin/sample", str(proc.pid), str(cfg.sample_duration_s), "5", "-file", str(sample_file)],
                            stdout=sample_fd,
                            stderr=subprocess.STDOUT,
                            text=True,
                        )
                    with HidDriver(dry_run=False) as hid:
                        hid.run_workload(WORKLOAD_SCRIPTS.get(cfg.workload, []))
                        if iso.telemetry_path.is_file():
                            try:
                                snapshots.append(json.loads(iso.telemetry_path.read_text(encoding="utf-8")))
                            except (OSError, json.JSONDecodeError):
                                pass

                # Wait for STORM_PERF_EXIT=1 clean exit
                remaining = max(5.0, cfg.timeout_s)
                exit_code = proc.wait(timeout=remaining)
            except subprocess.TimeoutExpired:
                proc.terminate()
                try:
                    exit_code = proc.wait(timeout=5.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    exit_code = proc.wait()
                timed_out_msg = f"session {cfg.session_id} timed out after {cfg.timeout_s}s"
            finally:
                try:
                    if proc.poll() is None:
                        proc.terminate()
                        try:
                            proc.wait(timeout=5.0)
                        except subprocess.TimeoutExpired:
                            proc.kill()
                            proc.wait(timeout=5.0)
                finally:
                    try:
                        if sample_proc is not None and sample_proc.poll() is None:
                            try:
                                sample_proc.wait(timeout=20.0)
                            except subprocess.TimeoutExpired:
                                sample_proc.terminate()
                                try:
                                    sample_proc.wait(timeout=5.0)
                                except subprocess.TimeoutExpired:
                                    sample_proc.kill()
                                    sample_proc.wait()
                    finally:
                        if sample_fd is not None:
                            sample_fd.close()

        # Persist captured artifacts to session_out_dir (even on timeout or partial crash)
        launch_log = iso.launch_log_path.read_text(encoding="utf-8", errors="replace") if iso.launch_log_path.is_file() else ""
        (session_out_dir / "launch.log").write_text(launch_log, encoding="utf-8")

        err_path = iso.logs_dir / "error.log"
        error_log = err_path.read_text(encoding="utf-8", errors="replace") if err_path.is_file() else ""
        (session_out_dir / "error.log").write_text(error_log, encoding="utf-8")

        if timed_out_msg is not None:
            return SessionArtifacts(
                session_id=cfg.session_id,
                exit_code=exit_code,
                launch_log=launch_log,
                error_log=error_log,
                telemetry_snapshots=snapshots,
                error_message=timed_out_msg,
            )

        parse_errors: list[str] = []
        frame_trace = None
        frame_trace_error: str | None = None
        if iso.frame_trace_path.is_file():
            dst_csv = session_out_dir / "renderer-frames.csv"
            shutil.copy2(iso.frame_trace_path, dst_csv)
            if dst_csv.stat().st_size == 0:
                frame_trace_error = "unflushed 0-byte renderer-frames.csv"
            else:
                try:
                    frame_trace = parse_renderer_frames_csv(dst_csv, warmup=0, active_sea_only=True, strict=False)
                except (OSError, ValueError) as exc:
                    frame_trace_error = f"renderer-frames.csv parse error: {exc}"
                    parse_errors.append(frame_trace_error)

        perf_capture = None
        if iso.perf_output_path.is_file():
            dst_md = session_out_dir / "perf-capture.md"
            shutil.copy2(iso.perf_output_path, dst_md)
            try:
                perf_capture = parse_perf_capture_md(dst_md)
            except (OSError, ValueError) as exc:
                parse_errors.append(f"perf-capture.md parse error: {exc}")

        sample_data = None
        if sample_file.is_file():
            try:
                sample_data = parse_sample_txt(sample_file)
            except (OSError, ValueError) as exc:
                parse_errors.append(f"sample parse error: {exc}")

        if snapshots:
            (session_out_dir / "telemetry-snapshots.json").write_text(
                json.dumps(snapshots, indent=2) + "\n", encoding="utf-8"
            )

        return SessionArtifacts(
            session_id=cfg.session_id,
            exit_code=exit_code,
            launch_log=launch_log,
            error_log=error_log,
            frame_trace=frame_trace,
            frame_trace_error=frame_trace_error,
            perf_capture=perf_capture,
            sample_data=sample_data,
            telemetry_snapshots=snapshots,
            error_message="; ".join(parse_errors) if parse_errors else None,
        )


def _write_reports(out_dir: Path, payload: dict[str, Any]) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "report.json").write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    lines = [
        f"# E2E Performance Report ({payload['mode']})",
        "",
        f"- Version: `{payload['version']}`",
        f"- Mode: `{payload['mode']}`",
        f"- Performance Acceptance: `{payload['performance_acceptance']}`",
        f"- Total Cases: `{payload['total']}` | Passed: `{payload['passed']}` | Failed: `{payload['failed']}` | Skipped(live-only): `{payload.get('skipped_live', 0)}`",
        "",
        "| Case ID | Tier | Feature | Status | Summary |",
        "| --- | :---: | --- | :---: | --- |",
    ]
    for item in payload["results"]:
        lines.append(
            f"| `{item['id']}` | {item['tier']} | {item['feature']} | {item['status']} | {item['summary']} |"
        )
    (out_dir / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def run_dry_run(
    *,
    tier: str = "all",
    case_id: str | None = None,
    run_unittest: bool = True,
    out_dir: Path | None = None,
) -> dict[str, Any]:
    """Run safe self-test & dry-run validation without ever launching metal-engine."""
    selected = select_cases(tier=tier, case_id=case_id)
    if not selected:
        raise ValueError(f"No E2E cases matched tier={tier!r}, case_id={case_id!r}")

    unittest_summary = {"ran": 0, "failures": 0, "errors": 0, "passed": True}
    if run_unittest and TESTS_DIR.is_dir():
        suite = unittest.defaultTestLoader.discover(start_dir=str(TESTS_DIR), pattern="test_*.py")
        result = unittest.TextTestRunner(verbosity=1).run(suite)
        unittest_summary = {
            "ran": result.testsRun,
            "failures": len(result.failures),
            "errors": len(result.errors),
            "passed": result.wasSuccessful(),
        }

    results: list[dict[str, Any]] = []
    passed = 0
    failed = 0
    skipped_live = 0
    binary = resolve_default_binary()

    for spec in selected:
        if spec.live_required:
            skipped_live += 1
            results.append(
                {
                    "id": spec.id,
                    "tier": spec.tier,
                    "feature": spec.feature,
                    "status": "SKIPPED_DRY_RUN",
                    "summary": "requires --live runtime execution",
                    "failures": [],
                }
            )
            continue
        res = evaluate_case(spec, sessions={}, binary=binary)
        status = "PASS" if res.passed else "FAIL"
        if res.passed:
            passed += 1
        else:
            failed += 1
        results.append(
            {
                "id": spec.id,
                "tier": spec.tier,
                "feature": spec.feature,
                "status": status,
                "summary": res.summary,
                "failures": res.failures,
                "metrics": res.metrics,
            }
        )

    overall_pass = unittest_summary["passed"] and (failed == 0)
    payload: dict[str, Any] = {
        "version": __version__,
        "mode": "dry-run",
        "performance_acceptance": False,
        "overall_pass": overall_pass,
        "unittest": unittest_summary,
        "total": len(selected),
        "passed": passed,
        "failed": failed,
        "skipped_live": skipped_live,
        "results": results,
    }
    if out_dir is not None:
        _write_reports(out_dir, payload)
    return payload


def run_live(
    *,
    tier: str = "all",
    case_id: str | None = None,
    binary: Path | None = None,
    out_dir: Path | None = None,
) -> dict[str, Any]:
    """Run live-app E2E evaluation across selected tiers."""
    running, procs = is_engine_running()
    if running:
        raise RuntimeError(f"Refusing --live run while engine process is active: {procs}")

    resolved_binary = resolve_default_binary(binary)
    if resolved_binary is None:
        raise FileNotFoundError("Cannot locate metal-engine binary for --live run")

    selected = select_cases(tier=tier, case_id=case_id)
    if not selected:
        raise ValueError(f"No E2E cases matched tier={tier!r}, case_id={case_id!r}")

    run_dir = out_dir if out_dir is not None else (DEFAULT_E2E_OUT_ROOT / time.strftime("%Y%m%d-%H%M%S"))
    run_dir.mkdir(parents=True, exist_ok=True)

    needed_set: set[str] = set()
    for c in selected:
        if c.session_id in SESSION_CONFIGS:
            needed_set.add(c.session_id)
        for extra in c.params.get("additional_mode_checks", ()):
            if extra.get("session_id") in SESSION_CONFIGS:
                needed_set.add(extra["session_id"])
        parity_sid = c.params.get("parity_baseline_session")
        if parity_sid in SESSION_CONFIGS:
            needed_set.add(parity_sid)
    needed_sessions = sorted(needed_set)
    sessions: dict[str, SessionArtifacts] = {}
    for sid in needed_sessions:
        sessions[sid] = _run_live_session(
            SESSION_CONFIGS[sid],
            binary=resolved_binary,
            session_out_dir=run_dir / "sessions" / sid,
        )

    baseline = load_baseline_hotspots()
    results: list[dict[str, Any]] = []
    passed = 0
    failed = 0
    for spec in selected:
        res = evaluate_case(spec, sessions=sessions, binary=resolved_binary, baseline_hotspots=baseline)
        if res.passed:
            passed += 1
        else:
            failed += 1
        results.append(
            {
                "id": spec.id,
                "tier": spec.tier,
                "feature": spec.feature,
                "status": "PASS" if res.passed else "FAIL",
                "summary": res.summary,
                "failures": res.failures,
                "metrics": res.metrics,
            }
        )

    overall_pass = failed == 0
    payload: dict[str, Any] = {
        "version": __version__,
        "mode": "live",
        "performance_acceptance": bool(needed_sessions) and overall_pass,
        "overall_pass": overall_pass,
        "binary": str(resolved_binary),
        "output_dir": str(run_dir),
        "sessions_run": needed_sessions,
        "total": len(selected),
        "passed": passed,
        "failed": failed,
        "skipped_live": 0,
        "results": results,
    }
    _write_reports(run_dir, payload)
    return payload
