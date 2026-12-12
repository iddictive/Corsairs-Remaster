#!/usr/bin/env python3
"""Verify source integration with a single runtime owner for island refinement."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent
launcher = (ROOT / "run.sh").read_text()
source = (ROOT / "engine/src/libs/geometry/src/geom_static.cpp").read_text()

assert 'STORM_METAL_ISLAND_GEOMETRY' not in launcher
assert 'std::strcmp(islandMode,"0")' in source
assert "island_geometry::islandModelPath(islandPath)" in source
assert 'refinableTerrainTexture' in source
assert "i.radius +=" not in source and "i.boxsize.x +=" not in source
assert "objectFaces" in source
print("PASS island source integration: refinement is opt-out, object-local, and public gameplay bounds remain authored")
