#pragma once
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace storm_metal {

// Standalone GPU rain roof-occlusion heightmap + wet-surface & puddle pass.
// One 512x512 top-down depth map (rendered from LandShadow packets) is the single
// source of truth for:
//   1. Per-drop roof occlusion in rain_field_vs (dry inside churches/cabins/porches,
//      rain visible outside windows and beyond eaves).
//   2. Outdoor surface wetness, glossy puddles, and animated raindrop ripples on
//      streets, courtyards, forts, and ship decks (dry indoors, skipped on open sea).
struct RainWetnessUniforms {
    simd_float4x4 inverseViewProjection;
    simd_float4 eyeRebased;    // xyz = camera in rebased space, w = reverseZ (1 or 0)
    simd_float4 worldOrigin;   // xyz = landShadow.worldOrigin, w = wetness (0..1)
    simd_float4 viewport;      // xy = origin, zw = size
    simd_float4 roofBounds;    // x = centerX, y = centerZ, z = 1/coverage, w = topY
    simd_float4 roofParams;    // x = depthEnvelope, y = rainClock, z = rainRate (0..1), w = hasRoofMap (0/1)
    simd_float4 skyHorizon;    // rgb = sky/haze horizon color, w = 0
    simd_float4 sunDirColor;   // xyz = towardSun, w = sunIntensity
};

static const char *rainWetnessMSL = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct RainWetU {
    float4x4 inverseViewProjection;
    float4 eyeRebased, worldOrigin, viewport, roofBounds, roofParams, skyHorizon, sunDirColor;
};

vertex float4 rain_wetness_vs(uint id [[vertex_id]]) {
    constexpr float2 c[3] = { float2(-1,-1), float2(3,-1), float2(-1,3) };
    return float4(c[id], 0.f, 1.f);
}

float rwHash(float2 p) {
    p = fract(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return fract(p.x * p.y);
}

float rwNoise(float2 p) {
    float2 i = floor(p), f = fract(p);
    f = f * f * (3.f - 2.f * f);
    float a = rwHash(i), b = rwHash(i + float2(1, 0));
    float c = rwHash(i + float2(0, 1)), d = rwHash(i + float2(1, 1));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float2 rwRippleNormal(float2 worldXZ, float t, float salt) {
    constexpr float cell = 0.85f;
    float2 g = floor(worldXZ / cell);
    float2 loc = worldXZ - g * cell;
    float h = rwHash(g + float2(salt * 13.7f, salt * 29.3f));
    float h2 = rwHash(g * 1.73f + float2(salt * 7.1f, 3.9f));
    float2 center = (0.24f + 0.52f * float2(h, h2)) * cell;
    float age = fract(t * (1.15f + 0.55f * h) + h2 * 6.28f);
    float2 d = loc - center;
    float r = length(d);
    float ringR = 0.02f + 0.34f * age;
    float q = r - ringR;
    float env = exp(-q * q * 420.f) * smoothstep(0.f, 0.12f, age) * (1.f - smoothstep(0.35f, 1.f, age));
    float wave = cos(q * 48.f) * env;
    return (d / max(r, 0.004f)) * (wave * 0.22f);
}

float3 rwUnproject(float2 px, float depth, constant RainWetU &u) {
    float2 ndc = (px - u.viewport.xy) / max(u.viewport.zw, float2(1.f)) * float2(2.f, -2.f) + float2(-1.f, 1.f);
    float4 p = u.inverseViewProjection * float4(ndc, depth, 1.f);
    return p.xyz / max(abs(p.w), 1e-7f) * sign(p.w);
}

fragment float4 rain_wetness_fs(float4 pos [[position]],
                                constant RainWetU &u [[buffer(0)]],
                                depth2d<float, access::read> sceneDepth [[texture(0)]],
                                depth2d<float, access::sample> roofDepth [[texture(1)]]) {
    float wetness = u.worldOrigin.w;
    if (wetness <= 0.004f || u.roofParams.w < 0.5f) discard_fragment();

    float2 dScale = float2(sceneDepth.get_width(), sceneDepth.get_height()) / max(u.viewport.zw, float2(1.f));
    uint2 at = min(uint2(pos.xy * dScale), uint2(sceneDepth.get_width() - 1, sceneDepth.get_height() - 1));
    float z = sceneDepth.read(at);
    bool revZ = u.eyeRebased.w > 0.5f;
    bool hasScene = revZ ? (z > 0.f) : (z < 1.f);
    if (!hasScene) discard_fragment();

    float3 rebased = rwUnproject(pos.xy, z, u);
    float3 viewVec = u.eyeRebased.xyz - rebased;
    float viewDist = length(viewVec);
    if (viewDist > 54.f || viewDist < 0.15f) discard_fragment();
    float3 V = viewVec / viewDist;

    // Geometric normal from screen-space derivatives of rebased world position.
    float3 dpdx = dfdx(rebased);
    float3 dpdy = dfdy(rebased);
    float3 rawN = cross(dpdx, dpdy);
    float nLen = length(rawN);
    if (nLen < 1e-7f) discard_fragment();
    float3 N = rawN / nLen;
    if (dot(N, V) < 0.f) N = -N;

    float3 absWorld = rebased - u.worldOrigin.xyz;
    // Project absWorld.xz into the top-down roof heightmap.
    float2 relXZ = (absWorld.xz - u.roofBounds.xy) * u.roofBounds.z;
    if (max(abs(relXZ.x), abs(relXZ.y)) > 0.495f) discard_fragment();
    float2 roofUV = float2(relXZ.x + 0.5f, 0.5f - relXZ.y);
    constexpr sampler sRaw(coord::normalized, address::clamp_to_edge, filter::nearest);
    // Empty roofDepth (1.0) means open ocean (not in LandShadow packets) -> skip wetness on sea!
    if (roofDepth.sample(sRaw, roofUV) >= 0.9995f) discard_fragment();

    // Hardware 9-tap PCF comparison so roof/eave transitions stay soft and shimmer-free
    // instead of producing sharp polygon edges or linear-depth interpolation ramps.
    constexpr sampler sRoofCmp(coord::normalized, address::clamp_to_edge, filter::linear, compare_func::greater_equal);
    float pixelRoofD = (u.roofBounds.w - (absWorld.y + 0.55f)) / max(u.roofParams.x, 1.f);
    float2 texel = float2(1.f / float(roofDepth.get_width()), 1.f / float(roofDepth.get_height())) * 2.2f;
    const float2 pcf[9] = {
        float2(0.f, 0.f), float2(-1.f, 0.f), float2(1.f, 0.f),
        float2(0.f, -1.f), float2(0.f, 1.f), float2(-0.75f, -0.75f),
        float2(0.75f, -0.75f), float2(-0.75f, 0.75f), float2(0.75f, 0.75f)
    };
    float exposed = 0.f;
    for (uint i = 0; i < 9; ++i) {
        exposed += roofDepth.sample_compare(sRoofCmp, roofUV + pcf[i] * texel, pixelRoofD);
    }
    exposed *= (1.f / 9.f);
    if (exposed <= 0.01f) discard_fragment();

    float distFade = 1.f - smoothstep(30.f, 44.f, viewDist);
    // Broad normal ramps avoid polygon-faceted seams on curved/rolling ship decks.
    float upMask = smoothstep(0.30f, 0.80f, N.y);
    float flatMask = smoothstep(0.55f, 0.82f, N.y);

    // Multi-scale domain-warped puddle field in world XZ (organic edges, zero repeating lattice).
    float2 warp = float2(rwNoise(absWorld.xz * 0.19f + float2(3.1f, -1.7f)),
                         rwNoise(absWorld.xz * 0.23f + float2(-2.4f, 5.3f))) - 0.5f;
    float2 wp = absWorld.xz + warp * 1.35f;
    float2 p1 = wp * 0.24f;
    float2 p2 = float2(wp.x * 0.57f - wp.y * 0.41f, wp.x * 0.41f + wp.y * 0.57f);
    float2 p3 = wp * 1.18f + float2(7.3f, -4.1f);
    float puddleField = rwNoise(p1) * 0.54f + rwNoise(p2) * 0.30f + rwNoise(p3) * 0.16f;
    float puddle = smoothstep(0.50f - 0.18f * wetness, 0.72f - 0.14f * wetness, puddleField) * flatMask;

    // Animated concentric raindrop ripples + subtle surface splash glint inside puddles.
    float3 wetN = N;
    float rippleGlint = 0.f;
    if (puddle > 0.02f && u.roofParams.z > 0.02f && viewDist < 36.f) {
        float t = u.roofParams.y;
        float2 rip = rwRippleNormal(absWorld.xz, t, 1.f) + rwRippleNormal(absWorld.xz * 1.37f + float2(4.1f, -2.7f), t * 1.13f, 2.f);
        float ripFade = (1.f - smoothstep(16.f, 36.f, viewDist)) * puddle * u.roofParams.z;
        wetN = normalize(N + float3(rip.x, 0.f, rip.y) * (ripFade * 1.35f));
        rippleGlint = saturate(length(rip) * 3.8f) * ripFade;
    }

    float NdotV = saturate(dot(wetN, V));
    float fresnel = 0.05f + 0.95f * pow(1.f - NdotV, 4.2f);
    float3 R = reflect(-V, wetN);
    // Keep overcast/twilight puddle reflections legible instead of vanishing to black.
    float3 skyBase = max(u.skyHorizon.rgb, float3(0.14f, 0.17f, 0.22f));
    float3 skyZenith = skyBase * float3(0.80f, 0.87f, 1.00f);
    float3 skyRefl = mix(skyBase * 1.25f, skyZenith, saturate(R.y * 1.5f + 0.15f));

    // Specular glint from directional sun/overcast highlight on wet decks & puddles.
    float3 L = normalize(u.sunDirColor.xyz);
    float3 H = normalize(L + V);
    float specExp = mix(24.f, 110.f, puddle);
    float spec = pow(saturate(dot(wetN, H)), specExp) * max(u.sunDirColor.w, 0.18f) * mix(0.14f, 0.70f, puddle);

    float w = wetness * exposed * distFade;
    float reflStrength = clamp((fresnel * mix(0.14f, 0.78f, puddle) * upMask) * w, 0.f, 0.68f);
    float darkenAlpha = clamp(w * (0.09f + 0.15f * upMask + 0.14f * puddle) + reflStrength * 0.42f, 0.f, 0.56f);
    float3 glossRgb = skyRefl * (reflStrength + rippleGlint * 0.38f * w) + skyBase * (spec * w * upMask * 1.25f);

    return float4(glossRgb, darkenAlpha);
}
)MSL";

class RainOcclusion {
public:
    static constexpr uint32_t Resolution = 1024;
    static constexpr float Coverage = 80.f;
    static constexpr float TopOffset = 75.f;
    static constexpr float DepthEnvelope = 120.f;

    id<MTLTexture> roofDepth = nil;
    id<MTLLibrary> library = nil;
    id<MTLRenderPipelineState> wetnessPipeline = nil;
    id<MTLDepthStencilState> noDepthState = nil;
    id<MTLDevice> owner = nil;
    MTLPixelFormat colorFormat = MTLPixelFormatInvalid;

    simd_float2 centerXZ{0.f, 0.f};
    float topY = 0.f;
    bool roofValid = false;
    uint64_t roofFrame = ~uint64_t(0);

    float wetness = 0.f;
    float rainRate = 0.f;
    double rainClock = 0.0;
    double lastUpdateTime = -1.0;

    void resetFrame() {
        roofValid = false;
    }

    void updateWetness(float targetRate, double nowSec) {
        rainRate = std::clamp(targetRate, 0.f, 1.f);
        if (lastUpdateTime < 0.0 || nowSec < lastUpdateTime) {
            lastUpdateTime = nowSec;
            if (rainRate > 0.05f && wetness < 0.62f) wetness = 0.62f;
            return;
        }
        const float dt = std::clamp(float(nowSec - lastUpdateTime), 0.f, 0.25f);
        lastUpdateTime = nowSec;
        rainClock = std::fmod(rainClock + double(dt), 10000.0);
        if (rainRate > 0.01f) {
            const float target = std::clamp(0.55f + 0.45f * rainRate, 0.f, 1.f);
            wetness += (target - wetness) * (1.f - std::exp(-dt * 0.45f));
        } else {
            wetness = std::max(0.f, wetness - dt * 0.05f);
        }
    }

    bool prepare(id<MTLDevice> device, MTLPixelFormat fmt) {
        if (owner != device) {
            owner = device;
            roofDepth = nil;
            library = nil;
            wetnessPipeline = nil;
            noDepthState = nil;
            colorFormat = MTLPixelFormatInvalid;
        }
        if (!roofDepth) {
            auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                        width:Resolution height:Resolution mipmapped:NO];
            d.storageMode = MTLStorageModePrivate;
            d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            roofDepth = [device newTextureWithDescriptor:d];
            if (!roofDepth) return false;
        }
        if (wetnessPipeline && noDepthState && colorFormat == fmt) return true;
        NSError *err = nil;
        if (!library) {
            library = [device newLibraryWithSource:[NSString stringWithUTF8String:rainWetnessMSL] options:nil error:&err];
            if (!library) {
                fprintf(stderr, "[StormMetal] rain wetness shader: %s\n", err.localizedDescription.UTF8String);
                return false;
            }
        }
        auto p = [MTLRenderPipelineDescriptor new];
        p.vertexFunction = [library newFunctionWithName:@"rain_wetness_vs"];
        p.fragmentFunction = [library newFunctionWithName:@"rain_wetness_fs"];
        auto c = p.colorAttachments[0];
        c.pixelFormat = fmt;
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = MTLBlendFactorOne;
        c.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        c.sourceAlphaBlendFactor = MTLBlendFactorZero;
        c.destinationAlphaBlendFactor = MTLBlendFactorOne;
        wetnessPipeline = [device newRenderPipelineStateWithDescriptor:p error:&err];
        if (!wetnessPipeline) {
            fprintf(stderr, "[StormMetal] rain wetness pipeline: %s\n", err.localizedDescription.UTF8String);
            return false;
        }
        if (!noDepthState) {
            auto ds = [MTLDepthStencilDescriptor new];
            ds.depthWriteEnabled = NO;
            ds.depthCompareFunction = MTLCompareFunctionAlways;
            noDepthState = [device newDepthStencilStateWithDescriptor:ds];
        }
        colorFormat = fmt;
        return noDepthState != nil;
    }

    simd_float4 roofBounds() const {
        return {centerXZ.x, centerXZ.y, 1.f / Coverage, topY};
    }

    bool encodeWetness(id<MTLDevice> device, id<MTLCommandBuffer> command,
                       id<MTLTexture> color, id<MTLTexture> depth,
                       simd_float4x4 viewProj, simd_float3 eyeRebased, simd_float3 worldOrigin,
                       simd_float4 viewport, bool reverseZ,
                       simd_float3 skyColor, simd_float3 towardSun, float sunIntensity) {
        if (!device || !command || !color || !depth || !roofValid || !roofDepth || wetness <= 0.004f) return false;
        if (color.sampleCount != 1 || depth.sampleCount != 1) return false;
        if (!prepare(device, color.pixelFormat)) return false;

        RainWetnessUniforms u{};
        u.inverseViewProjection = simd_inverse(viewProj);
        u.eyeRebased = {eyeRebased.x, eyeRebased.y, eyeRebased.z, reverseZ ? 1.f : 0.f};
        u.worldOrigin = {worldOrigin.x, worldOrigin.y, worldOrigin.z, wetness};
        u.viewport = viewport;
        u.roofBounds = roofBounds();
        u.roofParams = {DepthEnvelope, float(rainClock), rainRate, 1.f};
        u.skyHorizon = {skyColor.x, skyColor.y, skyColor.z, 0.f};
        u.sunDirColor = {towardSun.x, towardSun.y, towardSun.z, sunIntensity};

        auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = color;
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        auto e = [command renderCommandEncoderWithDescriptor:pass];
        if (!e) return false;
        [e setRenderPipelineState:wetnessPipeline];
        [e setViewport:MTLViewport{viewport.x, viewport.y, viewport.z, viewport.w, 0, 1}];
        [e setFragmentBytes:&u length:sizeof(u) atIndex:0];
        [e setFragmentTexture:depth atIndex:0];
        [e setFragmentTexture:roofDepth atIndex:1];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [e endEncoding];
        return true;
    }
};

} // namespace storm_metal
