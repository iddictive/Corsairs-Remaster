"""Opaque-box verifiers for static repo contracts, isolated configs, and live run artifacts."""

from __future__ import annotations

import fcntl
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Mapping, Sequence

from . import (
    BASELINE_SAMPLE_HOTSPOTS,
    BASELINE_SAMPLE_PATH,
    DEFAULT_INSTALLED_APP,
    DEFAULT_LIVE_USER_DIR,
    NATIVE_HEIGHT,
    NATIVE_METAL_DIR,
    NATIVE_WIDTH,
    REPO_ROOT,
    TARGET_SAVE_NAME,
    TARGET_SAVE_PROFILE,
    TOOLS_DIR,
)
from .metrics import parse_sample_txt

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import metal_graphics_settings as settings  # noqa: E402


@dataclass
class VerificationResult:
    passed: bool
    summary: str
    metrics: dict[str, Any] = field(default_factory=dict)
    failures: list[str] = field(default_factory=list)


# ---------------------------------------------------------------------------
# Read-only repository, build, sync, and binary checks
# ---------------------------------------------------------------------------


def verify_prepare_metal_inputs() -> VerificationResult:
    cmd = [sys.executable, str(TOOLS_DIR / "prepare_metal_inputs.py"), "--check"]
    res = subprocess.run(cmd, cwd=str(REPO_ROOT), capture_output=True, text=True, check=False)
    stdout = res.stdout.strip()
    m = re.search(r"Verified\s+(\d+)\s+portable dependency/content inputs", stdout)
    passed = res.returncode == 0 and m is not None
    failures = []
    if not passed:
        failures.append(f"prepare_metal_inputs failed (rc={res.returncode}): {stdout or res.stderr.strip()}")
    return VerificationResult(
        passed=passed,
        summary=stdout or f"prepare_metal_inputs rc={res.returncode}",
        metrics={"verified_inputs": int(m.group(1)) if m else 0, "returncode": res.returncode},
        failures=failures,
    )


def verify_gameplay_sync() -> VerificationResult:
    cmd = [sys.executable, str(TOOLS_DIR / "sync_metal_gameplay.py"), "check"]
    res = subprocess.run(cmd, cwd=str(REPO_ROOT), capture_output=True, text=True, check=False)
    stdout = res.stdout.strip()
    failures: list[str] = []
    if res.returncode != 0:
        failures.append(f"sync_metal_gameplay check exited {res.returncode}: {res.stderr.strip()}")
    if "Metal gameplay: 0 files pending; compiler ready" not in stdout:
        failures.append(f"dev runtime sync/compiler not clean: {stdout!r}")
    if DEFAULT_INSTALLED_APP.is_dir() and "Installed Metal gameplay: 0 files pending" not in stdout:
        failures.append(f"installed app gameplay sync not clean: {stdout!r}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary=stdout.replace("\n", " | "),
        metrics={"returncode": res.returncode, "installed_app_present": DEFAULT_INSTALLED_APP.is_dir()},
        failures=failures,
    )


def verify_renderer_consumer_probe() -> VerificationResult:
    probe = NATIVE_METAL_DIR / "renderer_consumer_coverage_probe.py"
    res = subprocess.run(
        [sys.executable, str(probe)],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        check=False,
    )
    stdout = res.stdout.strip()
    passed = res.returncode == 0 and stdout.startswith("PASS:")
    failures = [] if passed else [f"renderer probe failed (rc={res.returncode}): {stdout or res.stderr.strip()}"]
    return VerificationResult(
        passed=passed,
        summary=stdout or f"renderer probe rc={res.returncode}",
        metrics={"returncode": res.returncode},
        failures=failures,
    )


def verify_binary_codesign_and_deps(binary: Path) -> VerificationResult:
    if not binary.is_file():
        return VerificationResult(
            passed=False,
            summary=f"binary missing: {binary}",
            failures=[f"binary missing: {binary}"],
        )
    failures: list[str] = []
    resolved = binary.resolve()
    bundle = resolved.parents[2] if len(resolved.parents) > 2 else None
    target_to_verify = (
        bundle
        if bundle is not None and bundle.suffix == ".app" and (bundle / "Contents").is_dir()
        else binary
    )
    cs = subprocess.run(
        ["/usr/bin/codesign", "--verify", "--deep", "--strict", str(target_to_verify)],
        capture_output=True,
        text=True,
        check=False,
    )
    if cs.returncode != 0:
        failures.append(f"codesign verify failed: {cs.stderr.strip() or cs.stdout.strip()}")

    ot = subprocess.run(
        ["/usr/bin/otool", "-L", str(binary)],
        capture_output=True,
        text=True,
        check=False,
    )
    if ot.returncode != 0:
        failures.append(f"otool -L failed: {ot.stderr.strip()}")
    else:
        banned = [
            line.strip()
            for line in ot.stdout.splitlines()
            if any(tok in line.lower() for tok in ("vulkan", "dxvk", "moltenvk"))
        ]
        if banned:
            failures.append(f"disallowed Vulkan/DXVK/MoltenVK linkage: {banned}")

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"codesign+otool verified for {binary.name}" if not failures else "; ".join(failures),
        metrics={"binary": str(binary), "codesign_rc": cs.returncode, "otool_rc": ot.returncode},
        failures=failures,
    )


def verify_target_save_present(live_user_dir: Path = DEFAULT_LIVE_USER_DIR) -> VerificationResult:
    save_path = live_user_dir / "SAVE" / TARGET_SAVE_PROFILE / TARGET_SAVE_NAME
    exists = save_path.is_file()
    size = save_path.stat().st_size if exists else 0
    failures = [] if (exists and size > 0) else [f"target save missing or empty: {save_path}"]
    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"save {save_path.name} ({size} bytes)" if exists else f"missing {save_path}",
        metrics={"save_path": str(save_path), "exists": exists, "size_bytes": size},
        failures=failures,
    )


# ---------------------------------------------------------------------------
# Isolated metal_graphics_settings & public_launcher checks (temp dirs only)
# ---------------------------------------------------------------------------


