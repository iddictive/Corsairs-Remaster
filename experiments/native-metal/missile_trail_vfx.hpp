#pragma once
// Standalone Objective-C++ Metal missile VFX. No game state is read here.
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "frame_arena.hpp"
#include "effect_lighting.hpp"

namespace storm_metal {
enum class MissileVfxType { Kinzhal, Kalibr, Interceptor, Shtorm, Fragment, OreshnikCarrier, OreshnikReentry, Patriot = 7, KalibrEject = 8, ShockCone = 9, WaterSplash = 10 };

// Matched by the Metal shader; all positions are absolute world coordinates.
struct MissileVfxSprite { simd_float4 positionSize, axisLength, params, color, bend{}; };
struct MissileVfxView { simd_float4x4 vp; simd_float4 eye, right, up, viewport; };
static_assert(sizeof(MissileVfxSprite)==80);

// Arcade art controls, driven by existing rendered speed and ignition age.
// No trajectory, collision, audio, or physics data is changed.
struct MissileJetLook { float length, opacity, formation; };
inline MissileJetLook missileJetLook(float speed, float age)
{
    const auto ease = [](float x) { x=std::clamp(x,0.f,1.f); return x*x*(3.f-2.f*x); };
    const float drive = ease((speed-40.f)/620.f);
    const float rise = ease(age/.48f);
    return {.55f+.45f*drive*rise, .68f+.32f*rise, drive*rise};
}

static const char *missileVfxMSL=R"MSL(
#include <metal_stdlib>
using namespace metal;
struct S { float4 positionSize, axisLength, params, color, bend; };
struct V { float4x4 vp; float4 eye, right, up, viewport; };
struct O { float4 p [[position]]; float2 uv, bend; float4 params, color; float axial, mach; float3 wpos, wnorm; };
float missile_hash(float2 p) { return fract(sin(dot(p,float2(127.1,311.7)))*43758.5453); }
float missile_noise(float2 p) { float2 a=floor(p),f=fract(p); f=f*f*(3.-2.*f); return mix(mix(missile_hash(a),missile_hash(a+float2(1,0)),f.x),mix(missile_hash(a+float2(0,1)),missile_hash(a+1.),f.x),f.y); }
vertex O missile_vfx_vs(uint v [[vertex_id]], uint i [[instance_id]], constant V& view [[buffer(0)]], device const S* s [[buffer(1)]]) {
 constexpr float2 q[6]={float2(-1,-1),float2(1,-1),float2(1,1),float2(-1,-1),float2(1,1),float2(-1,1)};
 S a=s[i];
 if(a.params.z>3.5) {
  // A closed, camera-independent shell: 16 triangles share an apex and
  // form one surface around the direction of flight.
  float3 axis=normalize(a.axisLength.xyz);
  float3 ref=abs(axis.y)<.9 ? float3(0,1,0) : float3(1,0,0);
  float3 right=normalize(cross(axis,ref)), up=cross(right,axis);
  uint sector=v/3, corner=v%3;
  float angle=6.28318530718*(float(sector)+(corner==2 ? 1. : 0.))/16.;
  float3 radial=right*cos(angle)+up*sin(angle);
  float along=corner==0 ? 1. : 0.;
  float3 world=a.positionSize.xyz+axis*a.axisLength.w*(2.*along-1.)+radial*a.positionSize.w*(1.-along);
  float3 normal=normalize(radial+axis*(a.positionSize.w/max(2.*a.axisLength.w,.001)));
  float3 sight=normalize(view.eye.xyz-world);
  float fresnel=pow(clamp(1.-abs(dot(normal,sight)),0.,1.),2.0);
  O o; o.p=view.vp*float4(world,1); o.uv=float2(angle/6.28318530718,along); o.bend=float2(0.); o.params=a.params; o.color=a.color; o.axial=fresnel; o.mach=a.bend.w; o.wpos=world; o.wnorm=normal; return o;
 }
 float2 xy=q[v]; float3 r=view.right.xyz, u=view.up.xyz; float bend=0., expansion=1., axial=0.; float3 faceUp=float3(0.);
 if(a.params.z>.5 && a.params.z<1.5 && a.params.y>=9.5) {
  u=normalize(a.axisLength.xyz);
  float3 ref=abs(u.y)<.9 ? float3(0,1,0) : float3(1,0,0);
  float3 r0=normalize(cross(u,ref)), f0=cross(r0,u);
  float ang=(a.params.y-10.)*1.04719755;
  r=r0*cos(ang)+f0*sin(ang);
  float3 nrm=normalize(cross(u,r));
  float3 toEye=view.eye.xyz-a.positionSize.xyz;
  float3 sight=dot(toEye,toEye)>1e-8 ? normalize(toEye) : normalize(cross(view.right.xyz,view.up.xyz));
  axial=smoothstep(.08,.45,abs(dot(nrm,sight)));
  bend=clamp(dot(a.bend.xyz,r)*a.axisLength.w/max(a.positionSize.w,.01),-1.5,1.5);
  expansion=1.+abs(bend);
  r*=expansion;
  float4 center=view.vp*float4(a.positionSize.xyz,1.);
  float4 edge=view.vp*float4(a.positionSize.xyz+r*a.positionSize.w,1.);
  if(center.w>1e-4 && edge.w>1e-4) {
   float halfPixels=length((edge.xy/edge.w-center.xy/center.w)*view.viewport.zw*.5);
   r*=clamp(1.5/max(halfPixels,1e-4),1.,4.);
  }
 } else if((a.params.z>0.5 && a.params.z<1.5) || a.params.z>2.5) {
  u=normalize(a.axisLength.xyz); float3 toEye=view.eye.xyz-a.positionSize.xyz;
  float3 sight=dot(toEye,toEye)>1e-8 ? normalize(toEye) : normalize(cross(view.right.xyz,view.up.xyz));
  r=cross(u,sight);
  if(dot(r,r)<1e-8) {
   r=view.right.xyz-sight*dot(view.right.xyz,sight);
   if(dot(r,r)<1e-8) r=view.up.xyz-sight*dot(view.up.xyz,sight);
  }
  r=normalize(r);
  if(a.params.z<1.5 || a.params.z>2.5) {
   axial=smoothstep(.80,.98,abs(dot(u,sight)));
   faceUp=normalize(cross(sight,r));
   if(dot(faceUp,u)<0.) faceUp=-faceUp;
  }
  if(a.params.z>.5 && a.params.z<1.5) { bend=0.; expansion=1.; }
  // Bounded screen-space readability for distant hot reentry streaks without
  // foreshortening blow-up or multi-decametre pale screen-space bloating.
  float4 center=view.vp*float4(a.positionSize.xyz,1.);
  float4 edge=view.vp*float4(a.positionSize.xyz+r*a.positionSize.w,1.);
  if(a.params.z>2.5 && a.params.z<3.5 && center.w>1e-4 && edge.w>1e-4) {
   float halfWidth=length((edge.xy/edge.w-center.xy/center.w)*view.viewport.zw*.5);
   float unforeshortenedHalfLen=halfWidth*(a.axisLength.w/max(a.positionSize.w,1e-4));
   float hotBoost=mix(1.0,2.2,clamp(a.params.y,0.,1.));
   float wScale=clamp((3.2*hotBoost)/max(halfWidth,1e-4),1.,14.);
   float lScale=clamp((7.5*hotBoost)/max(unforeshortenedHalfLen,1e-4),1.,14.);
   r*=wScale;
   a.positionSize.xyz+=u*a.axisLength.w*.6*(1.-lScale);
   u*=lScale;
  } else if(a.params.z<1.5 && center.w>1e-4 && edge.w>1e-4) {
   float halfPixels=length((edge.xy/edge.w-center.xy/center.w)*view.viewport.zw*.5);
   r*=clamp(1.5/max(halfPixels,1e-4),1.,4.);
  }
 }
 if(a.params.z<.5) {
  float angle=a.params.w+a.params.x*.12; float c=cos(angle),s=sin(angle); float3 old=r; r=old*c+u*s; u=u*c-old*s;
  // Project the emitted segment onto the camera plane, then elongate the
  // billboard along that axis. This closes gaps without connecting emitters.
  float3 along=view.right.xyz*dot(a.axisLength.xyz,view.right.xyz)+view.up.xyz*dot(a.axisLength.xyz,view.up.xyz);
  float amount=length(along); if(amount>1e-4) { along/=amount; r+=along*dot(r,along)*amount; u+=along*dot(u,along)*amount; }
 }
 // Retain the side silhouette and its world-space center, but give an
 // end-on view a finite circular cross-section instead of an edge-on quad.
 float3 span=(a.params.z>.5 && a.params.z<1.5 && a.params.y>=9.5) ? (u*a.axisLength.w) : mix(u*a.axisLength.w,faceUp*a.positionSize.w,axial);
 float3 world=a.positionSize.xyz+r*xy.x*a.positionSize.w+span*xy.y;
 O o; o.p=view.vp*float4(world,1); o.uv=xy*.5+.5; o.bend=float2(bend,expansion); o.params=a.params; o.color=a.color; o.axial=axial; o.mach=a.bend.w; o.wpos=0.; o.wnorm=0.; return o;
}
fragment float4 missile_vfx_fs(O i [[stage_in]], constant V& view [[buffer(0)]], texture2d<float> smoke [[texture(0)]]) {
 if(i.params.z<.5) {
  constexpr sampler sm(coord::normalized,address::clamp_to_edge,filter::linear);
  float variation=fract(sin(i.params.w*37.73)*43758.5453);
  float progress=clamp(i.params.x/i.params.y,0.,1.);
  // Eight-second puffs traverse only ~50 frames: nearest-frame playback
  // visibly steps at ~6 Hz even when the scene and particle motion are smooth.
  // Blend premultiplied RGBA before deriving density; never blend atlas UVs.
  float frame=clamp(mix(variation*12.,58.+variation*5.,progress)+variation,0.,63.);
  float n=floor(frame),next=min(63.,n+1.);
  float2 cell=float2(fmod(n,8.),floor(n/8.)),nextCell=float2(fmod(next,8.),floor(next/8.));
  float2 texel=1./float2(smoke.get_width(),smoke.get_height());
  float2 p=float2(i.uv.x,1.-i.uv.y);
  float2 uv=clamp((cell+p)/8.,cell/8.+texel*.51,(cell+1.)/8.-texel*.51);
  float2 nextUV=clamp((nextCell+p)/8.,nextCell/8.+texel*.51,(nextCell+1.)/8.-texel*.51);
  float4 a=mix(smoke.sample(sm,uv),smoke.sample(sm,nextUV),fract(frame));
  float fade=smoothstep(0.,.06,i.params.x)*pow(1.-smoothstep(.28,1.,progress),1.45);
  // The atlas is premultiplied dark smoke. Preserve its density and texture
  // while lighting it with the exhaust's material instead of multiplying black.
  float detail=clamp(dot(a.rgb,float3(.2126,.7152,.0722))/max(a.a,.001),0.,1.);
  float alpha=a.a*i.color.a*fade;
  return float4(i.color.rgb*(.68+.32*detail)*alpha,alpha);
 }
 float2 p=i.uv*2.-1.;
 if(i.params.z>3.5) {
  // Sharp leading shock front / Prandtl-Glauert condensation shell: crisp forward lip,
  // hollow interior via rim Fresnel, and turbulent trailing breakup.
  float3 sight=normalize(view.eye.xyz-i.wpos);
  float3 nrm=length(i.wnorm)>1e-4 ? normalize(i.wnorm) : sight;
  float fresnel=pow(clamp(1.-abs(dot(nrm,sight)),0.,1.),2.8);
  float angle=i.uv.x*6.28318530718;
  float ripple=missile_noise(float2(cos(angle)*3.2+i.uv.y*11.-i.params.w*1.6, sin(angle)*3.2+i.params.w*.6));
  float frontLip=smoothstep(0.01,0.12,i.uv.y)*(1.-smoothstep(0.14,0.68,i.uv.y));
  float thinEdge=pow(clamp(1.-abs(i.uv.y-.16)*3.2,0.,1.),2.0);
  float tailBreakup=mix(.45,1.15,ripple);
  float alpha=clamp(((.05+.95*fresnel)*frontLip*tailBreakup + thinEdge*(.22+.55*fresnel)),0.,1.)*i.color.a;
  return float4(i.color.rgb*alpha,alpha);
 }
 if(i.params.z>2.5) {
  // One connected luminous head and short wake, with a soft irregular edge.
  float t=i.uv.y;
  float n=missile_noise(float2(t*9.-i.params.w*1.4,p.x*2.+i.params.w*.19));
  float width=mix(.08,.32,smoothstep(.12,.82,t))*(.78+.42*n);
  float wake=(1.-smoothstep(width*.35,width*1.35,abs(p.x+(n-.5)*.07)))*smoothstep(.08,.55,t)*(1.-smoothstep(.88,1.,t));
  float2 h=float2(p.x/(.49+.12*i.params.x),(t-.80)/(.19+.06*i.params.x));
  float head=1.-smoothstep(.32,1.1,length(h)+(n-.5)*.16);
  float alpha=clamp(max(wake*.72,head),0.,1.)*i.color.a;
  float endGlow=(1.-smoothstep(.12,.96,length(p)))*i.color.a;
  alpha=mix(alpha,endGlow,i.axial);
  float edgeWarm=i.params.y*.16*(1.-head*.8);
  float3 tint=mix(i.color.rgb,float3(1.,.60,.24),edgeWarm);
  // Extra incandescent core brightness for genuinely white-hot reentry bodies.
  float coreBoost=clamp(head,0.,1.)*clamp(i.params.y,0.,1.);
  tint=mix(tint,float3(1.42,1.28,1.04),coreBoost*.60);
  return float4(tint*alpha,alpha);
 }
 if(i.params.z>1.5) { float r=length(p); float a=(1.-smoothstep(.12,1.,r))*i.color.a; return float4(mix(i.color.rgb,float3(1.,.95,.78),1.-smoothstep(0.,.45,r))*a,a); }
 // Motor only. The nozzle is at along=1; the supersonic jet forms standing
 // Mach shock diamonds before cooling and tapering downstream.
 float along=(p.y+1.)*.5;
 float downstream=1.-along;
 float machVal=max(i.mach,.5);
 float machFactor=smoothstep(.85,1.50,machVal);
 float shockFreq=mix(8.0,3.6,clamp((machVal-1.)/4.5,0.,1.));
 float flowRate=1.2+.55*clamp(machVal-1.,0.,4.);
 float noise=missile_noise(float2(p.x*3.6,downstream*11.-i.params.w*5.2*flowRate));
 float fine=missile_noise(float2(p.x*6.8+noise,downstream*20.-i.params.w*7.4*flowRate));
 float build=smoothstep(downstream-.08,downstream+.08,i.params.x)*smoothstep(.08,.34,i.params.x);
 float shockPos=downstream*shockFreq;
 float cellFrac=fract(shockPos);
 float cellFade=(1.-smoothstep(.06,.82,downstream))*build*machFactor;
 float nozzleProfile=mix(.24,.39,smoothstep(0.,.10,downstream))*(1.-.78*smoothstep(.18,1.,downstream));
 float pinch=1.-.18*cellFade*pow(sin(cellFrac*3.14159265),1.3);
 float width=nozzleProfile*pinch*mix(1.,.82+.34*noise,smoothstep(.12,.95,downstream));
 float x=abs(p.x+(noise-.5)*.06*downstream);
 float body=pow(clamp(1.-smoothstep(width*.22,width,x),0.,1.),1.35);
 float core=pow(clamp(1.-smoothstep(width*.04,width*.38,x),0.,1.),1.25);
 float ends=smoothstep(0.,.42,along)*smoothstep(0.,.035,downstream+.02);
 float axialDist=abs(cellFrac-.5)*2.;
 float radialDist=x/max(width*.55,.015);
 float diamonds=(1.-smoothstep(.16,.88,axialDist+radialDist*.82))*cellFade;
 float glow=clamp(core*(.58+.42*along)+diamonds*.75,0.,1.);
 float variation=mix(1.,.72+.42*fine,smoothstep(.08,.90,downstream));
 float alpha=body*ends*i.color.a*variation*(.48+.52*core);
 float3 outer=i.color.rgb*mix(.42,1.05,along);
 float radius=length(i.uv*2.-1.);
 float endBody=1.-smoothstep(.42,.88,radius);
 float endCore=1.-smoothstep(.10,.48,radius);
 float endAlpha=endBody*i.color.a*variation*(.55+.45*endCore);
 float3 hotCore=mix(float3(1.,.94,.80),float3(.88,.96,1.),clamp((machVal-1.4)/3.5,0.,1.)*.45);
 float3 sideColor=mix(outer,hotCore,glow);
 float3 endColor=mix(i.color.rgb*.8,hotCore,endCore*.85);
 float3 premul=mix(sideColor*alpha,endColor*endAlpha,i.axial);
 return float4(premul,mix(alpha,endAlpha,i.axial));
}
)MSL";

