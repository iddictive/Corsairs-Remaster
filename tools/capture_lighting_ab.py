#!/usr/bin/env python3
"""Capture side-by-side A/B GPU screenshots: baked .col vs pure dynamic Metal lighting (no .col).

Uses an isolated temporary copy of the player's San Juan street save and spawns directly
into each target indoor/outdoor location without modifying game saves or repo state.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import metal_graphics_settings as settings

RUNTIME_ROOT = ROOT / "experiments/native-metal/.cache/runtime"
ENGINE_BIN = ROOT / "experiments/native-metal/.cache/CorsairsMetal.app/Contents/MacOS/metal-engine"
SDL_LIB = ROOT / "experiments/native-metal/inputs/native/d3d9/sdl2-fixed/lib"
PLAYER_DIR = Path.home() / "Library/Application Support/Iddictive Corsairs"
DEFAULT_SAVE = PLAYER_DIR / "SAVE/Кампот/Сан-Хуан улицы 2"
DEFAULT_OUT = Path(os.environ.get("STORM_LIGHTING_AB_OUT", str(ROOT / "experiments/native-metal/.cache/diagnostics/lighting_ab")))

# (slug, location_id, locator, hour, weather_preset, label)
SCENES = [
    ("tavern",    "SanJuan_tavern",    "reload1_back", 14, "",        "Tavern (SanJuan_tavern)"),
    ("townhall",  "SanJuan_townhall",  "reload1_back", 14, "",        "Residence / Townhall"),
    ("store",     "SanJuan_store",     "reload1_back", 14, "",        "Store (SanJuan_store)"),
    ("church",    "SanJuan_church",    "reload1",      14, "",        "Church (SanJuan_church)"),
    ("shipyard",  "SanJuan_Shipyard",  "reload1_back", 14, "",        "Shipyard (SanJuan_Shipyard)"),
    ("bank",      "SanJuan_Bank",      "reload1_back", 14, "",        "Bank (SanJuan_Bank)"),
    ("prison",    "SanJuan_prison",    "reload1",      14, "",        "Prison (SanJuan_prison)"),
    ("cave",      "SanJuan_Cave",      "reload1_back", 14, "",        "Cave (SanJuan_Cave)"),
    ("house",     "SanJuan_houseSp6",  "reload1",      14, "",        "House (SanJuan_houseSp6)"),
    ("jungle",    "SanJuan_jungle_01", "reload1_back", 14, "14 Hour", "Jungle (Day 14:00)"),
    ("town_day",  "SanJuan_town",      "reload4_back", 14, "14 Hour", "Town Street (Day 14:00)"),
    ("town_night","SanJuan_town",      "reload4_back", 23, "23 Hour", "Town Street (Night 23:00)"),
]


def create_program_overlay(run_dir: Path, loc_id: str, locator: str, hour: int, weather_preset: str) -> None:
    prog_src = RUNTIME_ROOT / "PROGRAM"
    prog_dst = run_dir / "PROGRAM"
    prog_dst.mkdir()
    for entry in prog_src.iterdir():
        if entry.name.lower() == "seadogs.c":
            continue
        os.symlink(entry.resolve(), prog_dst / entry.name)

    seadogs_bytes = (prog_src / "seadogs.c").read_bytes()
    try:
        text = seadogs_bytes.decode("utf-8")
        enc = "utf-8"
    except UnicodeDecodeError:
        text = seadogs_bytes.decode("cp1251", errors="replace")
        enc = "cp1251"

    # Set target clock before WeatherInit() so day/night weather matches the requested hour
    weather_needle = "WeatherInit();"
    if weather_needle not in text:
        raise RuntimeError("Could not locate WeatherInit() in seadogs.c")
    text = text.replace(weather_needle, f"SetCurrentTime({hour}, 0);\n\tWeatherInit();", 1)

    needle = 'LoadMainCharacterInFirstLocation(mainchar.location,"", mainchar.location.from_sea);'
    if needle not in text:
        raise RuntimeError("Could not locate LoadMainCharacterInFirstLocation in seadogs.c")
    lock_weather_line = ""
    if weather_preset:
        lock_weather_line = (
            f'\t\tint abLocIdx = FindLocation("{loc_id}");\n'
            f'\t\tif(abLocIdx >= 0) {{ Locations[abLocIdx].QuestlockWeather = "{weather_preset}"; }}\n'
        )
    override = (
        f'SetCurrentTime({hour}, 0);\n'
        f'{lock_weather_line}'
        f'\t\tLoadMainCharacterInFirstLocation("{loc_id}", "{locator}", mainchar.location.from_sea);'
    )
    patched = text.replace(needle, override, 1)

    # Critical: clear saved street XYZ positions instead of teleporting the character back to street coords!
    tlp_needle = 'SendMessage(&Locations[ldLoc], "l", MSG_LOCATION_TLPCHRPOSITIONS);'
    if tlp_needle not in patched:
        raise RuntimeError("Could not locate MSG_LOCATION_TLPCHRPOSITIONS in seadogs.c")
    patched = patched.replace(
        tlp_needle,
        'SendMessage(&Locations[ldLoc], "l", MSG_LOCATION_CLRCHRPOSITIONS);',
        1,
    )
    (prog_dst / "seadogs.c").write_bytes(patched.encode(enc, errors="replace"))


def patch_engine_ini(run_dir: Path) -> None:
    raw = (RUNTIME_ROOT / "engine.ini").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
    section_match = re.search(r"(?m)^\s*\[", raw)
    global_part = raw[:section_match.start()] if section_match else raw
    rest_part = raw[section_match.start():] if section_match else ""
    updates = {
        "program_directory": ".",
        "run": "bench_boot.c",
        "max_fps": "120",
        "run_in_background": "1",
        "sound_in_background": "0",
        "logs": "0",
        "full_screen": "0",
        "screen_x": "1280",
        "screen_y": "800",
        "vsync": "0",
        "msaa": "0",
    }
    for key, val in updates.items():
        global_part, count = re.subn(rf"(?m)^{re.escape(key)}\s*=.*$", f"{key} = {val}", global_part)
        if count == 0:
            global_part += f"\n{key} = {val}\n"
    (run_dir / "engine.ini").write_text(global_part + rest_part, encoding="utf-8")
    settings.initialize_record(run_dir)
    # Force canonical player Metal lighting settings (dynamic_lighting=1, light_shafts=1, shadow_quality=2)
    record_path = run_dir / "metal_graphics.json"
    if record_path.is_file():
        import json
        rec = json.loads(record_path.read_text())
        rec["dynamic_lighting"] = 1
        rec["light_shafts"] = 1
        rec["shadow_quality"] = 2
        record_path.write_text(json.dumps(rec, indent=2) + "\n")
    settings.apply_engine(run_dir)


def capture_one(
    loc_id: str, locator: str, hour: int, weather_preset: str, no_col: bool, out_png: Path, capture_frame: int = 120
) -> None:
    if out_png.exists():
        out_png.unlink()
    with tempfile.TemporaryDirectory(prefix=f"corsairs_ab_{loc_id}_") as td:
        run_dir = Path(td)
        os.symlink((RUNTIME_ROOT / "RESOURCE").resolve(), run_dir / "RESOURCE")
        create_program_overlay(run_dir, loc_id, locator, hour, weather_preset)
        (run_dir / "SAVE/bench").mkdir(parents=True, exist_ok=True)
        shutil.copy2(DEFAULT_SAVE, run_dir / "SAVE/bench/target_save")
        prof_opts = PLAYER_DIR / "SAVE/Кампот/options/options"
        if prof_opts.is_file():
            (run_dir / "SAVE/Кампот/options").mkdir(parents=True, exist_ok=True)
            shutil.copy2(prof_opts, run_dir / "SAVE/Кампот/options/options")
        for cfg in ("options", "project.df"):
            src_cfg = PLAYER_DIR / cfg if (PLAYER_DIR / cfg).is_file() else RUNTIME_ROOT / cfg
            if src_cfg.is_file():
                shutil.copy2(src_cfg, run_dir / cfg)
        userdata = run_dir / "userdata"
        userdata.mkdir(parents=True, exist_ok=True)
        (run_dir / "bench_boot.c").write_text(
            'void Main()\n{\n    LoadEngineState("SAVE\\\\bench\\\\target_save");\n}\n',
            encoding="ascii",
        )
        patch_engine_ini(run_dir)

        env = settings.launch_environment(run_dir, dict(os.environ))
        env["STORM_USERDATA"] = str(userdata)
        env["STORM_QUIET_CLIENT"] = "0"
        env["STORM_METAL_MODERN_EFFECTS"] = "1"
        env["STORM_METAL_DYNAMIC_LIGHTING"] = "1"
        env["STORM_METAL_LIGHT_SHAFTS"] = "1"
        env["STORM_METAL_SHADOW_QUALITY"] = "2"
        env["STORM_METAL_ISLAND_GEOMETRY"] = "0"
        env["STORM_METAL_ROCKK2"] = "0"
        env["STORM_METAL_PROFILE"] = "1"
        env["STORM_METAL_CAPTURE_PNG"] = str(out_png)
        env["STORM_METAL_CAPTURE_FRAME"] = str(capture_frame)
        env["STORM_METAL_DYNAMIC_NO_COL"] = "1" if no_col else "0"
        prev_dyld = env.get("DYLD_LIBRARY_PATH", "")
        env["DYLD_LIBRARY_PATH"] = f"{SDL_LIB}:{prev_dyld}" if prev_dyld else str(SDL_LIB)

        log_path = run_dir / "run.log"
        with log_path.open("w") as logf:
            proc = subprocess.Popen(
                [str(ENGINE_BIN)],
                cwd=str(run_dir),
                env=env,
                stdout=logf,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
            try:
                deadline = time.time() + 30.0
                while time.time() < deadline:
                    if out_png.is_file() and out_png.stat().st_size > 10000:
                        time.sleep(0.25)
                        break
                    if proc.poll() is not None:
                        break
                    time.sleep(0.15)
            finally:
                try:
                    os.killpg(proc.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                try:
                    proc.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
        if not out_png.is_file() or out_png.stat().st_size < 10000:
            tail = log_path.read_text(errors="replace")[-1500:] if log_path.is_file() else ""
            raise RuntimeError(f"Capture failed for {loc_id} (no_col={no_col}):\n{tail}")


def stitch_ab_and_measure(img_a: Path, img_b: Path, out_ab: Path, title: str) -> tuple[float, float, float, float]:
    """Use macOS CoreGraphics via small ObjC/C helper or Swift to stitch side-by-side and compute mean/std luma."""
    helper_bin = ROOT / "experiments/native-metal/.cache/ab-stitch"
    helper_src = ROOT / "experiments/native-metal/.cache/ab-stitch.mm"
    if not helper_bin.is_file():
        helper_src.write_text(r'''
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <Foundation/Foundation.h>
#include <cmath>
#include <cstdio>
#include <vector>

static CGImageRef loadPng(const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
    CGImageSourceRef src = CGImageSourceCreateWithURL(url, NULL);
    CFRelease(url);
    if (!src) return NULL;
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    CFRelease(src);
    return img;
}

static void stats(CGImageRef img, double &mean, double &sd) {
    size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    std::vector<uint8_t> buf(w * h * 4);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(buf.data(), w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
    CGContextRelease(ctx); CGColorSpaceRelease(cs);
    double sum = 0, sum2 = 0;
    size_t n = w * h;
    for (size_t i = 0; i < n; ++i) {
        double y = (0.2126 * buf[i*4] + 0.7152 * buf[i*4+1] + 0.0722 * buf[i*4+2]) / 255.0;
        sum += y; sum2 += y * y;
    }
    mean = sum / n;
    sd = std::sqrt(std::max(0.0, sum2 / n - mean * mean));
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    CGImageRef a = loadPng(argv[1]), b = loadPng(argv[2]);
    if (!a || !b) return 1;
    double ma, sa, mb, sb;
    stats(a, ma, sa); stats(b, mb, sb);
    size_t w = CGImageGetWidth(a), h = CGImageGetHeight(a);
    size_t outW = w * 2 + 4;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL, outW, h, 8, outW * 4, cs, kCGImageAlphaPremultipliedLast);
    CGContextSetRGBFillColor(ctx, 1, 0.85, 0.2, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, outW, h));
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), a);
    CGContextDrawImage(ctx, CGRectMake(w + 4, 0, w, h), b);
    CGImageRef combined = CGBitmapContextCreateImage(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[3], strlen(argv[3]), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
    CGImageDestinationAddImage(dst, combined, NULL);
    CGImageDestinationFinalize(dst);
    CFRelease(dst); CFRelease(url); CGImageRelease(combined); CGContextRelease(ctx); CGColorSpaceRelease(cs);
    CGImageRelease(a); CGImageRelease(b);
    printf("%.4f %.4f %.4f %.4f\n", ma, sa, mb, sb);
    return 0;
}
''')
        subprocess.run([
            "clang++", "-O2", "-std=c++20", "-framework", "CoreGraphics", "-framework", "ImageIO",
            "-framework", "Foundation", str(helper_src), "-o", str(helper_bin)
        ], check=True)
    out = subprocess.check_output([str(helper_bin), str(img_a), str(img_b), str(out_ab)], text=True).strip()
    ma, sa, mb, sb = map(float, out.split())
    return ma, sa, mb, sb


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--only", nargs="*", help="Only run named scene slugs")
    parser.add_argument("--frame", type=int, default=120)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    selected = [s for s in SCENES if not args.only or s[0] in args.only]
    print(f"{'Scene':12s} | {'Orig(.col) mean/std':20s} | {'Dyn(no .col) mean/std':22s} | {'Delta':8s}")
    print("-" * 72)
    for slug, loc_id, locator, hour, weather_preset, label in selected:
        pa = args.out / f"{slug}_A_col.png"
        pb = args.out / f"{slug}_B_nocol.png"
        pab = args.out / f"{slug}_AB.png"
        capture_one(loc_id, locator, hour, weather_preset, False, pa, args.frame)
        capture_one(loc_id, locator, hour, weather_preset, True, pb, args.frame)
        ma, sa, mb, sb = stitch_ab_and_measure(pa, pb, pab, label)
        delta = (mb - ma) * 100.0
        print(f"{slug:12s} | {ma:.3f} / {sa:.3f}        | {mb:.3f} / {sb:.3f}          | {delta:+5.1f}%")


if __name__ == "__main__":
    main()