def _write_basic_ini(runtime: Path, vsync: int = 1) -> None:
    (runtime / "engine.ini").write_text(
        "full_screen = 1\n"
        "screen_x = 2056\n"
        "screen_y = 1329\n"
        "display_mode = 0\n"
        f"vsync = {vsync}\n"
        "max_fps = 120\n"
        "[controls]\n"
        "ondebugkeys = 0\n",
        encoding="utf-8",
    )


def verify_metal_graphics_resolution_matrix() -> VerificationResult:
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="e2e_mg_") as td:
        rt = Path(td)
        # 1. Cold init from engine.ini -> resolution=4, 2056x1329
        _write_basic_ini(rt, vsync=1)
        settings.initialize_record(rt)
        settings.apply_engine(rt)
        vals = settings.graphics_values(rt)
        if (vals["resolution"], vals["render_width"], vals["render_height"]) != (4, NATIVE_WIDTH, NATIVE_HEIGHT):
            failures.append(f"cold init mismatch: {vals}")

        # 2. Preset 3 (2560) with 2056x1329 display -> 2560x1655
        (rt / "metal_graphics").write_text(
            "resolution=3\nresolution_width=2056\nresolution_height=1329\n"
            "display_width=2056\ndisplay_height=1329\nfull_screen=1\nvsync=1\n",
            encoding="utf-8",
        )
        settings.apply_engine(rt)
        vals3 = settings.graphics_values(rt)
        if (vals3["render_width"], vals3["render_height"]) != (2560, 1655):
            failures.append(f"preset 3 scaling mismatch: {(vals3['render_width'], vals3['render_height'])}")

        # 3. Desktop 5 + windowed (full_screen=0) -> downgraded to resolution 4, display_mode=0
        (rt / "metal_graphics").write_text(
            "resolution=5\nresolution_width=2056\nresolution_height=1329\n"
            "display_width=2056\ndisplay_height=1329\nfull_screen=0\nvsync=1\n",
            encoding="utf-8",
        )
        vals5 = settings.graphics_values(rt)
        settings.apply_engine(rt)
        ini_text = (rt / "engine.ini").read_text(encoding="utf-8")
        if vals5["resolution"] != 4 or "display_mode = 0" not in ini_text:
            failures.append(f"windowed desktop downgrade failed: resolution={vals5['resolution']}")

    return VerificationResult(
        passed=len(failures) == 0,
        summary="metal_graphics resolution 3/4/5 matrix verified" if not failures else "; ".join(failures),
        failures=failures,
    )


def verify_metal_graphics_upscaling_schema() -> VerificationResult:
    failures: list[str] = []
    tested_modes = list(range(settings.UPSCALING_MIN, settings.UPSCALING_MAX + 1))
    with tempfile.TemporaryDirectory(prefix="e2e_ups_") as td:
        rt = Path(td)
        _write_basic_ini(rt)
        for mode in tested_modes:
            (rt / "metal_graphics").write_text(
                f"upscaling={mode}\nresolution=4\nresolution_width=2056\nresolution_height=1329\n",
                encoding="utf-8",
            )
            vals = settings.graphics_values(rt)
            env = settings.launch_environment(rt, {})
            if vals["upscaling"] != mode or env.get("STORM_METAL_UPSCALING") != str(mode):
                failures.append(f"upscaling={mode} env/parse mismatch: {vals['upscaling']} / {env.get('STORM_METAL_UPSCALING')}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"upscaling schema modes {tested_modes} verified",
        metrics={"modes": tested_modes, "upscaling_max": settings.UPSCALING_MAX},
        failures=failures,
    )


def verify_metal_graphics_temporal_schema() -> VerificationResult:
    """Verify dynamically via metal_graphics_settings whether Temporal MetalFX is exposed."""
    failures: list[str] = []
    temporal_keys = [
        k
        for k in (*settings.DEFAULTS.keys(), *settings.ENV_KEYS.keys(), *settings.INTEGER_ENV_KEYS.keys())
        if k in ("upscaling_mode", "metalfx_mode") or "temporal" in str(k).lower()
    ]
    upscaling_modes = getattr(settings, "UPSCALING_MODES", None)
    temporal_mode_attr = getattr(settings, "TEMPORAL_UPSCALING_MODE", None)
    has_temporal_mode_const = (
        temporal_mode_attr is not None
        or (isinstance(upscaling_modes, (dict, list, tuple, set)) and any("temporal" in str(x).lower() for x in upscaling_modes))
        or settings.UPSCALING_MAX > 3
    )
    has_temporal_schema = has_temporal_mode_const or bool(temporal_keys)

    env_verified = False
    if has_temporal_schema:
        with tempfile.TemporaryDirectory(prefix="e2e_tfx_") as td:
            rt = Path(td)
            _write_basic_ini(rt)
            mode_val = temporal_mode_attr if temporal_mode_attr is not None else (
                settings.UPSCALING_MAX if settings.UPSCALING_MAX > 3 else 0
            )
            lines = [
                f"upscaling={mode_val}",
                "resolution=4",
                f"resolution_width={NATIVE_WIDTH}",
                f"resolution_height={NATIVE_HEIGHT}",
            ]
            for tk in temporal_keys:
                if tk not in ("upscaling",):
                    lines.append(f"{tk}=1")
            (rt / settings.METAL_OPTIONS).write_text("\n".join(lines) + "\n", encoding="utf-8")
            try:
                vals = settings.graphics_values(rt)
                env = settings.launch_environment(rt, {})
                env_verified = (vals.get("upscaling") == mode_val) and bool(env.get("STORM_METAL_UPSCALING"))
                if not env_verified:
                    failures.append(f"Temporal MetalFX settings failed round-trip: vals={vals}")
            except ValueError as exc:
                failures.append(f"Temporal MetalFX settings rejected by metal_graphics_settings: {exc}")
    else:
        failures.append(
            f"Temporal MetalFX is not yet exposed in metal_graphics_settings "
            f"(UPSCALING_MIN={settings.UPSCALING_MIN}, UPSCALING_MAX={settings.UPSCALING_MAX}, no temporal key)"
        )

    return VerificationResult(
        passed=len(failures) == 0,
        summary="Temporal MetalFX schema exposed in metal_graphics_settings" if not failures else failures[0],
        metrics={
            "upscaling_min": settings.UPSCALING_MIN,
            "upscaling_max": settings.UPSCALING_MAX,
            "temporal_keys": temporal_keys,
            "has_temporal_schema": has_temporal_schema,
            "env_verified": env_verified,
        },
        failures=failures,
    )


