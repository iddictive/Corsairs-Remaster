#pragma once
#import <Metal/Metal.h>
#include "ambient_occlusion.hpp"

namespace storm_metal {

inline constexpr const char* ambientCompositeSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

vertex float4 ao_comp_vs(uint i [[vertex_id]]) {
    float2 q = float2((i << 1) & 2, i & 2);
    return float4(q * float2(2, -2) + float2(-1, 1), 0, 1);
}

fragment half4 ao_comp_fs(float4 position [[position]],
                          texture2d<half, access::read> scene [[texture(0)]],
                          texture2d<float, access::read> lighting [[texture(1)]],
                          constant float& cap [[buffer(0)]]) {
    uint2 q = uint2(position.xy);
    half4 c = scene.read(q);
    float4 light = lighting.read(q);
    float3 color = float3(c.rgb);
    // Retain the ambient-only darkening budget; direct highlights and alpha
    // survive. With no material buffer use receiver colour as a bounded
    // diffuse reflectance proxy, not a constant additive light floor.
    float3 shaded = color - min(color * .58f, cap) * (1.f - light.r);
    if (any(light.gba > 0.f)) {
        float3 incident = light.gba * light.gba;
        float3 linear = pow(max(shaded, 0.f), 2.2f) + incident * saturate(color);
        shaded = pow(linear, 1.f / 2.2f);
    }
    return half4(half3(shaded), c.a);
}
)MSL";

struct AmbientOcclusionComposite {
    sm::AmbientOcclusionPass pass;
    id<MTLLibrary> library = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    MTLPixelFormat pipelineFormat = MTLPixelFormatInvalid;

    bool prepare(id<MTLDevice> device, NSUInteger width, NSUInteger height, MTLPixelFormat format) {
        if (!width || !height) return false;
        NSError* error = nil;
        if (!library) {
            if (!pass.initialize(device, &error)) return false;
            library = [device newLibraryWithSource:[NSString stringWithUTF8String:ambientCompositeSource]
                                           options:nil error:&error];
            if (!library) return false;
        }
        if (!pipeline || pipelineFormat != format) {
            auto descriptor = [MTLRenderPipelineDescriptor new];
            descriptor.vertexFunction = [library newFunctionWithName:@"ao_comp_vs"];
            descriptor.fragmentFunction = [library newFunctionWithName:@"ao_comp_fs"];
            descriptor.colorAttachments[0].pixelFormat = format;
            pipeline = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
            if (!pipeline) return false;
            pipelineFormat = format;
        }
        return true;
    }

    bool encode(id<MTLDevice> device, id<MTLCommandBuffer> command, id<MTLTexture> depth,
                id<MTLTexture> scene, id<MTLTexture> target, simd_float4x4 inverseProjection,
                float cap, float radius = .85f, float intensity = 1.15f, float distanceRadiusSlope = 0.f,
                id<MTLTexture> surfaceDepth = nil, float bias = .035f, bool reverseZ = false) {
        if (!scene || !target || scene == target || scene.width != target.width || scene.height != target.height ||
            !prepare(device, target.width, target.height, target.pixelFormat))
            return false;
        auto lighting = pass.encode(command, depth, nil, inverseProjection, radius, intensity, reverseZ,
                                    distanceRadiusSlope, surfaceDepth, bias, scene);
        if (!lighting) return false;
        auto descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        descriptor.colorAttachments[0].texture = target;
        descriptor.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
        auto encoder = [command renderCommandEncoderWithDescriptor:descriptor];
        if (!encoder) return false;
        [encoder setRenderPipelineState:pipeline];
        [encoder setFragmentTexture:scene atIndex:0];
        [encoder setFragmentTexture:lighting atIndex:1];
        [encoder setFragmentBytes:&cap length:sizeof(cap) atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [encoder endEncoding];
        return true;
    }
};

} // namespace storm_metal
