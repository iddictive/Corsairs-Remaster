#pragma once
#import <Metal/Metal.h>
#include <algorithm>
#include <simd/simd.h>

namespace sm {

// AO-only callers get R8 visibility. With a pre-HUD scene snapshot the same
// gather also estimates diffuse irradiance, stored as sqrt(linear RGB) in GBA.
struct AmbientOcclusionUniforms {
    simd_float4x4 inverseProjection;
    simd_float2 fullSize;
    uint32_t hasCoverage;
    uint32_t gatherLight;
    float radius;
    float bias;
    float intensity;
    float depthSigma;
    simd_float4 depthConvention; // reverseZ, distance radius slope, hasSurfaceDepthMask
};

inline const char* ambientOcclusionShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct AOU {
    float4x4 inverseProjection;
    float2 fullSize;
    uint hasCoverage;
    uint gatherLight;
    float radius;
    float bias;
    float intensity;
    float depthSigma;
    float4 depthConvention;
};

bool aoEmpty(float d, constant AOU& u) { return u.depthConvention.x > .5f ? d <= 0.f : d >= .999999f; }

float3 aoPosition(float2 uv, float depth, constant AOU& u) {
    float4 p = u.inverseProjection * float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1.0f);
    return p.xyz / max(abs(p.w), 1.0e-6f);
}

bool aoSurface(uint2 q, float d, texture2d<float, access::read> coverage,
               depth2d<float, access::read> surfaceDepth, constant AOU& u) {
    // Pre-water depth is an exact Depth32 blit. Even a tiny reverse-Z
    // difference can represent a different surface at sea distances.
    return !aoEmpty(d, u) && (!u.hasCoverage || coverage.read(q).r >= .5f) &&
           (u.depthConvention.z < .5f || surfaceDepth.read(q) == d);
}

// Choose the shallower depth gradient, never a masked pixel across an edge.
// Reconstruct only the chosen neighbour; the sign is fixed after the cross.
float3 aoTangent(depth2d<float, access::read> depth, texture2d<float, access::read> coverage,
                 depth2d<float, access::read> surfaceDepth, uint2 q, float d, float3 p,
                 uint2 axis, constant AOU& u) {
    uint2 l = max(q, axis) - axis, r = min(q + axis, uint2(u.fullSize) - 1);
    float dl = depth.read(l), dr = depth.read(r);
    bool right = any(r != q) && (all(l == q) || abs(dr - d) < abs(dl - d));
    uint2 s = right ? r : l;
    float sd = right ? dr : dl;
    if (!aoSurface(s, sd, coverage, surfaceDepth, u)) {
        s = right ? l : r;
        sd = right ? dl : dr;
        if (!aoSurface(s, sd, coverage, surfaceDepth, u)) return 0.f;
    }
    return aoPosition((float2(s) + .5f) / u.fullSize, sd, u) - p;
}

float3 aoNormal(depth2d<float, access::read> depth, texture2d<float, access::read> coverage,
                depth2d<float, access::read> surfaceDepth, uint2 q, float d, float3 p, constant AOU& u) {
    float3 px = aoTangent(depth, coverage, surfaceDepth, q, d, p, uint2(1, 0), u);
    float3 py = aoTangent(depth, coverage, surfaceDepth, q, d, p, uint2(0, 1), u);
    float3 product = cross(px, py);
    float3 n = dot(product, product) > 0.f ? normalize(product) : float3(0.f);
    return dot(n, -p) < 0.f ? -n : n;
}

constant float4 aoClear = float4(1.f, 0.f, 0.f, 0.f);

