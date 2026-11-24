#!/usr/bin/env python3
from pathlib import Path
import sys


def need(value: bool, message: str) -> None:
    if not value:
        raise SystemExit(f"FAIL: {message}")


root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / "engine"
source = "\n".join((root / relative).read_text() for relative in (
    "src/libs/weather/include/weather_base.h", "src/libs/weather/src/weather.h",
    "src/libs/weather/src/weather.cpp", "src/libs/weather/src/rain.cpp"))
rain = (root / "src/libs/weather/src/rain.cpp").read_text()
integration = (root.parent / "weather_engine_integration.hpp").read_text()
need("visualRainTarget=WeatherRainIntensity(c.rain)*5000.f" in integration and
     "weatherOutside ? visualState.rainIntensity : 0.f" in source and
     "SetVisualRainDrops(" not in rain,
     "native WEATHER owns the outdoor rain target, not a Clear/NumDrops script write")
need("field.advance(" in rain.split("void RAIN::Execute(",1)[1].split("void RAIN::",1)[0] and
     "field.advance(" not in rain.split("void RAIN::DrawRainField()",1)[1] and
     "StormMetalDrawRainField(rs->GetNativeDevice(),&draw,pWeather->GetVisualRainDrops())" in rain and
     "DrawPrimitive" in rain and "PrepareLegacyStreaks()" in rain,
     "active weather drives the field; drawing another view does not simulate time; legacy path retained")
need("fieldReady = false" in rain and "aDrops.clear();" in rain and "aSeaDrops.clear();" in rain and
     "Release();" in rain.split('if (*pAttribute == "Clear")',1)[1].split("return 0;",1)[0],
     "hard Clear retires displayed precipitation without overwriting the weather front")
need("GetVisualFloat(whf_wind_speed)" in source and "GetVisualFloat(whf_wind_angle)" in source,
     "rain rendering consumes smoothed wind")
need("GetVisualFloat(uint32_t)" in source and "whf_time_counter) return visualState.timeOfDay" in source
     and "GetVisualVector(whv_sun_pos,&sun)" in source,
     "time comes from the visual snapshot and angles use the same sky vector as rendered light")
need("GetVisualVector(uint32_t" in source and "visualState.sunAzimuth" in source,
     "sun overlays can consume the visual directional snapshot")
weather = (root / "src/libs/weather/src/weather.cpp").read_text()
common = weather.split("void WEATHER::SetCommonStates()", 1)[1].split("void WEATHER::", 1)[0]
visual = common.split("#ifdef STORM_METAL_WEATHER_VISUAL_STATE", 1)[1].split("#else", 1)[0]
legacy = common.split("#else", 1)[1].split("#endif", 1)[0]
need("fSunHeightAngle = visualState.sunHeight" in visual and
     "fSunAzimuthAngle = visualState.sunAzimuth" in visual and
     "GetFloat(whf_sun_height_angle)" in legacy and "GetFloat(whf_sun_azimuth_angle)" in legacy,
     "SetCommonStates keeps visual geometry Metal-only with the legacy fallback")
need(source.count("#ifdef STORM_METAL_WEATHER_VISUAL_STATE") >= 8,
     "all engine behavior changes remain Metal-build guarded")
need("virtual float GetVisualRainDrops() { return 0.f; }" in source,
     "base fallback remains inert")
print("PASS native outdoor rain ownership, view-independent field updates, display reset and legacy fallback")
