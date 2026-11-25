#!/usr/bin/env python3
"""Reproduce game Foley from the credited recordings, never from synthesis.

Pass the directory with the exact publisher downloads listed by --sources.
Without --write this only renders to memory and reports measurements.
"""
from __future__ import annotations

import argparse
from array import array
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import wave

BASE = Path(__file__).resolve().parents[1] / "src/assets/audio"
RATE = 24000
CC0 = "https://creativecommons.org/publicdomain/zero/1.0/"
CCBY = "https://creativecommons.org/licenses/by/4.0/"
SOURCES = {
    "cannon": ("cannon.mp3", "National Park Service, Natural Sounds and Night Skies Division, Cannon Fire",
               "https://www.nps.gov/media/video/view.htm?id=DB7AEB35-BF0F-7EB9-6F868E162D3061DE",
               "https://www.nps.gov/nps-audiovideo/legacy/mp3/nri/avElement/nri-cannon.mp3",
               "US government recording, public domain", None),
    "nasa": ("nasa131.mp3", "NASA, Discovery STS-131: Sound of Launch (natural sound recording)",
             "https://www.nasa.gov/historical-sounds/",
             "https://www.nasa.gov/wp-content/uploads/2015/01/590189main_ringtone_131_launchNats.mp3",
             "NASA-produced audio, not copyrighted in the US",
             "https://www.nasa.gov/nasa-brand-center/images-and-media/"),
    "fireA": ("fire1.mp3", "Rudmer Rotteveel, Sharp Explosion Weird_Natural_reverb (recorded fireworks)",
              "https://freesound.org/people/Rudmer_Rotteveel/sounds/336009/",
              "https://cdn.freesound.org/previews/336/336009_4921277-hq.mp3", "CC0 1.0", CC0),
    "fireB": ("fire2.mp3", "qubodup, Howling Massive Explosion (recorded firework)",
              "https://freesound.org/people/qubodup/sounds/840512/",
              "https://cdn.freesound.org/previews/840/840512_71257-hq.mp3", "CC0 1.0", CC0),
    "cloth": ("cloth.mp3", "harrietniamh, Fabric Swish (field-recorded cloth Foley)",
              "https://freesound.org/people/harrietniamh/sounds/400351/",
              "https://cdn.freesound.org/previews/400/400351_4061049-hq.mp3", "CC BY 4.0", CCBY),
    "splashA": ("splash1.mp3", "nilbul, Water splash (outdoor stone-in-water recording)",
                "https://freesound.org/people/nilbul/sounds/404829/",
                "https://cdn.freesound.org/previews/404/404829_262959-hq.mp3", "CC0 1.0", CC0),
    "splashB": ("splash2.mp3", "nknverpacker, watersplash02.wav (stone-in-water field recording)",
                "https://freesound.org/people/nknverpacker/sounds/563860/",
                "https://cdn.freesound.org/previews/563/563860_2395382-hq.mp3", "CC0 1.0", CC0),
    "deck": ("missile-cruise.wav", "U.S. Navy / Jonathan Sunderman, retained field recording used for engine Foley",
             "https://commons.wikimedia.org/wiki/File:USS_Barry_fires_Tomahawk_for_Operation_Odyssey_Dawn.ogv",
             "retained:src/assets/audio/missile-cruise.wav", "CC BY 2.0", "https://creativecommons.org/licenses/by/2.0/"),
    "impact": ("missile-impact.wav", "State Emergency Service of Ukraine, retained field recording of an explosion",
               "https://commons.wikimedia.org/wiki/File:Disposal_of_explosive_objects_in_Mykolaiv_Oblast_(2024-04-11).webm",
               "retained:src/assets/audio/missile-impact.wav", "CC BY 4.0", CCBY),
}