kernel void ambient_occlusion_full(depth2d<float, access::read> depth [[texture(0)]],
                                   texture2d<float, access::read> coverage [[texture(1)]],
                                   texture2d<float, access::write> output [[texture(2)]],
                                   depth2d<float, access::read> surfaceDepth [[texture(3)]],
                                   texture2d<float, access::read> scene [[texture(4)]],
                                   constant AOU& u [[buffer(0)]],
                                   uint2 q [[thread_position_in_grid]]) {
    if (any(q >= uint2(u.fullSize))) return;
    float d = depth.read(q);
    if (!aoSurface(q, d, coverage, surfaceDepth, u)) { output.write(aoClear, q); return; }
    float2 uv = (float2(q) + .5f) / u.fullSize;
    float3 p = aoPosition(uv, d, u);
    float worldRadius = u.depthConvention.y > 0.f
        ? max(u.radius, min(abs(p.z) * u.depthConvention.y, u.radius * 7.0f))
        : u.radius;
    // Perspective Depth32 cannot resolve sub-metre contacts at kilometre
    // distances. Fade out before its reconstruction error exceeds AO's bias.
    uint depthBits = as_type<uint>(d);
    float lowerDepth = as_type<float>(depthBits > 2u ? depthBits - 2u : 0u);
    float upperDepth = as_type<float>(depthBits + 2u);
    float depthError = max(abs(aoPosition(uv, lowerDepth, u).z - p.z),
                           abs(aoPosition(uv, upperDepth, u).z - p.z));
    float precisionBudget = max(worldRadius * u.bias, 1.e-6f);
    float precisionWeight = 1.f - smoothstep(precisionBudget * .5f, precisionBudget, depthError);
    if (precisionWeight <= 0.f) { output.write(aoClear, q); return; }
    constexpr float2 pattern[12] = {
        float2(1.000f, 0.000f), float2(-0.866f, 0.500f), float2(0.500f, 0.866f), float2(-0.500f, -0.866f),
        float2(0.000f, -1.000f), float2(-0.866f, -0.500f), float2(0.866f, -0.500f), float2(0.000f, 1.000f),
        float2(0.707f, 0.707f), float2(-0.707f, 0.707f), float2(0.707f, -0.707f), float2(-0.707f, -0.707f)
    };
    float rotation = fract(sin(dot(float2(q), float2(12.9898f, 78.233f))) * 43758.5453f) * 6.2831853f;
    float cs = cos(rotation), sn = sin(rotation), blocked = 0.0f, weight = 0.0f;
    float projectedRadius = worldRadius * .5f * max(u.fullSize.x / max(abs(u.inverseProjection[0][0]), 1.e-6f),
                                                    u.fullSize.y / max(abs(u.inverseProjection[1][1]), 1.e-6f))
                            / max(abs(p.z), .05f);
    if (projectedRadius < 1.f) { output.write(aoClear, q); return; }
    float3 n = aoNormal(depth, coverage, surfaceDepth, q, d, p, u);
    float3 irradiance = 0.f;
    float pixelRadius = min(projectedRadius, 14.f);
    for (uint i = 0; i < 12; ++i) {
        float2 dir = float2(pattern[i].x * cs - pattern[i].y * sn, pattern[i].x * sn + pattern[i].y * cs);
        float scale = pixelRadius * (.20f + .80f * float(i + 1) / 12.0f);
        int2 si = int2(q) + int2(round(dir * scale));
        if (any(si < 0) || any(si >= int2(u.fullSize))) continue;
        uint2 s = uint2(si); float sd = depth.read(s);
        if (!aoSurface(s, sd, coverage, surfaceDepth, u)) continue;
        float3 donor = aoPosition((float2(s) + .5f) / u.fullSize, sd, u);
        float3 delta = donor - p;
        float distance = length(delta);
        float range = saturate(1.0f - distance / max(worldRadius, 1.0e-4f));
        float3 ray = delta / max(distance, 1.e-4f);
        float receive = max(0.f, dot(n, ray) - u.bias) * range * range;
        blocked += receive;
        weight += range;
        // Only a tap above the receiver horizon can return light. Reject
        // back faces (e.g. a bright foreground silhouette over a dark wall).
        if (!u.gatherLight || receive <= 0.f) continue;
        float emit = -dot(aoNormal(depth, coverage, surfaceDepth, s, sd, donor, u), ray) - u.bias;
        if (emit <= 0.f) continue;

        // Check the projected chord once for intervening geometry. Device
        // depth interpolates linearly along the segment in screen space.
        uint2 mid = (q + s) / 2u;
        float md = depth.read(mid);
        if (!aoSurface(mid, md, coverage, surfaceDepth, u)) continue;
        float2 span = float2(s) - float2(q);
        float t = dot(float2(mid) - float2(q), span) / max(dot(span, span), 1.f);
        float ahead = (md - mix(d, sd, t)) * (u.depthConvention.x > .5f ? 1.f : -1.f);
        if (ahead > 0.f) continue;

        // Storm scene values use gamma 2.2 even on the extended-range path.
        // Roll off glints without shifting hue or clipping HDR to display white.
        float3 light = pow(max(scene.read(s).rgb, 0.f), 2.2f);
        irradiance += light * (receive * emit / (1.f + max(light.r, max(light.g, light.b))));
    }
    float ao = 1.0f - precisionWeight * u.intensity * blocked / max(weight, .25f);
    // Never promote an isolated tap to a hemisphere at a silhouette.
    output.write(float4(saturate(ao), sqrt(irradiance * (precisionWeight / max(weight, 4.f)))), q);
}

