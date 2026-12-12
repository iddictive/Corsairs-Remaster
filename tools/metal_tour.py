"""One continuous passage and its evidence for the native frame-pacing harness."""
from __future__ import annotations

from array import array
from html import escape
import csv
import math
from pathlib import Path
import re
import wave

# Legacy single-save orbit. The default passage below starts a fresh game.
FLIGHT = ((1, 7, 180), (220, 14, 360), (440, 18, 540), (610, 22, 720))

# Fixed water berth in PortoBello's local frame. Random encounters can
# occupy or reroute the default reload berth during sea admission.
BERTH = (3286.17, 1946.05)

# The route is a source fixture, not a snapshot of a player's campaign.
# Each cue is raised once after settling. The renderer records its actual
# present number, mix offset and perf row instead of guessing load durations.
SHOTS = (
    "Церковь · окна", "Улицы · дождь", "Джунгли", "Портобело · порт",
    "Материк · рассвет", "Берег · полдень", "Ватерлиния", "Под водой",
    "Палуба", "Гроза · берег", "Смерч", "Залп", "Корабельный бой",
    "Шторм · ночь", "Шторм стихает", "Закат", "Карта",
)


def passage_program(source):
    def replace(old, new):
        nonlocal source
        if source.count(old.encode()) != 1:
            raise RuntimeError(f"missing unique passage hook: {old}")
        source = source.replace(old.encode(), new.replace("\n", "\r\n").encode(), 1)

    replace("void Main_LogoVideo()\r\n{\r\n\tLoadGameOptions();",
            "void Main_LogoVideo()\n{\n\tLoadGameOptions();\n\tInterfaceStates.SkipStartVideo = 1;")
    replace("\tLaunchMainMenu();\r\n", """
    ClearEvents();
    ClearPostEvents();
    startHeroType = 3;
    PlayerProfile.name = "Passage";
    NullCharacter.HeroParam.HeroType = GetNewMainCharacterType(startHeroType);
    NullCharacter.HeroParam.Nation = SPAIN;
    SetEventHandler("frame","NewGame",1);
""")
    replace('LoadMainCharacterInFirstLocationGroup("Ship_deck_Low", "goto", "goto4");', """
        SetCurrentTime(14, 0);
        LoadMainCharacterInFirstLocationGroup("SanJuan_church", "reload", "reload1");
        SetEventHandler("frame","Passage_Frame",0);""")
    return source


# Both routes share exactly the same land entry, reloads and camera cues.
LAND_ENTRY = """
int iPassageShot = 0;
int iPassageSeaMs = 0;
int iPassageClock = 0;
int iPassagePhase = 0;

void Passage_Land(string place, string locator, int hour, string weather)
{
    int old = FindLoadedLocation();
    if (old >= 0) UnloadLocation(&Locations[old]);
    SetCurrentTime(hour, 0);
    int dest = FindLocation(place);
    if (dest >= 0) Locations[dest].QuestlockWeather = weather;
    LoadMainCharacterInFirstLocationGroup(place, "reload", locator);
}

"""
LAND_FRAME = """void Passage_Frame()
{
    int dt = iRealDeltaTime;
    if (dt < 1) dt = 1;
    if (dt > 80) dt = 80;
    if (iPassagePhase < 4)
    {
        if (FindLoadedLocation() < 0) return;
        iPassageClock += dt;
        if (iPassageClock >= 1400) iPassageShot = iPassagePhase + 1;
        if (iPassageClock < 1900) return;
        iPassagePhase++;
        iPassageClock = 0;
        if (iPassagePhase == 1) Passage_Land("SanJuan_town", "reload1_back", 14, "Storm03");
        if (iPassagePhase == 2) Passage_Land("SanJuan_jungle_01", "reload1_back", 15, "15 Hour");
        if (iPassagePhase == 3) Passage_Land("PortoBello_town", "reload1_back", 16, "16 Hour");
"""
PORT_CUES = (
    (80, "Фестиваль · общий план"), (128, "Фонари · первый ряд"),
    (180, "Дымка · вход"), (240, "Свет · перекрытие"),
    (300, "Свет · второй ряд"), (364, "Дымка · выход"),
    (432, "Фонари · затухание"), (472, "Фестиваль · финал"),
)


