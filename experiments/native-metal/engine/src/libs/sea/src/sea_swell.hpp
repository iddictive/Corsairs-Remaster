#pragma once
#include <algorithm>
#include <cmath>
#include <simd/simd.h>

// Translation required to rotate a wave basis around a fixed world point.
// The mesh uses (-across, along); optical noise uses (along, across).
inline simd_double2 seaWindShift(float dx, float dz, double x, double z)
{
    return {-dx*x - dz*z, dz*x - dx*z};
}

// Four oblique wave trains in one SIMD sample. A pair of plane waves
// repeats on a regular lattice even when their periods differ.
struct SeaSwell
{
    static constexpr float tau = 6.28318530718f;
    static constexpr float mean = 8.f / (3.f * tau); // mean of ((1+cos)/2)^1.5
    static constexpr simd_float4 length = {55.f, 109.f, 72.7f, 43.2f};
    static constexpr simd_float4 bearingX = {0.f, .8480481f, -.4539905f, .3255682f};
    static constexpr simd_float4 bearingZ = {1.f, .5299193f, .8910065f, .9455186f};
    static constexpr simd_float4 weight = {.29f, .35f, .23f, .13f};
    simd_float4 kx = (tau / length) * bearingX, kz = (tau / length) * bearingZ;
    simd_float4 speed = .65f * simd::sqrt(9.81f * tau / length);
    simd_float4 phase = {};

    void turn(float windX, float windZ, float pivotX, float pivotZ)
    {
        const auto x = (tau / length) * (bearingZ * windX + bearingX * windZ);
        const auto z = (tau / length) * (bearingZ * windZ - bearingX * windX);
        phase += (x-kx)*pivotX + (z-kz)*pivotZ;
        phase -= tau * simd::round(phase / tau);
        kx = x;
        kz = z;
    }

    void advance(float seconds)
    {
        phase += speed * seconds;
        phase -= tau * simd::round(phase / tau);
    }

    template<class Normal>
    void blend(float x, float z, float step, float range, float &height, Normal *normal, float swellEnergy = 0.f) const
    {
        const float energy = std::clamp(swellEnergy, 0.f, 1.f);
        const float effectiveRange = std::max(range, energy * 7.5f);
        if (effectiveRange <= 1.e-5f) return;
        const auto a = simd_clamp((step / length - .35f) / .55f, 0.f, 1.f);
        const auto fade = 1.f - a*a*(3.f-2.f*a);
        const auto angle = kx*x + kz*z - phase;
        simd_float4 s, c;
        if (normal) simd::sincos(angle, &s, &c);
        else c = simd::cos(angle);
        const auto u = simd_max(.5f + .5f*c, 0.f);
        const auto r = simd::sqrt(u);
        const float value = mean + simd_dot(weight, fade * (u*r - mean));
        const float share = (.16f + .16f * energy) * std::clamp(effectiveRange * .5f, .25f, 1.f);
        height += share * (effectiveRange * value - height);
        if (normal)
        {
            const auto slope = -.75f * r * s * weight * fade;
            const float scale = share * effectiveRange * std::max(normal->y, 1.e-4f);
            normal->x = normal->x * (1.f - share) - simd_dot(slope, kx) * scale;
            normal->z = normal->z * (1.f - share) - simd_dot(slope, kz) * scale;
        }
    }
};
