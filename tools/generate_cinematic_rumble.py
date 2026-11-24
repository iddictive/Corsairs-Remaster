#!/usr/bin/env python3
"""Generate small mono fictional environment tails; no sampled recordings."""
from hashlib import sha256
import math
from pathlib import Path
import struct
import wave

RATE = 22050
ROOT = Path(__file__).resolve().parents[1] / "src" / "assets" / "audio"
TAKES = {
    "a": (734921, 1.64, (0.045, 0.19, 0.37), (68, 103, 156)),
    "b": (918427, 1.89, (0.07, 0.25, 0.47), (56, 92, 138)),
}


def synthesize(seed, duration, attacks, modes):
    n = round(RATE * duration)
    sound = []
    bed = body = fizz = 0.0
    for i in range(n):
        t = i / RATE
        seed = (1664525 * seed + 1013904223) & 0xFFFFFFFF
        excitation = (seed >> 8) / 8388608 - 1
        bed += (excitation - bed) * .016
        body += (excitation - body) * .057
        fizz += (excitation - fizz) * .115

        pressure = 0.0
        for k, attack in enumerate(attacks):
            d = t - attack
            if d < 0:
                continue
            pulse = (1 - math.exp(-d * (32 - 4 * k))) * math.exp(-d * (4.0 + .5 * k))
            tone = math.sin(2 * math.pi * modes[k] * d + .18 * math.sin(d * 27))
            ripple = math.sin(2 * math.pi * (1.43 * modes[k]) * d + 1.2)
            pressure += pulse * (.86 * bed + .28 * (body - bed) + .045 * tone + .018 * ripple) / (1 + .7 * k)
        tail = min(1.0, (duration - t) / .18)
        tail = tail * tail * (3 - 2 * tail)
        air = min(1., t * 12) * math.exp(-t * 2.8) * (.12 * (fizz - body) + .07 * body)
        sound.append(tail * (pressure + air))

    level = .58 / max(abs(sample) for sample in sound)
    return b"".join(struct.pack("<h", round(sample * level * 32767)) for sample in sound)


def main():
    for suffix, recipe in TAKES.items():
        path = ROOT / f"cinematic-rumble-tail-{suffix}.wav"
        with wave.open(str(path), "wb") as dst:
            dst.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            dst.writeframes(synthesize(*recipe))
        print(path.name, sha256(path.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