def port_chapter():
    # A fresh game stops here. No boarding script or unrelated event hooks
    # are present in this profile. One tick = one presented simulation step.
    cues = "".join(f"    if (iPassageSeaMs == {tick * 16}) iPassageShot = {shot};\n"
                   for shot, (tick, _) in enumerate(PORT_CUES, 5))
    return (LAND_ENTRY + LAND_FRAME.replace("iPassageClock += dt;", "iPassageClock += 16;") +
            "        return;\n    }\n    iPassageSeaMs += 16;\n" + cues +
            "    if (iPassageSeaMs >= 7680) iPassageShot = -1;\n}\n")


def passage_script():
    return (LAND_ENTRY + """void Passage_Embark()
{
    pchar.Ship.Type = GenerateShipExt(SHIP_FRIGATE, 0, pchar);
    SetBaseShipData(pchar);
    SetCrewQuantity(pchar, GetMaxCrewQuantity(pchar));
    SetRandomNameToShip(pchar);
    SetCurrentTime(6, 0);
    string coast = "PortoBello";
    worldMap.zeroX = worldMap.islands.(coast).position.x;
    worldMap.zeroZ = worldMap.islands.(coast).position.z;
    ref port = GetIslandByIndex(FindIsland(coast));
    QuestToSeaLogin_Prepare(__BERTH__, coast);
    questToSeaLoginer.PlayerGroup.ay = port.reload.l1.ships.l0.ay;
    questToSeaLoginer.FromCoast = true;
    string fleet = "PassageFleet";
    Group_FindOrCreateGroup(fleet);
    Group_SetType(fleet,"trade");
    for (int j=0; j<6; j++)
    {
        string captain = "PassageCaptain" + j;
        ref npc = GetCharacter(NPC_GenerateCharacter(captain,"officer_2","man","man",20,PIRATE,0,true));
        int hull = SHIP_CORVETTE;
        if (j == 0) hull = SHIP_FRIGATE;
        if (j > 3) hull = SHIP_BRIG;
        FantomMakeCoolSailor(npc, hull, "", CANNON_TYPE_CANNON_LBS24, 75, 65, 70);
        Group_AddCharacter(fleet, captain);
    }
    Group_SetGroupCommander(fleet,"PassageCaptain0");
    Group_SetTaskAttack(fleet, PLAYER_GROUP);
    Group_SetAddress(fleet, coast, "", "");
    Group_LockTask(fleet);
    QuestToSeaLogin_Add(fleet);
    QuestToSeaLogin_Launch();
}

void Passage_Weather(int hour, string preset)
{
    SetCurrentTime(hour,0);
    SetNextWeather(preset);
    Whr_UpdateWeather();
}

""" + LAND_FRAME + """        if (iPassagePhase == 4) Passage_Embark();
        return;
    }
    if (iPassagePhase == 5)
    {
        iPassageClock += dt;
        if (iPassageClock >= 2800) iPassageShot = 17;
        if (iPassageClock >= 3400) iPassageShot = -1;
        return;
    }
    if (!bSeaActive || !bSeaLoaded || bSeaReloadStarted || !IsEntity(&Sea) || !IsEntity(&AISea)) return;
    int last = iPassageSeaMs;
    iPassageSeaMs += dt;
    int t = iPassageSeaMs;
    if (last == 0)
    {
        SendMessage(&AISea, "lsfff", AI_MESSAGE_RELOCATE_GROUP, PLAYER_GROUP, __BERTH__, stf(pchar.Ship.Ang.y));
        Passage_Weather(6, "6 Hour");
    }
    if (t >= 1400) iPassageShot = 5;
    if (last < 3200 && t >= 3200) Passage_Weather(13, "13 Hour");
    if (t >= 4500) iPassageShot = 6;
    if (t >= 6000) iPassageShot = 7;
    if (t >= 7500) iPassageShot = 8;
    if (t >= 10300) iPassageShot = 9;
    if (last < 10500 && t >= 10500)
    {
        Passage_Weather(17, "Storm02");
        Whr_RequestWeather(1.0, 0.92, 24.0, -1.0, false, true);
    }
    if (t >= 12600) iPassageShot = 10;
    if (last < 13400 && t >= 13400)
    {
        Event("NativeWeatherLightning", "fffl", stf(pchar.Ship.Pos.x) - 730.0, 480.0, stf(pchar.Ship.Pos.z) + 1070.0, 1);
        Whr_DebugTornado();
    }
    if (t >= 15100) iPassageShot = 11;
    if (t >= 15500 && t < 24500) SalvoBench_Frame();
    if (last < 16800 && t >= 16800) Sea.Phonk.PerfStress = 7.5;
    if (t >= 16000) iPassageShot = 12;
    if (t >= 19200) iPassageShot = 13;
    if (last < 20200 && t >= 20200) Passage_Weather(1, "Storm04");
    if (t >= 22200) iPassageShot = 14;
    if (last < 23100 && t >= 23100)
    {
        Passage_Weather(7, "Storm01");
        Whr_RequestWeather(0.0, 0.0, 6.0, -1.0, false, true);
    }
    if (t >= 25300) iPassageShot = 15;
    if (last < 26000 && t >= 26000) Passage_Weather(18, "18 Hour");
    if (t >= 28200) iPassageShot = 16;
    if (t >= 29300)
    {
        iPassagePhase = 5;
        worldMap.wdmCameraY = 300.0;
        Sea_MapLoad();
    }
}
""").replace("__BERTH__", ", ".join(map(str, BERTH)))


