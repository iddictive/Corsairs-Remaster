#pragma once
#import <Metal/Metal.h>
#include <algorithm>
#include <simd/simd.h>

namespace sm {

// Full-resolution horizon SSAO with edge-preserving bilateral filter. This
// module only produces an occlusion factor; the caller must apply it to
// ambient light, never to final scene color.
struct AmbientOcclusionUniforms {
    simd_float4x4 inverseProjection;
    simd_float2 fullSize;
    simd_float2 halfSize;
    float radius;
    float bias;
    float intensity;
    float depthSigma;
    simd_float4 depthConvention; // x: reverseZ, y: distance radius slope, z: hasSurfaceDepthMask
};

inline const char* ambientOcclusionShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct AOU {
    float4x4 inverseProjection;
    float2 fullSize;
    float2 halfSize;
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

float3 aoNormal(depth2d<float, access::read> depth, uint2 q, constant AOU& u) {
    uint2 hi = uint2(u.fullSize) - 1;
    uint2 l = uint2(q.x > 0 ? q.x - 1 : q.x, q.y);
    uint2 r = min(q + uint2(1, 0), hi);
    uint2 t = uint2(q.x, q.y > 0 ? q.y - 1 : q.y);
    uint2 b = min(q + uint2(0, 1), hi);
    float3 p = aoPosition((float2(q) + .5f) / u.fullSize, depth.read(q), u);
    float3 pl = aoPosition((float2(l) + .5f) / u.fullSize, depth.read(l), u);
    float3 pr = aoPosition((float2(r) + .5f) / u.fullSize, depth.read(r), u);
    float3 pt = aoPosition((float2(t) + .5f) / u.fullSize, depth.read(t), u);
    float3 pb = aoPosition((float2(b) + .5f) / u.fullSize, depth.read(b), u);
    // A central difference across a silhouette invents a normal between the
    // foreground and background. Use the nearer depth neighbour on each axis.
    float3 px = r.x != q.x && (l.x == q.x || abs(pr.z-p.z) < abs(p.z-pl.z)) ? pr-p : p-pl;
    float3 py = b.y != q.y && (t.y == q.y || abs(pb.z-p.z) < abs(p.z-pt.z)) ? pb-p : p-pt;
    float3 product = cross(px, py);
    float3 n = dot(product, product) > 1.e-12f ? normalize(product) : normalize(-p);
    return dot(n, -p) < 0.0f ? -n : n;
}

kernel void ambient_occlusion_full(depth2d<float, access::read> depth [[texture(0)]],
                                   texture2d<float, access::read> coverage [[texture(1)]],
                                   texture2d<float, access::write> output [[texture(2)]],
                                   depth2d<float, access::read> surfaceDepth [[texture(3)]],
                                   constant AOU& u [[buffer(0)]],
                                   uint2 q [[thread_position_in_grid]]) {
    if (any(q >= uint2(u.fullSize))) return;
    float d = depth.read(q);
    if (aoEmpty(d, u) || coverage.read(q).r < .5f) { output.write(float4(1.0f), q); return; }
    if (u.depthConvention.z > .5f && abs(surfaceDepth.read(q) - d) > 1.e-6f) {
        output.write(float4(1.0f), q);
        return;
    }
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
    if (precisionWeight <= 0.f) { output.write(float4(1.f), q); return; }
    float3 n = aoNormal(depth, q, u);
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
    if (projectedRadius < 1.f) { output.write(float4(1.f), q); return; }
    float pixelRadius = min(projectedRadius, 14.f);
    for (uint i = 0; i < 12; ++i) {
        float2 dir = float2(pattern[i].x * cs - pattern[i].y * sn, pattern[i].x * sn + pattern[i].y * cs);
        float scale = pixelRadius * (.20f + .80f * float(i + 1) / 12.0f);
        int2 si = int2(q) + int2(round(dir * scale));
        si = clamp(si, int2(0), int2(u.fullSize) - 1);
        uint2 s = uint2(si); float sd = depth.read(s);
        if (aoEmpty(sd, u) || coverage.read(s).r < .5f) continue;
        float3 delta = aoPosition((float2(s) + .5f) / u.fullSize, sd, u) - p;
        float distance = length(delta);
        float range = saturate(1.0f - distance / max(worldRadius, 1.0e-4f));
        blocked += max(0.0f, dot(n, delta) / max(distance, 1.0e-4f) - u.bias) * range;
        weight += range;
    }
    float ao = 1.0f - precisionWeight * u.intensity * blocked / max(weight, .25f);
    output.write(float4(saturate(ao)), q);
}

kernel void ambient_occlusion_bilateral_filter(
    texture2d<float, access::read> rawAO [[texture(0)]],
    depth2d<float, access::read> fullDepth [[texture(1)]],
    texture2d<float, access::read> coverage [[texture(2)]],
    texture2d<float, access::write> fullAO [[texture(3)]],
    constant AOU& u [[buffer(0)]], uint2 q [[thread_position_in_grid]]) {
    if (any(q >= uint2(u.fullSize))) return;
    float centerDepth = fullDepth.read(q);
    if (aoEmpty(centerDepth, u) || coverage.read(q).r < .5f) { fullAO.write(float4(1.0f), q); return; }
    float centerAO = rawAO.read(q).r;
    if (centerAO >= .999f) { fullAO.write(float4(1.0f), q); return; }
    float centerZ = aoPosition((float2(q) + .5f) / u.fullSize, centerDepth, u).z;
    float sum = 0.0f, weights = 0.0f;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        int2 si = clamp(int2(q) + int2(x, y), int2(0), int2(u.fullSize) - 1);
        uint2 s = uint2(si);
        float sampleDepth = fullDepth.read(s);
        if (aoEmpty(sampleDepth, u)) continue;
        float sampleZ = aoPosition((float2(s) + .5f) / u.fullSize, sampleDepth, u).z;
        float spatial = (x == 0 && y == 0) ? 1.0f : ((x == 0 || y == 0) ? .70f : .45f);
        float w = spatial * exp(-abs(sampleZ - centerZ) * u.depthSigma);
        sum += rawAO.read(s).r * w;
        weights += w;
    }
    fullAO.write(float4(weights > 0.0f ? sum / weights : centerAO), q);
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

    bool resize(id<MTLDevice> device, NSUInteger width, NSUInteger height) {
        if (!width || !height) return false;
        if (fullAO && fullAO.width == width && fullAO.height == height) return true;
        auto make = [&](NSUInteger w, NSUInteger h) {
            auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:w height:h mipmapped:NO];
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
                          float distanceRadiusSlope = 0.f, id<MTLTexture> surfaceDepth = nil, float bias = .035f) {
        if (!command || !depth || !opaqueCoverage || depth.width != opaqueCoverage.width || depth.height != opaqueCoverage.height ||
            !fullPipeline || !filterPipeline || !resize(command.device, depth.width, depth.height)) return nil;
        const bool hasSurfaceMask = surfaceDepth != nil && surfaceDepth.width == depth.width && surfaceDepth.height == depth.height;
        AmbientOcclusionUniforms u{
            inverseProjection,
            {float(depth.width), float(depth.height)},
            {float(depth.width), float(depth.height)},
            radius, bias, intensity, 80.f,
            {float(reverseZ), distanceRadiusSlope, float(hasSurfaceMask), 0.f}
        };
        auto dispatch = [&](id<MTLComputePipelineState> p, id<MTLTexture> a, id<MTLTexture> b, id<MTLTexture> c, id<MTLTexture> d) {
            auto e = [command computeCommandEncoder];
            [e setComputePipelineState:p];
            [e setTexture:a atIndex:0];
            [e setTexture:b atIndex:1];
            [e setTexture:c atIndex:2];
            if (d) [e setTexture:d atIndex:3];
            [e setBytes:&u length:sizeof(u) atIndex:0];
            NSUInteger tw = std::min<NSUInteger>(p.threadExecutionWidth, 8);
            NSUInteger th = std::max<NSUInteger>(1, std::min<NSUInteger>(p.maxTotalThreadsPerThreadgroup / tw, 8));
            [e dispatchThreads:MTLSizeMake(depth.width, depth.height, 1) threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
            [e endEncoding];
        };
        dispatch(fullPipeline, depth, opaqueCoverage, rawAO, hasSurfaceMask ? surfaceDepth : depth);
        dispatch(filterPipeline, rawAO, depth, opaqueCoverage, fullAO);
        return fullAO;
    }
};

} // namespace sm