class MissileTrailVfx {
    struct Puff { simd_float3 origin, drift, axis; double birth; float life, size, seed; float density=1.f; MissileVfxType type; };
    struct RetiringPuff { Puff puff; double retired; size_t slot; };
    struct Flash { simd_float3 position; double birth; MissileVfxType type; };
    // Nine one-second cohorts cover the maximum eight-second lifetime,
    // including both partially occupied end seconds.
    static constexpr size_t cohortCount=9, cohortCapacity=2048, capacity=cohortCount*cohortCapacity, maxHeads=4096;
    static constexpr size_t spatialHashSize=2048;
    struct SpatialEntry { uint64_t key=0; uint32_t slot=0; int64_t second=INT64_MIN; };
    struct Cohort { int64_t second=INT64_MIN; uint64_t seen=0; size_t count=0; };
    std::array<Puff,capacity> puffs{}; std::array<Cohort,cohortCount> cohorts{}; size_t count=0;
    std::array<SpatialEntry,spatialHashSize> spatialGrid{};
    static constexpr size_t retirementCapacity=1024;
    static constexpr float retirementDuration=.25f;
    std::array<RetiringPuff,retirementCapacity> retiring{}; size_t retireNext=0, retireCount=0;
    std::array<MissileVfxSprite,maxHeads> heads{}; size_t headCount=0, secondaryCount=0, shockCount=0;
    static constexpr size_t maxSecondaryHeads=2048, maxShockHeads=160;
    bool canAddSecondary() const { return headCount<maxHeads && secondaryCount<maxSecondaryHeads; }
    std::array<Flash,512> flashes{}; size_t flashNext=0, flashCount=0;
    struct SortKey { float distSq; uint32_t index; };
    std::vector<MissileVfxSprite> sprites{};
    std::vector<float> spriteDistSq{};
    std::vector<SortKey> sortKeys{};
    std::vector<MissileVfxSprite> sortedSprites{};
    double lastEmission=-100.0;
    double clock=0, reentryClock=0; uint32_t serial=1;
    id<MTLDevice> owner=nil; id<MTLLibrary> library=nil; id<MTLRenderPipelineState> pipeline=nil;
    id<MTLDepthStencilState> depthStates[2]={nil,nil}; MTLPixelFormat colorFormat=MTLPixelFormatInvalid, depthFormat=MTLPixelFormatInvalid;
    static bool finite(simd_float3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
    uint32_t randomBits() { serial^=serial<<13; serial^=serial>>17; serial^=serial<<5; return serial; }
    float random() { return float(randomBits()&65535)/65535.f; }
    static float coalesceCellSize(MissileVfxType type) {
        switch(type) {
            case MissileVfxType::KalibrEject:
            case MissileVfxType::Fragment:
            case MissileVfxType::Interceptor: return 1.8f;
            case MissileVfxType::WaterSplash: return 2.2f;
            case MissileVfxType::Kalibr:
            case MissileVfxType::Patriot: return 2.6f;
            default: return 3.8f;
        }
    }
    static uint64_t spatialKey(simd_float3 pos, MissileVfxType type) {
        const float invCell=1.f/coalesceCellSize(type);
        const int64_t cx=static_cast<int64_t>(std::floor(pos.x*invCell));
        const int64_t cy=static_cast<int64_t>(std::floor(pos.y*invCell));
        const int64_t cz=static_cast<int64_t>(std::floor(pos.z*invCell));
        uint64_t h=uint64_t(cx)*0x9e3779b97f4a7c15ull ^ uint64_t(cy)*0xbf58476d1ce4e5b9ull ^
                   uint64_t(cz)*0x94d049bb133111ebull ^ (uint64_t(type)<<56);
        h^=h>>30; h*=0xbf58476d1ce4e5b9ull; h^=h>>27; h*=0x94d049bb133111ebull; h^=h>>31;
        return h?h:1ull;
    }
    void store(const Puff &p) {
        if(clock-p.birth>=8.0) return;
        const int64_t second=static_cast<int64_t>(std::floor(p.birth));
        const size_t bucket=size_t((second%int64_t(cohortCount)+int64_t(cohortCount))%int64_t(cohortCount));
        auto &cohort=cohorts[bucket];
        if(cohort.second!=second) {
            if(cohort.second>second) return;
            count-=cohort.count; cohort={second,0,0};
        }
        // O(1) spatial coalescence: when salvos emit overlapping puffs into the
        // same 3D cell within the same age cohort, fold mass into the existing
        // puff (smooth radius growth + saturating optical density) instead of
        // stacking redundant billboards and burning GPU fillrate.
        const uint64_t key=spatialKey(p.origin,p.type);
        auto &cell=spatialGrid[key&(spatialHashSize-1)];
        if(cell.second==second && cell.key==key && cell.slot<capacity) {
            const size_t existingBucket=cell.slot/cohortCapacity;
            const size_t existingIndex=cell.slot%cohortCapacity;
            if(existingBucket==bucket && existingIndex<cohort.count) {
                auto &existing=puffs[cell.slot];
                if(existing.type==p.type && std::abs(existing.birth-p.birth)<0.85) {
                    const float mergeRadius=(existing.size+p.size)*0.45f;
                    const simd_float3 d=p.origin-existing.origin;
                    if(simd_dot(d,d)<=mergeRadius*mergeRadius) {
                        const float maxSize = (p.type == MissileVfxType::WaterSplash) ? (p.size * 1.55f) : std::min(p.size*1.55f,7.5f);
                        if(existing.size<maxSize) existing.size+=(maxSize-existing.size)*0.15f;
                        existing.density=std::min(1.85f,existing.density+(1.85f-existing.density)*0.22f);
                        existing.origin=existing.origin*0.86f+p.origin*0.14f;
                        existing.drift=existing.drift*0.86f+p.drift*0.14f;
                        existing.life=std::min(7.9f,std::max(existing.life,p.life+float(std::max(0.0,p.birth-existing.birth))*0.35f));
                        return;
                    }
                }
            }
        }
        // Reservoir sampling shares each second's fixed budget across all
        // emitters. A burst cannot evict smoke from a different age cohort.
        ++cohort.seen;
        size_t index;
        if(cohort.count<cohortCapacity) { index=cohort.count++; ++count; }
        else {
            const uint64_t choice=(uint64_t(randomBits())*cohort.seen)>>32;
            if(choice>=cohortCapacity) return;
            index=size_t(choice);
        }
        const size_t slot=bucket*cohortCapacity+index;
        if(cohort.seen>cohortCapacity && clock-puffs[slot].birth<puffs[slot].life) {
            retiring[retireNext]={puffs[slot],clock,slot};
            retireNext=(retireNext+1)%retirementCapacity;
            retireCount=std::min(retirementCapacity,retireCount+1);
        }
        puffs[slot]=p;
        cell={key,uint32_t(slot),second};
    }
    bool prepare(id<MTLDevice> device, MTLPixelFormat color, MTLPixelFormat depth) {
        if(owner!=device){ owner=device; library=nil; pipeline=nil; depthStates[0]=depthStates[1]=nil; }
        if(pipeline && depthStates[0] && depthStates[1] && color==colorFormat && depth==depthFormat) return true;
        NSError *error=nil;
        if(!library) library=[device newLibraryWithSource:[NSString stringWithUTF8String:missileVfxMSL] options:nil error:&error];
        if(!library) { fprintf(stderr,"missile VFX shader: %s\n",error.localizedDescription.UTF8String); return false; }
        auto d=[MTLRenderPipelineDescriptor new]; d.vertexFunction=[library newFunctionWithName:@"missile_vfx_vs"]; d.fragmentFunction=[library newFunctionWithName:@"missile_vfx_fs"];
        auto c=d.colorAttachments[0]; c.pixelFormat=color; c.blendingEnabled=YES;
        c.sourceRGBBlendFactor=c.sourceAlphaBlendFactor=MTLBlendFactorOne; c.destinationRGBBlendFactor=c.destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        d.depthAttachmentPixelFormat=depth; pipeline=[device newRenderPipelineStateWithDescriptor:d error:&error];
        if(!pipeline) { fprintf(stderr,"missile VFX pipeline: %s\n",error.localizedDescription.UTF8String); return false; }
        auto ds=[MTLDepthStencilDescriptor new]; ds.depthWriteEnabled=NO;
        ds.depthCompareFunction=MTLCompareFunctionLessEqual; depthStates[0]=[device newDepthStencilStateWithDescriptor:ds];
        ds.depthCompareFunction=MTLCompareFunctionGreaterEqual; depthStates[1]=[device newDepthStencilStateWithDescriptor:ds];
        colorFormat=color; depthFormat=depth; return depthStates[0]!=nil && depthStates[1]!=nil;
    }
public:
    bool ready(id<MTLDevice> device, MTLPixelFormat color, MTLPixelFormat depth) { return device && prepare(device,color,depth); }
    // Once per render frame, including after all missiles disappear. dt is game time.
    // Large gaps advance time but never schedule delayed emissions.
    void beginFrame(float dt) { if(std::isfinite(dt)&&dt>0) { clock+=dt; reentryClock=std::fmod(reentryClock+dt,1024.0); if(clock-lastEmission>=8.f) { cohorts={}; spatialGrid={}; count=retireNext=retireCount=flashNext=flashCount=0; } } headCount=secondaryCount=shockCount=0; }
    void clear() { cohorts={}; spatialGrid={}; count=retireNext=retireCount=headCount=secondaryCount=shockCount=flashNext=flashCount=0; clock=0; lastEmission=-100.f; }
    size_t storedCount() const { return count; }
    size_t activeHeadCount() const { return headCount; }
    bool hasVisible() const { return headCount || (count && clock-lastEmission<8.f) || (flashCount && clock-lastEmission<.45f); }
    // One-shot launch/ignition cloud. The cloud stays in world space and is
    // independent of the missile; call flash() separately while the flash lives.
    // Contact/separation flashes have no exhaust. Only ignition makes launch smoke.
    void burstFlash(simd_float3 position, MissileVfxType type) {
        if(!finite(position)) return;
        lastEmission=clock; flashes[flashNext]={position,clock,type}; flashNext=(flashNext+1)%flashes.size(); flashCount=std::min(flashes.size(),flashCount+1);
    }
    void burst(simd_float3 position, MissileVfxType type) {
        if(!finite(position)) return;
        burstFlash(position,type);
        const int puffCount = type==MissileVfxType::Interceptor ? 6 : type==MissileVfxType::Kalibr ? 8 : 12;
        for(int i=0;i<puffCount;i++) { float a=random()*6.2831853f, speed=2.f+random()*5.f; Puff p{};
            p.origin=position+simd_make_float3(std::cos(a),random()*.5f,std::sin(a))*(random()*3.f);
            p.drift={std::cos(a)*speed,1.f+random()*3.f,std::sin(a)*speed}; p.birth=clock;
            p.life=type==MissileVfxType::Interceptor?1.4f:2.8f; p.size=(type==MissileVfxType::Interceptor?1.1f:type==MissileVfxType::Kinzhal?3.5f:type==MissileVfxType::Kalibr?1.25f:2.2f)*(0.8f+random()*.4f);
            p.seed=random()*6.2831853f; p.type=type; store(p);
        }
    }
    void waterSplash(simd_float3 position, simd_float3 entryDirection, float scale) {
        if(!finite(position)||!std::isfinite(scale)||scale<=0.f) return;
        const float s=std::clamp(scale,.45f,16.0f);
        lastEmission=clock;
        // dir.y > 0.25 => upward underwater/surface blast blowout; dir.y <= 0.25 => kinetic water entry along entryDirection.
        simd_float3 dir={0.f,1.f,0.f};
        if(finite(entryDirection)) {
            const float dLen=simd_length(entryDirection);
            if(std::isfinite(dLen)&&dLen>1e-4f) dir=entryDirection/dLen;
        }
        const bool blastPlume = dir.y > 0.25f;
        simd_float3 fwd={dir.x,0.f,dir.z};
        const float fwdLen=simd_length(fwd);
        fwd = (std::isfinite(fwdLen)&&fwdLen>1e-3f) ? (fwd/fwdLen) : simd_make_float3(1.f,0.f,0.f);
        const simd_float3 side={-fwd.z,0.f,fwd.x};
        const float sinTheta=blastPlume ? 1.f : std::clamp(-dir.y,.02f,1.f);
        const float steep=blastPlume ? 1.f : std::clamp((sinTheta-.08f)/.64f,0.f,1.f);
        const float steepSmooth=steep*steep*(3.f-2.f*steep);
        // Scale plume velocity & life smoothly from ~20 m (s=1) up to ~250 m+ nuclear columns (s=12..16).
        const float velScale = std::pow(s, .62f);
        const float lifeScale = std::clamp(std::pow(s, .35f), .85f, 2.3f);
        const float alphaScale = blastPlume ? .26f : .28f;
        if(blastPlume || steepSmooth > .18f) {
            const float colScale = blastPlume ? 1.f : (.25f + .75f * steepSmooth);
            const simd_float3 colAxis = blastPlume ? simd_make_float3(0,1,0)
                : simd_normalize(simd_make_float3(0,1,0) + fwd * ((1.f - steepSmooth) * .55f));
            const int columnCount = blastPlume ? std::clamp(int(5.f + s * .55f), 5, 11) : std::clamp(int(4.f + s * .4f), 4, 8);
            for(int i=0;i<columnCount;++i) {
                const float f=float(i)/float(columnCount-1);
                const float a=random()*6.2831853f;
                const float radial=(.3f+1.25f*(1.f-f))*s;
                Puff p{};
                p.origin=position+simd_make_float3(std::cos(a)*radial,.25f+f*2.4f*s*colScale,std::sin(a)*radial);
                const float up=(9.0f+12.5f*f+random()*3.5f)*velScale*colScale;
                p.drift=colAxis*up+simd_make_float3(std::cos(a)*1.8f*velScale,0.f,std::sin(a)*1.8f*velScale);
                p.axis=colAxis*(1.5f+.4f*f);
                p.birth=clock+double(i)*.014;
                p.life=(1.25f+.70f*f+.25f*random())*lifeScale*(.55f+.45f*colScale);
                p.size=(1.3f+1.25f*(1.f-f*.35f))*s*(.85f+.3f*random());
                p.seed=random()*6.2831853f;
                p.density=blastPlume ? .92f : 1.05f;
                p.type=MissileVfxType::WaterSplash;
                store(p);
            }
        }
        if(!blastPlume && steepSmooth < .85f) {
            // Shallow grazing impact: elongated forward rooster-tail & lateral spray wings along flight track.
            const float shallow = 1.f - steepSmooth;
            const int wakeCount = std::clamp(int(6.f + s * .4f), 6, 10);
            for(int i=0;i<wakeCount;++i) {
                const float f=float(i)/float(wakeCount-1);
                const float fan=((random()-.5f)*.75f) * shallow;
                const simd_float3 sprayDir=simd_normalize(fwd*(.82f+.25f*shallow)+side*fan+simd_make_float3(0.f,.28f+.24f*steepSmooth+.15f*random(),0.f));
                const float spd=(9.5f+12.5f*f+random()*4.f)*velScale*(.75f+.45f*shallow);
                Puff p{};
                p.origin=position+fwd*(f*4.5f*s*shallow)+side*(fan*1.5f*s)+simd_make_float3(0.f,.25f,0.f);
                p.drift=sprayDir*spd;
                p.axis=sprayDir*(1.55f+.35f*f);
                p.birth=clock+double(i)*.012;
                p.life=(1.0f+.55f*random())*lifeScale;
                p.size=(1.15f+.95f*f)*s;
                p.seed=random()*6.2831853f;
                p.density=1.02f;
                p.type=MissileVfxType::WaterSplash;
                store(p);
            }
        }
        // Splash crown / sea-surface mist & base surge ring.
        const int crownCount = blastPlume ? std::clamp(int(7.f + s * .7f), 7, 15) : std::clamp(int(5.f + 4.f * steepSmooth), 5, 10);
        for(int i=0;i<crownCount;++i) {
            const float a=(float(i)/float(crownCount))*6.2831853f+(random()-.5f)*.35f;
            const simd_float3 outDir={std::cos(a),0.f,std::sin(a)};
            const float fwdBias = blastPlume ? 0.f : (1.f - steepSmooth) * 4.5f;
            const float horizSpeed=(4.5f+6.5f*random())*velScale;
            const float vertSpeed=(4.2f+4.8f*random())*velScale*(.45f+.55f*steepSmooth);
            Puff p{};
            p.origin=position+outDir*((1.1f+1.6f*random())*s)+simd_make_float3(0,.35f,0);
            p.drift=outDir*horizSpeed+fwd*fwdBias*velScale+simd_make_float3(0,vertSpeed,0);
            p.axis=simd_normalize(outDir*.75f+fwd*(fwdBias*.12f)+simd_make_float3(0,.75f,0))*1.35f;
            p.birth=clock+double(i%3)*.016;
            p.life=(1.1f+.55f*random())*lifeScale;
            p.size=(1.35f+.9f*random())*s;
            p.seed=random()*6.2831853f;
            p.density=alphaScale/.28f;
            p.type=MissileVfxType::WaterSplash;
            store(p);
        }
    }
    // Actual segment observed this frame, including guided turns. At most 24 newest
    // samples; remaining distance is dropped, never enqueued. Call only while burning.
    void emitSegment(simd_float3 from, simd_float3 to, float dt, MissileVfxType type, float visualLag=0.f) {
        // Reentry glow is attached to the moving head, not a persistent smoke trail.
        if(type==MissileVfxType::OreshnikReentry) return;
        if(!finite(from)||!finite(to)||!std::isfinite(dt)||dt<=0 ||
           !std::isfinite(visualLag)||visualLag<0.f||visualLag>=8.f) return;
        const double visualEnd=clock-double(visualLag);
        float length=simd_length(to-from); if(!std::isfinite(length)) return;
        // A stalled missile must not manufacture a cloud every frame. At low
        // speed emit by travel-scale cadence, with no debt or deferred work.
        float speed=length/dt; if(!std::isfinite(speed)||speed<2.f) return;
        const bool eject=type==MissileVfxType::KalibrEject;
        if(speed<60.f) {
            const float interval=eject?std::clamp(1.2f/speed,.04f,.3f):std::clamp(4.f/speed,.1f,2.f);
            // Subsegments end at distinct times within the observed frame.
            // Comparing every one with the full frame's end clustered their
            // paint samples and left sections of the same trail blank.
            constexpr double boundaryEpsilon=1e-7;
            if(std::floor((visualEnd+boundaryEpsilon)/interval)<=
               std::floor((visualEnd-dt+boundaryEpsilon)/interval))return;
        }
        lastEmission=clock;
        float spacing=eject?1.5f:type==MissileVfxType::Fragment?18.f:type==MissileVfxType::Patriot?6.f:type==MissileVfxType::Interceptor?7.f:type==MissileVfxType::Kalibr?7.f:10.f;
        const int maxSamples=type==MissileVfxType::Fragment?6:24;
        int n=std::min(maxSamples,std::max(1,int(std::ceil(std::min(length,spacing*float(maxSamples))/spacing))));
        float covered=std::min(length,spacing*float(n));
        auto direction=length>1e-5f?(to-from)/length:simd_make_float3(0,0,0);
        for(int i=0;i<n;i++) {
            float t=(float(i)+.35f+.30f*random())/float(n); Puff p{}; p.origin=to-direction*(covered*(1.f-t));
            p.birth=visualEnd-dt*(covered/std::max(length,covered+1e-5f))*(1.f-t); p.life=(eject?4.5f:type==MissileVfxType::Fragment?3.f:type==MissileVfxType::Interceptor?6.f:8.f)*(.85f+random()*.15f);
            p.seed=random()*6.28318f;
            p.size=(eject?1.1f:type==MissileVfxType::Fragment?.8f:type==MissileVfxType::Patriot?1.8f:type==MissileVfxType::Interceptor?1.3f:type==MissileVfxType::Kalibr?1.8f:4.0f)*(.78f+random()*.44f);
            float sampleSpacing=std::max(eject?1.f:4.f,covered/float(n));
            p.axis=direction*std::clamp(sampleSpacing/(p.size*.65f),1.f,2.6f);
            // Spread off the centerline in the emitter's own cross-section;
            // emitted positions remain fixed in world coordinates afterwards.
            auto reference=std::abs(direction.y)<.9f?simd_make_float3(0,1,0):simd_make_float3(1,0,0);
            auto cross=simd_cross(direction,reference); float crossLen=simd_length(cross);
            if(crossLen>1e-5f) { cross/=crossLen; auto second=simd_cross(direction,cross); p.origin+=(cross*std::cos(p.seed)+second*std::sin(p.seed))*(p.size*.12f*random()); }
            p.drift={ (random()-.5f)*2.2f, .5f+random()*1.5f, (random()-.5f)*2.2f }; p.type=type;
            if(eject) p.drift-=direction*(1.f+random()*2.f);
            store(p);
        }
    }
    // Submit current motor only while burning; type selects color and scale.
    // Direction points forwards; length is in world metres.
    void motor(simd_float3 tail, simd_float3 direction, MissileVfxType type, float phase, float heat=1.f, unsigned style=1, uint32_t seed=0, simd_float3 bend={0,0,0}, float jetSpeed=-1.f, float jetAge=0.f) {
        if(headCount>=maxHeads||!finite(tail)||!finite(direction)||!std::isfinite(phase)) return;
        if(type==MissileVfxType::Fragment && phase>=2.5f) return;
        float l=simd_length(direction); if(l<1e-4f||!std::isfinite(l)) return; direction/=l;
        // Bounded visual proxy for dynamic pressure; tail.y is world altitude.
        // This is art direction, not a thermal or atmospheric simulation.
        auto airLoad=[&]() {
            float density=std::exp(-std::max(tail.y,0.f)/8500.f);
            float speed=std::clamp(phase,0.f,12000.f)/2000.f;
            float q=density*speed*speed;
            return q/(1.f+q);
        };
        if(type==MissileVfxType::ShockCone) {
            if (!canAddSecondary() || shockCount >= maxShockHeads) return;
            // Transonic Prandtl-Glauert condensation collar around Mach 0.92..1.45,
            // transitioning to a crisp, thin Mach shock edge at higher supersonic speeds.
            float onset=std::clamp((phase-315.f)/45.f,0.f,1.f);
            onset=onset*onset*(3.f-2.f*onset);
            if(onset<=0.f) return;
            float load=airLoad();
            float mach=std::max(std::min(phase,12000.f)/343.f,1.01f);
            float transonic=std::exp(-std::pow((mach-1.08f)/.32f,2.f));
            float phaseTime=float(reentryClock)*(6.2831853f/1024.f)*310.f;
            float pulse=.96f+.04f*std::sin(phaseTime+direction.x*2.f+direction.z);
            float length=(3.8f+6.2f*load)*(1.f-.30f*transonic)*pulse;
            float width=std::clamp(length/std::sqrt(mach*mach-1.f),1.1f,6.5f);
            const float hot=std::isfinite(heat) ? std::clamp(heat,0.f,1.f) : 0.f;
            const auto color=simd_make_float3(.88f,.94f,1.f)*(1.f-hot*.25f)+simd_make_float3(1.f,.82f,.68f)*(hot*.25f);
            float baseAlpha=(.08f+.14f*load+.16f*transonic)*onset*(1.f-.45f*hot);
            heads[headCount++]={simd_make_float4(tail-direction*(length*.35f),width),
                simd_make_float4(direction,length*.5f),{0,1,4,phaseTime},simd_make_float4(color,baseAlpha)};
            ++secondaryCount; ++shockCount;
            return;
        }
        if(type==MissileVfxType::OreshnikReentry) {
            if (!canAddSecondary()) return;
            // Stable seed owns identity; animation never samples world position.
            if(!std::isfinite(heat)) return;
            heat=std::clamp(heat,0.f,1.f); if(heat<=0.f) return;
            // The visible hot envelope follows accumulated heat, not the
            // instantaneous aerodynamic load that drives its temperature.
            float load=heat;
            auto sample=[&](uint32_t salt) { uint32_t h=seed+salt; h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16; return float(h&65535u)/65535.f; };
            float shape=sample(0x9e3779b9u), proportion=sample(0x85ebca6bu), tone=sample(0xc2b2ae35u), pulse=sample(0x27d4eb2fu);
            // Integer cycles make the 1024-second wrap continuous; clear()
            // leaves this clock intact so lifecycle resets do not change phase.
            float cycles=1200.f+std::floor(pulse*601.f);
            float anim=float(reentryClock)*(6.2831853f/1024.f)*cycles+shape*6.2831853f;
            float flicker=.96f+.04f*std::sin(anim);
            float scale=.35f+.65f*heat;
            float length=(style==0?3.2f+5.2f*load:4.2f+10.5f*load)*scale*(.84f+.32f*proportion);
            float width=(.85f+1.55f*load)*scale*(.88f+.24f*shape);
            float opacity=std::clamp(load*2.f,0.f,1.f)*flicker*heat*(.88f+.12f*pulse);
            float hot=std::clamp((heat-.12f)/.45f,0.f,1.f);
            hot=hot*hot*(3.f-2.f*hot);
            simd_float3 cold={.65f,.035f,.01f};
            simd_float3 bright=style==0?simd_make_float3(1.f,.82f,.68f):simd_make_float3(1.f,.96f,.84f);
            auto tint=cold+(bright-cold)*hot;
            tint.y*=.94f+.06f*tone; tint.z*=.92f+.08f*tone;
            heads[headCount++]={simd_make_float4(tail-direction*(length*.5f),width),simd_make_float4(direction,length*.5f),{shape,hot,3,proportion*6.2831853f},simd_make_float4(tint,.98f*opacity)};
            ++secondaryCount;
            return;
        }
        float length=type==MissileVfxType::KalibrEject?4.f:type==MissileVfxType::Fragment?1.4f:type==MissileVfxType::OreshnikCarrier?28.f:type==MissileVfxType::Patriot?13.f:type==MissileVfxType::Kinzhal?22.f:type==MissileVfxType::Kalibr?7.5f:11.f;
        // The shader's nozzle half-width is .42 of this billboard width.
        // Match the model's tail radius before the plume expands downstream.
        float width=type==MissileVfxType::KalibrEject?.65f:type==MissileVfxType::Fragment?.28f:type==MissileVfxType::OreshnikCarrier?2.86f:type==MissileVfxType::Patriot?.81f:type==MissileVfxType::Interceptor?.50f:type==MissileVfxType::Kinzhal?1.10f:type==MissileVfxType::Kalibr?1.f:1.67f;
        simd_float4 color=type==MissileVfxType::Kalibr?simd_make_float4(.40f,.68f,1.f,.85f):simd_make_float4(1.f,.30f,.035f,.9f);
        if (type==MissileVfxType::Kalibr && std::isfinite(heat) && heat<1.f) {
            const float throttle=std::clamp(heat,0.f,1.f);
            if (throttle<=0.f) return;
            length*=.25f+.75f*throttle;
            width*=.5f+.5f*throttle;
            color.w*=.35f+.65f*throttle;
        }
        if(type==MissileVfxType::Patriot) color={1.f,.53f,.15f,.96f};
        // One fading streak reads as a fragment. A second bright point on
        // top of every streak made the debris look like a spray of sparks.
        if(type==MissileVfxType::Fragment) {
            if (!canAddSecondary()) return;
            color.w *= std::clamp(1.f-phase/2.5f,0.f,1.f);
            ++secondaryCount;
        }
        float formation=0.f;
        float mach=(std::isfinite(jetSpeed) && jetSpeed>=0.f) ? std::clamp(jetSpeed/343.f, 0.5f, 6.f) : 1.5f;
        if(std::isfinite(jetSpeed) && jetSpeed>=0.f && std::isfinite(jetAge)) {
            const auto look=missileJetLook(jetSpeed,jetAge);
            length*=look.length;
            color.w*=look.opacity;
            formation=look.formation;
        }
        // Extend the near edge slightly into the nozzle; depth testing clips
        // the overlap against the missile body rather than leaving a seam.
        constexpr float overlap=.25f;
        if(!finite(bend)) bend={0,0,0};
        if(type==MissileVfxType::Fragment) {
            heads[headCount++]={simd_make_float4(tail-direction*(length-overlap)*.5f,width),simd_make_float4(direction,(length+overlap)*.5f),{formation,1,1,phase},color,simd_make_float4(bend,mach)};
        } else {
            heads[headCount++]={simd_make_float4(tail-direction*(length-overlap)*.5f,width),simd_make_float4(direction,(length+overlap)*.5f),{formation,1,1,phase},color,simd_make_float4(0,0,0,mach)};
        }
    }
    // Heat is accumulated and cooled by the caller, not by this renderer.
    void reentry(simd_float3 head, simd_float3 direction, float speed, float heat, unsigned style, uint32_t seed, float bodyLength, float bodyRadius) {
        (void)bodyLength; (void)bodyRadius;
        if(style>1) return;
        motor(head,direction,MissileVfxType::OreshnikReentry,speed,heat,style,seed);
        if(!canAddSecondary() || !finite(head) || !std::isfinite(heat)) return;
        const float hot=std::clamp((heat-.12f)/.45f,0.f,1.f);
        const float glow=hot*hot*(3.f-2.f*hot);
        if(glow<=0.f) return;
        // A tapered, gently evolving hot envelope is attached to the nose
        // and aligned with flight at every distance, in the existing pass.
        const float directionLength=simd_length(direction);
        if(!std::isfinite(directionLength) || directionLength<1e-4f) return;
        const auto axis=direction/directionLength;
        const float length=(style==1 ? 20.f : 13.f)*(.65f+.35f*glow);
        const float width=(style==1 ? 4.8f : 3.1f)*(.65f+.35f*glow);
        const float phase=float(seed&65535u)*(6.2831853f/65536.f);
        const float motion=phase+1.1f*std::sin(float(reentryClock)*(6.2831853f/1024.f)*1200.f+phase);
        heads[headCount++]={simd_make_float4(head-axis*(length*.5f),width),simd_make_float4(axis,length*.5f),
            {.4f,hot,3,motion},{1.f,.38f+.46f*glow,.14f+.36f*glow,.48f*glow}};
        ++secondaryCount;
    }
    // One instantaneous lateral attitude-motor jet. Caller supplies the
    // actual outward exhaust direction and controls the short firing window.
    // Uses the shared head budget; no extra pass or persistent allocation.
    void divert(simd_float3 position, simd_float3 exhaustDirection, float intensity, float phase) {
        if(!canAddSecondary() || !finite(position) || !finite(exhaustDirection) ||
           !std::isfinite(intensity) || !std::isfinite(phase) || intensity<=0.f) return;
        float length=simd_length(exhaustDirection);
        if(!std::isfinite(length) || length<1e-4f) return;
        auto axis=exhaustDirection/length;
        float strength=std::clamp(intensity,0.f,1.f), jetLength=2.f+2.f*strength;
        heads[headCount++]={simd_make_float4(position+axis*jetLength*.5f,.32f+.18f*strength),
            simd_make_float4(-axis,jetLength*.5f),{0,1,1,phase},{1.f,.64f,.25f,.9f*strength}};
        ++secondaryCount;
    }
    // Explicit launch or ignition flash: call each frame with event age in
    // seconds. The caller owns crossing detection and keeps the event position.
    void flash(simd_float3 position, float age, MissileVfxType type) {
        if(!canAddSecondary()||!finite(position)||!std::isfinite(age)||age<0||age>=.45f)return;
        float scale=type==MissileVfxType::Kinzhal?11.f:type==MissileVfxType::Kalibr?7.f:5.f;
        float size=scale*(.35f+age*2.f), alpha=.9f*(1.f-age/.45f);
        heads[headCount++]={simd_make_float4(position,size),simd_make_float4(0,1,0,size),{age,.45f,2,0},{1.f,.31f,.045f,alpha}};
        ++secondaryCount;
    }
    struct PreparedBatch {
        id<MTLBuffer> buffer=nil;
        NSUInteger bufferOffset=0;
        size_t spriteCount=0;
        size_t coneCount=0;
    };
    float preparedSpriteDistSq(size_t i) const { return i<spriteDistSq.size()?spriteDistSq[i]:0.f; }
    // Build, depth-sort back-to-front, and upload once per frame so callers can
    // interleave smoke slices with volumetric explosions/blasts at true depth.
    PreparedBatch prepareBatch(id<MTLDevice> device,id<MTLTexture> target,id<MTLTexture> depth,id<MTLTexture> atlas,
                               simd_float3 eye,simd_float3 right,simd_float3 up,simd_float4 viewport,simd_float3 worldOrigin={0,0,0},FrameArena *arena=nullptr,simd_float3 forward={0,0,0},const EffectLighting& lighting={}) {
        PreparedBatch batch{};
        if(!device||!target||!depth||!atlas||atlas.device!=device||target.sampleCount!=1||depth.sampleCount!=1||target.width!=depth.width||target.height!=depth.height||!finite(eye)||!finite(right)||!finite(up)||viewport.z<=0||viewport.w<=0) return batch;
        const bool cullBehind = simd_length_squared(forward) > 0.5f;
        sprites.clear();
        sortKeys.clear();
        sprites.reserve(count+retireCount+headCount+flashCount);
        sortKeys.reserve(count+retireCount+headCount+flashCount);
        auto pushSprite=[&](const MissileVfxSprite &s, float distSq) {
            const uint32_t idx=uint32_t(sprites.size());
            sprites.push_back(s);
            sortKeys.push_back({distSq, idx});
        };
        auto appendPuff=[&](const Puff &p,size_t slot,float retirementFade) { float age=clock-p.birth; if(age<0||age>=p.life||retirementFade<=0) return;
            const bool isSplash=p.type==MissileVfxType::WaterSplash;
            float turbulence=std::sin(age*1.4f+p.seed)*age*.22f;
            auto pos=p.origin+worldOrigin+p.drift*age+simd_make_float3(turbulence,isSplash?(-4.905f*age*age):0.f,std::cos(age*1.1f+p.seed)*age*.18f);
            float size=p.size*(1.f+age*(p.type==MissileVfxType::KalibrEject?.12f:isSplash?.32f:.18f));
            const simd_float3 delta=pos-eye;
            if(cullBehind && simd_dot(delta, forward) + size*1.42f <= 0.f) return;
            const float distSq=simd_dot(delta, delta);
            if(distSq>=10000.f*10000.f) return;
            // Stable pool-slot selection keeps one quarter of the far plume.
            // Mix slot bits to avoid selecting the same emitter in a repeating
            // multi-missile emission order. Fade other slots before dropping them.
            const bool farSample=((slot^(slot>>5)^(slot>>2))&3u)==0;
            if(distSq>=4200.f*4200.f && !farSample) return;
            float visibility=1.f;
            if(distSq>3000.f*3000.f && !farSample) {
                float t=std::clamp((std::sqrt(distSq)-3000.f)/1200.f,0.f,1.f);
                visibility=1.f-t*t*(3.f-2.f*t);
            }
            float baseAlpha=(p.type==MissileVfxType::KalibrEject?.30f:p.type==MissileVfxType::Interceptor?.12f:isSplash?.34f:.17f);
            float opacity=std::min(.86f,retirementFade*visibility*baseAlpha*std::clamp(p.density,1.f,2.3f));
            const simd_float3 tint=isSplash?simd_make_float3(.90f,.96f,1.f):
                p.type==MissileVfxType::KalibrEject?simd_make_float3(.19f,.18f,.17f):p.type==MissileVfxType::Kalibr?simd_make_float3(.56f,.59f,.60f):
                (p.type==MissileVfxType::Interceptor||p.type==MissileVfxType::Patriot)?simd_make_float3(.93f,.93f,.90f):
                p.type==MissileVfxType::Shtorm?simd_make_float3(.72f,.74f,.76f):
                p.type==MissileVfxType::Fragment?simd_make_float3(.16f,.15f,.14f):simd_make_float3(.91f,.88f,.82f);
            pushSprite({simd_make_float4(pos,size),simd_make_float4(p.axis,size),{age,p.life,0.f,p.seed},simd_make_float4(tint,opacity)}, distSq);
        };
        for(size_t j=0;j<retireCount;j++) { const size_t slot=(retireNext+retirementCapacity-retireCount+j)%retirementCapacity; const auto &r=retiring[slot];
            float t=std::clamp(float((clock-r.retired)/retirementDuration),0.f,1.f);
            appendPuff(r.puff,r.slot,1.f-t*t*(3.f-2.f*t));
        }
        const int64_t currentSecond=static_cast<int64_t>(std::floor(clock));
        for(int64_t second=currentSecond-int64_t(cohortCount)+1;second<=currentSecond;second++) {
            const size_t bucket=size_t((second%int64_t(cohortCount)+int64_t(cohortCount))%int64_t(cohortCount));
            const auto &cohort=cohorts[bucket]; if(cohort.second!=second) continue;
            for(size_t j=0;j<cohort.count;j++) { const size_t slot=bucket*cohortCapacity+j; appendPuff(puffs[slot],slot,1.f); }
        }
        for(size_t j=0;j<flashCount;j++) { const auto &f=flashes[(flashNext+flashes.size()-flashCount+j)%flashes.size()]; float age=clock-f.birth; if(age<0||age>=.45f)continue;
            float scale=f.type==MissileVfxType::Kinzhal?11.f:f.type==MissileVfxType::Kalibr?7.f:5.f;
            float size=scale*(.35f+age*2.f),alpha=.9f*(1.f-age/.45f);
            const auto p=f.position+worldOrigin;
            pushSprite({simd_make_float4(p,size),simd_make_float4(0,1,0,size),{age,.45f,2,0},{1.f,.31f,.045f,alpha}}, simd_length_squared(p-eye));
        }
        for(size_t i=0;i<headCount;i++) if(heads[i].params.z<=3.5f) {
            auto sprite=heads[i]; sprite.positionSize.xyz+=worldOrigin;
            pushSprite(sprite, simd_length_squared(sprite.positionSize.xyz-eye));
        }
        const size_t coneStart=sprites.size();
        // Sort translucent puffs/flashes/plumes back-to-front by camera distance
        // so distant smoke never draws over foreground smoke clouds.
        std::sort(sortKeys.begin(),sortKeys.end(),[](const SortKey &a,const SortKey &b){
            return a.distSq>b.distSq;
        });
        spriteDistSq.resize(coneStart);
        sortedSprites.clear();
        sortedSprites.reserve(coneStart+headCount);
        for(size_t i=0;i<coneStart;++i) {
            spriteDistSq[i]=sortKeys[i].distSq;
            sortedSprites.push_back(sprites[sortKeys[i].index]);
        }
        for(size_t i=0;i<headCount;i++) if(heads[i].params.z>3.5f && heads[i].params.z<4.5f) { auto cone=heads[i]; cone.positionSize.xyz+=worldOrigin; sortedSprites.push_back(cone); }
        if(sortedSprites.empty())return batch;
        // Render copies only, after rebasing. The shader premultiplies once.
        for(auto& sprite:sortedSprites) {
            const auto center=sprite.positionSize.xyz;
            if(sprite.params.z<.5f || sprite.params.z>3.5f) {
                const auto light=lighting.scatter(eye,center,worldOrigin);
                sprite.color.xyz*=light.xyz;
                sprite.color.w*=light.w;
            } else {
                sprite.color.w*=lighting.transport(eye,center).w;
            }
        }
        if(!prepare(device,target.pixelFormat,depth.pixelFormat))return batch;
        const size_t bytes=sortedSprites.size()*sizeof(MissileVfxSprite);
        if(arena) {
            auto slice=arena->allocate(device,bytes);
            if(!slice.buffer)return batch;
            std::memcpy(slice.data,sortedSprites.data(),bytes);
            batch.buffer=slice.buffer;
            batch.bufferOffset=slice.offset;
        } else {
            batch.buffer=[device newBufferWithBytes:sortedSprites.data() length:bytes options:MTLResourceStorageModeShared];
            if(!batch.buffer)return batch;
            batch.bufferOffset=0;
        }
        batch.spriteCount=coneStart;
        batch.coneCount=sortedSprites.size()-coneStart;
        return batch;
    }
    bool encodePreparedRange(id<MTLCommandBuffer> command,id<MTLTexture> target,id<MTLTexture> depth,id<MTLTexture> atlas,
                             simd_float4x4 vp,simd_float3 eye,simd_float3 right,simd_float3 up,simd_float4 viewport,bool reverseZ,
                             const PreparedBatch &batch,size_t beginSprite,size_t endSprite,bool drawCones) {
        if(!command||!target||!depth||!atlas||!batch.buffer) return false;
        endSprite=std::min(endSprite,batch.spriteCount);
        const bool wantSprites=beginSprite<endSprite;
        const bool wantCones=drawCones && batch.coneCount>0;
        if(!wantSprites && !wantCones) return true;
        MissileVfxView view{vp,simd_make_float4(eye,1),simd_make_float4(right,0),simd_make_float4(up,0),viewport};
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor]; pass.colorAttachments[0].texture=target; pass.colorAttachments[0].loadAction=MTLLoadActionLoad; pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        pass.depthAttachment.texture=depth; pass.depthAttachment.loadAction=MTLLoadActionLoad; pass.depthAttachment.storeAction=MTLStoreActionStore;
        auto e=[command renderCommandEncoderWithDescriptor:pass]; if(!e)return false; [e setRenderPipelineState:pipeline]; [e setDepthStencilState:depthStates[reverseZ?1:0]];
        [e setViewport:MTLViewport{viewport.x,viewport.y,viewport.z,viewport.w,0,1}]; [e setVertexBytes:&view length:sizeof(view) atIndex:0]; [e setFragmentBytes:&view length:sizeof(view) atIndex:0]; [e setFragmentTexture:atlas atIndex:0];
        if(wantSprites) {
            [e setVertexBuffer:batch.buffer offset:batch.bufferOffset+beginSprite*sizeof(MissileVfxSprite) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:endSprite-beginSprite];
        }
        if(wantCones) {
            [e setVertexBuffer:batch.buffer offset:batch.bufferOffset+batch.spriteCount*sizeof(MissileVfxSprite) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:48 instanceCount:batch.coneCount];
        }
        [e endEncoding]; return true;
    }
    // Invoke once per frame outside another encoder, after opaque color/depth.
    // Atlas is WispySmoke02_8x8, premultiplied RGBA, no mipmaps. Matrices and
    // eye share absolute coordinates; no hidden origin conversion is performed.
    // reverseZ describes both vp and the attached depth, not the render target globally.
    bool encode(id<MTLDevice> device,id<MTLCommandBuffer> command,id<MTLTexture> target,id<MTLTexture> depth,id<MTLTexture> atlas,
                simd_float4x4 vp,simd_float3 eye,simd_float3 right,simd_float3 up,simd_float4 viewport,simd_float3 worldOrigin={0,0,0},bool reverseZ=false,FrameArena *arena=nullptr,const EffectLighting& lighting={}) {
        if(!command) return false;
        auto batch=prepareBatch(device,target,depth,atlas,eye,right,up,viewport,worldOrigin,arena,{},lighting);
        if(!batch.buffer) return !hasVisible();
        return encodePreparedRange(command,target,depth,atlas,vp,eye,right,up,viewport,reverseZ,batch,0,batch.spriteCount,true);
    }
};
}