# take = key; trim seconds; filter bands; peak cap dBFS; attack/tail ramp; loop blend.
# All variations are alternate takes or different crops/filters of mic recordings.
CUTS = {
    "sea-muzzle-round-1": ("cannon", .085, .86, 45, 4800, -8, .008, .22, 0),
    "sea-muzzle-round-2": ("fireA", .016, .62, 58, 4000, -9, .010, .16, 0),
    "sea-muzzle-bomb-1": ("cannon", .092, 1.30, 35, 3400, -8, .008, .31, 0),
    "sea-muzzle-bomb-2": ("fireB", 20.14, 1.30, 42, 3200, -9, .013, .34, 0),
    "sea-muzzle-chain-1": ("cannon", .104, .57, 78, 5900, -10, .008, .17, 0),
    "sea-muzzle-chain-2": ("fireA", .027, .60, 86, 5100, -10, .009, .20, 0),
    "sea-muzzle-grape-1": ("cannon", .110, .49, 110, 6300, -11, .012, .16, 0),
    "sea-muzzle-grape-2": ("fireA", .033, .48, 112, 5900, -11, .010, .17, 0),
    "sea-pass-round-1": ("cloth", .49, .46, 120, 5500, -15, .043, .17, 0),
    "sea-pass-round-2": ("cloth", 1.67, .62, 128, 4750, -15, .045, .18, 0),
    "sea-pass-bomb-1": ("cloth", .47, .54, 80, 2410, -14, .048, .19, 0),
    "sea-pass-bomb-2": ("cloth", 1.63, .70, 69, 2550, -14, .06, .24, 0),
    "sea-pass-chain-1": ("cloth", .53, .46, 180, 6500, -16, .032, .17, 0),
    "sea-pass-chain-2": ("cloth", 1.72, .58, 210, 6100, -16, .04, .18, 0),
    "sea-pass-grape-1": ("cloth", .56, .39, 300, 6600, -19, .036, .15, 0),
    "sea-pass-grape-2": ("cloth", 1.74, .53, 280, 7000, -19, .038, .17, 0),
    "sea-motor-light-1": ("nasa", 7.40, 2.75, 140, 2900, -15, 0, 0, .23),
    "sea-motor-light-2": ("nasa", 10.83, 2.83, 120, 2400, -15, 0, 0, .24),
    "sea-motor-heavy-1": ("nasa", 4.87, 3.27, 42, 1550, -14, 0, 0, .28),
    "sea-motor-heavy-2": ("nasa", 13.64, 3.44, 37, 1310, -14, 0, 0, .31),
    "sea-separation-1": ("fireA", .024, .53, 132, 5400, -12, .007, .16, 0),
    "sea-separation-2": ("cannon", .120, .70, 138, 4600, -13, .009, .21, 0),
    "cinematic-rumble-tail-a": ("cannon", .22, 1.78, 34, 220, -13, .043, .43, 0),
    "cinematic-rumble-tail-b": ("fireB", 20.18, 3.05, 33, 250, -14, .045, .52, 0),
    "missile-field-splash-a": ("splashA", .015, .80, 70, 5700, -14, .014, .17, 0),
    "missile-field-splash-b": ("splashB", .074, 1.23, 65, 5200, -13, .014, .23, 0),
    "missile-air-crack-a": ("fireA", .015, .42, 137, 4200, -10, .006, .13, 0),
    "missile-air-crack-b": ("fireB", 20.13, .55, 145, 3800, -11, .007, .16, 0),
    "missile-heavy-impact-a": ("cannon", .088, 2.20, 33, 4850, -5, .006, .44, 0),
    "missile-heavy-impact-b": ("fireB", 20.12, 3.50, 32, 4300, -6, .007, .55, 0),
    "missile-heavy-space-launch": ("nasa", .20, 2.63, 50, 3800, -8, .028, .43, 0),
    "missile-heavy-space-launch-b": ("nasa", 3.16, 2.96, 39, 3150, -9, .036, .51, 0),
    "laser-discharge": ("fireA", .035, .38, 260, 5000, -10, .013, .12, 0),
    "body-kalibr-launch-a": ("deck", .09, 2.12, 43, 3800, -8, .048, .45, 0),
    "body-kalibr-launch-b": ("deck", .21, 2.20, 42, 3450, -8, .057, .47, 0),
    "body-kalibr-ignition": ("deck", .16, 1.06, 44, 3400, -12, .11, .41, 0),
    "body-kalibr-motor-a": ("nasa", 7.40, 2.75, 46, 2300, -11, 0, 0, .23),
    "body-kalibr-motor-b": ("nasa", 10.83, 2.83, 52, 2200, -11, 0, 0, .24),
    "body-pass-a": ("deck", .59, .94, 95, 3800, -11, .10, .32, 0),
    "body-pass-b": ("nasa", 8.97, 1.04, 106, 3400, -12, .13, .36, 0),
    "body-impact-a": ("impact", .015, 1.72, 45, 4800, -6, .008, .36, 0),
    "body-impact-b": ("cannon", .097, 1.10, 42, 3900, -6, .008, .34, 0),
    "body-heavy-a": ("cannon", .088, 1.65, 32, 3850, -6, .008, .45, 0),
    # Begin just before the recorded pressure transient, not during the
    # 110 ms warning whistle. The game already scheduled the impact time.
    "body-heavy-b": ("fireB", 20.188, 1.942, 32, 3900, -7, .009, .49, 0),
    "body-contact-a": ("cannon", .098, .62, 91, 4100, -11, .008, .19, 0),
    "body-contact-b": ("impact", .014, .58, 103, 4600, -12, .009, .23, 0),
    "body-cannon-light-a": ("cannon", .101, .77, 76, 5350, -8, .010, .22, 0),
    "body-cannon-light-b": ("impact", .018, .56, 91, 5350, -9, .010, .19, 0),
    "body-cannon-medium-a": ("cannon", .091, .98, 52, 4700, -7, .009, .295, 0),
    "body-cannon-medium-b": ("impact", .009, .94, 58, 4900, -8, .008, .275, 0),
    "body-cannon-heavy-a": ("cannon", .081, 1.28, 36, 4180, -6, .008, .35, 0),
    "body-cannon-heavy-b": ("fireB", 20.11, 1.41, 39, 4320, -7, .009, .39, 0),
    "body-payload-water-a": ("splashA", .015, .80, 80, 5300, -18, .013, .22, 0),
    "body-payload-water-b": ("splashB", .074, .94, 69, 4750, -18, .016, .28, 0),
}

