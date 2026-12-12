#pragma once
#include "lighting_scene.hpp"
#include "engine/src/libs/shared_headers/include/shared/visual_effect_budget.hpp"
#include "engine/src/libs/shared_headers/include/shared/visible_effect_queue.hpp"
#include <algorithm>
#include <cmath>

namespace storm_metal {
struct VisualLightFrame {
    VisibleEffectQueue<SceneLight> flashes;

    void beginLights(const VisualEffectBudget& budget) {
        // Preserve four transient lights at Standard (2/4/8/uncapped).
        // A shadow-map slot is not an emitter lifetime.
        flashes.beginFrame(budget.maximumActive / 2048);
    }
    void offer(uint64_t id,simd_float3 center,float size,float age,float duration,simd_float3 /*eye*/) {
        if (!(age>=0.f && age<duration && size>0.f && std::isfinite(size) &&
              std::isfinite(simd_length_squared(center)))) return;
        const float fade=1.f-age/duration;
        const float range=std::clamp(4.f*size,12.f,480.f);
        SceneLight light{};
        light.positionRange=simd_make_float4(center,range);
        light.diffuse=simd_make_float4(simd_make_float3(1.25f,.86f,.48f)*fade,1.f);
        light.attenuation={1.f,0.f,16.f/(range*range),0.f};
        light.enabled=true;
        flashes.offer(id,light);
    }
};
}
