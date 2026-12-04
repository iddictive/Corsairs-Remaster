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
    static constexpr float kStep = 40.0f; // 6400 m x 6400 m window around active coast/camera
    bool valid = false;
    uint64_t islandTag = 0;
    uint64_t version = 1;
    float originX = 0.0f;
    float originZ = 0.0f;
    // R = signed/clamped distance to coast [0..3000m], G = solid island interior elevation/foundation mask [0..1]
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
        std::abs(centerX - (st.originX + halfSpan)) < 1200.f &&
        std::abs(centerZ - (st.originZ + halfSpan)) < 1200.f) {
        return;
    }

    const float snapX = std::floor(centerX / OceanCoastState::kStep) * OceanCoastState::kStep - halfSpan;
    const float snapZ = std::floor(centerZ / OceanCoastState::kStep) * OceanCoastState::kStep - halfSpan;
    constexpr int N = OceanCoastState::kSize;
    constexpr float S = OceanCoastState::kStep;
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
                interior[size_t(iz) * N + size_t(ix)] = std::clamp((depth + 1.8f) / 6.0f, 0.f, 1.f);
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
    if (!st.valid) {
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

// Single source of truth for seabed elevation across Metal rendering, Jolt collisions, and camera clamp.
inline float oceanFloorHeightFromCoast(float x, float z, float distToCoast, float interiorMask) {
    const float wx = x + 68.f * std::sin(z * 0.0023f + 0.7f) + 34.f * std::cos(x * 0.0041f - 1.1f);
    const float wz = z + 68.f * std::cos(x * 0.0021f - 0.5f) + 34.f * std::sin(z * 0.0039f + 1.4f);

    const float b1 = std::sin(wx * 0.0048f + wz * 0.0029f);
    const float b2 = std::cos(wx * 0.0026f - wz * 0.0054f + 1.2f);
    const float ridge1 = 1.f - 2.f * std::abs(std::sin(wx * 0.0073f + wz * 0.0061f + 0.4f));
    const float ridge2 = 1.f - 2.f * std::abs(std::cos(wx * 0.0115f - wz * 0.0092f + 2.1f));
    const float dunes = std::sin(wx * 0.031f + wz * 0.018f) * std::cos(wx * 0.022f - wz * 0.027f);
    const float micro = std::sin(x * 0.095f + z * 0.072f) * std::cos(z * 0.088f - x * 0.064f);

    const float hDelta = 15.0f * b1 + 11.0f * b2 + 9.0f * ridge1 + 5.0f * ridge2 + 2.6f * dunes + 0.5f * micro;
    // Open-ocean relief: trenches down to ~-124 m, banks/ridges rising to ~-38 m.
    const float openSea = -82.0f + 41.0f * std::tanh(hDelta / 38.0f);

    // Coastal shelf transition: shallow -12..-20m near shore, sloping to deep ocean past ~1700m.
    const float shelf = smoothstepLocal(30.f, 1750.f, distToCoast);
    const float nearShore = -13.5f + 5.0f * (0.4f * b1 + 0.4f * ridge1 + 0.2f * dunes);
    float depth = nearShore + (openSea - nearShore) * shelf;

    // Solid rocky pedestal beneath island shorelines/interiors so hollow single-sided island shells
    // cannot be entered or seen through from underneath.
    const float edgeCap = 1.f - smoothstepLocal(0.f, 75.f, distToCoast);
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
    const float originX = std::floor((centerX - radius) / step) * step;
    const float originZ = std::floor((centerZ - radius) / step) * step;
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
            if (((ix + iz) & 1) == 0) {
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

static inline float oceanFloorHeightFromCoast(float x, float z, float distToCoast, float interiorMask) {
    float wx = x + 68.f * sin(z * 0.0023f + 0.7f) + 34.f * cos(x * 0.0041f - 1.1f);
    float wz = z + 68.f * cos(x * 0.0021f - 0.5f) + 34.f * sin(z * 0.0039f + 1.4f);

    float b1 = sin(wx * 0.0048f + wz * 0.0029f);
    float b2 = cos(wx * 0.0026f - wz * 0.0054f + 1.2f);
    float ridge1 = 1.f - 2.f * abs(sin(wx * 0.0073f + wz * 0.0061f + 0.4f));
    float ridge2 = 1.f - 2.f * abs(cos(wx * 0.0115f - wz * 0.0092f + 2.1f));
    float dunes  = sin(wx * 0.031f + wz * 0.018f) * cos(wx * 0.022f - wz * 0.027f);
    float micro  = sin(x * 0.095f + z * 0.072f) * cos(z * 0.088f - x * 0.064f);

    float hDelta = 15.0f * b1 + 11.0f * b2 + 9.0f * ridge1 + 5.0f * ridge2 + 2.6f * dunes + 0.5f * micro;
    float openSea = -82.0f + 41.0f * tanh(hDelta / 38.0f);

    float shelf = smoothstep(30.0f, 1750.0f, distToCoast);
    float nearShore = -13.5f + 5.0f * (0.4f * b1 + 0.4f * ridge1 + 0.2f * dunes);
    float depth = mix(nearShore, openSea, shelf);

    float edgeCap = 1.0f - smoothstep(0.0f, 75.0f, distToCoast);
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
    bool alt = ((ix + iz) & 1u) != 0u;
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

    float ripplePhase = world.x * 1.65f + world.z * 0.85f + 1.8f * sin(world.z * 0.11f - world.x * 0.08f);
    float rippleSlope = cos(ripplePhase);
    float rockNoise = sin(world.x * 0.42f + world.z * 0.31f) * cos(world.z * 0.48f - world.x * 0.27f);

    float bankMask = smoothstep(-50.0f, -18.0f, world.y);
    float trenchMask = smoothstep(-58.0f, -108.0f, world.y);
    float coastWallMask = saturate((1.0f - smoothstep(10.0f, 95.0f, in.coastDist)) + in.interiorMask);
    float slopeMask = saturate(smoothstep(0.91f, 0.72f, n.y) + coastWallMask * 0.75f);

    float3 sandLight = float3(0.68f, 0.61f, 0.44f);
    float3 sandMid   = float3(0.40f, 0.44f, 0.35f);
    float3 rockColor = float3(0.22f, 0.24f, 0.23f);
    float3 siltColor = float3(0.11f, 0.16f, 0.19f);

    float3 albedo = mix(sandMid, sandLight, bankMask);
    albedo = mix(albedo, siltColor, trenchMask);
    albedo = mix(albedo, rockColor, saturate(slopeMask * 0.88f + max(0.0f, rockNoise) * 0.18f));

    float sandWeight = (1.0f - slopeMask) * (1.0f - 0.5f * trenchMask);
    float3 microN = normalize(n + float3(rippleSlope * 0.15f, 0.0f, rippleSlope * 0.08f) * sandWeight
                                + float3(rockNoise * 0.22f, 0.0f, -rockNoise * 0.18f) * slopeMask);

    float3 sunDir = normalize(u.sunDirection.xyz);
    float ndotl = max(dot(microN, sunDir), 0.0f);
    float depthLight = exp(-max(-world.y, 0.0f) * 0.011f);
    float causticStrength = seaCaustics(world.xz, time) * exp(-max(-world.y - 8.0f, 0.0f) * 0.032f);
    float3 causticGlow = float3(0.40f, 0.76f, 0.80f) * (causticStrength * (0.35f + 0.65f * ndotl) * u.sunDirection.w);

    float3 lit = albedo * (max(u.ambientColor.rgb, float3(0.28f)) * (0.72f + 0.28f * microN.y)
                         + u.sunColor.rgb * (ndotl * depthLight * 0.88f))
               + causticGlow * (0.55f + 0.45f * bankMask);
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

            auto td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG32Float
                                                                        width:OceanCoastState::kSize
                                                                       height:OceanCoastState::kSize
                                                                    mipmapped:NO];
            td.usage = MTLTextureUsageShaderRead;
            state->coastTex = [device newTextureWithDescriptor:td];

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
            [state->coastTex replaceRegion:MTLRegionMake2D(0, 0, OceanCoastState::kSize, OceanCoastState::kSize)
                               mipmapLevel:0
                                 withBytes:coast.samples.data()
                               bytesPerRow:OceanCoastState::kSize * sizeof(float) * 2];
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
