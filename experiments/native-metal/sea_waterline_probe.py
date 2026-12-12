#!/usr/bin/env python3
"""Source contract for camera-local waterline classification and coherent cubes."""

from pathlib import Path


ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / "engine/src/libs/sea/src"
REFLECTION = (SOURCE / "env_map.cpp").read_text()
SEA = (SOURCE / "sea.cpp").read_text()


def need(value: bool, message: str) -> None:
    if not value:
        raise SystemExit(f"FAIL: {message}")


# SimpleSea keeps the authored planar capture. A previous unapplied candidate's
# WaveXZ plane assertions did not describe the shipping geometry contract.
# Camera classification must use physical coordinates, including event waves.
# The first frame now samples both current wave maps, just like later
# frames. The renderer and underwater effects share one signed depth.
realize = SEA.split("void SEA::Realize(", 1)[1].split("float SEA::Trace(", 1)[0]
sample = "const float cameraDepth = WaveXZ(vCamPos.x, vCamPos.z) - vCamPos.y;"
need(sample in realize and "bUnderSea = cameraDepth > 0.f;" in realize,
     "classify the real camera coordinates by signed distance to the live surface")
need(realize.index("CalculateHeightMap(") < realize.index(sample) < realize.index("EnvMap_Render();")
     and "StormMetalPublishSeaCamera(rs->GetNativeDevice(), cameraDepth)" in realize,
     "startup and active waves must reach camera and reflection in the same frame")
need("vCamPos.z && bStarted" not in SEA,
     "boolean camera-z coercion must not survive")

# Open-sea reflections remain a coherent environment cube; the waterline repair
# must not introduce rolling faces or replace its existing projection owner.
environment = REFLECTION.split("bool SEA::EnvMap_Render()", 1)[1]
need("for (uint32_t i = 0; i < 6; i++)" in environment,
     "open-sea environment cube must update every face in the same frame")
need("envMapFace" not in environment and "envMapPrimed" not in environment,
     "dynamic cube must remain whole-frame coherent")

print("PASS: physical camera waterline; authored planar and coherent cube capture retained")
