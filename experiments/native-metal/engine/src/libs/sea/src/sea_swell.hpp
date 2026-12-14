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

// Eight oblique incommensurate trochoidal/Stokes wave components (2 SIMD lanes):
// breaks up the periodic round domes of the legacy 128x128 heightmap into sharp,
// natural ocean crests and sustains sculpted long swells far toward the horizon.
struct SeaOrganicChop
{
    static constexpr float tau = 6.28318530718f;
    static constexpr float mean = 0.375f; // exact mean of ((1+cos)/2)^2
    // Bank A: mid/short wind-chop ridges (19m..71m) with varied wind-spread bearings
    static constexpr simd_float4 lenA = {19.3f, 31.7f, 47.9f, 71.3f};
    static constexpr simd_float4 bxA  = { 0.2419219f, -0.3907311f,  0.6156615f, -0.7313537f};
    static constexpr simd_float4 bzA  = { 0.9702957f,  0.9205049f,  0.7880108f,  0.6819984f};
    static constexpr simd_float4 wA   = { 0.095f, 0.145f, 0.165f, 0.135f};
    // Bank B: long ocean swells + oblique cross-sea (97m..263m) visible to horizon
    static constexpr simd_float4 lenB = {97.1f, 139.4f, 193.7f, 263.0f};
    static constexpr simd_float4 bxB  = {-0.1564345f,  0.4848096f, -0.8480481f,  0.9455186f};
    static constexpr simd_float4 bzB  = { 0.9876883f,  0.8746197f,  0.5299193f,  0.3255682f};
    static constexpr simd_float4 wB   = { 0.145f, 0.130f, 0.105f, 0.080f};

    simd_float4 kxA = (tau / lenA) * bxA, kzA = (tau / lenA) * bzA;
    simd_float4 kxB = (tau / lenB) * bxB, kzB = (tau / lenB) * bzB;
    simd_float4 spdA = .68f * simd::sqrt(9.81f * tau / lenA);
    simd_float4 spdB = .62f * simd::sqrt(9.81f * tau / lenB);
    simd_float4 phA = {0.7f, 2.3f, 4.1f, 1.4f};
    simd_float4 phB = {3.2f, 0.5f, 5.1f, 2.8f};

    void turn(float windX, float windZ, float pivotX, float pivotZ)
    {
        const auto nxA = (tau / lenA) * (bzA * windX + bxA * windZ);
        const auto nzA = (tau / lenA) * (bzA * windZ - bxA * windX);
        phA += (nxA - kxA) * pivotX + (nzA - kzA) * pivotZ;
        phA -= tau * simd::round(phA / tau);
        kxA = nxA; kzA = nzA;

        const auto nxB = (tau / lenB) * (bzB * windX + bxB * windZ);
        const auto nzB = (tau / lenB) * (bzB * windZ - bxB * windX);
        phB += (nxB - kxB) * pivotX + (nzB - kzB) * pivotZ;
        phB -= tau * simd::round(phB / tau);
        kxB = nxB; kzB = nzB;
    }

    void advance(float seconds)
    {
        phA += spdA * seconds; phA -= tau * simd::round(phA / tau);
        phB += spdB * seconds; phB -= tau * simd::round(phB / tau);
    }

    template<class Normal>
    void blend(float x, float z, float step, float range, float &height, Normal *normal, float swellEnergy = 0.f) const
    {
        const float energy = std::clamp(swellEnergy, 0.f, 1.f);
        const float effectiveRange = std::max(range, energy * 6.5f);
        if (effectiveRange <= 1.e-5f) return;

        const auto aA = simd_clamp((step / lenA - .32f) / .58f, 0.f, 1.f);
        const auto fA = 1.f - aA * aA * (3.f - 2.f * aA);
        const auto aB = simd_clamp((step / lenB - .32f) / .58f, 0.f, 1.f);
        const auto fB = 1.f - aB * aB * (3.f - 2.f * aB);

        const auto angA = kxA * x + kzA * z - phA;
        const auto angB = kxB * x + kzB * z - phB;
        simd_float4 sA, cA, sB, cB;
        if (normal) { simd::sincos(angA, &sA, &cA); simd::sincos(angB, &sB, &cB); }
        else { cA = simd::cos(angA); cB = simd::cos(angB); }

        const auto uA = simd_max(.5f + .5f * cA, 0.f);
        const auto uB = simd_max(.5f + .5f * cB, 0.f);
        const float value = mean
            + simd_dot(wA, fA * (uA * uA - mean))
            + simd_dot(wB, fB * (uB * uB - mean));
        const float share = (.40f + .10f * energy) * std::clamp(effectiveRange * .45f, .24f, 1.f);
        height += share * (effectiveRange * value - height);
        if (normal)
        {
            const auto slA = -uA * sA * wA * fA;
            const auto slB = -uB * sB * wB * fB;
            const float scale = share * effectiveRange * std::max(normal->y, 1.e-4f);
            normal->x = normal->x * (1.f - share) - (simd_dot(slA, kxA) + simd_dot(slB, kxB)) * scale;
            normal->z = normal->z * (1.f - share) - (simd_dot(slA, kzA) + simd_dot(slB, kzB)) * scale;
        }
    }
};
