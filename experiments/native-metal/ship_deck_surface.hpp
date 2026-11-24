#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <simd/simd.h>
#include <string_view>
#include "engine/src/libs/ship/include/ship_deck_wetness.hpp"
#include "engine/src/libs/ship/include/ship_deck_catalog.hpp"

namespace storm_metal {

struct ShipDeckSurfaceUniform {
    simd_float4x4 fromModel;
    simd_float4 eyeRoot, sunRoot, upWorld;
    // Four pairs: (x,y,z,wet), (radius,flowX,flowZ,film).
    simd_float4 patch[8];
    simd_uint4 counts; // patch count, admitted timber role, reserved, reserved
    simd_float4 rainGrid, rainWater, skyLight;
    float roof[storm::ship::deck_wetness::RainSurface::samples];
};
static_assert(offsetof(ShipDeckSurfaceUniform, patch) == 112);
static_assert(offsetof(ShipDeckSurfaceUniform, rainGrid) == 256);
static_assert(offsetof(ShipDeckSurfaceUniform, roof) == 304);
static_assert(sizeof(ShipDeckSurfaceUniform) == 544);

class ShipDeckDrawScope {
    simd_float4x4 absoluteToRoot{};
    ShipDeckSurfaceUniform material{};
    std::string_view texture; // Points at the stock catalog, never a caller buffer.

    static bool finite(simd_float4 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) &&
               std::isfinite(value.z) && std::isfinite(value.w);
    }

    static bool finite(simd_float4x4 matrix) {
        for (const auto &column : matrix.columns)
            if (!finite(column)) return false;
        return true;
    }

    static simd_float4 unitDirection(simd_float4 value) {
        value.w = 0.f;
        const float squared = simd_dot(value, value);
        return std::isfinite(squared) && squared > 1.e-10f ? value / std::sqrt(squared) : simd_float4{};
    }

public:
    bool begin(const float *rootWorld, const char *modelName, const storm::ship::deck_wetness::Patch *patches, uint32_t count,
               const storm::ship::deck_wetness::RainSurface *rain) {
        // Only a successfully opened scope may be ended by its caller.
        if (!texture.empty() || !rootWorld || !modelName || (count && !patches)) return false;
        const auto expected = shipDeckTextureForModel(modelName);
        if (expected.empty()) return false;

        simd_float4x4 root;
        std::memcpy(&root, rootWorld, sizeof(root));
        if (!finite(root) || std::abs(root.columns[0].w) > .0001f ||
            std::abs(root.columns[1].w) > .0001f || std::abs(root.columns[2].w) > .0001f ||
            std::abs(root.columns[3].w-1.f) > .0001f) return false;
        const float determinant = simd_determinant(root);
        if (!std::isfinite(determinant) || std::abs(determinant) < .0001f) return false;
        const simd_float4x4 inverse = simd_inverse(root);
        const simd_float4 up = unitDirection(root.columns[1]);
        if (!finite(inverse) || simd_dot(up,up) < .5f) return false;

        material = {};
        material.upWorld = up;
        material.counts.y = 1;
        for (uint32_t i = 0; i < std::min(count,4u); ++i) {
            const auto &p=patches[i];
            simd_float4 hit={p.x,p.y,p.z,p.wet},shape={p.radius,p.flowX,p.flowZ,p.film};
            if (!finite(hit) || !finite(shape) || hit.w <= 0.f || shape.x <= 0.f) continue;
            hit.w = std::min(hit.w,1.f);
            shape.w = std::clamp(shape.w,0.f,hit.w);
            const uint32_t index = material.counts.x++ * 2u;
            material.patch[index] = hit;
            material.patch[index+1u] = shape;
        }
        if (rain && rain->invX>0.f && rain->invZ>0.f && (rain->liquid>0.f || rain->damp>0.f)) {
            material.rainGrid={rain->x0,rain->z0,rain->invX,rain->invZ};
            material.rainWater={std::clamp(.60f*rain->liquid+.53f*rain->damp,0.f,1.f),
                                std::clamp(rain->liquid,0.f,1.f),0.f,0.f};
            std::copy(rain->roof.begin(),rain->roof.end(),material.roof);
        }
        absoluteToRoot = inverse;
        texture = expected;
        return true;
    }

