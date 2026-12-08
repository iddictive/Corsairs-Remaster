#!/usr/bin/env python3
"""Launch interactive location tour with pure dynamic Metal lighting (no .col).

Starts the dev metal-engine in an isolated temporary runtime with STORM_METAL_DYNAMIC_NO_COL=1,
cycles the player through representative interiors, caves, and day/night streets every N seconds,
and provides hotkeys:
  9 — next location immediately
  8 — previous location
  0 — pause / resume auto-advance
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import metal_graphics_settings as settings

RUNTIME_ROOT = ROOT / "experiments/native-metal/.cache/runtime"
ENGINE_BIN = ROOT / "experiments/native-metal/.cache/CorsairsMetal.app/Contents/MacOS/metal-engine"
SDL_LIB = ROOT / "experiments/native-metal/inputs/native/d3d9/sdl2-fixed/lib"
PLAYER_DIR = Path.home() / "Library/Application Support/Iddictive Corsairs"
DEFAULT_SAVE = PLAYER_DIR / "SAVE/Кампот/Сан-Хуан улицы 2"
TOUR_DIR = Path("/tmp/corsairs_lighting_tour")

# (location_id, reload_locator, hour, weather_preset, rus_title)
TOUR_STOPS = [
    ("SanJuan_tavern",          "reload1", 14, "",        "Таверна"),
    ("SanJuan_townhall",        "reload1", 14, "",        "Резиденция губернатора"),
    ("SanJuan_store",           "reload1", 14, "",        "Магазин"),
    ("SanJuan_church",          "reload1", 14, "",        "Церковь"),
    ("SanJuan_Shipyard",        "reload1", 14, "",        "Верфь"),
    ("SanJuan_Bank",            "reload1", 14, "",        "Ростовщик / Банк"),
    ("SanJuan_PortOffice",      "reload1", 14, "",        "Портовое управление"),
    ("SanJuan_houseSp6",        "reload1", 14, "",        "Жилой дом"),
    ("SanJuan_tavern_upstairs", "reload1", 14, "",        "Комната в таверне"),
    ("SanJuan_prison",          "reload1", 14, "",        "Тюрьма"),
    ("SanJuan_Cave",            "reload1", 14, "",        "Пещера"),
    ("SanJuan_jungle_01",       "reload1", 14, "14 Hour", "Джунгли днём"),
    ("SanJuan_town",            "reload4", 14, "14 Hour", "Город днём (14:00)"),
    ("SanJuan_town",            "reload4", 23, "23 Hour", "Город ночью (23:00)"),
]


def build_tour_script(interval_ms: int, no_col: bool) -> str:
    n = len(TOUR_STOPS)
    mode_tag = "БЕЗ .col (динамика)" if no_col else "ОРИГИНАЛ (.col)"
    cases_loc = []
    cases_ltr = []
    cases_hr = []
    cases_w = []
    cases_lbl = []
    for i, (loc, ltr, hr, w, lbl) in enumerate(TOUR_STOPS):
        cases_loc.append(f'        case {i}: return "{loc}"; break;')
        cases_ltr.append(f'        case {i}: return "{ltr}"; break;')
        cases_hr.append(f'        case {i}: return {hr}; break;')
        cases_w.append(f'        case {i}: return "{w}"; break;')
        cases_lbl.append(f'        case {i}: return "{lbl}"; break;')

    return f'''
// === Interactive Lighting Tour (injected by launch_lighting_tour.py) ===
int g_LightTourIdx = 0;
int g_LightTourGen = 0;
bool g_LightTourPaused = false;
int g_LightTourIntervalMs = {interval_ms};
int g_LightTourCount = {n};

string LightTour_Loc(int idx)
{{
    switch(idx)
    {{
{chr(10).join(cases_loc)}
    }}
    return "SanJuan_tavern";
}}

string LightTour_Ltr(int idx)
{{
    switch(idx)
    {{
{chr(10).join(cases_ltr)}
    }}
    return "reload1";
}}

int LightTour_Hour(int idx)
{{
    switch(idx)
    {{
{chr(10).join(cases_hr)}
    }}
    return 14;
}}

string LightTour_Weather(int idx)
{{
    switch(idx)
    {{
{chr(10).join(cases_w)}
    }}
    return "";
}}

string LightTour_Label(int idx)
{{
    switch(idx)
    {{
{chr(10).join(cases_lbl)}
    }}
    return "";
}}

void LightTour_Announce()
{{
    string pauseStr = "";
    if (g_LightTourPaused) pauseStr = " [ПАУЗА]";
    Log_Info("[" + (g_LightTourIdx + 1) + "/" + g_LightTourCount + "] " + LightTour_Label(g_LightTourIdx) + " ({mode_tag})" + pauseStr);
    Log_Info("Клавиши: 9 = след. | 8 = пред. | 0 = пауза авто-тура");
}}

void LightTour_ScheduleNext()
{{
    g_LightTourGen = g_LightTourGen + 1;
    if (!g_LightTourPaused)
    {{
        PostEvent("evntLightTourTick", g_LightTourIntervalMs, "l", g_LightTourGen);
    }}
}}

void LightTour_Go(int idx)
{{
    if (idx < 0) idx = g_LightTourCount - 1;
    if (idx >= g_LightTourCount) idx = 0;
    g_LightTourIdx = idx;

    string locId = LightTour_Loc(idx);
    string ltr = LightTour_Ltr(idx);
    int hr = LightTour_Hour(idx);
    string wPreset = LightTour_Weather(idx);

    SetCurrentTime(hr, 0);
    int lIdx = FindLocation(locId);
    if (lIdx >= 0 && wPreset != "")
    {{
        Locations[lIdx].QuestlockWeather = wPreset;
    }}
    DoQuestReloadToLocation(locId, "reload", ltr, "");
    PostEvent("evntLightTourAnnounce", 900);
    LightTour_ScheduleNext();
}}

void LightTour_OnAnnounce()
{{
    LightTour_Announce();
}}

void LightTour_OnTick()
{{
    int gen = GetEventData();
    if (gen != g_LightTourGen) return;
    if (g_LightTourPaused) return;
    if (sti(InterfaceStates.Launched) != 0 || DialogRun)
    {{
        LightTour_ScheduleNext();
        return;
    }}
    LightTour_Go(g_LightTourIdx + 1);
}}

void LightTour_InitControls()
{{
    CI_CreateAndSetControls("PrimaryLand", "LightTour_Next", CI_GetKeyCode("KEY_9"), 0, true);
    MapControlToGroup("LightTour_Next", "FightModeControls");
    MapControlToGroup("LightTour_Next", "BattleInterfaceControls");
    CI_CreateAndSetControls("PrimaryLand", "LightTour_Prev", CI_GetKeyCode("KEY_8"), 0, true);
    MapControlToGroup("LightTour_Prev", "FightModeControls");
    MapControlToGroup("LightTour_Prev", "BattleInterfaceControls");
    CI_CreateAndSetControls("PrimaryLand", "LightTour_Pause", CI_GetKeyCode("KEY_0"), 0, true);
    MapControlToGroup("LightTour_Pause", "FightModeControls");
    MapControlToGroup("LightTour_Pause", "BattleInterfaceControls");
}}
'''


def setup_tour_runtime(run_dir: Path, interval_sec: int, no_col: bool) -> None:
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)
    os.symlink((RUNTIME_ROOT / "RESOURCE").resolve(), run_dir / "RESOURCE")

    prog_src = RUNTIME_ROOT / "PROGRAM"
    prog_dst = run_dir / "PROGRAM"
    prog_dst.mkdir()
    for entry in prog_src.iterdir():
        if entry.name.lower() == "seadogs.c":
            continue
        os.symlink(entry.resolve(), prog_dst / entry.name)

    raw_seadogs = (prog_src / "seadogs.c").read_bytes()
    try:
        text = raw_seadogs.decode("utf-8")
        seadogs_enc = "utf-8"
    except UnicodeDecodeError:
        text = raw_seadogs.decode("cp1251", errors="replace")
        seadogs_enc = "cp1251"

    # 0. Replace LaunchMainMenu() in Main() so full ControlsInit()/pcs_controls runs, then auto-loads the tour save
    menu_needle = "LaunchMainMenu();"
    if menu_needle not in text:
        raise RuntimeError("LaunchMainMenu() not found in seadogs.c")
    text = text.replace(menu_needle, 'LoadEngineState("SAVE\\\\tour\\\\target_save");', 1)

    # 1. Start straight in SanJuan_tavern (reload1) with cleared saved street coords
    first_loc, first_ltr, first_hr, _, _ = TOUR_STOPS[0]
    weather_needle = "WeatherInit();"
    if weather_needle not in text:
        raise RuntimeError("WeatherInit() not found in seadogs.c")
    text = text.replace(weather_needle, f"SetCurrentTime({first_hr}, 0);\n\tWeatherInit();", 1)

    load_needle = 'LoadMainCharacterInFirstLocation(mainchar.location,"", mainchar.location.from_sea);'
    if load_needle not in text:
        raise RuntimeError("LoadMainCharacterInFirstLocation not found in seadogs.c")
    text = text.replace(
        load_needle,
        f'LoadMainCharacterInFirstLocation("{first_loc}", "{first_ltr}_back", mainchar.location.from_sea);',
        1,
    )

    init_ctrl_needle = 'SeaPhonk_InitControls();'
    if init_ctrl_needle not in text:
        raise RuntimeError("SeaPhonk_InitControls() not found in seadogs.c")
    text = text.replace(
        init_ctrl_needle,
        init_ctrl_needle + '\n'
        '\tLightTour_InitControls();\n'
        '\tPostEvent("evntLightTourAnnounce", 1200);\n'
        '\tLightTour_ScheduleNext();',
        1,
    )

    tlp_needle = 'SendMessage(&Locations[ldLoc], "l", MSG_LOCATION_TLPCHRPOSITIONS);'
    if tlp_needle not in text:
        raise RuntimeError("MSG_LOCATION_TLPCHRPOSITIONS not found in seadogs.c")
    text = text.replace(
        tlp_needle,
        'SendMessage(&Locations[ldLoc], "l", MSG_LOCATION_CLRCHRPOSITIONS);',
        1,
    )

    # 2. Hook hotkeys 9 / 8 / 0 inside ControlProcess
    ctrl_needle = 'if (ControlName == "BOAL_Control")\t{ LaunchDebuderMenu(); return; }'
    if ctrl_needle not in text:
        raise RuntimeError("BOAL_Control hook not found in seadogs.c")
    hotkey_block = (
        ctrl_needle + '\n'
        '\tif (ControlName == "LightTour_Next")  { LightTour_Go(g_LightTourIdx + 1); return; }\n'
        '\tif (ControlName == "LightTour_Prev")  { LightTour_Go(g_LightTourIdx - 1); return; }\n'
        '\tif (ControlName == "LightTour_Pause") {\n'
        '\t\tg_LightTourPaused = !g_LightTourPaused;\n'
        '\t\tLightTour_ScheduleNext();\n'
        '\t\tLightTour_Announce();\n'
        '\t\treturn;\n'
        '\t}'
    )
    text = text.replace(ctrl_needle, hotkey_block, 1)

    # 3. Register event handlers and insert tour functions BEFORE OnLoad()
    ev_needle = '#event_handler("StopQuestCheckProcessFreeze","ProcessStopQuestCheckProcessFreeze");'
    if ev_needle not in text:
        raise RuntimeError("Event handler anchor not found in seadogs.c")
    text = text.replace(
        ev_needle,
        ev_needle
        + '\n#event_handler("evntLightTourAnnounce", "LightTour_OnAnnounce");'
        + '\n#event_handler("evntLightTourTick", "LightTour_OnTick");\n'
        + build_tour_script(interval_sec * 1000, no_col),
        1,
    )
    (prog_dst / "seadogs.c").write_bytes(text.encode(seadogs_enc, errors="replace"))

    # Copy save & configs
    (run_dir / "SAVE/tour").mkdir(parents=True, exist_ok=True)
    shutil.copy2(DEFAULT_SAVE, run_dir / "SAVE/tour/target_save")
    prof_opts = PLAYER_DIR / "SAVE/Кампот/options/options"
    if prof_opts.is_file():
        (run_dir / "SAVE/Кампот/options").mkdir(parents=True, exist_ok=True)
        shutil.copy2(prof_opts, run_dir / "SAVE/Кампот/options/options")
    for cfg in ("options", "project.df"):
        src_cfg = PLAYER_DIR / cfg if (PLAYER_DIR / cfg).is_file() else RUNTIME_ROOT / cfg
        if src_cfg.is_file():
            shutil.copy2(src_cfg, run_dir / cfg)

    # Patch engine.ini: normal seadogs.c boot (so pcs_controls/WASD/mouse initialize), large window, dynamic lighting
    raw = (RUNTIME_ROOT / "engine.ini").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
    section_match = re.search(r"(?m)^\s*\[", raw)
    global_part = raw[:section_match.start()] if section_match else raw
    rest_part = raw[section_match.start():] if section_match else ""
    updates = {
        "program_directory": "PROGRAM",
        "run": "seadogs.c",
        "max_fps": "120",
        "run_in_background": "1",
        "sound_in_background": "0",
        "logs": "1",
        "full_screen": "0",
        "screen_x": "1440",
        "screen_y": "900",
        "vsync": "1",
        "msaa": "0",
    }
    for key, val in updates.items():
        global_part, count = re.subn(rf"(?m)^{re.escape(key)}\s*=.*$", f"{key} = {val}", global_part)
        if count == 0:
            global_part += f"\n{key} = {val}\n"
    (run_dir / "engine.ini").write_text(global_part + rest_part, encoding="utf-8")

    settings.initialize_record(run_dir)
    record_path = run_dir / "metal_graphics.json"
    if record_path.is_file():
        rec = json.loads(record_path.read_text())
        rec["dynamic_lighting"] = 1
        rec["light_shafts"] = 1
        rec["shadow_quality"] = 2
        record_path.write_text(json.dumps(rec, indent=2) + "\n")
    settings.apply_engine(run_dir)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--interval", type=int, default=12, help="Seconds per location (default: 12)")
    parser.add_argument("--with-col", action="store_true", help="Run with original .col instead of pure dynamic")
    args = parser.parse_args()

    no_col = not args.with_col
    setup_tour_runtime(TOUR_DIR, args.interval, no_col)
    userdata = TOUR_DIR / "userdata"
    userdata.mkdir(parents=True, exist_ok=True)

    env = settings.launch_environment(TOUR_DIR, dict(os.environ))
    env["STORM_USERDATA"] = str(userdata)
    env["STORM_QUIET_CLIENT"] = "0"
    env["STORM_METAL_MODERN_EFFECTS"] = "1"
    env["STORM_METAL_DYNAMIC_LIGHTING"] = "1"
    env["STORM_METAL_LIGHT_SHAFTS"] = "1"
    env["STORM_METAL_SHADOW_QUALITY"] = "2"
    env["STORM_METAL_ISLAND_GEOMETRY"] = "0"
    env["STORM_METAL_ROCKK2"] = "0"
    env["STORM_METAL_DYNAMIC_NO_COL"] = "1" if no_col else "0"
    prev_dyld = env.get("DYLD_LIBRARY_PATH", "")
    env["DYLD_LIBRARY_PATH"] = f"{SDL_LIB}:{prev_dyld}" if prev_dyld else str(SDL_LIB)

    print(f"Launching Lighting Tour ({'NO .col dynamic' if no_col else 'ORIGINAL .col'}) — {len(TOUR_STOPS)} stops, {args.interval}s each")
    print("Controls: 9 = next | 8 = prev | 0 = pause/resume")
    os.chdir(TOUR_DIR)
    os.execve(str(ENGINE_BIN), [str(ENGINE_BIN)], env)


if __name__ == "__main__":
    main()