def commands():
    return "\n".join(
        f"if (iSalvoBenchFrame == {frame}) {{ SetCurrentTime({hour}, 0); Whr_UpdateWeather(); }}"
        for frame, hour, _ in FLIGHT
    )


def validate_flight(text, path):
    if not all(f"[SeaBenchFlight] frame={frame} " in text for frame in (0, 450)):
        raise RuntimeError(f"camera did not reach the crest: {path}")
    weather = []
    for _, expected, frame in FLIGHT:
        match = re.search(rf"\[SeaBenchCapture\] frame={frame} hour=([0-9.]+) sky=1 field=1 photo=1 joined=1 fog=(\d+)/(\d+)", text)
        if not match or int(float(match[1])) != expected or match[2] != match[3]:
            raise RuntimeError(f"expected current photo air at {expected}:00 for frame {frame}: {path}")
        weather.append({"frame": frame, "hour": float(match[1])})
    return weather


def db(value):
    return round(20 * math.log10(max(value, 1e-6)), 1)


def mix_report(raw, wav, log):
    """Measure unclamped PCM, then make an audition copy without normalization."""
    spec = re.search(r"\[TourMix\] rate=(\d+) channels=(\d+) samples=(\d+) full=(\d+)", log)
    if not spec or not raw.is_file():
        return {"issue": "no engine audio capture"}
    rate, channels, count, full = map(int, spec.groups())
    if not count or not rate or not channels or count % channels or 4*count != raw.stat().st_size:
        return {"issue": "empty or incomplete engine audio"}
    peak = energy = 0.
    clipped = invalid = 0
    windows = []
    with raw.open("rb") as src, wave.open(str(wav), "wb") as out:
        out.setparams((channels, 2, rate, 0, "NONE", ""))
        while data := src.read(rate * channels):
            samples = array("f", data)
            pcm = array("h")
            power = 0.
            for x in samples:
                if not math.isfinite(x):
                    invalid += 1
                    x = 0.
                if abs(x) > peak:
                    peak = abs(x)
                if abs(x) > 1.:
                    clipped += 1
                    x = math.copysign(1., x)
                power += x*x
                pcm.append(int(x * 32767))
            out.writeframesraw(pcm.tobytes())
            energy += power
            windows.append(db(math.sqrt(power/len(samples))))
    result = {"path": str(wav), "rate": rate, "channels": channels, "seconds": round(count / rate / channels, 2),
              "peak_dbfs": db(peak), "rms_dbfs": db(math.sqrt(energy/count)),
              "over_range": clipped, "nonfinite": invalid, "quarter_second_rms_dbfs": windows}
    if windows:
        result["loudest_at_s"] = .25*windows.index(max(windows))
        result["loudest_dbfs"] = max(windows)
    if full or invalid or peak < .0001 or clipped:
        result["issue"] = ("audio truncated" if full else "non-finite mix" if invalid else
                           "silent mix" if peak < .0001 else f"{clipped} samples over 0 dBFS")
    elif windows and max(windows) < -54.:
        result["issue"] = "very quiet mix (loudest 250 ms below −54 dBFS)"
    return result