def verify_metal_graphics_negative_inputs() -> VerificationResult:
    failures: list[str] = []
    invalid_records = [
        ("malformed_line", "not_a_kv_line\n"),
        ("invalid_key", "BadKey=1\n"),
        ("upscaling_negative", "upscaling=-1\n"),
        ("upscaling_overflow", f"upscaling={settings.UPSCALING_MAX + 1}\n"),
        ("shadow_overflow", "shadow_quality=3\n"),
        ("aa_overflow", "antialiasing_mode=4\n"),
        ("resolution_overflow", "resolution=6\n"),
        ("resolution4_missing_height", "resolution=4\nresolution_width=2056\n"),
        ("width_below_min", "resolution=4\nresolution_width=100\nresolution_height=1329\n"),
    ]
    with tempfile.TemporaryDirectory(prefix="e2e_neg_") as td:
        rt = Path(td)
        _write_basic_ini(rt)
        ini_before = (rt / "engine.ini").read_bytes()
        for label, body in invalid_records:
            (rt / "metal_graphics").write_text(body, encoding="utf-8")
            try:
                settings.initialize_record(rt)
            except ValueError:
                pass
            else:
                failures.append(f"expected ValueError for {label}")
            if (rt / "engine.ini").read_bytes() != ini_before:
                failures.append(f"engine.ini modified on invalid record {label}")

        # Bad vsync=2 in engine.ini
        (rt / "metal_graphics").write_text("resolution=2\n", encoding="utf-8")
        _write_basic_ini(rt, vsync=2)
        try:
            settings.graphics_values(rt)
        except ValueError:
            pass
        else:
            failures.append("expected ValueError for vsync=2 in engine.ini")

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"rejected {len(invalid_records) + 1} invalid metal_graphics/engine.ini inputs",
        failures=failures,
    )


def verify_metal_graphics_legacy_upgrade_no_clobber() -> VerificationResult:
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="e2e_leg_") as td:
        rt = Path(td)
        _write_basic_ini(rt, vsync=1)
        legacy = "dynamic_lighting=1\nantialiasing=1\nresolution=2\n"
        (rt / "metal_graphics").write_text(legacy, encoding="utf-8")
        settings.initialize_record(rt)
        upgraded = (rt / "metal_graphics").read_text(encoding="utf-8")
        if not upgraded.startswith(legacy):
            failures.append("legacy bytes clobbered during initialize_record upgrade")
        if "vsync=1" not in upgraded or "upscaling=0" not in upgraded:
            failures.append(f"missing upgraded keys in {upgraded!r}")
        vals = settings.graphics_values(rt)
        if vals["antialiasing_mode"] != 3 or vals["antialiasing"] is not True:
            failures.append(f"legacy antialiasing=1 did not map to MSAA4+FXAA (3): {vals}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary="legacy metal_graphics upgrade preserved bytes and mapped antialiasing_mode=3",
        failures=failures,
    )


def verify_metal_graphics_env_precedence() -> VerificationResult:
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="e2e_env_") as td:
        rt = Path(td)
        _write_basic_ini(rt)
        (rt / "metal_graphics").write_text(
            "upscaling=1\ndynamic_sky=0\nmodern_water=1\nmodern_lighting=1\nshadow_quality=2\n",
            encoding="utf-8",
        )
        env_default = settings.launch_environment(rt, {})
        if env_default.get("STORM_METAL_UPSCALING") != "1" or env_default.get("STORM_METAL_DYNAMIC_SKY") != "0":
            failures.append(f"default env emission mismatch: {env_default}")
        env_override = settings.launch_environment(
            rt,
            {"STORM_METAL_UPSCALING": "3", "STORM_METAL_DYNAMIC_SKY": "1"},
        )
        if env_override.get("STORM_METAL_UPSCALING") != "3" or env_override.get("STORM_METAL_DYNAMIC_SKY") != "1":
            failures.append(f"explicit env override failed: {env_override}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary="STORM_METAL_* env emission and override precedence verified",
        failures=failures,
    )


