#!/usr/bin/env python3
"""Source contracts for coherent sea geometry and owner-scoped ship lights."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
SOURCE = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "engine"


def require(value, message):
    if not value:
        raise AssertionError(message)


sea = {relative: (SOURCE / relative).read_text() for relative in (
    "src/libs/sea/src/sea.h", "src/libs/sea/src/sea.cpp",
    "src/libs/sea/src/env_map.cpp", "src/libs/ship/src/ship_lights.cpp")}
env = sea["src/libs/sea/src/env_map.cpp"]
for layer in ("SEA_REFLECTION", "SEA_REFLECTION2", "SEA_SUNROAD"):
    require(layer in env, f"{layer} reflection layer removed")
environment = env.split("bool SEA::EnvMap_Render()", 1)[1]
sunroad = env.split("bool SEA::SunRoad_Render()", 1)[1].split("bool SEA::EnvMap_Render()", 1)[0]
require("for (uint32_t i = 0; i < 6; i++)" in environment,
        "dynamic geometry reflection must retain complete same-frame faces")
require("envMapFace" not in environment and "envMapPrimed" not in environment,
        "dynamic geometry reflection must not retain mixed-frame faces")
require("sunRoadPrimed ? sunRoadFace : 0" in sunroad and
        "sunRoadPrimed ? sunRoadFace + 1 : 6" in sunroad,
        "sun-road must prime all faces before amortizing")
require("sunRoadFace = (sunRoadFace + 1) % 6" in sunroad and
        "while (sunRoadFace == uint32_t(storm_render::CubeFace::NegativeY))" in sunroad,
        "sun-road cursor must cover all allowed faces")
require("hash != dwShipCode && hash != dwSailCode && hash != dwIslandCode" in sunroad,
        "amortized sun-road must exclude moving geometry")
# The sun-road is a celestial layer in both media. Initialize all six
# faces, but never project a duplicate disc onto the lower hemisphere.
require("bUnderSea" not in sunroad and
        "if (i == uint32_t(storm_render::CubeFace::NegativeY))" in sunroad and
        "lowerReady = clearSeaCubeFace(rs, pSunRoadMap, i, nullptr, 0u)" in sunroad and
        "sunRoadPrimed = lowerReady" in sunroad,
        "prime 5 sun-road faces plus black nadir and retry a failed clear")
require("sunRoadPrimed = false" in sea["src/libs/sea/src/sea.cpp"], "reset reprime missing")
require("!light.bOff && light.pObject == pObject" in sea["src/libs/ship/src/ship_lights.cpp"],
        "ship light reset is still fleet-global")

print("PASS: direct sea source keeps coherent geometry reflections, complete amortized sun-road faces and owner-scoped ship light reset")