def evidence(log, frame_paths, audio, perf_csv, offscreen, *, port=False):
    titles = SHOTS[:4] + tuple(title for _, title in PORT_CUES) if port else SHOTS
    frames = [dict(re.findall(r"(\w+)=([^ ]+)", line)) for line in log.splitlines()
              if line.startswith("[TourFrame] ")]
    clocks = {int(f): (float(h), int(s), int(a), int(p), int(j), int(fog), int(scene))
              for f,h,s,a,p,j,fog,scene in re.findall(
                  r"\[SeaBenchCapture\] frame=(\d+) hour=([\d.]+) sky=(\d+) field=(\d+) photo=(\d+) joined=(\d+) fog=(\d+)/(\d+)",log)}
    cues = {int(frame):(int(shot),int(sample),int(row)) for shot,frame,sample,row in re.findall(
        r"\[TourCue\] shot=(\d+) frame=(\d+) sample=(\d+) perf=(\d+)", log)}
    images = {int(frame): (int(lo), int(hi)) for frame, lo, hi in
              re.findall(r"\[TourImage\] frame=(\d+) lo=(\d+) hi=(\d+)", log)}
    files = {int(Path(path).stem.rsplit("-",1)[1]) for path in frame_paths}
    with perf_csv.open() as f:
        cadence = [float(row["cadence_ms"]) for row in csv.DictReader(f)]
    findings = []
    if audio.get("issue"):
        findings.append(audio["issue"])
    if offscreen and "[TourSurface] hidden=1" not in log:
        findings.append("hidden window not confirmed")
    if files != set(cues) or files != {int(f["frame"]) for f in frames}:
        findings.append("capture log/image mismatch")
    shots = {}
    for f in frames:
        n = int(f["frame"])
        shot, sample, row = cues.get(n, (0,0,0))
        f["shot"] = shot
        if 1 <= shot <= len(titles):
            shots[shot] = f
            f["title"] = titles[shot-1]
        if audio.get("rate"):
            f["seconds"] = round(sample/audio["rate"]/audio["channels"],2)
            if f["seconds"] > audio["seconds"]:
                findings.append(f"audio ends before frame {n}")
            quarter = int(f["seconds"]*4)
            levels = audio["quarter_second_rms_dbfs"][max(0,quarter-2):quarter+2]
            if levels:
                f["local_dbfs"] = max(levels)
        # Measure the half-second leading into the shot. The PNG readback
        # itself stays in the global pacing report, not the shot metric.
        elapsed = count = 0
        for i in range(min(row,len(cadence))-1,-1,-1):
            if elapsed >= 500: break
            elapsed += cadence[i]
            count += 1
        if elapsed:
            f["fps"] = round(1000*count/elapsed,1)
        if n in clocks:
            hour,sky,field,photo,joined,fog,scene=clocks[n]
            f["hour"]=hour
            if not port and 5 <= shot <= 16 and not (sky and field and photo and joined and fog==scene):
                findings.append(f"stale photo air: {f['title']}")
        elif shot:
            findings.append(f"clock missing: {shot}")
        if n not in images or images[n][1]-images[n][0] < 4:
            findings.append(f"blank or unreadable frame {n}")
    for shot,title in enumerate(titles,1):
        if shot not in shots:
            findings.append(f"missing: {title}")
    for i,loc in enumerate(("SanJuan_church","SanJuan_town","SanJuan_jungle_01","PortoBello_town"),1):
        if f"[LandBenchFlight] location={loc} tick=1" not in log or shots.get(i,{}).get("land")!="1":
            findings.append(f"location not confirmed: {loc}")
    def value(i,key):
        return float(shots.get(i,{}).get(key,"nan"))
    if not (value(1,"indoor")==1 and value(1,"shafts")>0 and value(1,"apertures")>0):
        findings.append("window lighting not confirmed")
    if port:
        if not value(2,"rain") > 0 or any(value(i,"land") != 1 for i in range(5, len(titles)+1)):
            findings.append("land route or rain not confirmed")
    else:
        _water_checks(log, value, findings)
    warnings = sorted({line[:200] for line in log.splitlines() if "Load warning" in line})
    errors = sorted({line[:200] for line in log.splitlines() if "Load warning" not in line and re.search(
        r"runtime error|compile error|shader.*fail|command buffer.*error|pipeline.*failed", line, re.I)})
    if errors:
        findings.append(f"{len(errors)} distinct runtime error(s)")
    return {"frames": frames, "audio": audio, "findings": findings, "errors": errors, "warnings": warnings}


