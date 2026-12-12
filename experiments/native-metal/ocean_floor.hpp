#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#if defined(__OBJC__)
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <chrono>
#include <memory>
#include <mutex>
#endif

namespace storm_metal {

// Global coastal shelf / island-foundation field shared identically by GPU rendering, Jolt physics, and ship camera.
struct OceanCoastState {
    static constexpr int kSize = 160;
    static constexpr float kStep = 32.f; // two floor cells
    static constexpr float kRecenter = 1024.f; // keep the rendered kilometre plus the 360m shelf inside
    bool valid = false;
    uint64_t islandTag = 0;
    uint64_t version = 1;
    float originX = 0.0f;
    float originZ = 0.0f;
    // R = coast distance [0..3200m], G = solid island foundation mask [0..1]
    std::array<float, kSize * kSize * 2> samples{};
};

inline OceanCoastState &oceanCoastState() {
    static OceanCoastState state;
    return state;
}

template <typename IslandPtr>
inline void updateOceanCoast(IslandPtr *island, float centerX, float centerZ, uint64_t islandTag) {
    auto &st = oceanCoastState();
    if (!island) {
        if (st.valid) {
            st.valid = false;
            st.islandTag = 0;
            ++st.version;
        }
        return;
    }
    const float halfSpan = 0.5f * float(OceanCoastState::kSize) * OceanCoastState::kStep;
    if (st.valid && st.islandTag == islandTag &&
        std::abs(centerX - (st.originX + halfSpan)) < st.kRecenter &&
        std::abs(centerZ - (st.originZ + halfSpan)) < st.kRecenter) {
        return;
    }

    constexpr int N = OceanCoastState::kSize;
    constexpr float S = OceanCoastState::kStep;
    // Texel centres coincide with world grid vertices, including across a recenter.
    const float snapX = (std::floor(centerX / S) - .5f) * S - halfSpan;
    const float snapZ = (std::floor(centerZ / S) - .5f) * S - halfSpan;
    std::vector<float> dist(size_t(N) * N, 3200.f);
    std::vector<float> interior(size_t(N) * N, 0.f);

    for (int iz = 0; iz < N; ++iz) {
        const float z = snapZ + (float(iz) + 0.5f) * S;
        for (int ix = 0; ix < N; ++ix) {
            const float x = snapX + (float(ix) + 0.5f) * S;
            float depth = -50.f;
            const bool found = island->GetDepthFast(x, z, &depth);
            if (found && depth >= -1.8f) {
                dist[size_t(iz) * N + size_t(ix)] = 0.f;
                // The navigation map encodes solid land at zero, never at +4.2m.
                interior[size_t(iz) * N + size_t(ix)] = std::clamp((depth + 1.8f) / 1.8f, 0.f, 1.f);
            }
        }
    }

    // Two-pass Chamfer 3x3 distance transform in world metres (~0.25 ms once per region)
    const float dDiag = S * 1.41421356f;
    for (int iz = 0; iz < N; ++iz) {
        for (int ix = 0; ix < N; ++ix) {
            const size_t idx = size_t(iz) * N + size_t(ix);
            float d = dist[idx];
            if (d <= 0.f) continue;
            if (ix > 0) d = std::min(d, dist[idx - 1] + S);
            if (iz > 0) {
                d = std::min(d, dist[idx - N] + S);
                if (ix > 0) d = std::min(d, dist[idx - N - 1] + dDiag);
                if (ix + 1 < N) d = std::min(d, dist[idx - N + 1] + dDiag);
            }
            dist[idx] = d;
        }
    }
    for (int iz = N - 1; iz >= 0; --iz) {
        for (int ix = N - 1; ix >= 0; --ix) {
            const size_t idx = size_t(iz) * N + size_t(ix);
            float d = dist[idx];
            if (d <= 0.f) continue;
            if (ix + 1 < N) d = std::min(d, dist[idx + 1] + S);
            if (iz + 1 < N) {
                d = std::min(d, dist[idx + N] + S);
                if (ix > 0) d = std::min(d, dist[idx + N - 1] + dDiag);
                if (ix + 1 < N) d = std::min(d, dist[idx + N + 1] + dDiag);
            }
            dist[idx] = d;
        }
    }

    for (size_t i = 0; i < size_t(N) * N; ++i) {
        st.samples[i * 2 + 0] = std::min(dist[i], 3200.f);
        st.samples[i * 2 + 1] = interior[i];
    }
    st.originX = snapX;
    st.originZ = snapZ;
    st.islandTag = islandTag;
    st.valid = true;
    ++st.version;
}

inline void clearOceanCoast() {
    auto &st = oceanCoastState();
    if (!st.valid) return;
    st.valid = false;
    st.islandTag = 0;
    std::fill(st.samples.begin(), st.samples.end(), 0.f);
    ++st.version;
}

inline void clearOceanCoastIfTag(uint64_t islandTag) {
    auto &st = oceanCoastState();
    if (st.valid && st.islandTag == islandTag) clearOceanCoast();
}

inline void sampleOceanCoast(float x, float z, float &outDist, float &outInterior) {
    const auto &st = oceanCoastState();
    constexpr float span = OceanCoastState::kSize * OceanCoastState::kStep;
    if (!st.valid || x < st.originX || z < st.originZ || x > st.originX + span || z > st.originZ + span) {
        outDist = 2400.f;
        outInterior = 0.f;
        return;
    }
    const float fx = (x - st.originX) / OceanCoastState::kStep - 0.5f;
    const float fz = (z - st.originZ) / OceanCoastState::kStep - 0.5f;
    constexpr int N = OceanCoastState::kSize;
    const int x0 = std::clamp(int(std::floor(fx)), 0, N - 1);
    const int z0 = std::clamp(int(std::floor(fz)), 0, N - 1);
    const int x1 = std::min(x0 + 1, N - 1);
    const int z1 = std::min(z0 + 1, N - 1);
    const float tx = std::clamp(fx - float(x0), 0.f, 1.f);
    const float tz = std::clamp(fz - float(z0), 0.f, 1.f);

    const auto at = [&](int ix, int iz, int c) { return st.samples[(size_t(iz) * N + size_t(ix)) * 2 + c]; };
    const float d0 = at(x0, z0, 0) + (at(x1, z0, 0) - at(x0, z0, 0)) * tx;
    const float d1 = at(x0, z1, 0) + (at(x1, z1, 0) - at(x0, z1, 0)) * tx;
    outDist = d0 + (d1 - d0) * tz;

    const float i0 = at(x0, z0, 1) + (at(x1, z0, 1) - at(x0, z0, 1)) * tx;
    const float i1 = at(x0, z1, 1) + (at(x1, z1, 1) - at(x0, z1, 1)) * tx;
    outInterior = i0 + (i1 - i0) * tz;
}

inline float smoothstepLocal(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / std::max(1.e-4f, edge1 - edge0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float floorHash2D(int ix, int iz) {
    uint32_t h = uint32_t(ix) * 374761393u + uint32_t(iz) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0x00ffffffu) * (1.0f / 16777216.0f);
}

inline float floorNoise2D(float x, float z) {
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const int ix = int(fx);
    const int iz = int(fz);
    const float ux = x - fx;
    const float uz = z - fz;
    const float sx = ux * ux * (3.f - 2.f * ux);
    const float sz = uz * uz * (3.f - 2.f * uz);
    const float a = floorHash2D(ix, iz);
    const float b = floorHash2D(ix + 1, iz);
    const float c = floorHash2D(ix, iz + 1);
    const float d = floorHash2D(ix + 1, iz + 1);
    const float ab = a + (b - a) * sx;
    const float cd = c + (d - c) * sx;
    return (ab + (cd - ab) * sz) * 2.f - 1.f;
}

// Single source of truth for seabed elevation across Metal rendering, Jolt collisions, and camera clamp.
inline float oceanFloorHeightFromCoast(float x, float z, float distToCoast, float interiorMask) {
    const float warpX = floorNoise2D(x * 0.0021f + 3.7f, z * 0.0021f - 1.9f);
    const float warpZ = floorNoise2D(x * 0.0021f - 8.3f, z * 0.0021f + 5.1f);
    const float wx = x + 135.f * warpX;
    const float wz = z + 135.f * warpZ;

    // Non-periodic multi-scale relief: broad basins, rotated underwater ridges, canyons & sandbars.
    const float macro = floorNoise2D(wx * 0.0024f, wz * 0.0024f);
    const float rx1 = wx * 0.80f - wz * 0.60f;
    const float rz1 = wx * 0.60f + wz * 0.80f;
    const float ridge1 = 1.f - 2.f * std::abs(floorNoise2D(rx1 * 0.0053f + 4.1f, rz1 * 0.0053f - 2.7f));
    const float rx2 = wx * 0.48f + wz * 0.877f;
    const float rz2 = -wx * 0.877f + wz * 0.48f;
    const float ridge2 = 1.f - 2.f * std::abs(floorNoise2D(rx2 * 0.0115f - 6.3f, rz2 * 0.0115f + 9.2f));
    const float banks = floorNoise2D(wx * 0.024f + 1.5f, wz * 0.024f - 3.4f);
    const float micro = floorNoise2D(x * 0.068f - 2.2f, z * 0.068f + 7.1f);

    const float hDelta = 22.0f * macro + 13.0f * ridge1 + 7.5f * ridge2 + 4.2f * banks + 1.3f * micro;
    // Open-ocean relief: trenches down to ~-124 m, seamounts/ridges rising to ~-36 m.
    const float openSea = -80.0f + 43.0f * std::tanh(hDelta / 36.0f);

    // Steep coastal drop-off: immediate -20..-30m diving depth ~40m off shore, reaching full ocean depth by ~360m.
    const float shelf = smoothstepLocal(15.f, 360.f, distToCoast);
    const float nearShore = -25.0f + 5.5f * (0.45f * macro + 0.35f * ridge1 + 0.20f * banks);
    float depth = nearShore + (openSea - nearShore) * shelf;

    // Tight rocky foundation under island shorelines/interiors so hollow single-sided island shells
    // remain sealed from underneath without creating wide shallow shelves.
    const float edgeCap = 1.f - smoothstepLocal(0.f, 38.f, distToCoast);
    const float pedestal = -4.2f + 3.0f * smoothstepLocal(0.05f, 0.55f, interiorMask);
    const float foundationBlend = std::max(edgeCap * 0.92f, smoothstepLocal(0.0f, 0.35f, interiorMask));
    depth = std::max(depth, depth + (pedestal - depth) * foundationBlend);
    return depth;
}

inline float oceanFloorHeight(float x, float z) {
    float dist = 2400.f, interior = 0.f;
    sampleOceanCoast(x, z, dist, interior);
    return oceanFloorHeightFromCoast(x, z, dist, interior);
}

template <typename Vec3>
inline void appendOceanFloorTriangles(std::vector<Vec3> &triangles, float centerX, float centerZ, float radius, float step = 24.f) {
    if (radius <= 0.f || step <= 0.f) return;
    const int firstX = int(std::floor((centerX - radius) / step));
    const int firstZ = int(std::floor((centerZ - radius) / step));
    const float originX = firstX * step;
    const float originZ = firstZ * step;
    const int cells = std::max(2, int(std::ceil((2.f * radius) / step)) + 1);
    triangles.reserve(triangles.size() + size_t(cells) * size_t(cells) * 6u);
    std::vector<float> h(size_t(cells + 1) * size_t(cells + 1));
    for (int iz = 0; iz <= cells; ++iz) {
        const float z = originZ + float(iz) * step;
        for (int ix = 0; ix <= cells; ++ix) {
            const float x = originX + float(ix) * step;
            h[size_t(iz) * size_t(cells + 1) + size_t(ix)] = oceanFloorHeight(x, z);
        }
    }
    const auto v = [&](int ix, int iz) -> Vec3 {
        return Vec3(originX + float(ix) * step, h[size_t(iz) * size_t(cells + 1) + size_t(ix)], originZ + float(iz) * step);
    };
    for (int iz = 0; iz < cells; ++iz) {
        for (int ix = 0; ix < cells; ++ix) {
            const Vec3 p00 = v(ix, iz);
            const Vec3 p10 = v(ix + 1, iz);
            const Vec3 p01 = v(ix, iz + 1);
            const Vec3 p11 = v(ix + 1, iz + 1);
            // World parity, not the camera-relative quad index (also in ocean_floor_vs).
            if (((firstX + ix + firstZ + iz) & 1) == 0) {
                triangles.push_back(p00); triangles.push_back(p01); triangles.push_back(p10);
                triangles.push_back(p10); triangles.push_back(p01); triangles.push_back(p11);
            } else {
                triangles.push_back(p00); triangles.push_back(p01); triangles.push_back(p11);
                triangles.push_back(p00); triangles.push_back(p11); triangles.push_back(p10);
            }
        }
    }
}

#if defined(__OBJC__)
struct OceanFloorUniforms {
    simd_float4x4 viewProj;
    simd_float4 worldOrigin;   // xyz = worldOrigin, w = time
    simd_float4 gridSpec;      // x = snapOriginX, y = snapOriginZ, z = gridStep, w = float(gridCells)
    simd_float4 coastSpec;     // x = coastOriginX, y = coastOriginZ, z = invSpan, w = hasCoast
    simd_float4 sunDirection;  // xyz = dir to sun, w = sunEnergy
    simd_float4 sunColor;      // rgb = sun diffuse, a = unused
    simd_float4 ambientColor;  // rgb = ambient fill, a = unused
};

inline const char *oceanFloorMSL = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct OceanU {
    float4x4 viewProj;
    float4 worldOrigin;
    float4 gridSpec;
    float4 coastSpec;
    float4 sunDirection;
    float4 sunColor;
    float4 ambientColor;
};

struct OceanV {
    float4 position [[position]];
    float3 worldPos;
    float3 normal;
    float coastDist;
    float interiorMask;
};

static inline float2 sampleCoastInfo(float x, float z, constant OceanU &u, texture2d<float, access::sample> coastTex, sampler s) {
    if (u.coastSpec.w < 0.5f) return float2(2400.0f, 0.0f);
    float2 uv = float2((x - u.coastSpec.x) * u.coastSpec.z, (z - u.coastSpec.y) * u.coastSpec.z);
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f) return float2(2400.0f, 0.0f);
    return coastTex.sample(s, uv, level(0.0f)).rg;
}

static inline float floorHash2D(int ix, int iz) {
    uint h = uint(ix) * 374761393u + uint(iz) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0x00ffffffu) * (1.0f / 16777216.0f);
}

