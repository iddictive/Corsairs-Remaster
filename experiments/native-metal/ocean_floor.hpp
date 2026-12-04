#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#if defined(__OBJC__)
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <chrono>
#include <memory>
#include <mutex>
#endif

namespace storm_metal {

// Shared single source of truth for procedural seabed elevation across GPU rendering and Jolt hull physics.
inline float oceanFloorHeight(float x, float z) {
    const float wx = x + 68.f * std::sin(z * 0.0023f + 0.7f) + 34.f * std::cos(x * 0.0041f - 1.1f);
    const float wz = z + 68.f * std::cos(x * 0.0021f - 0.5f) + 34.f * std::sin(z * 0.0039f + 1.4f);

    const float b1 = std::sin(wx * 0.0048f + wz * 0.0029f);
    const float b2 = std::cos(wx * 0.0026f - wz * 0.0054f + 1.2f);
    const float ridge1 = 1.f - 2.f * std::abs(std::sin(wx * 0.0073f + wz * 0.0061f + 0.4f));
    const float ridge2 = 1.f - 2.f * std::abs(std::cos(wx * 0.0115f - wz * 0.0092f + 2.1f));
    const float dunes = std::sin(wx * 0.031f + wz * 0.018f) * std::cos(wx * 0.022f - wz * 0.027f);
    const float micro = std::sin(x * 0.095f + z * 0.072f) * std::cos(z * 0.088f - x * 0.064f);

    const float hDelta = 10.0f * b1 + 7.5f * b2 + 6.0f * ridge1 + 3.5f * ridge2 + 2.0f * dunes + 0.4f * micro;
    // Bounded in [-70.5 m .. -19.5 m] so surface ships never ground in open sea while submarines explore canyons and banks.
    return -45.0f + 25.5f * std::tanh(hDelta / 26.0f);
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
    float4 sunDirection;
    float4 sunColor;
    float4 ambientColor;
};

struct OceanV {
    float4 position [[position]];
    float3 worldPos;
    float3 normal;
};

static inline float oceanFloorHeight(float x, float z) {
    float wx = x + 68.f * sin(z * 0.0023f + 0.7f) + 34.f * cos(x * 0.0041f - 1.1f);
    float wz = z + 68.f * cos(x * 0.0021f - 0.5f) + 34.f * sin(z * 0.0039f + 1.4f);

    float b1 = sin(wx * 0.0048f + wz * 0.0029f);
    float b2 = cos(wx * 0.0026f - wz * 0.0054f + 1.2f);
    float ridge1 = 1.f - 2.f * abs(sin(wx * 0.0073f + wz * 0.0061f + 0.4f));
    float ridge2 = 1.f - 2.f * abs(cos(wx * 0.0115f - wz * 0.0092f + 2.1f));
    float dunes  = sin(wx * 0.031f + wz * 0.018f) * cos(wx * 0.022f - wz * 0.027f);
    float micro  = sin(x * 0.095f + z * 0.072f) * cos(z * 0.088f - x * 0.064f);

    float hDelta = 10.0f * b1 + 7.5f * b2 + 6.0f * ridge1 + 3.5f * ridge2 + 2.0f * dunes + 0.4f * micro;
    return -45.0f + 25.5f * tanh(hDelta / 26.0f);
}

vertex OceanV ocean_floor_vs(uint id [[vertex_id]], constant OceanU &u [[buffer(1)]]) {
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
    float wy = oceanFloorHeight(wx, wz);

    float eps = 2.5f;
    float hx = oceanFloorHeight(wx + eps, wz) - oceanFloorHeight(wx - eps, wz);
    float hz = oceanFloorHeight(wx, wz + eps) - oceanFloorHeight(wx, wz - eps);
    float3 n = normalize(float3(-hx, 2.0f * eps, -hz));

    float3 rebased = float3(wx, wy, wz) + u.worldOrigin.xyz;
    OceanV o;
    o.position = u.viewProj * float4(rebased, 1.0f);
    o.worldPos = float3(wx, wy, wz);
    o.normal = n;
    return o;
}

static inline float seaCaustics(float2 p, float t) {
    float2 q1 = p * 0.21f + float2(t * 0.42f, -t * 0.31f);
    float2 q2 = float2(p.x * 0.17f - p.y * 0.19f, p.x * 0.18f + p.y * 0.16f) + float2(-t * 0.28f, t * 0.37f);
    float w1 = abs(sin(q1.x + 0.65f * sin(q1.y * 1.15f)) + cos(q1.y + 0.55f * cos(q1.x * 1.1f)));
    float w2 = abs(sin(q2.x + 0.60f * cos(q2.y * 1.25f)) + cos(q2.y + 0.60f * sin(q2.x * 1.05f)));
    float ridge = pow(saturate(1.0f - 0.5f * min(w1, w2)), 3.2f);
    return ridge;
}

fragment float4 ocean_floor_fs(OceanV in [[stage_in]], constant OceanU &u [[buffer(1)]]) {
    float3 world = in.worldPos;
    float3 n = normalize(in.normal);
    float time = u.worldOrigin.w;

    // Fine sand ripples and rock striations directly from world XZ (zero texture tiling)
    float ripplePhase = world.x * 1.65f + world.z * 0.85f + 1.8f * sin(world.z * 0.11f - world.x * 0.08f);
    float rippleSlope = cos(ripplePhase);
    float rockNoise = sin(world.x * 0.42f + world.z * 0.31f) * cos(world.z * 0.48f - world.x * 0.27f);

    float bankMask = smoothstep(-40.0f, -23.0f, world.y);
    float trenchMask = smoothstep(-46.0f, -66.0f, world.y);
    float slopeMask = smoothstep(0.90f, 0.72f, n.y);

    float3 sandLight = float3(0.66f, 0.59f, 0.42f);
    float3 sandMid   = float3(0.42f, 0.45f, 0.36f);
    float3 rockColor = float3(0.21f, 0.24f, 0.25f);
    float3 siltColor = float3(0.14f, 0.19f, 0.21f);

    float3 albedo = mix(sandMid, sandLight, bankMask);
    albedo = mix(albedo, siltColor, trenchMask);
    albedo = mix(albedo, rockColor, saturate(slopeMask * 0.88f + max(0.0f, rockNoise) * 0.16f));

    // Perturb shading normal slightly for sand ripples on flat ground and strata on rock walls
    float sandWeight = (1.0f - slopeMask) * (1.0f - 0.5f * trenchMask);
    float3 microN = normalize(n + float3(rippleSlope * 0.14f, 0.0f, rippleSlope * 0.07f) * sandWeight
                                + float3(rockNoise * 0.18f, 0.0f, -rockNoise * 0.15f) * slopeMask);

    float3 sunDir = normalize(u.sunDirection.xyz);
    float ndotl = max(dot(microN, sunDir), 0.0f);
    float depthLight = exp(-max(-world.y, 0.0f) * 0.015f);
    float causticStrength = seaCaustics(world.xz, time) * exp(-max(-world.y - 12.0f, 0.0f) * 0.042f);
    float3 causticGlow = float3(0.35f, 0.68f, 0.72f) * (causticStrength * (0.35f + 0.65f * ndotl) * u.sunDirection.w);

    float3 lit = albedo * (max(u.ambientColor.rgb, float3(0.28f)) * (0.72f + 0.28f * microN.y)
                         + u.sunColor.rgb * (ndotl * depthLight * 0.85f))
               + causticGlow * (0.55f + 0.45f * bankMask);
    return float4(saturate(lit), 1.0f);
}
)MSL";

struct OceanFloorRenderer {
    static constexpr uint32_t kGridCells = 128u;
    static constexpr float kGridStep = 14.0f;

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
        bool failed = false;
    };
    std::shared_ptr<State> state = std::make_shared<State>();

    bool prepare(id<MTLDevice> device) {
        if (!device) return false;
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->library) return true;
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
        return state->depthLessEqual && state->depthGreaterEqual;
    }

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