kernel void ambient_occlusion_bilateral_filter(
    texture2d<float, access::read> rawAO [[texture(0)]],
    depth2d<float, access::read> fullDepth [[texture(1)]],
    texture2d<float, access::write> fullAO [[texture(2)]],
    constant AOU& u [[buffer(0)]], uint2 q [[thread_position_in_grid]]) {
    if (any(q >= uint2(u.fullSize))) return;
    // Clear includes sky, uncovered and replaced surfaces. Never pull any
    // neighbour's contribution into such a pixel.
    float4 center = rawAO.read(q);
    if (center.r >= .999f && (!u.gatherLight || !any(center.gba > 0.f))) { fullAO.write(aoClear, q); return; }
    float centerDepth = fullDepth.read(q);
    float centerZ = aoPosition((float2(q) + .5f) / u.fullSize, centerDepth, u).z;
    float4 sum = 0.f;
    float weights = 0.f;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        int2 si = clamp(int2(q) + int2(x, y), int2(0), int2(u.fullSize) - 1);
        uint2 s = uint2(si);
        float sampleDepth = fullDepth.read(s);
        if (aoEmpty(sampleDepth, u)) continue;
        float sampleZ = aoPosition((float2(s) + .5f) / u.fullSize, sampleDepth, u).z;
        float spatial = (x == 0 && y == 0) ? 1.0f : ((x == 0 || y == 0) ? .70f : .45f);
        float w = spatial * exp(-abs(sampleZ - centerZ) * u.depthSigma);
        float4 tap = rawAO.read(s);
        tap.gba *= tap.gba;
        sum += tap * w;
        weights += w;
    }
    float4 filtered = sum / weights; // center has weight 1
    filtered.gba = sqrt(filtered.gba);
    fullAO.write(filtered, q);
}
)MSL";

struct AmbientOcclusionPass {
    id<MTLComputePipelineState> fullPipeline = nil;
    id<MTLComputePipelineState> filterPipeline = nil;
    id<MTLTexture> rawAO = nil;
    id<MTLTexture> fullAO = nil;

    bool initialize(id<MTLDevice> device, NSError** error) {
        auto source = [NSString stringWithUTF8String:ambientOcclusionShaderSource];
        auto library = [device newLibraryWithSource:source options:nil error:error];
        if (!library) return false;
        fullPipeline = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"ambient_occlusion_full"] error:error];
        if (!fullPipeline) return false;
        filterPipeline = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"ambient_occlusion_bilateral_filter"] error:error];
        return filterPipeline != nil;
    }

    bool resize(id<MTLDevice> device, NSUInteger width, NSUInteger height, bool gatherLight = false) {
        if (!width || !height) return false;
        auto format = gatherLight ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatR8Unorm;
        if (rawAO && fullAO && fullAO.width == width && fullAO.height == height && fullAO.pixelFormat == format) return true;
        auto make = [&](NSUInteger w, NSUInteger h) {
            auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:w height:h mipmapped:NO];
            d.storageMode = MTLStorageModePrivate;
            d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            return [device newTextureWithDescriptor:d];
        };
        rawAO = make(width, height);
        fullAO = make(width, height);
        return rawAO != nil && fullAO != nil;
    }

    id<MTLTexture> encode(id<MTLCommandBuffer> command, id<MTLTexture> depth,
                          id<MTLTexture> opaqueCoverage, const simd_float4x4& inverseProjection,
                          float radius = .85f, float intensity = 1.15f, bool reverseZ = false,
                          float distanceRadiusSlope = 0.f, id<MTLTexture> surfaceDepth = nil, float bias = .035f,
                          id<MTLTexture> scene = nil) {
        if (!command || !depth || (!opaqueCoverage && !scene) ||
            (opaqueCoverage && (depth.width != opaqueCoverage.width || depth.height != opaqueCoverage.height)) ||
            (scene && (scene.width != depth.width || scene.height != depth.height)) ||
            (surfaceDepth && (surfaceDepth.width != depth.width || surfaceDepth.height != depth.height)) ||
            !fullPipeline || !filterPipeline || !resize(command.device, depth.width, depth.height, scene != nil)) return nil;
        AmbientOcclusionUniforms u{
            inverseProjection,
            {float(depth.width), float(depth.height)},
            uint32_t(opaqueCoverage != nil), uint32_t(scene != nil),
            radius, bias, intensity, 80.f,
            {float(reverseZ), distanceRadiusSlope, float(surfaceDepth != nil), 0.f}
        };
        auto dispatch = [&](id<MTLComputePipelineState> p, id<MTLTexture> a, id<MTLTexture> b, id<MTLTexture> c) {
            auto e = [command computeCommandEncoder];
            if (!e) return false;
            [e setComputePipelineState:p];
            [e setTexture:a atIndex:0];
            [e setTexture:b atIndex:1];
            [e setTexture:c atIndex:2];
            if (p == fullPipeline) {
                [e setTexture:surfaceDepth ?: depth atIndex:3];
                [e setTexture:scene ?: opaqueCoverage atIndex:4];
            }
            [e setBytes:&u length:sizeof(u) atIndex:0];
            NSUInteger tw = std::min<NSUInteger>(p.threadExecutionWidth, 8);
            NSUInteger th = std::max<NSUInteger>(1, std::min<NSUInteger>(p.maxTotalThreadsPerThreadgroup / tw, 8));
            [e dispatchThreads:MTLSizeMake(depth.width, depth.height, 1) threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
            [e endEncoding];
            return true;
        };
        if (!dispatch(fullPipeline, depth, opaqueCoverage ?: scene, rawAO) ||
            !dispatch(filterPipeline, rawAO, depth, fullAO)) return nil;
        return fullAO;
    }
};

} // namespace sm