static inline float floorNoise2D(float x, float z) {
    float fx = floor(x);
    float fz = floor(z);
    int ix = int(fx);
    int iz = int(fz);
    float ux = x - fx;
    float uz = z - fz;
    float sx = ux * ux * (3.0f - 2.0f * ux);
    float sz = uz * uz * (3.0f - 2.0f * uz);
    float a = floorHash2D(ix, iz);
    float b = floorHash2D(ix + 1, iz);
    float c = floorHash2D(ix, iz + 1);
    float d = floorHash2D(ix + 1, iz + 1);
    float ab = mix(a, b, sx);
    float cd = mix(c, d, sx);
    return mix(ab, cd, sz) * 2.0f - 1.0f;
}

static inline float oceanFloorHeightFromCoast(float x, float z, float distToCoast, float interiorMask) {
    float warpX = floorNoise2D(x * 0.0021f + 3.7f, z * 0.0021f - 1.9f);
    float warpZ = floorNoise2D(x * 0.0021f - 8.3f, z * 0.0021f + 5.1f);
    float wx = x + 135.f * warpX;
    float wz = z + 135.f * warpZ;

    float macro = floorNoise2D(wx * 0.0024f, wz * 0.0024f);
    float rx1 = wx * 0.80f - wz * 0.60f;
    float rz1 = wx * 0.60f + wz * 0.80f;
    float ridge1 = 1.f - 2.f * abs(floorNoise2D(rx1 * 0.0053f + 4.1f, rz1 * 0.0053f - 2.7f));
    float rx2 = wx * 0.48f + wz * 0.877f;
    float rz2 = -wx * 0.877f + wz * 0.48f;
    float ridge2 = 1.f - 2.f * abs(floorNoise2D(rx2 * 0.0115f - 6.3f, rz2 * 0.0115f + 9.2f));
    float banks = floorNoise2D(wx * 0.024f + 1.5f, wz * 0.024f - 3.4f);
    float micro = floorNoise2D(x * 0.068f - 2.2f, z * 0.068f + 7.1f);

    float hDelta = 22.0f * macro + 13.0f * ridge1 + 7.5f * ridge2 + 4.2f * banks + 1.3f * micro;
    float openSea = -80.0f + 43.0f * tanh(hDelta / 36.0f);

    float shelf = smoothstep(15.0f, 360.0f, distToCoast);
    float nearShore = -25.0f + 5.5f * (0.45f * macro + 0.35f * ridge1 + 0.20f * banks);
    float depth = mix(nearShore, openSea, shelf);

    float edgeCap = 1.0f - smoothstep(0.0f, 38.0f, distToCoast);
    float pedestal = -4.2f + 3.0f * smoothstep(0.05f, 0.55f, interiorMask);
    float foundationBlend = max(edgeCap * 0.92f, smoothstep(0.0f, 0.35f, interiorMask));
    return max(depth, mix(depth, pedestal, foundationBlend));
}

