#pragma once
#include <simd/simd.h>

namespace storm_metal {
// First-order Lambert irradiance, already divided by pi. The GPU projects the
// displayed upper hemisphere; below it there is no invented ground emitter.
inline simd_float3 skyIrradiance(simd_float3 normal, const simd_float4* sh) {
    return simd_max(sh[0].xyz + sh[1].xyz * normal.x +
                    sh[2].xyz * normal.y + sh[3].xyz * normal.z, 0.f);
}
// Storm's RDF geometry exports zero material ambient even for opaque wood or
// stone. A tagged authored field (w > 0) uses diffuse reflectance for those
// materials, but preserves COLOR1 (including black baked occlusion) and the
// sail's authored cloth response. Other light terms are unchanged.
inline simd_float3 skyReflectance(simd_float3 ambient, simd_float3 diffuse, bool fromColor,
                                  const simd_float4* sh) {
    return sh[0].w>0.f && !fromColor && ambient.x==0.f && ambient.y==0.f && ambient.z==0.f ? diffuse : ambient;
}
inline const char* skyIrradianceMSL = R"MSL(
float3 skyReflectance(float3 ambient,float3 diffuse,bool fromColor,constant float4* sh) {
    return sh[0].w>0.f && !fromColor && all(ambient==float3(0.f)) ? diffuse : ambient;
}
float3 skyIrradiance(float3 normal, constant float4* sh) {
    return max(sh[0].rgb + sh[1].rgb * normal.x +
               sh[2].rgb * normal.y + sh[3].rgb * normal.z, 0.f);
}
)MSL";
}
