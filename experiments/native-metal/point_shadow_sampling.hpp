#pragma once
namespace storm_metal::point_shadow {
inline constexpr const char* SamplingMSL = R"MSL(
#include <metal_stdlib>
using namespace metal;
// Lamp strength is incident energy, not display brightness. The range
// window only tapers the tail; the finite source core bounds close-ups.
float localIrradiance(float d2,float range,float3 falloff) {
 float edge=saturate(1.f-d2/(range*range));
 return edge*edge/max(.0001f,falloff.x+falloff.y*sqrt(d2)+falloff.z*d2);
}
float3 lanternIrradiance(float4 color,float cosine,float attenuation,float visibility) {
 // The local return survives when the direct ray is occluded.
 return color.rgb*color.rgb*((cosine*visibility+color.w)*attenuation);
}
float samplePoint(depthcube<float> map,float3 ray,float receiverMajor,float far,float radius) {
 constexpr sampler comparison(coord::normalized,address::clamp_to_edge,filter::linear,compare_func::less_equal);
 float3 direction=ray/max(receiverMajor,.00001f),a=abs(direction);
 float3 u=a.x>=a.y&&a.x>=a.z?float3(0,0,1):float3(1,0,0);
 float3 v=a.y>a.x&&a.y>=a.z?float3(0,0,1):float3(0,1,0);
 float step=2.f*radius/float(map.get_width());
 float depth=far/(far-.1f)-(.1f*far/(far-.1f))/receiverMajor-.0012f;
 float visibility=0.f;
 for(uint i=0;i<4;i++) {
  float2 offset=float2(i&1u? .5f:-.5f,i&2u? .5f:-.5f)*step;
  visibility+=map.sample_compare(comparison,normalize(direction+u*offset.x+v*offset.y),depth);
 }
 return visibility*.25f;
}
)MSL";
}