vertex OceanV ocean_floor_vs(uint id [[vertex_id]],
                             constant OceanU &u [[buffer(1)]],
                             texture2d<float, access::sample> coastTex [[texture(0)]],
                             sampler coastSampler [[sampler(0)]]) {
    uint cells = max(1u, uint(u.gridSpec.w));
    uint quad = id / 6u;
    uint corner = id % 6u;
    uint ix = quad % cells;
    uint iz = quad / cells;
    int2 worldCell = int2(round(u.gridSpec.xy / u.gridSpec.z)) + int2(ix, iz);
    bool alt = ((worldCell.x + worldCell.y) & 1) != 0;
    uint2 off;
    if (!alt) {
        off = corner == 0u ? uint2(0u, 0u) :
              corner == 1u ? uint2(0u, 1u) :
              corner == 2u ? uint2(1u, 0u) :
              corner == 3u ? uint2(1u, 0u) :
              corner == 4u ? uint2(0u, 1u) : uint2(1u, 1u);
    } else {
        off = corner == 0u ? uint2(0u, 0u) :
              corner == 1u ? uint2(0u, 1u) :
              corner == 2u ? uint2(1u, 1u) :
              corner == 3u ? uint2(0u, 0u) :
              corner == 4u ? uint2(1u, 1u) : uint2(1u, 0u);
    }

    float step = u.gridSpec.z;
    float wx = u.gridSpec.x + float(ix + off.x) * step;
    float wz = u.gridSpec.y + float(iz + off.y) * step;
    float2 cCenter = sampleCoastInfo(wx, wz, u, coastTex, coastSampler);
    float wy = oceanFloorHeightFromCoast(wx, wz, cCenter.x, cCenter.y);

    float eps = 3.0f;
    float2 cxp = sampleCoastInfo(wx + eps, wz, u, coastTex, coastSampler);
    float2 cxm = sampleCoastInfo(wx - eps, wz, u, coastTex, coastSampler);
    float2 czp = sampleCoastInfo(wx, wz + eps, u, coastTex, coastSampler);
    float2 czm = sampleCoastInfo(wx, wz - eps, u, coastTex, coastSampler);
    float hx = oceanFloorHeightFromCoast(wx + eps, wz, cxp.x, cxp.y) - oceanFloorHeightFromCoast(wx - eps, wz, cxm.x, cxm.y);
    float hz = oceanFloorHeightFromCoast(wx, wz + eps, czp.x, czp.y) - oceanFloorHeightFromCoast(wx, wz - eps, czm.x, czm.y);
    float3 n = normalize(float3(-hx, 2.0f * eps, -hz));

    float3 rebased = float3(wx, wy, wz) + u.worldOrigin.xyz;
    OceanV o;
    o.position = u.viewProj * float4(rebased, 1.0f);
    o.worldPos = float3(wx, wy, wz);
    o.normal = n;
    o.coastDist = cCenter.x;
    o.interiorMask = cCenter.y;
    return o;
}