def verify_public_launcher_isolated() -> VerificationResult:
    """Test public_launcher.py --stage-only, --dry-run, stale-dir refusal, and lock contention."""
    failures: list[str] = []
    app_launcher = DEFAULT_INSTALLED_APP / "Contents" / "Resources" / "public_launcher.py"
    with tempfile.TemporaryDirectory(prefix="e2e_pub_") as td:
        base = Path(td)
        tmp_home = base / "home"
        tmp_user = base / "user"
        tmp_home.mkdir()

        if app_launcher.is_file():
            launcher_script = app_launcher
            expected_prog = DEFAULT_INSTALLED_APP / "Contents" / "Resources" / "PROGRAM"
            expected_res = DEFAULT_INSTALLED_APP / "Contents" / "Resources" / "RESOURCE"
        else:
            # Build a minimal synthetic bundle Resources/ layout if app absent
            bundle_res = base / "SyntheticApp.app" / "Contents" / "Resources"
            bundle_mac = base / "SyntheticApp.app" / "Contents" / "MacOS"
            (bundle_res / "PROGRAM").mkdir(parents=True)
            (bundle_res / "RESOURCE").mkdir(parents=True)
            bundle_mac.mkdir(parents=True)
            (bundle_mac / "metal-engine").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            (bundle_res / "engine.ini").write_text("full_screen = 1\nscreen_x = 2056\nscreen_y = 1329\n", encoding="utf-8")
            (bundle_res / "options").write_bytes(b"opts")
            (bundle_res / "project.df").write_bytes(b"proj")
            shutil.copy2(TOOLS_DIR / "metal_graphics_settings.py", bundle_res / "metal_graphics_settings.py")
            shutil.copy2(NATIVE_METAL_DIR / "public_launcher.py", bundle_res / "public_launcher.py")
            launcher_script = bundle_res / "public_launcher.py"
            expected_prog = bundle_res / "PROGRAM"
            expected_res = bundle_res / "RESOURCE"

        env = {
            "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
            "HOME": str(tmp_home),
            "CORSAIRS_USER_DIR": str(tmp_user),
        }

        st = subprocess.run(
            [sys.executable, str(launcher_script), "--user-dir", str(tmp_user), "--stage-only"],
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        if st.returncode != 0:
            failures.append(f"--stage-only failed (rc={st.returncode}): {st.stderr.strip()}")
        if not (tmp_user / "PROGRAM").is_symlink() or (tmp_user / "PROGRAM").resolve() != expected_prog.resolve():
            failures.append("PROGRAM symlink mismatch after --stage-only")
        if not (tmp_user / "RESOURCE").is_symlink() or (tmp_user / "RESOURCE").resolve() != expected_res.resolve():
            failures.append("RESOURCE symlink mismatch after --stage-only")
        if not (tmp_user / "metal_graphics").is_file() or not (tmp_user / "userdata").is_dir():
            failures.append("missing metal_graphics or userdata after --stage-only")

        dr = subprocess.run(
            [sys.executable, str(launcher_script), "--user-dir", str(tmp_user), "--dry-run"],
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        if dr.returncode != 0 or f"STORM_USERDATA={tmp_user.resolve() / 'userdata'}" not in dr.stdout:
            failures.append(f"--dry-run failed or wrong STORM_USERDATA: rc={dr.returncode} out={dr.stdout!r}")

        # Negative 1: lock contention
        lock_path = tmp_user / ".launch.lock"
        with lock_path.open("a+") as lock_fd:
            fcntl.flock(lock_fd.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            try:
                lk = subprocess.run(
                    [sys.executable, str(launcher_script), "--user-dir", str(tmp_user), "--dry-run"],
                    env=env,
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if lk.returncode == 0:
                    failures.append("expected non-zero exit under active .launch.lock")
            finally:
                fcntl.flock(lock_fd.fileno(), fcntl.LOCK_UN)

        # Negative 2: stale non-symlink PROGRAM directory
        (tmp_user / "PROGRAM").unlink()
        (tmp_user / "PROGRAM").mkdir()
        bad = subprocess.run(
            [sys.executable, str(launcher_script), "--user-dir", str(tmp_user), "--stage-only"],
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        if bad.returncode == 0:
            failures.append("expected non-zero exit when PROGRAM is a non-symlink directory")

    return VerificationResult(
        passed=len(failures) == 0,
        summary="public_launcher isolated stage, dry-run, lock & stale-dir checks passed" if not failures else "; ".join(failures),
        metrics={"used_installed_app": app_launcher.is_file()},
        failures=failures,
    )


# ---------------------------------------------------------------------------
# Artifact & runtime verifiers (used by both --self-test unit tests and --live)
# ---------------------------------------------------------------------------


def verify_frame_pacing(
    timing_dist: Mapping[str, Any] | None,
    *,
    max_mean_ms: float | None = 8.33,
    min_fps: float | None = 120.0,
    max_p95_ms: float | None = None,
    max_p99_ms: float | None = None,
    min_frames: int = 0,
) -> VerificationResult:
    if not timing_dist:
        return VerificationResult(passed=False, summary="missing timing distribution", failures=["missing timing distribution"])
    failures: list[str] = []
    if min_frames > 0:
        count = timing_dist.get("count")
        if count is None or int(count) < min_frames:
            failures.append(f"frame count {count} < min_frames {min_frames}")

    mean_ms = float(timing_dist["mean"])
    fps = float(timing_dist["fps"])
    p95_raw = timing_dist.get("p95")
    p99_raw = timing_dist.get("p99")
    p95_ms = float(p95_raw) if p95_raw is not None else None
    p99_ms = float(p99_raw) if p99_raw is not None else None

    for label, val in (("mean", mean_ms), ("fps", fps)):
        if not math.isfinite(val):
            failures.append(f"non-finite {label}: {val}")
    if p95_ms is not None and not math.isfinite(p95_ms):
        failures.append(f"non-finite p95: {p95_ms}")
    if p99_ms is not None and not math.isfinite(p99_ms):
        failures.append(f"non-finite p99: {p99_ms}")

    if max_mean_ms is not None and mean_ms > max_mean_ms:
        failures.append(f"mean {mean_ms:.3f} ms exceeds {max_mean_ms:.3f} ms")
    if min_fps is not None and fps < min_fps:
        failures.append(f"fps {fps:.2f} below {min_fps:.2f}")
    if max_p95_ms is not None:
        if p95_ms is None:
            failures.append("missing p95 frame pacing metric")
        elif p95_ms > max_p95_ms:
            failures.append(f"p95 {p95_ms:.3f} ms exceeds {max_p95_ms:.3f} ms")
    if max_p99_ms is not None:
        if p99_ms is None:
            failures.append("missing p99 frame pacing metric")
        elif p99_ms > max_p99_ms:
            failures.append(f"p99 {p99_ms:.3f} ms exceeds {max_p99_ms:.3f} ms")

    p95_str = f"{p95_ms:.2f}ms" if p95_ms is not None else "N/A"
    p99_str = f"{p99_ms:.2f}ms" if p99_ms is not None else "N/A"
    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"mean={mean_ms:.2f}ms fps={fps:.1f} p95={p95_str} p99={p99_str}",
        metrics={"mean_ms": mean_ms, "fps": fps, "p95_ms": p95_ms, "p99_ms": p99_ms},
        failures=failures,
    )


def _dist_is_finite(dist: Mapping[str, Any]) -> bool:
    for key in ("min", "mean", "median", "p95", "p99", "max", "fps"):
        if key in dist and dist[key] is not None:
            try:
                val = float(dist[key])
            except (TypeError, ValueError):
                return False
            if not math.isfinite(val):
                return False
    return True


def verify_metal_frame_trace(
    trace_data: Mapping[str, Any],
    *,
    min_sea_draws: int = 1,
    min_sails: int = 1,
    min_sky_current: int = 0,
    min_animated: int = 0,
    min_frames: int = 30,
    max_missing_commands: int = 0,
    max_mid_sea_zero_frames: int = 0,
    max_non_monotonic_completions: int | None = None,
    require_cadence: bool = True,
    max_gpu_cmd_p95_ms: float | None = None,
    max_gpu_wait_p95_ms: float | None = None,
    max_drawable_wait_p95_ms: float | None = None,
    max_buffers_p95: float | None = None,
    max_upload_bytes_p95: float | None = None,
    max_draws_p95: float | None = None,
) -> VerificationResult:
    failures: list[str] = []
    warm_frames = int(trace_data.get("warm_frames", 0))
    if warm_frames < min_frames:
        failures.append(f"warm_frames {warm_frames} < min_frames {min_frames}")
    if not trace_data.get("all_commands_completed", False):
        failures.append(f"incomplete/failed GPU commands: {trace_data.get('failed_commands', [])[:3]}")
    missing_cmds = trace_data.get("frames_missing_commands", [])
    if len(missing_cmds) > max_missing_commands:
        failures.append(
            f"{len(missing_cmds)} frames missing GPU commands exceeds max_missing_commands={max_missing_commands}"
        )
    mid_sea_zero = int(trace_data.get("mid_sea_zero_frames", 0))
    if mid_sea_zero > max_mid_sea_zero_frames:
        failures.append(
            f"mid-voyage sea_draws==0 dropout frames {mid_sea_zero} exceeds max_mid_sea_zero_frames={max_mid_sea_zero_frames}"
        )
    non_mono = int(trace_data.get("non_monotonic_completions", 0))
    mono_limit = max(2, warm_frames // 20) if max_non_monotonic_completions is None else max_non_monotonic_completions
    if non_mono > mono_limit:
        failures.append(
            f"non_monotonic_completions {non_mono} exceeds max_non_monotonic_completions={mono_limit}"
        )
    cadence = trace_data.get("cadence_ms")
    if require_cadence and cadence is None:
        failures.append("missing cadence_ms GPU completion timing distribution")
    elif cadence is not None and not _dist_is_finite(cadence):
        failures.append("non-finite cadence_ms distribution values")

    frame_ms = trace_data.get("frame_ms")
    if frame_ms is not None and not _dist_is_finite(frame_ms):
        failures.append("non-finite frame_ms distribution values")

    minima = trace_data.get("pass_minima", {})
    if minima.get("sea_draws", 0) < min_sea_draws:
        failures.append(f"sea_draws min {minima.get('sea_draws', 0)} < {min_sea_draws}")
    if minima.get("sails", 0) < min_sails:
        failures.append(f"sails min {minima.get('sails', 0)} < {min_sails}")
    if minima.get("sky_current", 0) < min_sky_current:
        failures.append(f"sky_current min {minima.get('sky_current', 0)} < {min_sky_current}")
    if minima.get("animated", 0) < min_animated:
        failures.append(f"animated min {minima.get('animated', 0)} < {min_animated}")

    gpu_union = trace_data.get("gpu_union_ms")
    if gpu_union is None:
        failures.append("missing gpu_union_ms command intervals")
    elif not _dist_is_finite(gpu_union):
        failures.append("non-finite gpu_union_ms distribution values")
    elif max_gpu_cmd_p95_ms is not None:
        gpu_p95 = gpu_union.get("p95")
        if gpu_p95 is None or not math.isfinite(float(gpu_p95)):
            failures.append("missing or non-finite gpu_union_ms p95")
        elif float(gpu_p95) > max_gpu_cmd_p95_ms:
            failures.append(f"gpu_union p95 {float(gpu_p95):.2f}ms > {max_gpu_cmd_p95_ms:.2f}ms")

    gpu_wait = trace_data.get("gpu_wait_ms")
    drawable_wait = trace_data.get("drawable_wait_ms")
    buffers = trace_data.get("buffers")
    upload_bytes = trace_data.get("upload_bytes")
    draws = trace_data.get("draws")

    for dist_name, dist_obj in (
        ("gpu_wait_ms", gpu_wait),
        ("drawable_wait_ms", drawable_wait),
        ("buffers", buffers),
        ("upload_bytes", upload_bytes),
        ("draws", draws),
    ):
        if dist_obj is not None and not _dist_is_finite(dist_obj):
            failures.append(f"non-finite {dist_name} distribution values")

    if max_gpu_wait_p95_ms is not None:
        if gpu_wait is None:
            failures.append("missing gpu_wait_ms distribution")
        elif gpu_wait.get("p95") is None or not math.isfinite(float(gpu_wait["p95"])):
            failures.append("missing or non-finite gpu_wait_ms p95")
        elif float(gpu_wait["p95"]) > max_gpu_wait_p95_ms:
            failures.append(f"gpu_wait_ms p95 {float(gpu_wait['p95']):.2f}ms > {max_gpu_wait_p95_ms:.2f}ms")
    if max_drawable_wait_p95_ms is not None:
        if drawable_wait is None:
            failures.append("missing drawable_wait_ms distribution")
        elif drawable_wait.get("p95") is None or not math.isfinite(float(drawable_wait["p95"])):
            failures.append("missing or non-finite drawable_wait_ms p95")
        elif float(drawable_wait["p95"]) > max_drawable_wait_p95_ms:
            failures.append(f"drawable_wait_ms p95 {float(drawable_wait['p95']):.2f}ms > {max_drawable_wait_p95_ms:.2f}ms")
    if max_buffers_p95 is not None:
        if buffers is None:
            failures.append("missing buffers distribution")
        elif buffers.get("p95") is None or not math.isfinite(float(buffers["p95"])):
            failures.append("missing or non-finite buffers p95")
        elif float(buffers["p95"]) > max_buffers_p95:
            failures.append(f"buffers p95 {float(buffers['p95']):.1f} > {max_buffers_p95:.1f}")
    if max_upload_bytes_p95 is not None:
        if upload_bytes is None:
            failures.append("missing upload_bytes distribution")
        elif upload_bytes.get("p95") is None or not math.isfinite(float(upload_bytes["p95"])):
            failures.append("missing or non-finite upload_bytes p95")
        elif float(upload_bytes["p95"]) > max_upload_bytes_p95:
            failures.append(f"upload_bytes p95 {float(upload_bytes['p95']):.0f} > {max_upload_bytes_p95:.0f}")
    if max_draws_p95 is not None:
        if draws is None:
            failures.append("missing draws distribution")
        elif draws.get("p95") is None or not math.isfinite(float(draws["p95"])):
            failures.append("missing or non-finite draws p95")
        elif float(draws["p95"]) > max_draws_p95:
            failures.append(f"draws p95 {float(draws['p95']):.0f} > {max_draws_p95:.0f}")

    draws_p95 = draws["p95"] if draws else None
    buffers_p95 = buffers["p95"] if buffers else None
    upload_p95 = upload_bytes["p95"] if upload_bytes else None
    return VerificationResult(
        passed=len(failures) == 0,
        summary=(
            f"frames={warm_frames} "
            f"draws_p95={f'{draws_p95:.0f}' if draws_p95 is not None else 'N/A'} "
            f"buffers_p95={f'{buffers_p95:.0f}' if buffers_p95 is not None else 'N/A'} "
            f"minima={minima}"
        ),
        metrics={
            "warm_frames": warm_frames,
            "frames_missing_commands": len(missing_cmds),
            "mid_sea_zero_frames": mid_sea_zero,
            "non_monotonic_completions": non_mono,
            "pass_minima": minima,
            "draws_p95": draws_p95,
            "buffers_p95": buffers_p95,
            "upload_bytes_p95": upload_p95,
            "gpu_union_p95_ms": gpu_union["p95"] if gpu_union else None,
        },
        failures=failures,
    )


def verify_telemetry_json(
    snapshots_or_path: Path | Sequence[Mapping[str, Any]] | Mapping[str, Any],
    *,
    require_finite: bool = True,
    require_camera_delta: bool = False,
    min_frame: int = 1,
) -> VerificationResult:
    if isinstance(snapshots_or_path, Path):
        data = json.loads(snapshots_or_path.read_text(encoding="utf-8"))
        snapshots: list[Mapping[str, Any]] = [data] if isinstance(data, dict) else list(data)
    elif isinstance(snapshots_or_path, Mapping):
        snapshots = [snapshots_or_path]
    else:
        snapshots = list(snapshots_or_path)

    if not snapshots:
        return VerificationResult(passed=False, summary="empty telemetry snapshots", failures=["empty telemetry snapshots"])

    failures: list[str] = []
    views: list[tuple[float, ...]] = []
    origins: list[tuple[float, ...]] = []
    max_frame = 0
    for idx, snap in enumerate(snapshots):
        frame_raw = snap.get("frame", 0)
        if isinstance(frame_raw, bool) or not isinstance(frame_raw, int):
            failures.append(f"snapshot[{idx}] has non-integer frame {frame_raw!r}")
            continue
        frame = frame_raw
        max_frame = max(max_frame, frame)
        cam = snap.get("camera") or {}
        view = cam.get("view")
        origin = cam.get("worldOrigin")
        if not isinstance(view, list) or len(view) != 16:
            failures.append(f"snapshot[{idx}] missing 16-element camera.view")
            continue
        if not isinstance(origin, list) or len(origin) != 3:
            failures.append(f"snapshot[{idx}] missing 3-element camera.worldOrigin")
            continue
        if not all(not isinstance(v, bool) and isinstance(v, (int, float)) for v in (*view, *origin)):
            failures.append(f"snapshot[{idx}] contains non-numeric/bool camera values")
            continue
        if require_finite and not all(math.isfinite(float(v)) for v in (*view, *origin)):
            failures.append(f"snapshot[{idx}] contains non-finite camera values")
            continue
        if all(float(v) == 0.0 for v in view):
            failures.append(f"snapshot[{idx}] camera.view is all zeros")
        views.append(tuple(float(v) for v in view))
        origins.append(tuple(float(v) for v in origin))

    if max_frame < min_frame:
        failures.append(f"telemetry max frame {max_frame} < {min_frame}")

    camera_changed = False
    if len(views) >= 2:
        for i in range(1, len(views)):
            delta_v = max(abs(a - b) for a, b in zip(views[0], views[i]))
            delta_o = max(abs(a - b) for a, b in zip(origins[0], origins[i]))
            if delta_v > 1e-4 or delta_o > 1e-4:
                camera_changed = True
                break
    if require_camera_delta and not camera_changed:
        failures.append("camera.view/worldOrigin did not change across turns/camera switch")

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"snapshots={len(snapshots)} max_frame={max_frame} camera_changed={camera_changed}",
        metrics={"snapshots": len(snapshots), "max_frame": max_frame, "camera_changed": camera_changed},
        failures=failures,
    )


def verify_control_trace(log_text: str, required_actions: Sequence[str] = ()) -> VerificationResult:
    observed_maps: set[str] = set()
    observed_states: dict[str, int] = {}
    for line in log_text.splitlines():
        m_map = re.search(r"CONTROL_TRACE\s+map\s+action=(\S+)", line)
        if m_map:
            observed_maps.add(m_map.group(1))
        m_state = re.search(r"CONTROL_TRACE\s+state\s+action=(\S+)", line)
        if m_state:
            act = m_state.group(1)
            observed_states[act] = observed_states.get(act, 0) + 1

    failures: list[str] = []
    for action in required_actions:
        if observed_states.get(action, 0) < 1:
            failures.append(f"missing CONTROL_TRACE state transition for {action}")
    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"control_trace states={observed_states}",
        metrics={"mapped": sorted(observed_maps), "states": observed_states},
        failures=failures,
    )


_LIGHTNING_ALLOWLIST_RE = re.compile(
    r"^COMPILE ERROR in seadogs\.c\(\d+\): Load warning - variable: 'fLightningScale[XY]' not found$"
)


def verify_error_log(error_log_text: str, *, allow_preexisting_lightning_warning: bool = True) -> VerificationResult:
    lines = [ln.strip() for ln in error_log_text.splitlines() if ln.strip()]
    unexpected: list[str] = []
    for ln in lines:
        if allow_preexisting_lightning_warning and _LIGHTNING_ALLOWLIST_RE.match(ln):
            continue
        unexpected.append(ln)
    failures = [f"unexpected error.log line: {ln}" for ln in unexpected]
    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"error.log total={len(lines)} unexpected={len(unexpected)}",
        metrics={"total_lines": len(lines), "unexpected_lines": unexpected},
        failures=failures,
    )


def verify_launch_log_metalfx(
    log_text: str,
    *,
    expected_mode: int | str,
    require_temporal: bool = False,
) -> VerificationResult:
    failures: list[str] = []
    has_spatial = bool(re.search(r"\[StormMetal\]\s+MetalFX Spatial mode\s+(\d+):\s+(\d+x\d+)\s*->\s*(\d+x\d+)", log_text))
    has_temporal = bool(
        re.search(rf"\[StormMetal\]\s+MetalFX Temporal(?:\s+mode\s+\d+)?:\s+\d+x\d+\s*->\s*{NATIVE_WIDTH}x{NATIVE_HEIGHT}", log_text)
    )
    has_any_temporal = bool(re.search(r"\[StormMetal\]\s+MetalFX Temporal", log_text))
    has_unavailable = "MetalFX unavailable" in log_text
    has_enc_fail = "MetalFX encoding failed" in log_text
    has_shader_fail = any(tok in log_text for tok in ("MTLShaderCompilationError", "Failed to create pipeline", "newRenderPipelineStateWithDescriptor"))

    if not log_text.strip():
        failures.append("empty launch.log")
    if has_shader_fail:
        failures.append("Metal shader/pipeline creation error in launch.log")
    if has_enc_fail:
        failures.append("MetalFX encoding failed in launch.log")

    if expected_mode == 0:
        if has_unavailable:
            failures.append("MetalFX unavailable logged when native expected_mode == 0")
        if has_spatial or has_any_temporal:
            failures.append("MetalFX unexpectedly active when expected_mode == 0")
    elif expected_mode in (1, 2, 3):
        if has_unavailable:
            failures.append("MetalFX unavailable fallback logged on MetalFX-capable host")
        if has_any_temporal:
            failures.append(f"MetalFX Temporal unexpectedly logged when Spatial mode {expected_mode} expected")
        m = re.search(rf"\[StormMetal\]\s+MetalFX Spatial mode\s+{expected_mode}:\s+(\d+x\d+)\s*->\s*{NATIVE_WIDTH}x{NATIVE_HEIGHT}", log_text)
        if not m:
            failures.append(f"expected '[StormMetal] MetalFX Spatial mode {expected_mode}: <w>x<h> -> {NATIVE_WIDTH}x{NATIVE_HEIGHT}' in launch.log")
    elif expected_mode == "temporal" or require_temporal:
        if has_unavailable:
            failures.append("MetalFX unavailable fallback logged for Temporal mode")
        if not has_temporal:
            failures.append(
                f"missing '[StormMetal] MetalFX Temporal: <w>x<h> -> {NATIVE_WIDTH}x{NATIVE_HEIGHT}' log line in launch.log"
            )

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"metalfx mode={expected_mode} spatial={has_spatial} temporal={has_temporal}",
        metrics={
            "expected_mode": expected_mode,
            "has_spatial": has_spatial,
            "has_temporal": has_temporal,
            "has_unavailable": has_unavailable,
            "has_enc_fail": has_enc_fail,
        },
        failures=failures,
    )


def load_baseline_hotspots() -> dict[str, Any]:
    if BASELINE_SAMPLE_PATH.is_file():
        parsed = parse_sample_txt(BASELINE_SAMPLE_PATH)
        return {
            "source": str(BASELINE_SAMPLE_PATH),
            "main_thread_samples": parsed["main_thread_samples"],
            "non_idle_samples": parsed["non_idle_samples"],
            "hotspots": parsed["hotspots"],
        }
    return {
        "source": "documented_nov13_baseline",
        "main_thread_samples": BASELINE_SAMPLE_HOTSPOTS["main_thread_samples"],
        "non_idle_samples": BASELINE_SAMPLE_HOTSPOTS["non_idle_samples"],
        "hotspots": BASELINE_SAMPLE_HOTSPOTS,
    }


def verify_sample_regressions(
    sample_data: Mapping[str, Any],
    baseline_data: Mapping[str, Any] | None,
    checks: Sequence[dict[str, Any]],
    *,
    min_main_samples: int = 100,
    min_non_idle_samples: int = 100,
    min_main_non_idle_samples: int = 50,
) -> VerificationResult:
    """Compare sample hotspot %/counts against baseline or absolute thresholds.

    Each check dict supports:
      - symbol: key in `sample_data["hotspots"]`
      - metric: `"main_pct"` | `"main_first_hit"` | `"all_threads_first_hit"` | `"all_threads_self"` | `"non_idle_pct"`
      - max_ratio_of_baseline: float (e.g. 0.85 means <= 85% of baseline)
      - max_abs: float (optional hard cap)
    """
    if baseline_data is None:
        baseline_data = load_baseline_hotspots()
    cur_spots = sample_data.get("hotspots", {})
    base_spots = baseline_data.get("hotspots", {})
    failures: list[str] = []
    details: dict[str, Any] = {}

    main_found = bool(sample_data.get("main_thread_found", False))
    main_samples = int(sample_data.get("main_thread_samples", 0))
    main_non_idle_samples = int(sample_data.get("main_thread_non_idle_samples", 0))
    non_idle_samples = int(sample_data.get("non_idle_samples", 0))
    if not main_found:
        failures.append("main thread ('Main Thread' / 'com.apple.main-thread') not found in .sample.txt")
    if main_samples < min_main_samples:
        failures.append(f"main_thread_samples {main_samples} < min_main_samples {min_main_samples}")
    if main_non_idle_samples < min_main_non_idle_samples:
        failures.append(
            f"main_thread_non_idle_samples {main_non_idle_samples} < min_main_non_idle_samples {min_main_non_idle_samples}"
        )
    if non_idle_samples < min_non_idle_samples:
        failures.append(f"non_idle_samples {non_idle_samples} < min_non_idle_samples {min_non_idle_samples}")

    for chk in checks:
        sym = chk["symbol"]
        metric = chk.get("metric", "main_pct")
        cur_val = float(cur_spots.get(sym, {}).get(metric, 0.0))
        base_val = float(base_spots.get(sym, {}).get(metric, 0.0))
        entry = {"current": cur_val, "baseline": base_val, "metric": metric}
        max_ratio = chk.get("max_ratio_of_baseline")
        max_abs = chk.get("max_abs")
        if max_ratio is not None:
            if base_val > 0.0:
                limit = base_val * float(max_ratio)
                entry["baseline_limit"] = limit
                if cur_val > limit:
                    failures.append(f"{sym}.{metric}={cur_val:.2f} exceeds {max_ratio:.2f}x baseline ({limit:.2f})")
            elif max_abs is None:
                failures.append(f"{sym}.{metric} baseline is 0.0; cannot evaluate max_ratio_of_baseline")
        if max_abs is not None:
            entry["max_abs"] = float(max_abs)
            if cur_val > float(max_abs):
                failures.append(f"{sym}.{metric}={cur_val:.2f} exceeds max_abs={float(max_abs):.2f}")
        details[sym] = entry

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"sample hotspots checked={len(checks)} failures={len(failures)}",
        metrics={
            "main_thread_found": main_found,
            "main_thread_samples": main_samples,
            "main_thread_non_idle_samples": main_non_idle_samples,
            "non_idle_samples": non_idle_samples,
            "hotspots": details,
        },
        failures=failures,
    )


