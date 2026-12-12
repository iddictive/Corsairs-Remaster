#pragma once

#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace storm_metal {

// Bake a 32^3 display-space 3D LUT once on init. The composite pass pays one
// trilinear texture fetch per pixel regardless of grading complexity.
template <typename Transform>
inline id<MTLTexture> bakeSceneColorLUT3D(id<MTLDevice> device, Transform &&transform) {
    constexpr NSUInteger size = 32;
    std::vector<simd_half4> pixels(size * size * size);
    for (NSUInteger b = 0; b < size; ++b)
        for (NSUInteger g = 0; g < size; ++g)
            for (NSUInteger r = 0; r < size; ++r) {
                const simd_float3 c = simd_make_float3(r, g, b) / float(size - 1);
                const simd_float3 graded = transform(c);
                pixels[(b * size + g) * size + r] = simd_make_half4(
                    graded.x, graded.y, graded.z, 1.f);
            }
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor new];
    descriptor.textureType = MTLTextureType3D;
    descriptor.pixelFormat = MTLPixelFormatRGBA16Float;
    descriptor.width = descriptor.height = descriptor.depth = size;
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
    if (texture)
        [texture replaceRegion:MTLRegionMake3D(0, 0, 0, size, size, size)
                   mipmapLevel:0 slice:0 withBytes:pixels.data()
                   bytesPerRow:size * sizeof(simd_half4)
                 bytesPerImage:size * size * sizeof(simd_half4)];
    return texture;
}

inline id<MTLTexture> makeSceneColorLUT(id<MTLDevice> device) {
    auto smooth = [](float a, float b, float x) {
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    return bakeSceneColorLUT3D(device, [&](simd_float3 c) {
        const float luma = simd_dot(c, simd_make_float3(.2126f, .7152f, .0722f));
        // This is an already display-referred image, not linear HDR.
        // Keep only a small, black-anchored toe for shadow separation.
        // A broad lift here flattens shaded brick and cloth after the
        // interior composite. Keep the soft shoulder on lamp cores.
        const float rest = 1.f-luma;
        const float toe = .018f * (1.f-std::exp(-15.f*luma)) * rest*rest*rest;
        const float shoulder = .11f * smooth(.62f,.94f,luma) * rest;
        const float value = luma+toe-shoulder;
        const float shade = 1.f-smooth(.12f,.50f,luma);
        const float chromaGain = 1.f + .45f*toe/std::max(.035f,luma);
        const float saturation = 1.065f-.21f*shade-.045f*smooth(.72f,1.f,luma);
        simd_float3 chroma=(c-luma)*chromaGain*saturation;
        const simd_float3 split=toe*simd_make_float3(-.13f,.010f,.22f)+
            shoulder*simd_make_float3(.13f,.025f,-.18f);
        chroma+=split-simd_dot(split,simd_make_float3(.2126f,.7152f,.0722f));
        // Compress chroma towards the same luminance instead of
        // clipping individual channels and changing their hue.
        float fit=1.f;
        for(int n=0;n<3;++n){
            if(chroma[n]>0.f)fit=std::min(fit,(1.f-value)/chroma[n]);
            if(chroma[n]<0.f)fit=std::min(fit,-value/chroma[n]);
        }
        return simd_clamp(value+chroma*fit,0.f,1.f);
    });
}

// Dramatic filmic maritime LUT for open-sea scenes: deep anchored shadow contrast,
// neutral-slate midtones without blue color cast, gentle warm-ivory sunlit highlights,
// and natural refined saturation (preserving clouds, sky, stone, timber, and flags).
inline id<MTLTexture> makeSeaColorLUT(id<MTLDevice> device) {
    auto smooth = [](float a, float b, float x) {
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    constexpr simd_float3 kLuma{0.2126f, 0.7152f, 0.0722f};
    return bakeSceneColorLUT3D(device, [&](simd_float3 c) {
        const float luma = simd_dot(c, kLuma);
        // The HDR shoulder is already resolved. Open the toe where dark
        // paint and sail folds live; keep true black and bright cloud detail.
        const float toe = .034f * smooth(.018f, .17f, luma) * (1.f - smooth(.18f, .44f, luma));
        const float contrast = .021f * smooth(.49f, .76f, luma) * (1.f - smooth(.81f, 1.f, luma));
        const float value = luma + toe + contrast;
        const float deepShadow = smooth(.025f, .13f, luma) * (1.f - smooth(.17f, .39f, luma));
        const float sunlitHigh = smooth(.56f, .92f, luma) * (1.f - luma);
        // Recover colour in low-chroma timber and water without boosting
        // already saturated flags or painting chartreuse patches on rock.
        const float spread = std::max({c.r,c.g,c.b}) - std::min({c.r,c.g,c.b});
        const float green = std::max(0.f,c.g - std::max(c.r,c.b));
        const float vibrance = smooth(.02f,.15f,luma)*(1.f-smooth(.12f,.42f,spread));
        const float saturation = 1.f + .15f*vibrance - .18f*smooth(.02f,.14f,green);
        simd_float3 chroma = (c - luma) * saturation;

        const simd_float3 split =
            deepShadow * simd_make_float3(-.004f, .001f, .006f) +
            sunlitHigh * simd_make_float3(.014f, .006f, -.014f);
        chroma += split - simd_dot(split, kLuma);

        float fit = 1.f;
        for (int n = 0; n < 3; ++n) {
            if (chroma[n] > 0.f) fit = std::min(fit, (1.f - value) / chroma[n]);
            if (chroma[n] < 0.f) fit = std::min(fit, -value / chroma[n]);
        }
        return simd_clamp(value + chroma * fit, 0.f, 1.f);
    });
}

inline constexpr const char *sceneColorGradeShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

float4 sceneColorGrade(float4 color, texture3d<float> lut, sampler linearClamp,
                      float enabled) {
    if (enabled < .5f) return color;
    const float size = float(lut.get_width());
    // Sample lattice centers, including exact black/white endpoints.
    const float3 uv = (clamp(color.rgb, 0.f, 1.f) * (size - 1.f) + .5f) / size;
    return float4(lut.sample(linearClamp, uv).rgb, color.a);
}
)MSL";

} // namespace storm_metal