static inline float seaCaustics(float2 p, float t) {
    float2 q1 = p * 0.21f + float2(t * 0.42f, -t * 0.31f);
    float2 q2 = float2(p.x * 0.17f - p.y * 0.19f, p.x * 0.18f + p.y * 0.16f) + float2(-t * 0.28f, t * 0.37f);
    float w1 = abs(sin(q1.x + 0.65f * sin(q1.y * 1.15f)) + cos(q1.y + 0.55f * cos(q1.x * 1.1f)));
    float w2 = abs(sin(q2.x + 0.60f * cos(q2.y * 1.25f)) + cos(q2.y + 0.60f * sin(q2.x * 1.05f)));
    return pow(saturate(1.0f - 0.5f * min(w1, w2)), 3.2f);
}

fragment float4 ocean_floor_fs(OceanV in [[stage_in]], constant OceanU &u [[buffer(1)]]) {
    float3 world = in.worldPos;
    float3 n = normalize(in.normal);
    float time = u.worldOrigin.w;

    // Multi-scale non-repeating seabed materials: organic silt/sand patches, warped sand ripples,
    // fractured basalt outcrops, and sparse mineral speckle.
    float macroPatch = floorNoise2D(world.x * 0.018f + 5.2f, world.z * 0.018f - 3.1f);
    float medPatch = floorNoise2D(world.x * 0.065f - 1.7f, world.z * 0.065f + 8.4f);
    float rockVar = 0.55f * floorNoise2D(world.x * 0.28f + 4.0f, world.z * 0.28f - 6.2f)
                  + 0.45f * floorNoise2D(world.x * 0.74f - 9.1f, world.z * 0.74f + 2.3f);
    float fineGrain = floorNoise2D(world.x * 2.15f + 1.1f, world.z * 2.15f - 4.7f);

    float flowWarp = floorNoise2D(world.x * 0.041f, world.z * 0.041f);
    float rippleCoord = world.x * 0.95f + world.z * 0.62f + 4.5f * flowWarp + 2.2f * medPatch;
    float rippleSlope = cos(rippleCoord) * (0.65f + 0.35f * floorNoise2D(world.x * 0.14f, world.z * 0.14f));

    float bankMask = smoothstep(-52.0f, -16.0f, world.y + macroPatch * 6.0f);
    float trenchMask = smoothstep(-56.0f, -108.0f, world.y - macroPatch * 5.0f);
    float coastWallMask = saturate((1.0f - smoothstep(6.0f, 55.0f, in.coastDist)) + in.interiorMask);
    float rockPatchMask = smoothstep(0.18f, 0.58f, macroPatch * 0.6f + medPatch * 0.4f);
    float slopeMask = saturate(smoothstep(0.91f, 0.72f, n.y) + coastWallMask * 0.75f + rockPatchMask * 0.45f);

    float3 sandLight = float3(0.56f, 0.50f, 0.37f);
    float3 sandMid   = float3(0.32f, 0.36f, 0.29f);
    float3 rockDark  = float3(0.14f, 0.16f, 0.17f);
    float3 rockMid   = float3(0.24f, 0.25f, 0.22f);
    float3 siltColor = float3(0.09f, 0.13f, 0.16f);

    float3 sandTone = mix(sandMid, sandLight, saturate(bankMask + medPatch * 0.18f));
    sandTone *= (0.90f + 0.12f * fineGrain);
    float3 rockTone = mix(rockDark, rockMid, saturate(0.5f + rockVar * 0.6f));
    float3 albedo = mix(sandTone, siltColor, trenchMask);
    albedo = mix(albedo, rockTone, saturate(slopeMask * 0.88f + max(0.0f, rockVar) * 0.22f));

    float sandWeight = (1.0f - slopeMask) * (1.0f - 0.45f * trenchMask);
    float3 microN = normalize(n + float3(rippleSlope * 0.12f, 0.0f, rippleSlope * 0.09f) * sandWeight
                                + float3(rockVar * 0.26f, 0.0f, fineGrain * 0.14f) * slopeMask);

    float3 sunDir = normalize(u.sunDirection.xyz);
    float ndotl = max(dot(microN, sunDir), 0.0f);
    float depthLight = exp(-max(-world.y, 0.0f) * 0.015f);
    float causticStrength = seaCaustics(world.xz + float2(flowWarp * 2.5f, medPatch * 2.5f), time)
                          * exp(-max(-world.y - 6.0f, 0.0f) * 0.036f);
    float3 causticGlow = float3(0.30f, 0.62f, 0.68f) * (causticStrength * (0.35f + 0.65f * ndotl) * u.sunDirection.w);

    float3 lit = albedo * (max(u.ambientColor.rgb, float3(0.22f)) * (0.72f + 0.28f * microN.y)
                         + u.sunColor.rgb * (ndotl * depthLight * 0.84f))
               + causticGlow * (0.50f + 0.50f * bankMask);
    return float4(saturate(lit), 1.0f);
}
)MSL";