def verify_perf_capture_md(
    perf_data: Mapping[str, Any],
    *,
    max_avg_ms: float | None = None,
    min_fps: float | None = None,
    max_p95_ms: float | None = None,
    max_p99_ms: float | None = None,
    min_frames: int = 0,
    check_zero_draws_anomaly: bool = True,
    require_gpu_draws: bool = False,
    entity_checks: Sequence[dict[str, Any]] = (),
) -> VerificationResult:
    failures: list[str] = []
    avg_fps = float(perf_data.get("avg_fps", 0.0))
    avg_ms = float(perf_data.get("avg_ms", 0.0))
    if not math.isfinite(avg_fps) or avg_fps <= 0.0:
        failures.append(f"perf-capture.md invalid avg_fps {avg_fps!r} <= 0.0")
    if not math.isfinite(avg_ms) or avg_ms <= 0.0:
        failures.append(f"perf-capture.md invalid avg_ms {avg_ms!r} <= 0.0")
    if min_frames > 0 and int(perf_data.get("frames", 0)) < min_frames:
        failures.append(f"perf-capture frames {perf_data.get('frames', 0)} < min_frames {min_frames}")
    if check_zero_draws_anomaly and perf_data.get("draws_zero_anomaly"):
        failures.append("perf-capture.md GPU section shows Avg draws/frame == 0.0 with GPU samples > 0")
    if require_gpu_draws:
        gpu = perf_data.get("gpu", {})
        if "avg_draws_per_frame" not in gpu:
            failures.append("perf-capture.md missing GPU / Metal Avg draws/frame line")
        else:
            avg_draws = float(gpu["avg_draws_per_frame"])
            if not math.isfinite(avg_draws) or avg_draws <= 0.0:
                failures.append(f"perf-capture.md Avg draws/frame={gpu['avg_draws_per_frame']!r} <= 0.0 or non-finite")
    if max_avg_ms is not None and math.isfinite(avg_ms) and avg_ms > max_avg_ms:
        failures.append(f"avg_ms {avg_ms:.2f} > {max_avg_ms:.2f}")
    if min_fps is not None and math.isfinite(avg_fps) and avg_fps < min_fps:
        failures.append(f"avg_fps {avg_fps:.1f} < {min_fps:.1f}")

    p95_raw = perf_data.get("p95_ms")
    if p95_raw is not None:
        p95_val = float(p95_raw)
        if not math.isfinite(p95_val):
            failures.append(f"perf-capture.md non-finite p95_ms {p95_raw!r}")
        elif max_p95_ms is not None and p95_val > max_p95_ms:
            failures.append(f"p95_ms {p95_val:.2f} > {max_p95_ms:.2f}")
    elif max_p95_ms is not None:
        failures.append("missing P95 in perf-capture.md")

    p99_raw = perf_data.get("p99_ms")
    if p99_raw is not None:
        p99_val = float(p99_raw)
        if not math.isfinite(p99_val):
            failures.append(f"perf-capture.md non-finite p99_ms {p99_raw!r}")
        elif max_p99_ms is not None and p99_val > max_p99_ms:
            failures.append(f"p99_ms {p99_val:.2f} > {max_p99_ms:.2f}")
    elif max_p99_ms is not None:
        failures.append("missing P99 in perf-capture.md (required by M1/R1)")

    for ech in entity_checks:
        section = "execute_entities" if ech.get("phase") == "execute" else "realize_entities"
        cls_name = ech["class"]
        require_present = ech.get("require_present", True)
        row = perf_data.get(section, {}).get(cls_name)
        if row is None:
            if require_present:
                failures.append(f"missing {section} row for {cls_name}")
        else:
            ent_avg_raw = row.get("avg_ms_per_frame")
            if ent_avg_raw is None or not math.isfinite(float(ent_avg_raw)):
                failures.append(f"{section}.{cls_name} non-finite avg_ms/frame={ent_avg_raw!r}")
            elif "max_avg_ms" in ech and float(ent_avg_raw) > float(ech["max_avg_ms"]):
                failures.append(
                    f"{section}.{cls_name} avg_ms/frame={float(ent_avg_raw):.3f} > {ech['max_avg_ms']:.3f}"
                )

    return VerificationResult(
        passed=len(failures) == 0,
        summary=f"perf_capture frames={perf_data['frames']} fps={perf_data['avg_fps']:.1f} avg={perf_data['avg_ms']:.2f}ms",
        metrics={
            "frames": perf_data["frames"],
            "avg_fps": perf_data["avg_fps"],
            "avg_ms": perf_data["avg_ms"],
            "p95_ms": perf_data.get("p95_ms"),
            "p99_ms": perf_data.get("p99_ms"),
            "draws_zero_anomaly": perf_data.get("draws_zero_anomaly"),
        },
        failures=failures,
    )
