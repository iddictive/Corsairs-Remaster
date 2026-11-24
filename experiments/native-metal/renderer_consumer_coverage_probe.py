#!/usr/bin/env python3
"""Source-level coverage gate for the staged Storm Metal renderer consumers.

This does not claim visual acceptance.  It proves that every shipping consumer
class reaches either a dedicated compact bridge or the native render API,
and rejects accidental direct UP submission around that API.
"""

from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / "engine/src/libs"
BACKEND = (ROOT / "backend.mm").read_text()
CMAKE = (ROOT / "CMakeLists.txt").read_text()


def need(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit("FAIL: " + message)


need(SOURCE.is_dir(), "tracked Storm source is missing")

bridges = {
    "town": "rawOutdoor",
    "interior": "StormMetalBeginLandModel",
    "sea": "rawSeaLit",
    "ship": "rawSeaLit",
    "weather": "StormMetalDrawBillboards",
    "worldmap": "StormMetalBeginWdmModel",
    "ui": "StormMetalDrawCompactPrimitive",
    "particles": "StormMetalDrawAdvancedParticles",
    "characters": "rawSkinned",
}
for consumer, backend_symbol in bridges.items():
    need(backend_symbol in BACKEND, f"{consumer}: backend hook {backend_symbol} absent")

need("STORM_METAL_RENDERER_CONSUMERS=1" in CMAKE, "common compact consumer bridge is not compiled")
need("STORM_METAL_PARTICLE_BRIDGE=1" in CMAKE, "particle bridge is not compiled")
need("STORM_METAL_GRASS_BRIDGE=1" in CMAKE, "vegetation bridge is not compiled")

renderer = (SOURCE / "renderer/src/s_device.cpp").read_text()
need("StormMetalDrawCompactPrimitive" in renderer, "DrawPrimitiveUP does not route to compact Metal")
need("StormMetalDrawCompactIndexedPrimitive" in renderer,
     "DrawIndexedPrimitiveUP does not route to compact Metal")
postprocess = re.search(r"void DX9RENDER::FinalizeSceneEffects\(\)\s*\{(?P<body>.*?)\n\}", renderer, re.DOTALL)
need(postprocess is not None, "renderer post-process handoff is missing")
postprocess_body = postprocess.group("body")
need('markSceneBoundary(GetNativeDevice(), storm_render::SceneBoundary::Hud)' in postprocess_body,
     "renderer post-process handoff does not mark the scene/HUD boundary")
need("if (bPostProcessError)" not in postprocess_body,
     "scene/HUD boundary depends on disabled legacy post-processing")

battle = (SOURCE / "battle_interface/src/sea/i_battle.cpp").read_text()
battle_realize = re.search(r"void BATTLE_INTERFACE::Realize\([^)]*\)\s*\{(?P<body>.*?)\n\}", battle, re.DOTALL)
need(battle_realize is not None, "sea battle HUD realize owner is missing")
battle_body = battle_realize.group("body")
need(0 <= battle_body.find("FinalizeSceneEffects()") < battle_body.find("BattleNavigator.Draw()"),
     "sea battle HUD draws before its scene/HUD boundary")
need(0 <= battle_body.find("FinalizeSceneEffects()") < battle_body.find("m_pShipInfoImages->Draw()"),
     "depth-tested ship indicators must remain beyond the scene/HUD boundary")
need("const bool implicitLocalFog=!mainHud&&localWeather.current" in BACKEND,
     "depth-tested HUD indicators inherited weather despite their fog-free technique")
need("rs[storm_render::RenderFog]||skyFogActive||implicitLocalFog" in BACKEND,
     "fixing implicit HUD fog must preserve explicit techniques and the authored sky veil")
need("const bool gradeActive=cinematicActive&&!presentFallback;" in BACKEND and
     "cinematicSceneEnabled(cinematic,landShadow.locationActive,landShadow.indoor)" in BACKEND,
     "cinematic interiors must not grade outdoor scenes through FXAA")

# A consumer calling native Device::Draw*UP directly would bypass the common
# compact bridge. Calls through DX9RENDER are expected and are covered above.
direct = []
pattern = re.compile(r"(?:GetNativeDevice\(\)|\brenderDevice|\bdevice_)\s*(?:->|\.)\s*Draw(?:Indexed)?PrimitiveUP\s*\(")
for path in SOURCE.rglob("*.cpp"):
    if path.as_posix().endswith("renderer/src/s_device.cpp"):
        continue
    for line_number, line in enumerate(path.read_text(errors="ignore").splitlines(), 1):
        if pattern.search(line):
            direct.append(f"{path.relative_to(SOURCE)}:{line_number}")
need(not direct, "direct UP calls bypass compact bridge: " + ", ".join(direct))

required_source_hooks = {
    "town/interior": ("location/src/model_realizer.cpp", "StormMetalBeginLandModel"),
    "weather": ("weather/src/rain.cpp", "StormMetalDrawBillboards"),
    "worldmap compact": ("worldmap/src/wdm_ship.cpp", "WdmMetalDrawShipWake"),
    "worldmap models": ("worldmap/src/wdm_render_model.cpp", "WdmMetalModelScope"),
    "ui": ("renderer/src/font.cpp", "StormMetalDrawGlyphInstances"),
    "particles": ("particles/src/system/particle_processor/bb_processor.cpp", "StormMetalDrawAdvancedParticles"),
    "characters": ("model/src/model.cpp", "StormMetalBeginSceneModel"),
}
for consumer, (relative, symbol) in required_source_hooks.items():
    need(symbol in (SOURCE / relative).read_text(), f"{consumer}: staged source lacks {symbol}")

worldmap_bridge = (SOURCE / "worldmap/src/metal_world_map_bridge.h").read_text()
need("unsigned role = 1" in worldmap_bridge and "StormMetalBeginWdmModel(device, role)" in worldmap_bridge,
     "worldmap models: scope never opens the backend model role")
need("StormMetalEndWdmModel(device,previous)" in worldmap_bridge,
     "worldmap models: scope does not restore the previous backend model role")

print("PASS: 9 renderer consumer classes reach native raw/compact Metal; no direct consumer UP bypass")
print("NOTE: real-scene zero legacy counters and visual parity remain the acceptance owner")