struct OceanFloorRenderer {
    static constexpr uint32_t kGridCells = 128u;
    static constexpr float kGridStep = 16.0f;

    struct PipelineKey {
        unsigned samples;
        MTLPixelFormat colorFormat;
        MTLPixelFormat depthFormat;
        bool operator==(const PipelineKey &o) const {
            return samples == o.samples && colorFormat == o.colorFormat && depthFormat == o.depthFormat;
        }
    };
    struct State {
        std::mutex mutex;
        id<MTLLibrary> library = nil;
        std::vector<std::pair<PipelineKey, id<MTLRenderPipelineState>>> pipelines;
        id<MTLDepthStencilState> depthLessEqual = nil;
        id<MTLDepthStencilState> depthGreaterEqual = nil;
        id<MTLTexture> coastTex = nil;
        id<MTLSamplerState> coastSampler = nil;
        uint64_t uploadedCoastVersion = 0;
        bool failed = false;
    };
    std::shared_ptr<State> state = std::make_shared<State>();

    static id<MTLTexture> makeCoastTexture(id<MTLDevice> device) {
        auto td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG32Float
                                                                    width:OceanCoastState::kSize
                                                                   height:OceanCoastState::kSize
                                                                mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead;
        return [device newTextureWithDescriptor:td];
    }