# A brief low envelope from an actual recording sits under the water
# texture. This does not create a second attack, voice, or carrier-sized report.
RECORDING_BODY = {
    "body-payload-water-a": ("cannon", .118, .73, 50, 245, -17, .016, .22, 0),
    "body-payload-water-b": ("fireB", 20.204, .80, 47, 255, -18, .017, .255, 0),
}
# Per-take changes, not a global bass boost. The crest control is most active
# on the narrow impulse of the heavy takes and leaves late measured tails intact.
MASTER = {
    "body-kalibr-launch-a": (6.5, 2.4, .16, 2.0),
    "body-kalibr-launch-b": (6.0, 2.7, .17, 2.0),
    "body-kalibr-ignition": (4.0, 1.8, .13, 2.2),
    "body-kalibr-motor-a": (1.5, 2.3, .14, 2.2),
    "body-kalibr-motor-b": (1.2, 2.2, .14, 2.2),
    "body-pass-a": (0.0, 1.4, .11, 2.0),
    "body-pass-b": (0.0, 1.3, .11, 2.0),
    "body-impact-a": (0.0, 2.8, .105, 2.4),
    "body-impact-b": (0.0, 3.4, .060, 3.0),
    "body-heavy-a": (1.2, 3.5, .050, 3.4),
    "body-heavy-b": (1.4, 3.3, .055, 3.5),
    "body-contact-a": (0.0, 2.4, .075, 2.2),
    "body-contact-b": (0.0, 2.0, .10, 2.4),
    **{f"body-cannon-{size}-{v}": (0.0, 2.5, .075, 2.7)
       for size in ("light","medium","heavy") for v in ("a","b")},
}

