#!/usr/bin/env python3
"""Check local-light influence, catalog ownership and rendered occlusion."""
from pathlib import Path
from subprocess import run

root = Path(__file__).resolve().parent
build = root / ".cache/build"
probes = (
    "local-light-bounds-probe",
    "lighting-scene-probe",
    "sea_point_shadow-probe",
    "sea_point_shadow_gpu-probe",
    "dynamic_lighting-probe",
)
run([root / "inputs/toolchain/bin/cmake", "--build", build, "--target", *probes], check=True)
for probe in probes:
    run([build / "bin" / probe], check=True)