def _water_checks(log, value, findings):
    origin = re.search(r"\[SeaBenchFlight\] frame=0 .*?focus=\(([-.\d]+),[-.\d]+,([-.\d]+)\)", log)
    if not origin or math.dist(BERTH, tuple(map(float, origin.groups()))) > 10:
        findings.append("off course at PortoBello")
    if not (value(7,"depth")<0 and value(8,"depth")>0 and value(9,"depth")<0):
        findings.append("waterline crossing missing")
    if not (value(2,"rain")>0 and value(10,"rain")>0 and value(11,"film")>0 and
            value(16,"rain")<value(11,"rain") and value(16,"film")<value(11,"film")):
        findings.append("rain or deck drying not confirmed")
    if not 0 < value(16,"lightning") < 180:
        findings.append("lightning missing or persistent")
    for marker in ("TourTornado","TourMap","TourSalvo","TourBroadside"):
        if f"[{marker}]" not in log:
            findings.append(f"missing: {marker}")
    if not any(int(v)>1 for v in re.findall(r"\[TourFleet\] frame=\d+ ships=(\d+)", log)):
        findings.append("no fleet")
    for key in ("impacts","trails"):
        if not value(16,key)>0:
            findings.append(f"no {key} submitted")


def captures(data):
    events = {"lightning": "Молния", "trail": "След ракеты", "impact": "Взрыв"}
    paths = {int(Path(p).stem.rsplit("-", 1)[1]): Path(p).name for p in data["artifacts"]["flight_captures"]}
    for f in data["tour"]["frames"]:
        frame = int(f["frame"])
        if frame not in paths:
            continue
        title = f.get("title") or events.get(f["event"], "Событие")
        caption = [f"№{frame}"]
        if "hour" in f and f["shot"] != len(SHOTS):
            minute = round(f["hour"] * 60) % 1440
            caption.append(f"{minute // 60:02d}:{minute % 60:02d}")
        if "fps" in f:
            caption.append(f"{f['fps']:.1f} FPS")
        if "local_dbfs" in f:
            caption.append(f"{f['local_dbfs']:g} дБFS")
        if float(f["rain"]) > 0:
            caption.append(f"дождь {float(f['rain']):.0f}")
        if float(f["film"]) > 0:
            caption.append(f"вода на палубе {float(f['film']):.0%}")
        yield paths[frame], title, " · ".join(caption), f.get("seconds")


