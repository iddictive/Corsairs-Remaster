"""Isolated temporary startup root builder for opaque-box E2E runs."""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import (
    DEFAULT_INSTALLED_APP,
    DEFAULT_LIVE_USER_DIR,
    DEFAULT_STAGED_APP,
    NATIVE_HEIGHT,
    NATIVE_METAL_DIR,
    NATIVE_WIDTH,
    TARGET_SAVE_NAME,
    TARGET_SAVE_PROFILE,
    TOOLS_DIR,
)

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import metal_graphics_settings as settings  # noqa: E402

ENGINE_PROCESS_SUFFIXES = ("/metal-engine", "/native-engine", "/engine-1", "engine.exe")

DEFAULT_ENGINE_INI_TEMPLATE = """\
modules path = modules\\
full_screen = 1
window_borders = 0
PostProcess = 0
max_fps = 120
screen_x = 2056
screen_y = 1329
lockable_back_buffer = 0
show_exinfo = 0
screen_bpp = D3DFMT_X8R8G8B8
texture_degradation = 0
controls = pcs_controls
program_directory = PROGRAM
program_bin_directory = PROGRAM_BIN
run = seadogs.c
show_fps = 1
safe_render = 0
texture_log = 0
geometry_log = 0
NearClipPlane = 0.115
FarClipPlane = 32000.0
debugwindow = 1
mem_profile = memory.mp
startFontIniFile = resource\\ini\\fonts.ini
font = interface_normal
firstlaunch = 0
HyperThreading = 1
EnableSSE = 1
adapter = 0
vsync = 1
msaa = 0
fov_multiplier = 1.0
screenshot_format = jpg
display_mode = 0
run_in_background = 1

[sea]
foamenable = 1
seadebug = 0

[script]
debuginfo = 0
codefiles = 0
runtimelog = 1
tracefiles = 1

[compatibility]
target_version = teho

[sound]
sound path = resource\\sounds\\

[controls]
ondebugkeys = 0
"""


def is_engine_running() -> tuple[bool, list[str]]:
    """Return (running, matching_process_lines) without touching any lock file."""
    output = subprocess.check_output(["ps", "-axo", "pid=,comm="], text=True)
    matches: list[str] = []
    for raw in output.splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split(None, 1)
        comm = parts[1] if len(parts) > 1 else parts[0]
        if any(comm.endswith(suffix) or suffix in comm for suffix in ENGINE_PROCESS_SUFFIXES):
            matches.append(line)
    return (len(matches) > 0, matches)


