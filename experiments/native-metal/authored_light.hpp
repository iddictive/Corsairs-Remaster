#pragma once
#include <simd/simd.h>
#include <algorithm>
#include <cmath>

namespace storm_metal {
inline simd_float4 panoramaPhase(float hour,bool enabled) {
    // WEATHER supplies the visible sun OR moon; the direction's Y alone
    // would turn moonrise into a second sunrise. Evaluate the continuous
    // tropical day gate once per uniform, not once per panorama pixel.
    const float elevation=1.3780972f*std::sin((hour-5.5f)*.232710567f)-.2f;
    auto ramp=[](float a,float b,float x){
        const float t=std::clamp((x-a)/(b-a),0.f,1.f);
        return t*t*(3.f-2.f*t);
    };
    return simd_make_float4(ramp(-.26f,.20f,elevation),
        ramp(-.42f,-.02f,elevation)*(1.f-ramp(.08f,.85f,elevation)),
        1.f-ramp(-.57f,-.08f,elevation),float(enabled));
}

// One response for the photographed sky, the air field and the indirect
// illumination of hulls, decks and land. As with authored_sky.hpp, compile
// the same arithmetic as host C++ and as part of the runtime Metal library.
#define STORM_PHOTO_LIGHT \
inline float3 lightAuthoredPanorama(float4 sky,float3 d,float3 light,float4 phase,float storm) { \
    if(phase.w<.5f)return sky.xyz; \
    d.y=abs(d.y); \
    float mu=clamp(dot(d,light),-1.f,1.f); \
    float day=phase.x,lowSun=phase.y,night=phase.z; \
    float transmission=saturate(sky.w),cloud=1.f-transmission; \
    float clear=1.f-saturate(storm); \
    /* A nadir sentinel means diffuse sky without a solar disc. */ \
    float direct=clear*smoothstep(-.12f,.04f,light.y); \
    float luma=dot(sky.xyz,float3{.2126f,.7152f,.0722f}); \
    float3 headroom=1.f-sky.xyz; \
    float slant=.16f/(.16f+d.y); \
    float crossSun=1.f-mu*mu; \
    float blueAir=transmission*day*(1.f-slant)*(.40f+.60f*crossSun)*clear; \
    float3 c=sky.xyz*(1.f-blueAir*float3{.32f,.12f,.015f}); \
    c+=headroom*blueAir*float3{.0f,.018f,.060f}; \
    /* Forward scattering, g=.55. Thin edges carry more than cloud cores. */ \
    float den=max(.2025f,1.3025f-1.10f*mu); \
    float forward=.091125f*rsqrt(den)/den; \
    float veil=4.f*transmission*cloud; \
    float3 solar=mix(float3{1.f,.90f,.76f},float3{1.f,.47f,.17f},lowSun); \
    float base=cloud*(1.f-luma); \
    float rim=veil*smoothstep(.12f,.88f,luma); \
    float relief=day*(.50f+.50f*clear)*(1.f-slant); \
    c*=1.f-base*relief*float3{.29f,.20f,.105f}; \
    float silver=forward*forward; \
    float illumination=direct*(day*forward*(.13f*transmission+.34f*veil) \
                         +rim*(.14f*relief+.44f*silver*day)); \
    c+=headroom*solar*illumination; \
    float sunward=.5f+.5f*mu; \
    /* The twilight belt survives even when the sun is occluded. */ \
    float twilight=lowSun*clear*slant; \
    float belt=twilight*(.50f+.50f*transmission); \
    c+=headroom*belt*float3{.46f,.13f,.105f}; \
    c*=1.f-belt*float3{0.f,.047f,.16f}; \
    float ribbon=lowSun*slant*direct*sunward*sunward*.74f; \
    c+=headroom*ribbon*(.43f*transmission+.74f*veil)*float3{.91f,.275f,.075f}; \
    c*=1.f-ribbon*(.18f+.31f*cloud)*float3{.01f,.14f,.39f}; \
    c+=headroom*lowSun*clear*(1.f-sunward)*(.36f+.64f*slant)*transmission*float3{.051f,.012f,.075f}; \
    float moon=night*(.28f+.72f*clear)*smoothstep(-.02f,.14f,light.y); \
    float sourceSignal=smoothstep(.0f,.06f,luma); \
    float lunarColumn=night*clear*(.38f+.62f*slant)*transmission; \
    c+=headroom*sourceSignal*(lunarColumn*float3{.018f,.043f,.079f}+ \
        moon*forward*(.40f*transmission+.70f*veil)*float3{.122f,.169f,.230f}); \
    /* The storm plate can contain sunlit holes. Compress direct highlights */ \
    /* into cool diffuse skylight, equally in the dome, fog and bounce. */ \
    float ceiling=1.f-clear; \
    float grey=dot(c,float3{.2126f,.7152f,.0722f}); \
    float3 overcast=(.50f*c+.50f*grey*float3{.79f,.91f,1.03f})/(1.f+.57f*grey); \
    c=saturate(c+ceiling*(overcast-c)); \
    return c+relief*.36f*c*(1.f-c)*(2.f*luma-1.f); \
}

namespace photo {
using float3=simd_float3;
using float4=simd_float4;
using std::abs;
using std::clamp;
using std::max;
inline float dot(float3 a,float3 b){return simd_dot(a,b);}
inline float rsqrt(float x){return 1.f/std::sqrt(x);}
inline float saturate(float x){return std::clamp(x,0.f,1.f);}
inline float3 saturate(float3 v){return simd_clamp(v,0.f,1.f);}
inline float smoothstep(float a,float b,float x){
    float t=saturate((x-a)/(b-a));
    return t*t*(3.f-2.f*t);
}
inline float3 mix(float3 a,float3 b,float t){return a+(b-a)*t;}
STORM_PHOTO_LIGHT
}
#define STORM_PHOTO_STRING_(...) #__VA_ARGS__
#define STORM_PHOTO_STRING(...) STORM_PHOTO_STRING_(__VA_ARGS__)
inline constexpr const char* photoLightMSL=STORM_PHOTO_STRING(STORM_PHOTO_LIGHT);
#undef STORM_PHOTO_STRING
#undef STORM_PHOTO_STRING_
#undef STORM_PHOTO_LIGHT
}