def port_metrics(variant, log, perf_path, trace_path, distribution, findings):
    """Join by the renderer's actual frame and perf row, never by elapsed time."""
    records = [dict((key, int(value)) for key, value in re.findall(r"(\w+)=(\d+)", line))
               for line in log.splitlines() if line.startswith("[PortFestival] ")]
    if [row["t"] for row in records] != list(range(1, 480)):
        findings.append(f"port chapter incomplete: {len(records)}/479 ticks")
    with perf_path.open() as stream:
        cpu = list(csv.DictReader(stream))
    commands = {}
    with trace_path.open() as stream:
        for row in csv.DictReader(stream):
            if row["record"] == "command" and row["status"] == "4":
                start, end = float(row["gpu_start_s"]), float(row["gpu_end_s"])
                if 0 < start < end:
                    commands.setdefault(int(row["frame"]), []).append((start, end))
    excluded = {tick + offset for tick, _ in PORT_CUES for offset in range(-2, 4)}
    phases = {}
    for label, lo, hi in (("warmup", 1, 64), ("wide", 65, 149), ("entry", 150, 209),
                          ("overlap", 210, 309), ("exit", 310, 399), ("fade", 400, 477),
                          ("measured", 65, 477)):
        rows = [r for r in records if lo <= r["t"] <= hi and r["t"] not in excluded]
        if not rows or any(r["perf"] >= len(cpu) or r["trace"] not in commands for r in rows):
            findings.append(f"missing synchronized CPU/GPU data: {label}")
            continue
        stats = {field: distribution([float(cpu[r["perf"]][field]) for r in rows])
                 for field in ("frame_ms", "cadence_ms", "script_ms", "execute_ms", "realize_ms")}
        stats["fps"] = 1000 / stats["cadence_ms"]["mean"]
        stats["worst_tick"] = max(rows, key=lambda r: float(cpu[r["perf"]]["cadence_ms"]))["t"]
        # Sum active command-buffer durations, not the idle span between submissions.
        stats["gpu_ms"] = distribution([1000 * sum(b-a for a,b in commands[r["trace"]]) for r in rows])
        stats["max_sprites"] = max(r["quads"] for r in rows)
        stats["min_receiver_lamps"] = min(r["receivers"] for r in rows)
        phases[label] = stats
    layers = 240 + (72 if variant == "overlap" else 0)
    bad = []
    for row in records:
        t = row["t"]
        expected = (4 if t < 438 else 0) + max(0, min(188, (t-95)*3))
        if (row["active"] != expected or row["quads"] != expected or row["layers"] != layers + (8 if t < 438 else 0) or
                row["held"] != (4 if t < 438 else 0) or row["catalog"] != min(8, expected)):
            bad.append(t)
    if bad:
        findings.append(f"port admission/submission mismatch at {len(bad)} ticks, first: {bad[0]}")
    if records and not any(r["receivers"] for r in records):
        findings.append("no physical festival lamps selected by land receivers")
    return {"variant": variant, "seed": 73421, "camera_ms_per_tick": 16, "ticks": len(records),
            "capture_exclusion": [-2, 3], "phases": phases, "mismatch_ticks": bad,
            "keyframes": [r for r in records if r["t"] in dict(PORT_CUES)]}


def port_summary(info):
    port = info.get("port")
    if not port:
        return
    yield f'Порт · {port["variant"]} · seed {port["seed"]} · {port["ticks"]} кадров'
    yield "Первые 64 кадра — прогрев. Замеры исключают снимки (−2…+3 кадра)."
    for label, stats in port["phases"].items():
        cadence, gpu = stats["cadence_ms"], stats["gpu_ms"]
        yield (f'{label}: {stats["fps"]:.1f} FPS · p95/p99/max '
               f'{cadence["p95"]:.2f}/{cadence["p99"]:.2f}/{cadence["max"]:.2f} мс '
               f'· GPU p95 {gpu["p95"]:.2f} мс · пик на кадре {stats["worst_tick"]}')


def gallery(scenarios):
    data = scenarios["passage"]
    info = data["tour"]
    lines = ["", "## [Пролёт](index.html)", "", "[Лог](passage-run.log) · [Замеры](passage-perf-capture.md)"]
    lines.extend(f"- {line}" for line in port_summary(info))
    if info["audio"].get("path"):
        lines.append(" · [Микс](passage.wav)")
    lines.extend(f"- {err}" for err in info["findings"] + info["errors"] + info["warnings"])
    for file, title, note, seconds in captures(data):
        at = f" · {seconds:g} с" if seconds is not None else ""
        lines.extend(["", f"{title}{at} · {note}", "", f"![{title}](<{file}>)"])
    return lines