    bool active() const { return !texture.empty(); }

    void end() { texture = {}; }

    bool admits(std::string_view textureName) const {
        return shipDeckTextureMatches(textureName, texture);
    }

    ShipDeckSurfaceUniform uniform(const simd_float4x4 &absoluteModel, simd_float4 absoluteEye,
                                   simd_float4 worldToSun) const {
        if (texture.empty() || !finite(absoluteModel) || !finite(absoluteEye)) return {};
        auto result = material;
        result.fromModel = simd_mul(absoluteToRoot,absoluteModel);
        absoluteEye.w = 1.f;
        worldToSun.w = 0.f;
        result.eyeRoot = simd_mul(absoluteToRoot,absoluteEye);
        result.sunRoot = unitDirection(simd_mul(absoluteToRoot,worldToSun));
        if (!finite(result.fromModel) || !finite(result.eyeRoot)) return {};
        return result;
    }
};


inline constexpr char shipDeckSurfaceMSL[] = R"MSL(
struct ShipDeckSurface {
    float4x4 fromModel;
    float4 eyeRoot, sunRoot, upWorld;
    float4 patch[8];
    uint4 counts;
    float4 rainGrid, rainWater, skyLight;
    float roof[60];
};

float deckRainExposure(float3 root, constant ShipDeckSurface &s) {
    if (s.rainWater.x<=0.f) return 0.f;
    float2 uv=clamp((root.xz-s.rainGrid.xy)*s.rainGrid.zw,float2(0.f),float2(4.f,11.f));
    uint2 ij=min(uint2(uv),uint2(3,10)); float2 f=uv-float2(ij);
    uint k=ij.y*5u+ij.x;
    // Interpolate four exposure tests, not four heights: averaging a tall
    // cabin with its low neighbor would invent a diagonal roof between them.
    float4 roof=float4(s.roof[k],s.roof[k+1],s.roof[k+5],s.roof[k+6]);
    float4 open=smoothstep(-.64f,-.18f,float4(root.y)-roof);
    return mix(mix(open.x,open.y,f.x),mix(open.z,open.w,f.x),f.y);
}

float2 shipDeckWetness(float3 root, constant ShipDeckSurface &surface) {
    float2 dry = 1.f;
    for (uint i = 0; i < min(surface.counts.x, 4u); ++i) {
        float4 hit = surface.patch[i*2u], shape = surface.patch[i*2u+1u];
        if (hit.w <= 0.f || shape.x <= 0.f) continue;
        float radius = shape.x;
        // A thin level gate prevents the same XZ hit from wetting stacked
        // decks or the cabin roof. Anchor the runoff to the actual hit Y.
        float level = 1.f - smoothstep(.16f, min(.65f,.30f+radius*.12f), abs(root.y-hit.y));
        float2 delta = root.xz-hit.xz, flow = shape.yz;
        float tail = saturate(dot(delta,flow)/max(dot(flow,flow),.0001f));
        float headMask = 1.f-smoothstep(radius*.38f,radius,length(delta));
        float tailRadius = radius*mix(.62f,.19f,tail);
        float tailMask = (1.f-smoothstep(tailRadius*.28f,tailRadius,length(delta-tail*flow))) *
            smoothstep(.001f,.10f,dot(flow,flow)) * (1.f-.68f*tail);
        dry *= 1.f - saturate(float2(hit.w,shape.w) * level * max(headMask,tailMask));
    }
    return 1.f-dry;
}

// A phase in radians per world unit; fade the resolved signal before the
// Nyquist limit instead of baking visible grain into the distant mip chain.
float shipDeckFrequency(float phase) {
    return 1.f - smoothstep(.65f,2.5f,fwidth(phase));
}

float shipDeckGlint(float3 halfVector, float3 surfaceNormal, float2 spread) {
    float lift = max(.08f,dot(halfVector,surfaceNormal));
    float2 tangent = (halfVector.xz-surfaceNormal.xz) / lift;
    float2 spreadTangent = tangent / spread;
    return exp2(-dot(spreadTangent,spreadTangent));
}

