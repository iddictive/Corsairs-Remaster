#pragma once
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <cmath>

namespace storm_metal {
// Native weather density spans 5e-6 (clear) to 45e-6 (rain). At 10 km
// the green channel transmits ~65% and ~6% respectively.
inline float marineAerosol(float density) {
    return std::isfinite(density)&&density>0.f ? density*6.f : 0.f;
}

// World up in camera space, then eye altitude above mean sea level.
inline simd_float4 airEye(const simd_float4x4& inverseView,simd_float3 origin) {
    return {inverseView.columns[0].y,inverseView.columns[1].y,inverseView.columns[2].y,
            inverseView.columns[3].y-origin.y};
}

struct SkyFogDraw {
    simd_float4x4 worldFromClip;
    simd_float4 viewport;
    simd_float4 options; // X: field; Y: veil; Z: volume; W: 0 straight, 1 additive, 2 premultiplied.
    simd_float4x4 volumeClipFromWorld;
    simd_float4 volumeCameraRange;
    simd_float4 volumeAngles;
    simd_float4 depthConvention; // x: 1 for reverse-Z, 0 for forward-Z
};

inline SkyFogDraw makeSkyFogDraw(simd_float4x4 worldFromClip, simd_float4 viewport,
                               bool current, bool veil = false, bool reverseZ = false) {
    const float determinant = simd_determinant(worldFromClip);
    return {worldFromClip, viewport,
            {float(current && std::isfinite(determinant) && std::abs(determinant)>1.e-12f &&
                   viewport.z>0.f && viewport.w>0.f), float(veil), 0, 0}, {}, {}, {}, {float(reverseZ),0,0,0}};
}

inline const char* skyFogMSL=R"MSL(
#include <metal_stdlib>
using namespace metal;
struct SkyFogDraw {float4x4 worldFromClip;float4 viewport,options;float4x4 volumeClipFromWorld;float4 volumeCameraRange,volumeAngles,depthConvention;};
constant float3 molecularExtinction=float3(5.8e-6f,13.5e-6f,33.1e-6f);
// Integrate the sea-spray profile (1+h/H)^-2 along the view segment.
// The mean is the product of the reciprocal endpoint factors, even
// on horizontal rays. Rain leaves a deeper, well-mixed component.
float marineColumn(float aerosol,float eyeY,float endY) {
    float rain=saturate((aerosol-30.e-6f)/240.e-6f);
    float H=mix(200.f,420.f,rain);
    float marine=(H*H)/((H+max(eyeY,0.f))*(H+max(endY,0.f)));
    return aerosol*mix(marine,1.f,mix(.40f,.75f,rain));
}
// Outdoor exponential modes carry inverse focal lengths in the otherwise
// unused start/end slots. Shadow replay consumes the same radial path.
float3 airTransmission(float4 fog,float z,float2 pixel,float4 viewport,float4 eye) {
    if(fog.w==0.f)return float3(1.f);
    if(fog.w==3.f)return float3(saturate((fog.y-z)/max(.0001f,fog.y-fog.x)));
    float3 extinction=molecularExtinction;
    if(fog.w<0.f){
        float2 slope=((pixel-viewport.xy)/viewport.zw*2.f-1.f)*fog.xy;
        float endY=eye.w+z*dot(float3(slope.x,-slope.y,1.f),eye.xyz);
        extinction+=marineColumn(fog.z,eye.w,endY);
        z*=sqrt(1.f+dot(slope,slope));
    }else{
        float storm=smoothstep(.0001f,.02f,fog.z);
        extinction=extinction*.45f+fog.z*mix(.45f,1.f,storm);
    }
    float3 tau=extinction*z;
    return exp(abs(fog.w)==2.f?-tau*tau:-tau);
}
float3 throughAir(float3 color,float3 air,float3 transmission,float mode) {
    // Approximate linear-light transport in scene gamma, as for water.
    if(mode<0.f)return sqrt(max(mix(air*air,color*color,transmission),0.f));
    return mix(air,color,transmission);
}
// A fixed world-direction lattice, with continuous extra resolution near the
// thin ground-fog layer. Both the producer and receiver use this same mapping.
float skyLocalTheta(float elevation){return sinh((elevation*2.f-1.f)*7.f)/sinh(7.f)*1.57079632679f;}
float skyLocalElevation(float theta){return .5f+.5f*asinh(theta*sinh(7.f)/1.57079632679f)/7.f;}
float4 skyLocalMedium(float3 pixel,constant SkyFogDraw&draw,texture3d<float>volume){
    if(draw.options.z<.5f||draw.options.x<.5f)return float4(0,0,0,1);
    // The sky veil is a background mask, not an atmospheric endpoint at the
    // radius of its mesh. Match the sky's full view-ray transport at its edge.
    float farDepth=draw.depthConvention.x>.5f?0.f:1.f;
    if(draw.options.y>.5f)pixel.z=farDepth;
    float2 uv=(pixel.xy-draw.viewport.xy)/draw.viewport.zw;
    if(any(uv<0)||any(uv>1))return float4(0,0,0,1);
    float4 near=draw.worldFromClip*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,1.f-farDepth,1);
    float4 far=draw.worldFromClip*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,farDepth,1);
    float3 ray=normalize(far.xyz*near.w-near.xyz*far.w);
    float4 p=draw.worldFromClip*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,pixel.z,1);
    if(abs(p.w)<1.e-8f && pixel.z!=farDepth)return float4(0,0,0,1);
    float3 world=p.xyz/(abs(p.w)<1.e-8f?1.f:p.w);
    float azimuth=atan2(ray.z,ray.x);
    float column=fmod(azimuth-draw.volumeAngles.x+12.56637061436f,6.28318530718f)/draw.volumeAngles.y;
    float maxCol=max(1.f,draw.volumeAngles.z-1.f);
    if(column>maxCol)return float4(0,0,0,1);
    float edgeFade=smoothstep(0.f,min(4.f,maxCol*.15f),column)*smoothstep(0.f,min(4.f,maxCol*.15f),maxCol-column);
    float theta=asin(clamp(ray.y,-1.f,1.f));
    float elevation=skyLocalElevation(theta);
    float2 screen=float2((column+.5f)/float(volume.get_width()),(elevation*float(volume.get_height()-1)+.5f)/float(volume.get_height()));
    float distance=pixel.z==farDepth?draw.volumeCameraRange.w:length(world-draw.volumeCameraRange.xyz);
    float z=clamp(log(1.f+distance/8.f)/log(1.f+draw.volumeCameraRange.w/8.f),0.f,1.f);
    // Slice zero is the camera (identity transport). Prefix endpoints occupy
    // the other slices; map endpoints to texel centres, not texture edges.
    constexpr sampler s(coord::normalized,address::clamp_to_edge,filter::linear);
    float slices=float(volume.get_depth()-1);
    float4 med=volume.sample(s,float3(screen,(z*slices+.5f)/float(volume.get_depth())),level(0));
    return mix(float4(0,0,0,1),med,edgeFade);
}
float4 skyLocalComposite(float4 value,float3 pixel,constant SkyFogDraw&draw,texture3d<float>volume,bool additive=false){
    float4 medium=skyLocalMedium(pixel,draw,volume);
    float scatterWeight=draw.options.w>1.5f?value.a:1.f;
    value.rgb=value.rgb*medium.a+((additive||(draw.options.w>.5f&&draw.options.w<1.5f))?float3(0):medium.rgb*scatterWeight);
    return value;
}
// Foreground haze uses the shared atmospheric field. Water may include its
// twilight scattering; actual cloud reflections belong to the reflection cube.
float3 skyFogDirectionColor(float3 ray,float3 authored,constant SkyFogDraw&draw,texture2d<float> environment,bool includeGlow=false) {
    if(draw.options.x<.5f)return authored;
    // Diamond bearing, signed root of altitude. The inverse in the two
    // producers removes atan2 and asin from every sea, land and shadow tap.
    float x=ray.x/max(abs(ray.x)+abs(ray.z),1.e-8f);
    float2 skyUV=.5f+float2(copysign(.25f*(1.f-x),ray.z),
                            copysign(.5f*sqrt(abs(ray.y)),ray.y));
    constexpr sampler s(coord::normalized,s_address::repeat,t_address::clamp_to_edge,filter::linear);
    float4 sample=environment.sample(s,skyUV,level(0));
    float3 lit=sample.rgb+float3(1.f,.25f,.055f)*sample.a;
    if(draw.options.y>.5f||includeGlow)return lit;
    return sample.rgb;
}
float3 skyFogColor(float2 pixel,float3 authored,constant SkyFogDraw&draw,texture2d<float> environment,bool includeGlow=false,float lowerToHorizon=0.f) {
    if(draw.options.x<.5f)return authored;
    float2 uv=(pixel-draw.viewport.xy)/draw.viewport.zw;
    float farDepth=draw.depthConvention.x>.5f?0.f:1.f;
    float4 a=draw.worldFromClip*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,1.f-farDepth,1);
    float4 b=draw.worldFromClip*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,farDepth,1);
    float3 ray=normalize(b.xyz*a.w-a.xyz*b.w);
    // Direction lookup uses Y (sine elevation) and XZ azimuth separately.
    // Do not renormalize: even a steep downward ray retains its bearing.
    ray.y-=min(ray.y,0.f)*lowerToHorizon;
    return skyFogDirectionColor(ray,authored,draw,environment,includeGlow);
}
)MSL";
}