ADDED_CONSUMERS = {
    "missile-field-splash-a.wav": "phonk_missile_water_splash, phonk_water_payload_impact",
    "missile-field-splash-b.wav": "phonk_missile_water_splash, phonk_water_payload_impact",
    "missile-air-crack-a.wav": "phonk_missile_sonic, phonk_missile_intercept_hit",
    "missile-air-crack-b.wav": "phonk_missile_sonic, phonk_missile_self_destruct",
    "missile-heavy-impact-a.wav": "phonk_missile_impact_oreshnik, phonk_missile_impact_shtorm",
    "missile-heavy-impact-b.wav": "phonk_missile_impact_oreshnik, phonk_missile_impact_kinzhal",
    "missile-heavy-space-launch.wav": "phonk_missile_launch_oreshnik",
    "missile-heavy-space-launch-b.wav": "phonk_missile_launch_oreshnik",
    **{f"body-kalibr-launch-{v}.wav":"phonk_missile_launch_kalibr" for v in ("a","b")},
    "body-kalibr-ignition.wav": "phonk_missile_cruise",
    **{f"body-kalibr-motor-{v}.wav":"phonk_motor_kalibr" for v in ("a","b")},
    **{f"body-pass-{v}.wav":"phonk_missile_flyby" for v in ("a","b")},
    **{f"body-impact-{v}.wav":"phonk_missile_impact, impact_kalibr, impact_kinzhal" for v in ("a","b")},
    **{f"body-heavy-{v}.wav":"phonk_missile_impact_oreshnik" for v in ("a","b")},
    **{f"body-contact-{v}.wav":"phonk_missile_intercept_hit, phonk_missile_separation" for v in ("a","b")},
    **{f"body-cannon-{size}-{v}.wav":"cannon_fire calibre banks" for size in ("light","medium","heavy") for v in ("a","b")},
    **{f"body-payload-water-{v}.wav":"phonk_water_payload_impact" for v in ("a","b")},
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def smooth(t):
    return t * t * (3 - 2 * t)


def render(source, cut, mastering=None):
    _, start, duration, hpf, lpf, peak, attack, tail, cross = cut
    filters = f"highpass=f={hpf},lowpass=f={lpf}"
    if mastering:
        low, body, threshold, comp = mastering
        filters += (f",equalizer=f=108:t=q:w=.9:g={low},equalizer=f=250:t=q:w=.9:g={body}"
                    f",acompressor=threshold={threshold}:ratio={comp}:attack=4:release=110")
    data = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-i", str(source), "-ss", str(start),
        "-t", str(duration), "-af", filters,
        "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-",
    ])
    values = array("f", data)
    if sys.byteorder != "little":
        values.byteswap()
    if len(values) < RATE * duration - 64:
        raise RuntimeError(f"Recording too short to render verified crop: {source}")
    if cross:
        blend = round(cross * RATE)
        core = values[blend:-blend]
        for i in range(blend):
            mix = smooth(i / (blend - 1))
            core.append(values[-blend + i] * (1 - mix) + values[i] * mix)
        values = core
    else:
        a, b = round(attack * RATE), round(tail * RATE)
        for i in range(a):
            values[i] *= smooth(i / max(1, a - 1))
        for i in range(b):
            values[-1-i] *= smooth(i / max(1, b - 1))
    amplitude = max(abs(v) for v in values)
    scale = 32767 * math.pow(10, peak / 20) / amplitude
    pcm = array("h", [round(v * scale) for v in values])
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm.tobytes()

