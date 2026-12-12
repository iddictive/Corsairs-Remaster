#pragma once

#include "dx9render.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sea_spray
{
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float smooth(float x) { x = unit(x); return x*x*(3.f-2.f*x); }
struct Tints
{
    uint32_t water{}, mist{};
    float fringeScale{1.f};
};
// The light direction is the direction in which sunlight travels, so looking
// into the sun makes it align with water-to-eye. Airborne droplets transmit
// much more light at that angle than the packed, low water lip.
inline Tints lightTints(uint32_t ambient, const storm_render::Light &light, CVECTOR waterToEye)
{
    float rim = 0.f;
    if (light.Type == storm_render::LightKind::Directional)
    {
        const CVECTOR direction(light.Direction.x, light.Direction.y, light.Direction.z);
        const float denom = (~direction) * (~waterToEye);
        if (denom > 1.e-6f && std::isfinite(denom))
        {
            const float mu = (direction | waterToEye) / std::sqrt(denom);
            rim = smooth((mu-.47f)/.45f);
        }
    }
    Tints result;
    const float diffuseSky = (.2126f*float((ambient>>16)&255u)+
        .7152f*float((ambient>>8)&255u)+.0722f*float(ambient&255u))/255.f;
    const float diffuseSun = unit(.2126f*light.Diffuse.r+.7152f*light.Diffuse.g+.0722f*light.Diffuse.b);
    const float scattering = unit(.88f*diffuseSky+(.39f+.64f*rim)*diffuseSun);
    for (unsigned i = 0; i < 3; ++i)
    {
        const unsigned shift = (2-i)*8;
        const float sky = float((ambient>>shift)&255u)/255.f;
        const float sun = std::max(0.f, i==0 ? light.Diffuse.r : i==1 ? light.Diffuse.g : light.Diffuse.b);
        const float fill=smooth((sky+sun)/.30f);
        result.water |= uint32_t(255.f*unit(.095f*fill+1.01f*sky+(.53f+.17f*rim)*sun))<<shift;
        // Airborne droplets scatter mixed sky light. Keep directional light
        // and darkness, but avoid repeating the colored water shadow in mist.
        const float direct=.075f*fill+.88f*sky+(.39f+.64f*rim)*sun;
        result.mist |= uint32_t(255.f*unit(std::lerp(direct,scattering+.075f*smooth(scattering/.30f),.55f)))<<shift;
    }
    const float luminance = unit(.2126f*light.Diffuse.r+.7152f*light.Diffuse.g+.0722f*light.Diffuse.b);
    result.fringeScale = 1.f+luminance*(.21f*rim-.11f);
    return result;
}

inline Tints current(VDX9RENDER &renderer, CVECTOR waterToEye = CVECTOR(0.f))
{
    uint32_t ambient = 0;
    renderer.GetRenderState(storm_render::RenderAmbient, &ambient);
    BOOL enabled = FALSE;
    renderer.GetLightEnable(0, &enabled);
    storm_render::Light sun{};
    if (enabled) renderer.GetLight(0, &sun);
    return lightTints(ambient, sun, waterToEye);
}
}
