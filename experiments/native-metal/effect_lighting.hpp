#pragma once
#include "visual_light_frame.hpp"
#include <shockwave/metal/smoke_lighting.hpp>
#include <algorithm>

namespace storm_metal {
struct EffectLighting : SmokeLighting, VisualLightFrame {
    static constexpr float longPulse=1.1f, shortPulse=.36f;
    EffectLighting nextFrame() {
        EffectLighting next{};
        next.flashes=std::move(flashes);
        next.beginLights(activeVisualEffectBudget());
        return next;
    }

    // The volume shaders already integrate their own fire. Only other
    // receivers need the transient light added to the marine irradiance.
    simd_float4 scatter(simd_float3 eye,simd_float3 position,simd_float3 origin)const {
        auto result=transport(eye,position);
        for(std::size_t i=0;i<flashes.size();++i) {
            const auto& light=flashes[i].source;
            const float d2=simd_length_squared(position-(light.positionRange.xyz+origin));
            const float range=light.positionRange.w;
            if(d2>=range*range) continue;
            const float edge=1.f-d2/(range*range);
            const float falloff=edge*edge/(light.attenuation.x+light.attenuation.z*d2);
            result.xyz+=light.diffuse.xyz*std::sqrt(falloff);
        }
        return result;
    }

    // Authored particle colors are straight ARGB. When local fog owns the
    // composite it must see the original coverage, not a second fog fade.
    uint32_t smokeTint(uint32_t tint,simd_float3 eye,simd_float3 position,bool localFog)const {
        const auto light=scatter(eye,position,{});
        auto channel=[tint](unsigned shift,float factor) {
            return uint32_t(std::min(255.f,float((tint>>shift)&255)*factor+.5f))<<shift;
        };
        return channel(24,localFog?1.f:light.w)|channel(16,light.x)|channel(8,light.y)|channel(0,light.z);
    }
};
}