    bool prepare(id<MTLDevice> device) {
        if (!device) return false;
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->library) {
            if (state->failed) return false;
            NSError *error = nil;
            state->library = [device newLibraryWithSource:[NSString stringWithUTF8String:oceanFloorMSL] options:nil error:&error];
            if (!state->library) {
                state->failed = true;
                fprintf(stderr, "[StormMetal] ocean floor shader failed: %s\n", error ? error.localizedDescription.UTF8String : "unknown");
                return false;
            }
            auto dLess = [MTLDepthStencilDescriptor new];
            dLess.depthCompareFunction = MTLCompareFunctionLessEqual;
            dLess.depthWriteEnabled = YES;
            state->depthLessEqual = [device newDepthStencilStateWithDescriptor:dLess];

            auto dGreater = [MTLDepthStencilDescriptor new];
            dGreater.depthCompareFunction = MTLCompareFunctionGreaterEqual;
            dGreater.depthWriteEnabled = YES;
            state->depthGreaterEqual = [device newDepthStencilStateWithDescriptor:dGreater];

            state->coastTex = makeCoastTexture(device);

            auto sd = [MTLSamplerDescriptor new];
            sd.minFilter = MTLSamplerMinMagFilterLinear;
            sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            state->coastSampler = [device newSamplerStateWithDescriptor:sd];
        }
        return state->depthLessEqual && state->depthGreaterEqual && state->coastTex && state->coastSampler;
    }

    id<MTLTexture> syncCoastTexture(id<MTLDevice> device) {
        if (!prepare(device)) return nil;
        const auto &coast = oceanCoastState();
        std::lock_guard<std::mutex> lock(state->mutex);
        if (coast.valid && state->uploadedCoastVersion != coast.version) {
            // In-flight draws retain the prior texture and its matching world origin.
            auto next = state->uploadedCoastVersion ? makeCoastTexture(device) : state->coastTex;
            if (!next) return nil;
            [next replaceRegion:MTLRegionMake2D(0, 0, OceanCoastState::kSize, OceanCoastState::kSize)
                    mipmapLevel:0
                      withBytes:coast.samples.data()
                    bytesPerRow:OceanCoastState::kSize * sizeof(float) * 2];
            state->coastTex = next;
            state->uploadedCoastVersion = coast.version;
        }
        return state->coastTex;
    }

    id<MTLSamplerState> coastSampler() const { return state->coastSampler; }

    id<MTLRenderPipelineState> pipeline(id<MTLDevice> device, unsigned samples, MTLPixelFormat colorFmt, MTLPixelFormat depthFmt) {
        if (!prepare(device)) return nil;
        std::lock_guard<std::mutex> lock(state->mutex);
        PipelineKey key{samples, colorFmt, depthFmt};
        for (const auto &entry : state->pipelines) {
            if (entry.first == key) return entry.second;
        }
        auto desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = [state->library newFunctionWithName:@"ocean_floor_vs"];
        desc.fragmentFunction = [state->library newFunctionWithName:@"ocean_floor_fs"];
        desc.rasterSampleCount = samples;
        desc.colorAttachments[0].pixelFormat = colorFmt;
        desc.depthAttachmentPixelFormat = depthFmt;
        NSError *error = nil;
        id<MTLRenderPipelineState> pso = [device newRenderPipelineStateWithDescriptor:desc error:&error];
        if (!pso) {
            fprintf(stderr, "[StormMetal] ocean floor pipeline failed: %s\n", error ? error.localizedDescription.UTF8String : "unknown");
            return nil;
        }
        state->pipelines.push_back({key, pso});
        return pso;
    }

    id<MTLDepthStencilState> depthState(bool reverseZ) const {
        return reverseZ ? state->depthGreaterEqual : state->depthLessEqual;
    }
};
#endif

} // namespace storm_metal