def resolve_default_binary(explicit_binary: Path | None = None) -> Path | None:
    """Locate the native metal-engine binary (never launches it)."""
    if explicit_binary is not None:
        return explicit_binary if explicit_binary.is_file() else None
    candidates = [
        DEFAULT_INSTALLED_APP / "Contents" / "MacOS" / "metal-engine",
        DEFAULT_STAGED_APP / "Contents" / "MacOS" / "metal-engine",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def resolve_resources_dir(binary: Path | None = None) -> Path | None:
    """Resolve Contents/Resources alongside a bundle binary or installed app."""
    if binary is not None:
        bundle_resources = binary.resolve().parent.parent / "Resources"
        if (bundle_resources / "PROGRAM").is_dir() and (bundle_resources / "RESOURCE").is_dir():
            return bundle_resources
    for app in (DEFAULT_INSTALLED_APP, DEFAULT_STAGED_APP):
        res = app / "Contents" / "Resources"
        if (res / "PROGRAM").is_dir() and (res / "RESOURCE").is_dir():
            return res
    runtime = NATIVE_METAL_DIR / ".cache" / "runtime"
    if (runtime / "PROGRAM").is_dir() and (runtime / "RESOURCE").is_dir():
        return runtime
    return None


def generate_seadogs_autoload_wrapper(
    source_text: str,
    save_rel_path: str = r"SAVE\e2e\puertorico_sea",
    profile_name: str = "e2e",
    strict: bool = False,
) -> str:
    """Return temp-only seadogs.c text that fires evntLoad on first menu tick.

    Never modifies src/gameplay/ or installed resources; caller writes result to
    the isolated temp startup root's PROGRAM/seadogs.c.
    """
    newline = "\r\n" if "\r\n" in source_text else "\n"
    text = source_text.replace("\r\n", "\n")

    logo_marker = "LoadGameOptions();"
    start_marker = "LaunchMainMenu();"
    has_markers = (logo_marker in text) and (start_marker in text)

    if not has_markers:
        if strict:
            raise ValueError("seadogs.c missing expected Main_LogoVideo / Main_Start markers")
        # Clean synthetic fallback for dry-run tests with minimal fixtures
        fallback = (
            "// E2E synthetic boot wrapper fallback\n"
            + text.rstrip("\n")
            + "\n\nvoid E2E_AutoLoadBoot()\n{\n"
            + f'    PlayerProfile.name = "{profile_name}";\n'
            + '    SetEventHandler("evntLoad", "LoadGame", 1);\n'
            + f'    PostEvent("evntLoad", 0, "s", "{save_rel_path}");\n'
            + '    Event("evntPreLoad");\n'
            + "}\n\n"
            + "void E2E_OnSeaReady()\n{\n"
            + '    Trace("E2E_SEA_READY");\n'
            + '    CI_CreateAndSetControls("", "Ship_E2E_Ready", -1, 0, false);\n'
            + "}\n"
        )
        return fallback.replace("\n", newline)

    patched = text.replace(
        logo_marker,
        "LoadGameOptions();\n\tInterfaceStates.SkipStartVideo = 1;",
        1,
    )
    patched = patched.replace(
        start_marker,
        'LaunchMainMenu();\n\tSetEventHandler("frame", "E2E_AutoLoadBoot", 1);',
        1,
    )
    save_start_marker = "SaveStartGameParam();"
    load_state_marker = "LoadEngineState(pchar.savegamename);"
    ready_stmt = 'Trace("E2E_SEA_READY");\n\tCI_CreateAndSetControls("", "Ship_E2E_Ready", -1, 0, false);'
    if save_start_marker in patched:
        patched = patched.replace(
            save_start_marker,
            f"SaveStartGameParam();\n\t{ready_stmt}",
            1,
        )
    elif load_state_marker in patched:
        patched = patched.replace(
            load_state_marker,
            f"LoadEngineState(pchar.savegamename);\n\t{ready_stmt}",
            1,
        )
    boot_fn = (
        "\n\nvoid E2E_AutoLoadBoot()\n"
        "{\n"
        '\tDelEventHandler("frame", "E2E_AutoLoadBoot");\n'
        f'\tPlayerProfile.name = "{profile_name}";\n'
        "\tInterfaceStates.Launched = false;\n"
        '\tSendMessage(&GameInterface, "l", MSG_INTERFACE_RELEASE);\n'
        "\tResetSound();\n"
        '\tSetEventHandler("evntLoad", "LoadGame", 1);\n'
        f'\tPostEvent("evntLoad", 0, "s", "{save_rel_path}");\n'
        '\tEvent("evntPreLoad");\n'
        "}\n"
    )
    patched = patched.rstrip("\n") + boot_fn
    return patched.replace("\n", newline)


def _upsert_ini_key(section_text: str, key: str, value: str) -> str:
    pattern = re.compile(rf"(?m)^{re.escape(key)}\s*=.*$")
    if pattern.search(section_text):
        return pattern.sub(f"{key} = {value}", section_text, count=1)
    suffix = "" if not section_text or section_text.endswith("\n") else "\n"
    return f"{section_text}{suffix}{key} = {value}\n"


def patch_engine_ini(
    source_text: str,
    width: int = NATIVE_WIDTH,
    height: int = NATIVE_HEIGHT,
    full_screen: bool = True,
    vsync: bool = True,
    max_fps: int = 120,
    run_in_background: bool = True,
    runtimelog: bool = True,
    tracefiles: bool = True,
) -> str:
    """Patch global and [script] sections of an isolated engine.ini copy."""
    text = source_text.replace("\r\n", "\n")
    first_section = re.search(r"(?m)^\s*\[", text)
    if first_section:
        global_part = text[: first_section.start()]
        rest_part = text[first_section.start() :]
    else:
        global_part = text
        rest_part = ""

    for k, v in (
        ("full_screen", "1" if full_screen else "0"),
        ("screen_x", str(width)),
        ("screen_y", str(height)),
        ("display_mode", "0"),
        ("vsync", "1" if vsync else "0"),
        ("max_fps", str(max_fps)),
        ("run_in_background", "1" if run_in_background else "0"),
    ):
        global_part = _upsert_ini_key(global_part, k, v)

    # Update or create [script] section
    script_match = re.search(r"(?ms)^\[script\]\s*\n(.*?)(?=^\[|\Z)", rest_part)
    if script_match:
        body = script_match.group(1)
        body = _upsert_ini_key(body, "runtimelog", "1" if runtimelog else "0")
        body = _upsert_ini_key(body, "tracefiles", "1" if tracefiles else "0")
        rest_part = rest_part[: script_match.start(1)] + body + rest_part[script_match.end(1) :]
    else:
        suffix = "" if not rest_part or rest_part.endswith("\n") else "\n"
        rest_part += (
            f"{suffix}[script]\n"
            f"runtimelog = {'1' if runtimelog else '0'}\n"
            f"tracefiles = {'1' if tracefiles else '0'}\n"
        )
    return global_part + rest_part


def write_metal_graphics(
    runtime_dir: Path,
    *,
    resolution: int = 4,
    width: int = NATIVE_WIDTH,
    height: int = NATIVE_HEIGHT,
    display_width: int = NATIVE_WIDTH,
    display_height: int = NATIVE_HEIGHT,
    vsync: bool = True,
    full_screen: bool = True,
    upscaling: int = 0,
    antialiasing_mode: int = 0,
    shadow_quality: int = 1,
    modern_water: bool = True,
    modern_lighting: bool = True,
    dynamic_lighting: bool = True,
    cinematic: bool = True,
    light_shafts: bool = True,
    dynamic_sky: bool = False,
) -> Path:
    """Write `metal_graphics` in `runtime_dir` and apply it via metal_graphics_settings."""
    lines = [
        f"dynamic_lighting={int(dynamic_lighting)}",
        f"shadow_quality={int(shadow_quality)}",
        f"modern_water={int(modern_water)}",
        f"modern_lighting={int(modern_lighting)}",
        f"cinematic={int(cinematic)}",
        f"light_shafts={int(light_shafts)}",
        f"dynamic_sky={int(dynamic_sky)}",
        f"antialiasing={int(antialiasing_mode != 0)}",
        f"antialiasing_mode={int(antialiasing_mode)}",
        f"upscaling={int(upscaling)}",
        f"vsync={int(vsync)}",
        f"full_screen={int(full_screen)}",
        f"resolution={int(resolution)}",
        f"resolution_width={int(width)}",
        f"resolution_height={int(height)}",
        f"display_width={int(display_width)}",
        f"display_height={int(display_height)}",
    ]
    record_path = runtime_dir / settings.METAL_OPTIONS
    record_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    settings.initialize_record(runtime_dir)
    settings.apply_engine(runtime_dir)
    return record_path


@dataclass
class IsolatedStartupRoot:
    """Self-cleaning temporary startup root for isolated game launches."""

    root: Path
    userdata_dir: Path
    logs_dir: Path
    artifacts_dir: Path
    save_file: Path
    seadogs_wrapper: Path
    frame_trace_path: Path
    telemetry_path: Path
    perf_output_path: Path
    launch_log_path: Path
    _tempdir: tempfile.TemporaryDirectory[str] | None = field(default=None, repr=False)

    def build_launch_env(
        self,
        *,
        autocapture_sec: float = 8.0,
        perf_exit: bool = True,
        perf_stress: bool = False,
        upscaling_override: int | None = None,
        extra_env: dict[str, str] | None = None,
        base_env: dict[str, str] | None = None,
    ) -> dict[str, str]:
        """Construct clean launch environment anchored to this isolated root."""
        inherited = dict(os.environ if base_env is None else base_env)
        for drop_prefix in ("DXVK_", "MVK_", "VULKAN_"):
            for key in [k for k in inherited if k.startswith(drop_prefix)]:
                inherited.pop(key, None)
        inherited.pop("STORM_METAL_GPU_CAPTURE", None)
        for env_key in (*settings.ENV_KEYS.values(), *settings.INTEGER_ENV_KEYS.values()):
            inherited.pop(env_key, None)
        if upscaling_override is not None:
            inherited["STORM_METAL_UPSCALING"] = str(int(upscaling_override))

        env = settings.launch_environment(self.root, inherited)
        env["STORM_USERDATA"] = str(self.userdata_dir.resolve())
        env["STORM_QUIET_CLIENT"] = "0"
        env["STORM_METAL_PROFILE"] = "1"
        env["STORM_METAL_MODERN_EFFECTS"] = "1"
        env["STORM_METAL_ISLAND_GEOMETRY"] = "0"
        env["STORM_METAL_ROCKK2"] = "0"
        env["STORM_CONTROL_TRACE"] = "1"
        env["STORM_METAL_FRAME_TRACE"] = str(self.frame_trace_path.resolve())
        env["STORM_METAL_DEV_TELEMETRY"] = str(self.telemetry_path.resolve())
        env["STORM_PERF_AUTOCAPTURE"] = f"{float(autocapture_sec):.2f}"
        env["STORM_PERF_OUTPUT"] = str(self.perf_output_path.resolve())
        env["STORM_PERF_EXIT"] = "1" if perf_exit else "0"
        if perf_stress:
            env["STORM_PERF_STRESS"] = "1"
        else:
            env.pop("STORM_PERF_STRESS", None)
        if extra_env:
            env.update(extra_env)
        return env

    def cleanup(self) -> None:
        if self._tempdir is not None:
            self._tempdir.cleanup()
            self._tempdir = None

    def __enter__(self) -> "IsolatedStartupRoot":
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self.cleanup()


def create_isolated_startup_root(
    *,
    resources_dir: Path | None = None,
    live_user_dir: Path = DEFAULT_LIVE_USER_DIR,
    save_source: Path | None = None,
    options_source: Path | None = None,
    upscaling: int = 0,
    antialiasing_mode: int = 0,
    shadow_quality: int = 1,
    modern_water: bool = True,
    modern_lighting: bool = True,
    dynamic_sky: bool = False,
    vsync: bool = True,
    full_screen: bool = True,
    resolution: int = 4,
    width: int = NATIVE_WIDTH,
    height: int = NATIVE_HEIGHT,
    allow_synthetic_fallback: bool = True,
    run_id: str = "run",
) -> IsolatedStartupRoot:
    """Create an isolated temp startup root without touching live user state or app bundle."""
    tempdir = tempfile.TemporaryDirectory(prefix="corsairs_e2e_")
    root = Path(tempdir.name)
    try:
        userdata_dir = root / "userdata"
        logs_dir = userdata_dir / "Logs"
        artifacts_dir = root / "artifacts"
        save_dir = root / "SAVE" / "e2e"
        save_opts_dir = save_dir / "options"
        program_dir = root / "PROGRAM"

        logs_dir.mkdir(parents=True, exist_ok=True)
        (root / "logs").mkdir(parents=True, exist_ok=True)
        artifacts_dir.mkdir(parents=True, exist_ok=True)
        save_opts_dir.mkdir(parents=True, exist_ok=True)
        program_dir.mkdir(parents=True, exist_ok=True)

        resolved_res = resources_dir if resources_dir is not None else resolve_resources_dir()

        # RESOURCE symlink (or synthetic dir in dry-run tests without installed app)
        if resolved_res is not None and (resolved_res / "RESOURCE").is_dir():
            (root / "RESOURCE").symlink_to(resolved_res / "RESOURCE", target_is_directory=True)
        elif allow_synthetic_fallback:
            (root / "RESOURCE").mkdir(exist_ok=True)
        else:
            raise FileNotFoundError("Cannot locate RESOURCE directory for isolated startup root")

        # PROGRAM per-entry symlinks + temp-only seadogs.c evntLoad wrapper
        seadogs_src: Path | None = None
        if resolved_res is not None and (resolved_res / "PROGRAM").is_dir():
            src_program = resolved_res / "PROGRAM"
            for entry in src_program.iterdir():
                if entry.name.lower() == "seadogs.c":
                    seadogs_src = entry
                    continue
                (program_dir / entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
        elif not allow_synthetic_fallback:
            raise FileNotFoundError("Cannot locate PROGRAM directory for isolated startup root")

        if seadogs_src is not None and seadogs_src.is_file():
            raw_bytes = seadogs_src.read_bytes()
            # PROGRAM/seadogs.c is UTF-8 per manifest.json; fall back to cp1251 if needed
            try:
                seadogs_text = raw_bytes.decode("utf-8")
                out_encoding = "utf-8"
            except UnicodeDecodeError:
                seadogs_text = raw_bytes.decode("cp1251", errors="replace")
                out_encoding = "cp1251"
            wrapped = generate_seadogs_autoload_wrapper(seadogs_text, strict=False)
            seadogs_dst = program_dir / "seadogs.c"
            seadogs_dst.write_bytes(wrapped.encode(out_encoding, errors="replace"))
        elif allow_synthetic_fallback:
            seadogs_dst = program_dir / "seadogs.c"
            wrapped = generate_seadogs_autoload_wrapper("void Main() {}", strict=False)
            seadogs_dst.write_text(wrapped, encoding="utf-8")
        else:
            raise FileNotFoundError("Cannot locate PROGRAM/seadogs.c")

        # Copy target save to ASCII SAVE/e2e/puertorico_sea
        src_save = (
            save_source
            if save_source is not None
            else (live_user_dir / "SAVE" / TARGET_SAVE_PROFILE / TARGET_SAVE_NAME)
        )
        dst_save = save_dir / "puertorico_sea"
        if src_save.is_file():
            shutil.copy2(src_save, dst_save)
        elif allow_synthetic_fallback:
            dst_save.write_bytes(b"SYNTHETIC_E2E_SAVE_PLACEHOLDER\n")
        else:
            raise FileNotFoundError(f"Target save not found: {src_save}")

        src_save_opts = (
            options_source
            if options_source is not None
            else (live_user_dir / "SAVE" / TARGET_SAVE_PROFILE / "options" / "options")
        )
        if src_save_opts.is_file():
            shutil.copy2(src_save_opts, save_opts_dir / "options")

        # Copy baseline root files (options, project.df, engine.ini)
        for fname in ("options", "project.df"):
            for candidate_dir in (
                resolved_res,
                live_user_dir,
                NATIVE_METAL_DIR / ".cache" / "runtime",
            ):
                if candidate_dir is not None and (candidate_dir / fname).is_file():
                    shutil.copy2(candidate_dir / fname, root / fname)
                    break

        ini_source = DEFAULT_ENGINE_INI_TEMPLATE
        for candidate_dir in (
            resolved_res,
            NATIVE_METAL_DIR / ".cache" / "runtime",
            live_user_dir,
        ):
            if candidate_dir is not None and (candidate_dir / "engine.ini").is_file():
                ini_source = (candidate_dir / "engine.ini").read_text(encoding="utf-8-sig")
                break

        (root / "engine.ini").write_text(
            patch_engine_ini(
                ini_source,
                width=width,
                height=height,
                full_screen=full_screen,
                vsync=vsync,
                max_fps=120,
                run_in_background=True,
                runtimelog=True,
                tracefiles=True,
            ),
            encoding="utf-8",
        )

        write_metal_graphics(
            root,
            resolution=resolution,
            width=width,
            height=height,
            display_width=width,
            display_height=height,
            vsync=vsync,
            full_screen=full_screen,
            upscaling=upscaling,
            antialiasing_mode=antialiasing_mode,
            shadow_quality=shadow_quality,
            modern_water=modern_water,
            modern_lighting=modern_lighting,
            dynamic_sky=dynamic_sky,
        )

        # Fresh unused paths (STORM_METAL_FRAME_TRACE opens with "wx")
        frame_trace_path = artifacts_dir / f"{run_id}-renderer-frames.csv"
        telemetry_path = artifacts_dir / f"{run_id}-telemetry.json"
        perf_output_path = artifacts_dir / f"{run_id}-perf-capture.md"
        launch_log_path = artifacts_dir / f"{run_id}-launch.log"

        return IsolatedStartupRoot(
            root=root,
            userdata_dir=userdata_dir,
            logs_dir=logs_dir,
            artifacts_dir=artifacts_dir,
            save_file=dst_save,
            seadogs_wrapper=seadogs_dst,
            frame_trace_path=frame_trace_path,
            telemetry_path=telemetry_path,
            perf_output_path=perf_output_path,
            launch_log_path=launch_log_path,
            _tempdir=tempdir,
        )
    except Exception:
        tempdir.cleanup()
        raise