def html_gallery(report):
    body = ""
    for error in report["failures"].values():
        body += f'<p class="issue">{escape(error.splitlines()[0])}</p>'
    if data := report["scenarios"].get("passage"):
        info = data["tour"]
        audio = info["audio"]
        timing = data["cpu_frames"]
        cadence = timing["cadence_ms"]
        duration = data["perf_capture"]["duration_s"]
        body += f'<p>Весь запуск: {data["wall_seconds"]:g} с · {len(info["frames"])} снимков</p>'
        body += (f'<p>С переходами и записью кадров: {duration:g} с · {timing["avg_fps"]:.1f} FPS'
                 f' · 5% low {1000/cadence["p95"]:.1f} · 1% low {1000/cadence["p99"]:.1f}</p>'
                 '<nav><a href="passage-run.log">Лог</a><a href="passage-perf-frames.csv">Кадры CSV</a>'
                 '<a href="passage-perf-capture.md">Замеры</a></nav>')
        for line in port_summary(info):
            body += f"<p>{escape(line)}</p>"
        for issue in info["findings"] + info["errors"]:
            body += f'<p class="issue">{escape(issue)}</p>'
        if audio.get("path"):
            body += (f'<div class="mix"><audio id="mix" preload="metadata" controls src="passage.wav"></audio>'
                     f'<span>Пик {audio["peak_dbfs"]:g} · RMS {audio["rms_dbfs"]:g} дБFS</span>'
                     f'<button data-at="{audio["loudest_at_s"]}">▶ Самый громкий момент</button></div>')
        body += '<main>'
        for file, title, note, seconds in captures(data):
            listen = f'<button data-at="{seconds}">▶ {seconds:g} с</button>' if seconds is not None else ""
            body += (f'<figure><a href="{escape(file)}"><img loading="lazy" width="2056" height="1329" '
                     f'src="{escape(file)}" alt="{escape(title)}"></a>'
                     f'<figcaption><strong>{escape(title)}</strong>{listen}</figcaption><p>{escape(note)}</p></figure>')
        body += '</main>'
    return """<!doctype html>
<html lang="ru"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Corsairs · Пролёт</title>
<style>
:root{color-scheme:dark;background:#101215;color:#f3f3ef;font:16px/1.45 system-ui,sans-serif}
body{margin:0 auto;padding:clamp(16px,3vw,48px);max-width:1560px;overflow-wrap:anywhere}
h1,figure,p{margin:0}h1{font-size:clamp(26px,3vw,42px);letter-spacing:-.035em}
p,.mix,nav{font-size:14px;color:#c5c9cd;font-variant-numeric:tabular-nums}
nav,figcaption,.mix{display:flex;align-items:center;gap:6px 18px;flex-wrap:wrap;margin-top:8px}
.mix{position:sticky;top:0;padding:12px 0;background:#101215}
audio{max-width:100%;height:36px}
.issue{color:#ffbe7c}button{border:0;background:none;font:inherit;cursor:pointer;padding:3px 0}
a,button{color:#89d9ee;text-decoration:none}a:hover,button:hover{color:white}
main{display:grid;gap:22px 16px;grid-template-columns:repeat(auto-fit,minmax(min(100%,420px),1fr));margin-top:14px}
img{display:block;width:100%;height:auto}
@media(max-width:620px){.mix span,.mix button{display:none}audio{width:100%}}
</style>
<h1>Corsairs · Пролёт</h1>""" + body + """
<script>
const mix = document.getElementById('mix');
document.querySelectorAll('button[data-at]').forEach(button => {
  button.onclick = () => {
    mix.currentTime = Math.max(0, Number(button.dataset.at) - 0.45);
    mix.play();
  };
});
</script></html>"""