float3 shipDeckShade(float3 rgb, float3 localPosition, float3 worldNormal,
                     float3 directSun, float sunVisibility, constant ShipDeckSurface &surface) {
    if (surface.counts.y != 1u) return rgb;
    // Root-up rotates with the hull; a same-texture rail stays unaffected.
    float up = dot(worldNormal, surface.upWorld.xyz);
    float facing = smoothstep(.58f,.90f,up);
    float3 root = (surface.fromModel * float4(localPosition,1.f)).xyz;

    // The ship's long axis is Z. These wavelengths describe grain groups
    // (about 15 cm and 4 cm across), not a second set of painted board seams.
    // A slow along-grain bend interrupts ruler-straight parallel stripes.
    float bend = sin(root.z*1.9f)*1.25f + sin(root.z*.57f+root.x*3.2f)*.65f;
    float bandPhase = root.x*42.f + bend + root.z*.65f;
    float porePhase = root.x*153.f + bend*2.3f + root.z*2.4f;
    float bandFade = shipDeckFrequency(bandPhase), poreFade = shipDeckFrequency(porePhase);
    float band = sin(bandPhase)*bandFade, pores = sin(porePhase)*poreFade;
    if (facing <= 0.f) return rgb;

    float2 wave = shipDeckWetness(root,surface);
    float2 rain = surface.rainWater.xy * deckRainExposure(root,surface);
    float2 wetAndFilm = (1.f-(1.f-wave)*(1.f-rain))*facing;
    // Moisture retained in timber and a separate surface film are intentionally
    // different. Low parts of the grain hold a stronger sheen, but neither
    // detail nor Fresnel can add a film where splash and exposed rain are absent.
    float moisture = wetAndFilm.x;
    float film = wetAndFilm.y;
    float channel = film * saturate(.76f-.20f*band-.04f*pores);
    float wood = 1.f + facing*((.044f + .024f*moisture)*band + .022f*pores);
    float3 result = rgb * wood * mix(float3(1.f),float3(.60f,.65f,.69f),moisture);

    // Only the existing visible directional sun is allowed to add a glint.
    // Dry fibers broaden the reflection across the grain; the film forms a
    // tighter footprint and smooths the apparent grain-normal tilt.
    float3 delta = surface.eyeRoot.xyz-root;
    float3 eye = delta * rsqrt(max(dot(delta,delta),.000001f));
    // A water film also reflects the broad outdoor sky on an overcast day.
    // Fresnel grows at grazing incidence. No sky/emissive floor at night;
    // absorbed water stays dark after the specular film drains.
    float grazing=1.f-saturate(eye.y);
    float fresnelSky=(.024f+.37f*grazing*grazing*grazing*grazing*grazing)*
                     channel*smoothstep(0.f,.05f,eye.y);
    result=mix(result,surface.skyLight.rgb,fresnelSky);
    float sunUp = surface.sunRoot.y;
    float daylight = min(saturate(sunUp*13.f),saturate(eye.y*18.f)) * saturate(sunVisibility);
    if (daylight <= 0.f) return result;
    float3 sum = eye + surface.sunRoot.xyz;
    float3 halfVector = sum * rsqrt(max(dot(sum,sum),.000001f));
    float grooveSlope = (.045f*cos(bandPhase)*bandFade + .018f*cos(porePhase)*poreFade);
    float3 dryNormal = normalize(float3(grooveSlope,1.f,0.f));
    float3 wetNormal = normalize(float3(grooveSlope*.24f,1.f,0.f));
    float dryGlint = .047f * shipDeckGlint(halfVector,dryNormal,float2(.46f,.24f));
    float fineCoverage = max(bandFade,poreFade);
    float2 wetSpread = mix(float2(.18f,.14f),float2(.12f,.075f),fineCoverage);
    float rim = 1.f-saturate(dot(eye,halfVector));
    float fresnel = .24f + .44f*rim*rim;
    float wetGlint = fresnel * shipDeckGlint(halfVector,wetNormal,wetSpread);
    float highlight = mix(dryGlint,wetGlint,channel) * daylight * facing;
    return result + max(directSun,float3(0.f)) * highlight;
}
)MSL";

} // namespace storm_metal
