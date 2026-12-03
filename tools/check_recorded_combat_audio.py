#!/usr/bin/env python3
"""Small offline gate for genuinely recorded Corsairs cues and smooth clip edges."""
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import wave

from prepare_recorded_combat_audio import BASE, CUTS, RECORDING_BODY

ROOT = BASE.parents[2]
ALIAS_PATH = ROOT / "src/gameplay/RESOURCE/INI/aliases/sound_alias.ini"
SOURCE = ROOT / "experiments/native-metal/engine/src/libs/ship/src/phonk_ordnance.cpp"
APP_ALIAS = {
    "phonk_missile_launch_kalibr", "phonk_missile_launch_shtorm", "phonk_missile_launch_kinzhal",
    "phonk_missile_launch_oreshnik", "phonk_missile_interceptor", "phonk_missile_interceptor_patriot",
    "phonk_missile_cruise", "phonk_missile_flyby", "phonk_missile_sonic", "phonk_missile_separation",
    "phonk_missile_intercept_hit", "phonk_missile_self_destruct", "phonk_missile_water_splash",
    "phonk_missile_impact", "phonk_missile_impact_kalibr", "phonk_missile_impact_kinzhal",
    "phonk_missile_impact_shtorm", "phonk_missile_impact_oreshnik", "phonk_water_payload_impact",
    "phonk_laser_fire", "phonk_motor_light", "phonk_motor_heavy", "phonk_motor_interceptor", "phonk_motor_kalibr",
} | {f"naval_{kind}_{family}" for kind in ("muzzle", "pass") for family in ("round", "bomb", "chain", "grape")}


def rms(samples):
    return math.sqrt(sum(sample * sample for sample in samples) / len(samples))


def db(value):
    return 20 * math.log10(max(value, 0.000001))


def pcm(path):
    with wave.open(str(path), "rb") as f:
        assert f.getnchannels() == 1 and f.getsampwidth() == 2 and f.getcomptype() == "NONE", path
        frames = f.getnframes()
        return f.getframerate(), struct.unpack(f"<{frames}h", f.readframes(frames))


def low_rms(samples, rate, cutoff=180):
    value = total = 0.0
    coefficient = -math.expm1(-2 * math.pi * cutoff / rate)
    for sample in samples:
        value += coefficient * (sample - value)
        total += value * value
    return math.sqrt(total / len(samples))


def main():
    manifest = json.loads((BASE / "manifest.json").read_text())["files"]
    aliases = dict(re.findall(r"(?ms)^\[([^\n]+)\]\n(.*?)(?=^\[|\Z)", ALIAS_PATH.read_text()))
    engine = SOURCE.read_text()
    used = set()
    for alias in sorted(APP_ALIAS):
        body = aliases[alias]
        assert "distance_fade = smooth" in body, alias
        takes = re.findall(r"(?m)^(?:name|cinematic_tail)\s*=\s*([^\n]+\.wav)", body, re.I)
        assert takes, alias
        used.update(takes)
        if alias.startswith("phonk_"):
            if alias == "phonk_missile_impact":
                assert all(f'"{alias}_{v}"' in engine for v in ("kalibr", "kinzhal", "shtorm", "oreshnik")), f"Missing game route: {alias}"
            else:
                assert f'"{alias}"' in engine or alias == "phonk_laser_fire", f"Missing game route: {alias}"
    for runtime_path in used:
        row = manifest["RESOURCE/Sounds/" + runtime_path.replace("\\", "/")]
        assert re.search(r"\brecord(ed|ing)\b|\bexcerpt\b|In-game launch edit", row["provenance"], flags=re.I), runtime_path
        assert not re.search(r"synthetic|synthesized|procedural", row["provenance"], flags=re.I), runtime_path
        for field, hash_field in [("source", "source_sha256"), ("prepared", "sha256")]:
            assert hashlib.sha256((BASE / row[field]).read_bytes()).hexdigest() == row[hash_field], runtime_path

    for name, cut in CUTS.items():
        file = BASE / (name + ".wav")
        rate, values = pcm(file)
        assert rate == 24000
        peak = db(max(map(abs, values)) / 32768)
        if name in RECORDING_BODY:
            row = manifest["RESOURCE/Sounds/Phonk/" + name + ".wav"]
            assert row.get("body_layer", {}).get("sha256"), name
            assert -20 < peak <= -14.99, (name, peak)
            assert db(low_rms(values, rate) / rms(values)) > -8, name
        else:
            assert abs(peak - cut[5]) < .1, name
        if cut[8]:
            # Crossfade ends in the adjacent original sample, not a discontinuous jump.
            seam = abs(values[0] - values[-1])
            largest_adjacent = max(abs(a - b) for a, b in zip(values, values[1:]))
            assert seam <= largest_adjacent and seam < 700, name
        else:
            assert values[0] == values[-1] == 0, name
        if "rumble-tail" in name or "heavy-impact" in name:
            low = db(low_rms(values, rate) / rms(values))
            tail = db(max(1, rms(values[-round(.07 * rate):])) / rms(values))
            assert low > -6 and tail < -18, (name, low, tail)
            print(f"{name:25} peak {cut[5]:+3} dBFS | 180 Hz low-band ratio {low:+.1f} dB | last 70 ms {tail:+.1f} dB rel.")
    assert set(re.findall(r"name = (.+\.wav)", aliases["phonk_missile_sonic"])).isdisjoint(
        re.findall(r"name = (.+\.wav)", aliases["phonk_missile_impact"]))
    print(f"PASS: {len(APP_ALIAS)} live aliases / {len(used)} WAV references: recording origin, hashes, phase routing and PCM edges.")


if __name__ == "__main__":
    main()
