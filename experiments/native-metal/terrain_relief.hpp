#pragma once

#include "anti_tiling_policy.hpp"
#include "rockk2_stochastic.hpp"

namespace storm_metal {

// Full black-to-white height in world metres, not a screen-space contrast
// multiplier. Island rock tiles span hundreds of metres; the Porto Bello
// rockK3 spans tens, fort masonry ~15 and plantation paving ~2.
inline float terrainReliefHeight(std::string_view label) {
    const auto name = anti_tiling::basename(label);
    using anti_tiling::matchesAuthoredTexture;
    for (auto alias : rockk2::aliases)
        if (matchesAuthoredTexture(name, alias)) return .86f;
    for (auto rock : {"rockK1.tga", "rockK1a.tga", "rockK2.tga", "rockK4.tga",
                      "rockK5.tga", "rockSh1.tga"})
        if (matchesAuthoredTexture(name, rock)) return .36f;
    if (matchesAuthoredTexture(name, "rockK3.tga")) return .058f;
    for (auto stone : {"fortstone1.tga", "pierStone1.tga", "town_cob.tga", "cobbleM1.tga"})
        if (matchesAuthoredTexture(name, stone)) return .023f;
    if (matchesAuthoredTexture(name, "floorU3.tga")) return .007f;
    return 0.f;
}

inline constexpr const char *terrainReliefMSL = R"MSL(
// Reconstruct the surface gradient from the filtered diffuse sample itself.
// It already includes the authored UV orientation, mip and stochastic blends.
float3 terrainRelight(float3 lit, float3 direct, float visibility, float3 normal,
                      float3 local, float4x4 world, float depth, float3 diffuse, float4 sun) {
    float height = dot(diffuse, float3(.2126f,.7152f,.0722f)) * sun.w;
    float2 dh = float2(dfdx(height), dfdy(height));
    float3 dx = dfdx(local), dy = dfdy(local);
    // Take all quad derivatives before any nonuniform early exit. Larger
    // cliff features remain legible farther away than small paving joints.
    float reach = 32.f + 1500.f * sun.w;
    if (depth >= reach || visibility <= 0.f || !any(direct > 0.f)) return lit;
    float3 N = normal * rsqrt(max(dot(normal,normal), 1.e-8f));
    float base = dot(N,sun.xyz) - .04f;
    if (base <= 0.f) return lit;
    float3 px = (world * float4(dx,0.f)).xyz;
    float3 py = (world * float4(dy,0.f)).xyz;
    float3 rx = cross(py,N), ry = cross(N,px);
    float det = dot(px,rx);
    // Dampen the inverse at nearly collinear footprints or when the smooth
    // normal lies in the face plane. Preserve the sign on mirrored islands.
    float inverse = det / max(1.e-20f,det*det + .0016f*dot(px,px)*dot(py,py));
    float3 slope = (dh.x*rx + dh.y*ry) * inverse;
    // Bound steep albedo edges smoothly; a painted seam is not a cliff.
    slope *= rsqrt(1.f + 5.f*dot(slope,slope));
    float3 detail = normalize(N - slope);
    float bumped = max(0.f,dot(detail,sun.xyz) - .04f);
    // Replace only the visible direct response, never ambient or local lamps.
    // Regularise the ratio near the terminator where vertex lighting vanishes.
    float fade = 1.f - smoothstep(.35f*reach,reach,depth);
    float change = (bumped - base) / max(base,.20f);
    return max(float3(0.f),lit + min(lit,direct*visibility) * (change*fade));
}
)MSL";

} // namespace storm_metal
