#!/usr/bin/env python3
"""Prepare a softer in-game launcher take without changing the airborne cue."""
import hashlib
import math
import struct
import wave
from pathlib import Path

base = Path(__file__).resolve().parents[1] / "src/assets/audio"
source = base / "missile-cruise.wav"
output = base / "sea-kalibr-launch.wav"


def smooth(ratio):
    x = max(0.0, min(1.0, ratio))
    return x*x*(3.0-2.0*x)


with wave.open(str(source)) as f:
    assert f.getnchannels() == 1 and f.getsampwidth() == 2
    rate = f.getframerate()
    f.setpos(round(rate * .095))
    raw = f.readframes(min(round(rate * 2.16), f.getnframes() - f.tell()))
    samples = [row[0] / 32768.0 for row in struct.iter_unpack("<h", raw)]

stages = [0.0, 0.0]
length = len(samples) / rate
prepared = []
for i, value in enumerate(samples):
    time = i / rate
    cutoff = 1450.0 + 4050.0 * smooth((time - .08) / .52)
    a = 1.0 - math.exp(-2.0 * math.pi * cutoff / rate)
    stages[0] += a * (value - stages[0])
    stages[1] += a * (stages[0] - stages[1])
    contour = smooth(time / .047) * smooth((length - time) / .19)
    wet = stages[1] * contour
    # Rounded peaks, while preserving the lower report's body after onset.
    shaped = .87 * math.tanh(wet * 1.10)
    prepared.append(round(shaped * 32767))

with wave.open(str(output), "wb") as f:
    f.setparams((1, 2, rate, 0, "NONE", "not compressed"))
    f.writeframes(struct.pack(f"<{len(prepared)}h", *prepared))

print(output.name, hashlib.sha256(output.read_bytes()).hexdigest())
