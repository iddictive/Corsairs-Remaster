#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <simd/simd.h>

namespace storm_metal {

struct ParticlePresentationBounds {
    bool visible = true;
    // The full (unclipped) billboard silhouette major axis in raster pixels.
    // Negative means the projection was not safe for representation changes.
    float majorPixels = -1.f;
};

// Match bridge_advanced_vs: transform the center first, then add the rotated
// quad in view XY, then project. Reject only when all four corners are safely
// outside the same clip plane; never reject a large sprite by its center.
template<class Particle>
ParticlePresentationBounds particlePresentationBounds(
    simd_float4x4 view, simd_float4x4 projection, simd_float2 rasterSize,
    const Particle& particle)
{
    const simd_float4 center = simd_mul(view, simd_make_float4(
        particle.center[0], particle.center[1], particle.center[2], 1.f));
    const float cosine = std::cos(particle.angle), sine = std::sin(particle.angle);
    unsigned outsideAll = 0x3fu;
    float minX = std::numeric_limits<float>::infinity(), minY = minX;
    float maxX = -minX, maxY = -minX;
    bool projectable = std::isfinite(rasterSize.x) && std::isfinite(rasterSize.y) &&
        rasterSize.x > 0.f && rasterSize.y > 0.f;
    for (float y : {-particle.halfHeight, particle.halfHeight}) {
        for (float x : {-particle.halfWidth, particle.halfWidth}) {
            auto corner = center;
            corner.x += x * cosine - y * sine;
            corner.y += x * sine + y * cosine;
            const simd_float4 clip = simd_mul(projection, corner);
            if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
                !std::isfinite(clip.z) || !std::isfinite(clip.w)) return {};
            // Include guard room for CPU/GPU arithmetic at the clip boundary.
            const float epsilon = 1.e-5f *
                std::max({1.f, std::abs(clip.x), std::abs(clip.y), std::abs(clip.z), std::abs(clip.w)});
            unsigned planes = 0;
            if (clip.x < -clip.w - epsilon) planes |= 1u;
            if (clip.x >  clip.w + epsilon) planes |= 2u;
            if (clip.y < -clip.w - epsilon) planes |= 4u;
            if (clip.y >  clip.w + epsilon) planes |= 8u;
            if (clip.z < -epsilon) planes |= 16u;
            if (clip.z >  clip.w + epsilon) planes |= 32u;
            outsideAll &= planes;
            // Near-plane intersections and uncertain homogeneous divisions
            // must not make a broad or nearby particle look subpixel.
            if (clip.w <= epsilon || clip.z <= epsilon || clip.z >= clip.w - epsilon)
                projectable = false;
            if (projectable) {
                const float ndcX = clip.x / clip.w, ndcY = clip.y / clip.w;
                minX = std::min(minX, ndcX); maxX = std::max(maxX, ndcX);
                minY = std::min(minY, ndcY); maxY = std::max(maxY, ndcY);
            }
        }
    }
    if (outsideAll) return {false, -1.f};
    if (!projectable) return {};
    const float major = .5f * std::max((maxX - minX) * rasterSize.x,
                                       (maxY - minY) * rasterSize.y);
    return {true, std::isfinite(major) ? major : -1.f};
}

inline float particlePresentationSmoothstep(float lo, float hi, float value)
{
    const float x = std::clamp((value - lo) / (hi - lo), 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

// Pressure is optional and must be supplied by the caller as a continuous
// [0,1] control. Only explicitly eligible, faint subpixel source-over
// particles may be attenuated. Mixed/pure additive particles retain their
// intensity: shadeAdvanced scales output alpha (not RGB) by addPower.
inline float particlePresentationOpacity(ParticlePresentationBounds bounds,
    uint32_t color, float addPower, float pressure, bool protect = true)
{
    if (protect || !bounds.visible || bounds.majorPixels < 0.f ||
        !std::isfinite(addPower) || addPower < 1.f || !std::isfinite(pressure))
        return 1.f;
    const float alpha = float(color >> 24) / 255.f;
    const float small = 1.f - particlePresentationSmoothstep(.35f, 1.f, bounds.majorPixels);
    const float faint = 1.f - particlePresentationSmoothstep(.035f, .12f, alpha);
    return 1.f - std::clamp(pressure, 0.f, 1.f) * small * faint;
}

} // namespace storm_metal