def layer(primary, body, ceiling_db=-15):
    def decode(data):
        samples = array("h", data)
        if sys.byteorder != "little":
            samples.byteswap()
        return samples
    a,b = decode(primary),decode(body)
    mixed = [x + (b[i]*.86 if i<len(b) else 0) for i,x in enumerate(a)]
    scale = min(1., 32767*math.pow(10,ceiling_db/20)/max(abs(x) for x in mixed))
    result = array("h", (round(x*scale) for x in mixed))
    if sys.byteorder != "little":
        result.byteswap()
    return result.tobytes()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("recordings", nargs="?", type=Path)
    p.add_argument("--sources", action="store_true")
    p.add_argument("--write", action="store_true")
    p.add_argument("--only", choices=CUTS, action="append", help="select individual edited takes")
    args = p.parse_args()
    if args.sources:
        for file, name, url, download, license_, _ in SOURCES.values():
            print(f"{file:12} {download}  ({license_}; {name}; {url})")
        return
    if not args.recordings:
        p.error("a recordings directory is required")
    manifest_path = BASE / "manifest.json"
    manifest_text = manifest_path.read_text()
    manifest = json.loads(manifest_text)
    prepared = {}
    for name, cut in CUTS.items():
        if args.only and name not in args.only:
            continue
        file, attribution, url, download, license_, license_url = SOURCES[cut[0]]
        raw = BASE / file if download.startswith("retained:") else args.recordings / file
        mastering = MASTER.get(name)
        extra = RECORDING_BODY.get(name)
        original_hash = sha(raw.read_bytes())
        name += ".wav"
        folder = "AMBIENT/SEA" if name.startswith("cinematic-") else "Phonk"
        key = f"RESOURCE/Sounds/{folder}/{name}"
        known = manifest["files"].get(key, {})
        if "recording_sha256" in known and known["recording_sha256"] != original_hash:
            raise RuntimeError(f"Publisher download changed for {name}")
        pcm = render(raw, cut, mastering)
        body_provenance = None
        if extra:
            f2, author2, page2, file2, license2, license_url2 = SOURCES[extra[0]]
            path2 = args.recordings / f2
            body_provenance = {
                "title":author2, "url":page2, "download":file2, "license":license2,
                "license_url":license_url2, "sha256":sha(path2.read_bytes()),
                "start_seconds":extra[1], "duration_seconds":extra[2], "filter_hz":[extra[3],extra[4]],
            }
            if known.get("body_layer") and known["body_layer"] != body_provenance:
                raise RuntimeError(f"Recorded body source changed for {name}")
            pcm = layer(pcm, render(path2, extra))
        description = (f"{attribution}. {license_}. Edited field recording for fictional game audio, not a recording of the named in-game munition. "
                       f"Crop {cut[1]:.3f}s for {cut[2]:.3f}s, {cut[3]}–{cut[4]} Hz EQ; "
                       + (f"{cut[8]:.3f}s cyclic crossfade; " if cut[8] else f"{cut[6]:.3f}s attack and {cut[7]:.3f}s release fades; ")
                       + (f"108/250 Hz EQ ({mastering[0]:g}/{mastering[1]:g} dB) and {mastering[3]:g}:1 peak control; "
                          if mastering else "")
                       + (f"short recorded body layer: {body_provenance['title']} ({body_provenance['license']}); "
                          if body_provenance else "")
                       + f"mono {RATE} Hz PCM, peak {'capped at -15' if body_provenance else cut[5]} dBFS.")
        prepared[key] = (name, pcm, known, original_hash, description, url, download, license_, license_url, body_provenance)
        print(f"{name:30} {len(pcm)/(2*RATE):.3f} s {cut[5]:3} dBFS")
    if not args.write:
        return
    for key, (name, pcm, known, original_hash, description, url, download, license_, license_url, body_provenance) in prepared.items():
        dest = BASE / name
        with wave.open(str(dest), "wb") as wave_out:
            wave_out.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            wave_out.writeframes(pcm)
        output_hash = sha(dest.read_bytes())
        row = {
            "source": name, "prepared": name, "sha256": output_hash, "source_sha256": output_hash,
            "consumer": ADDED_CONSUMERS.get(name, known.get("consumer", "phonk_missile/cues")),
            "provenance": description, "url": url, "recording_download": download,
            "recording_sha256": original_hash, "license": license_,
        }
        if license_url:
            row["license_url"] = license_url
        if body_provenance:
            row["body_layer"] = body_provenance
        # Leave credit formatting and exact bytes of untouched rows alone.
        row_json = "\n".join("    " + line for line in json.dumps({key: row}, ensure_ascii=False, indent=2).splitlines()[1:-1])
        row_json = "\n".join(line[2:] for line in row_json.splitlines())
        anchor = f"    {json.dumps(key)}: "
        start = manifest_text.find(anchor)
        if start >= 0:
            opening = start + len(anchor)
            _, length = json.JSONDecoder().raw_decode(manifest_text[opening:])
            manifest_text = manifest_text[:start] + row_json + manifest_text[opening + length:]
        else:
            last = manifest_text.rfind("\n  }")
            manifest_text = manifest_text[:last] + ",\n" + row_json + manifest_text[last:]
    json.loads(manifest_text)
    manifest_path.write_text(manifest_text)


if __name__ == "__main__":
    main()
