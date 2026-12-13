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
 // 12 triangles (36 verts) of a unit cube [-1, 1]^3 with outward face normals for true 3D volumetric raymarching.
 constexpr float3 boxPos[36]={
  // +X
  float3(1,-1,-1),float3(1,1,-1),float3(1,1,1), float3(1,-1,-1),float3(1,1,1),float3(1,-1,1),
  // -X
  float3(-1,-1,1),float3(-1,1,1),float3(-1,1,-1), float3(-1,-1,1),float3(-1,1,-1),float3(-1,-1,-1),
  // +Y
  float3(-1,1,-1),float3(-1,1,1),float3(1,1,1), float3(-1,1,-1),float3(1,1,1),float3(1,1,-1),
  // -Y
  float3(-1,-1,1),float3(-1,-1,-1),float3(1,-1,-1), float3(-1,-1,1),float3(1,-1,-1),float3(1,-1,1),
  // +Z
  float3(-1,-1,1),float3(1,-1,1),float3(1,1,1), float3(-1,-1,1),float3(1,1,1),float3(-1,1,1),
  // -Z
  float3(1,-1,-1),float3(-1,-1,-1),float3(-1,1,-1), float3(1,-1,-1),float3(-1,1,-1),float3(1,1,-1)
 };
 constexpr float3 boxNrm[6]={
  float3(1,0,0), float3(-1,0,0), float3(0,1,0), float3(0,-1,0), float3(0,0,1), float3(0,0,-1)
 };
 S a=s[i];
 if(a.params.z>3.5) {
  // 3D volumetric bounding box for raymarched ShockCone (params.z == 4) and rocket exhaust plume (params.z == 5).
  float3 axis=normalize(a.axisLength.xyz);
  float3 ref=abs(axis.y)<.9 ? float3(0,1,0) : float3(1,0,0);
  float3 right=normalize(cross(axis,ref)), up=cross(right,axis);
  float3 lp=boxPos[v];
  float3 ln=boxNrm[v/6];
  float3 world=a.positionSize.xyz + right*(lp.x*a.positionSize.w) + up*(lp.y*a.positionSize.w) + axis*(lp.z*a.axisLength.w);
  float3 wnorm=normalize(right*ln.x + up*ln.y + axis*ln.z);
  O o;
  o.p=view.vp*float4(world,1);
  o.uv=float2(a.positionSize.w, a.axisLength.w);
  o.bend=float2(float(i), 0.);
  o.params=a.params;
  o.color=a.color;
  o.axial=0.;
  o.mach=a.bend.w;
  o.wpos=world;
  o.wnorm=wnorm;
  return o;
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
 } else if(a.params.z>0.5 && a.params.z<1.5 && a.params.y>1.5 && a.params.y<2.5) {
  // Nozzle-anchored rear throat glow: camera-facing disk locked at the nozzle,
  // visible only from the rear hemisphere so chase views never show a wandering ball.
  u=normalize(a.axisLength.xyz);
  float3 toEye=view.eye.xyz-a.positionSize.xyz;
  float3 sight=dot(toEye,toEye)>1e-8 ? normalize(toEye) : normalize(cross(view.right.xyz,view.up.xyz));
  axial=dot(sight,-u);
  r=view.right.xyz;
  faceUp=view.up.xyz;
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
   axial=abs(dot(u,sight));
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
   a.positionSize.xyz+=u*a.axisLength.w*.72*(1.-lScale);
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
 // Keep plumes and reentry streaks anchored along the true 3D flight axis;
 // nozzle throat glow uses a camera-facing disk locked at the nozzle.
 float3 span=(a.params.z>.5 && a.params.z<1.5 && a.params.y>1.5 && a.params.y<2.5)
  ? (faceUp*a.positionSize.w)
  : (u*a.axisLength.w);
 float3 world=a.positionSize.xyz+r*xy.x*a.positionSize.w+span*xy.y;
 O o; o.p=view.vp*float4(world,1); o.uv=xy*.5+.5; o.bend=float2(bend,expansion); o.params=a.params; o.color=a.color; o.axial=axial; o.mach=a.bend.w; o.wpos=0.; o.wnorm=0.; return o;
}
fragment float4 missile_vfx_fs(O i [[stage_in]], constant V& view [[buffer(0)]], device const S* s [[buffer(1)]], texture2d<float> smoke [[texture(0)]]) {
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
  // True 3D volumetric raymarching inside the local bounding box for:
  //   params.z == 4: transonic Prandtl-Glauert vapor cone
  //   params.z == 5: rocket exhaust plume & divert jets
  //   params.z == 6: hypersonic bow-shock plasma reentry envelope
  bool isPlume=i.params.z>4.5 && i.params.z<5.5;
  bool isPlasma=i.params.z>5.5;
  float3 viewToFrag=i.wpos-view.eye.xyz;
  float faceDot=dot(i.wnorm, viewToFrag);
  S a=s[uint(i.bend.x+.5)];
  float3 axis=normalize(a.axisLength.xyz);
  float3 ref=abs(axis.y)<.9 ? float3(0,1,0) : float3(1,0,0);
  float3 right=normalize(cross(axis,ref)), up=cross(right,axis);
  float W=max(a.positionSize.w, .05), H=max(a.axisLength.w, .05);
  float3 rdW=normalize(viewToFrag);
  float3 relEye=view.eye.xyz-a.positionSize.xyz;
  float3 ro=float3(dot(relEye,right)/W, dot(relEye,up)/W, dot(relEye,axis)/H);
  float3 rd=float3(dot(rdW,right)/W, dot(rdW,up)/W, dot(rdW,axis)/H);
  // Use front faces when camera is outside the plume box so horizon water behind the box
  // never depth-clips the flame; switch to back faces only if the camera enters the box.
  bool eyeInside=max(abs(ro.x), max(abs(ro.y), abs(ro.z))) < 1.02;
  bool useBackFace=isPlume && eyeInside;
  if(useBackFace ? (faceDot<=0.) : (faceDot>=0.)) discard_fragment();
  float3 safeRd=select(rd, float3(1e-6), abs(rd)<1e-6);
  float3 invRd=1./safeRd;
  float3 tA=(-1.-ro)*invRd, tB=(1.-ro)*invRd;
  float3 tMin=min(tA,tB), tMax=max(tA,tB);
  float t0=max(0., max(tMin.x, max(tMin.y, tMin.z)));
  float t1=min(tMax.x, min(tMax.y, tMax.z));
  if(t1<=t0) discard_fragment();
  float jitter=missile_hash(i.p.xy + fract(i.params.w*17.31));
  if(isPlasma) {
   // 3D volumetric hypersonic bow-shock plasma sheath: incandescent nose stagnation cap + glowing turbulent wake.
   constexpr int N=8;
   float dt=(t1-t0)/float(N);
   float stepNorm=clamp(dt/(1.8*W), .02, .45);
   float hot=clamp(i.params.y, 0., 1.);
   float3 accRgb=0.; float accA=0.;
   for(int k=0;k<N;++k) {
    float t=t0+(float(k)+jitter)*dt;
    float3 q=ro+rd*t;
    float d=(1.-q.z)*.5; // 0 at nose front, 1 at trailing wake end
    float r=length(q.xy);
    if(r>=.99 || d<=.01 || d>=.99) continue;
    float n1=missile_noise(float2(q.x*3.0+q.y*1.4, d*8.5-i.params.w*2.8));
    float n2=missile_noise(float2(q.y*5.5-q.x*2.2, d*16.0-i.params.w*4.2));
    float turb=n1*.60+n2*.40;
    // Parabolic bow shock cap wrapping the nosecone (d ~ 0.12..0.30) into a tapered plasma wake.
    float bowR=mix(.06, .76, pow(clamp((d-.08)/.85, 0., 1.), .52));
    float bowThick=mix(.14, .26, d);
    float shell=exp(-pow((r-bowR)/bowThick, 2.));
    float frontFade=smoothstep(.07, .22, d);
    float rearFade=1.-smoothstep(.80, .98, d);
    float noseCap=exp(-dot(float3(q.xy/.32, (d-.23)/.085), float3(q.xy/.32, (d-.23)/.085)))*frontFade;
    float axialEnv=smoothstep(.07, .22, d)*pow(1.-smoothstep(.28, .92, d), 1.45);
    float boxFade=1.-smoothstep(.66, .95, r);
    float dens=max(shell*axialEnv*(.55+.75*turb), noseCap*1.35)*boxFade*frontFade*rearFade;
    float dA=clamp(dens*i.color.a*stepNorm*3.2, 0., 1.);
    if(dA<.001) continue;
    float3 tint=mix(i.color.rgb, float3(1.,.62,.24), hot*.18*(1.-noseCap*.7));
    tint=mix(tint, float3(1.55,1.38,1.12), clamp(noseCap*hot, 0., 1.)*.70);
    accRgb+=(1.-accA)*tint*dA;
    accA+=(1.-accA)*dA;
    if(accA>.97) break;
   }
   if(accA<.003) discard_fragment();
   return float4(accRgb, accA);
  }
  if(!isPlume) {
   // 3D volumetric Prandtl-Glauert condensation cone: soft misty shell wrapping the fuselage.
   constexpr int N=8;
   float dt=(t1-t0)/float(N);
   float stepNorm=dt/(2.*W);
   float3 accRgb=0.; float accA=0.;
   for(int k=0;k<N;++k) {
    float t=t0+(float(k)+jitter)*dt;
    float3 q=ro+rd*t;
    float d=(1.-q.z)*.5;
    float r=length(q.xy);
    if(r>=.99 || d<=.01 || d>=.99) continue;
    float rCone=mix(.14, .82, pow(d, .85));
    float thick=mix(.08, .22, d);
    float shell=exp(-pow((r-rCone)/thick, 2.));
    float env=smoothstep(.04, .26, d)*pow(1.-smoothstep(.30, .95, d), 1.45);
    float boxFade=1.-smoothstep(.82, .99, r);
    float rip=.62+.56*missile_noise(float2(q.x*3.4+d*7.5-i.params.w*2.2, q.y*3.4+i.params.w*.7));
    float dA=clamp(shell*env*boxFade*rip*i.color.a*stepNorm*3.2, 0., 1.);
    accRgb+=(1.-accA)*i.color.rgb*dA;
    accA+=(1.-accA)*dA;
    if(accA>.97) break;
   }
   if(accA<.003) discard_fragment();
   return float4(accRgb, accA);
  }
  // 3D volumetric rocket exhaust plume: incandescent Mach-diamond core + turbulent billowing fire.
  constexpr int N=10;
  float dt=(t1-t0)/float(N);
  // Normalize optical thickness by plume diameter so side, 3/4, and dead-rear views all read with rich 3D volume.
  float stepNorm=clamp(dt/(1.85*W), .02, .45);
  float machVal=max(i.mach, .5);
  float machFactor=smoothstep(.80, 1.45, machVal);
  float shockFreq=mix(6.5, 3.6, clamp((machVal-1.)/4.5, 0., 1.));
  float flowRate=2.0+.85*clamp(machVal-1., 0., 4.);
  float phaseWrap=fmod(max(i.params.w, 0.), 64.);
  float adv=phaseWrap*13.0*flowRate;
  bool blueJet=i.color.b>i.color.r*1.15;
  float3 outerCol=blueJet ? float3(.12,.30,.92) : float3(.88,.12,.008);
  float3 midCol  =blueJet ? float3(.48,.78,1.22) : float3(1.32,.50,.04);
  float3 hotCol  =blueJet ? float3(1.25,1.40,1.65) : float3(1.68,1.46,1.04);
  float3 accRgb=0.; float accA=0.;
  for(int k=0;k<N;++k) {
   float t=t0+(float(k)+jitter)*dt;
   float3 q=ro+rd*t;
   float d=(1.-q.z)*.5;
   float r=length(q.xy);
   if(r>=.99 || d<=.002 || d>=.995) continue;
   float billow=smoothstep(.08, .92, d);
   float w1=missile_noise(float2(q.x*2.6+q.y*1.2, d*5.8-adv*.82));
   float n1=missile_noise(float2(q.y*3.6-q.x*1.4+(w1-.5)*1.3, d*9.8-adv));
   float n2=missile_noise(float2((q.x+q.y)*5.8+(n1-.5)*1.5, d*19.5-adv*1.65));
   float fbm=n1*.56+n2*.44;
   float build=smoothstep(d-.10, d+.10, i.params.x)*smoothstep(.04, .24, i.params.x);
   float shockPos=d*shockFreq;
   float cellFrac=fract(shockPos);
   float cellFade=(1.-smoothstep(.04, .65, d))*build*machFactor;
   float baseR=mix(.26, .52, smoothstep(0., .14, d))*(1.-.42*pow(smoothstep(.26, 1., d), 1.15));
   float pinch=1.-.18*cellFade*pow(sin(cellFrac*3.14159265), 1.4);
   float R=baseR*pinch*mix(.95, .62+.86*fbm, billow);
   // Subtle lateral turbulence sway in 3D cross-section.
   float2 qSway=q.xy+float2(w1-.5, n1-.5)*(.24*billow);
   float rs=length(qSway);
   float outer=1.-smoothstep(R*.18, R*(1.08+.30*n2), rs);
   float core=pow(clamp(1.-smoothstep(R*.02, R*.46, rs), 0., 1.), 1.25)*(1.-smoothstep(.08, .72, d));
   float axialDist=abs(cellFrac-.45)*2.05;
   float radialDist=rs/max(R*.42, .015);
   float diamonds=pow(clamp(1.-smoothstep(.08, .78, axialDist+radialDist*.95), 0., 1.), 1.5)*cellFade;
   float ends=smoothstep(.01, .06, d)*smoothstep(.99, .68, d);
   float boxFade=1.-smoothstep(.76, .98, r);
   float tongue=mix(1., smoothstep(.22, .78, fbm+.36*(1.-d)), billow*.80);
   float dens=outer*ends*boxFade*tongue*(.60+.60*fbm)*(.52+.48*core+diamonds*.55);
   float dA=clamp(dens*i.color.a*stepNorm*3.8, 0., 1.);
   if(dA<.001) continue;
   float heatBand=clamp(core*.85+diamonds*.95+(1.-d)*.42*outer+(fbm-.45)*.32, 0., 1.);
   float3 col=heatBand<.50
    ? mix(outerCol, midCol, heatBand/.50)
    : mix(midCol, hotCol, (heatBand-.50)/.50);
   accRgb+=(1.-accA)*col*dA;
   accA+=(1.-accA)*dA;
   if(accA>.98) break;
  }
  if(accA<.003) discard_fragment();
  return float4(accRgb, accA);
 }
 if(i.params.z>2.5) {
  // One connected luminous bow-shock head and tapered wake, cleanly faded before all quad edges.
  float t=i.uv.y;
  float n=missile_noise(float2(t*9.-i.params.w*1.4,p.x*2.+i.params.w*.19));
  float width=mix(.08,.30,smoothstep(.10,.74,t))*(.78+.42*n);
  float wake=(1.-smoothstep(width*.35,width*1.35,abs(p.x+(n-.5)*.07)))*smoothstep(.06,.48,t)*(1.-smoothstep(.76,.92,t));
  float2 h=float2(p.x/(.46+.10*i.params.x),(t-.72)/(.15+.03*i.params.x));
  float head=1.-smoothstep(.28,1.05,length(h)+(n-.5)*.14);
  float edgeMask=smoothstep(1.0,0.88,t)*smoothstep(0.0,0.08,t)*(1.-smoothstep(0.78,1.0,abs(p.x)));
  float alpha=clamp(max(wake*.72,head),0.,1.)*edgeMask*i.color.a;
  float edgeWarm=i.params.y*.16*(1.-head*.8);
  float3 tint=mix(i.color.rgb,float3(1.,.60,.24),edgeWarm);
  float coreBoost=clamp(head,0.,1.)*clamp(i.params.y,0.,1.);
  tint=mix(tint,float3(1.42,1.28,1.04),coreBoost*.60);
  return float4(tint*alpha,alpha);
 }
 if(i.params.z>1.5) { float r=length(p); float a=(1.-smoothstep(.12,1.,r))*i.color.a; return float4(mix(i.color.rgb,float3(1.,.95,.78),1.-smoothstep(0.,.45,r))*a,a); }
 if(i.params.y>1.5 && i.params.y<2.5) {
  // Nozzle-anchored rear throat glow (visible only when looking into the exhaust from behind).
  float rearVis=smoothstep(.20,.82,i.axial);
  float radius=length(p);
  float endNoise=missile_noise(float2(atan2(p.y,p.x)*2.4,radius*5.-i.params.w*5.5));
  float endBody=(1.-smoothstep(.10,.95,radius))*(.76+.30*endNoise);
  float endCore=1.-smoothstep(.04,.46,radius);
  float machVal=max(i.mach,.5);
  float3 hotCore=mix(float3(1.,.94,.80),float3(.88,.96,1.),clamp((machVal-1.4)/3.5,0.,1.)*.45);
  float endAlpha=endBody*i.color.a*rearVis*(.58+.42*endCore);
  float3 endColor=mix(i.color.rgb*.90,hotCore,endCore*.88);
  return float4(endColor*endAlpha,endAlpha);
 }
 // Motor only. Nozzle is at along=1; dense blinding core expanding into
 // billowing, ragged, fast-advected fiery tongues rather than a rigid cone.
 float along=(p.y+1.)*.5;
 float downstream=1.-along;
 float machVal=max(i.mach,.5);
 float machFactor=smoothstep(.80,1.45,machVal);
 float shockFreq=mix(7.0,3.8,clamp((machVal-1.)/4.5,0.,1.));
 float flowRate=2.1+.85*clamp(machVal-1.,0.,4.);
 float advect=i.params.w*12.5*flowRate;
 // Domain-warped 3-octave turbulence so flame eddies roll and lick outward downstream.
 float w1=missile_noise(float2(p.x*3.0,downstream*6.5-advect*.85));
 float n1=missile_noise(float2(p.x*4.4+(w1-.5)*1.3,downstream*10.-advect));
 float n2=missile_noise(float2(p.x*9.2+(n1-.5)*1.8,downstream*21.-advect*1.65));
 float n3=missile_noise(float2(p.x*18.+(n2-.5)*1.5,downstream*38.-advect*2.35));
 float fbm=n1*.48+n2*.33+n3*.19;
 float billow=smoothstep(.08,.95,downstream);
 float sway=(w1-.5)*.28*billow + (n2-.5)*.16*billow;
 float build=smoothstep(downstream-.08,downstream+.08,i.params.x)*smoothstep(.06,.30,i.params.x);
 float shockPos=downstream*shockFreq;
 float cellFrac=fract(shockPos);
 float cellFade=(1.-smoothstep(.04,.62,downstream))*build*machFactor;
 // Under-expanded bell at nozzle -> billowing ragged flame plume -> broken fiery wisps.
 float baseProfile=mix(.38,.66,smoothstep(0.,.14,downstream))*(1.-.42*pow(smoothstep(.25,1.,downstream),1.1));
 float pinch=1.-.18*cellFade*pow(sin(cellFrac*3.14159265),1.4);
 float width=baseProfile*pinch*mix(.95,.55+1.05*fbm,billow);
 float x=abs(p.x+sway);
 // Break up outer edges & tail into distinct flickering fire tongues.
 float tongueMask=smoothstep(.22,.78,fbm+.38*(1.-downstream));
 float edgeSoft=mix(.25,.65,billow);
 float body=pow(clamp(1.-smoothstep(width*(1.-edgeSoft),width*(1.05+.35*n2),x),0.,1.),1.15)*mix(1.,tongueMask,billow*.85);
 float core=pow(clamp(1.-smoothstep(width*.03,width*.40,x),0.,1.),1.30)*(1.-smoothstep(.10,.72,downstream));
 float axialDist=abs(cellFrac-.45)*2.1;
 float radialDist=x/max(width*.44,.015);
 float diamonds=pow(clamp(1.-smoothstep(.08,.76,axialDist+radialDist*.95),0.,1.),1.5)*cellFade;
 float ends=smoothstep(0.,.32,along)*smoothstep(0.,.02,downstream+.015);
 float sideVis=1.-smoothstep(.84,.97,i.axial);
 float alpha=clamp(body*ends*i.color.a*(.68+.55*fbm)*(.58+.42*core+diamonds*.45)*sideVis,0.,1.);
 bool blueJet=i.color.b>i.color.r*1.15;
 float heatBand=clamp(core*.82+diamonds*.90+along*.42*body+(fbm-.45)*.38,0.,1.);
 float3 outerCol=blueJet ? float3(.14,.32,.92) : float3(.82,.10,.005);
 float3 midCol  =blueJet ? float3(.48,.78,1.18) : float3(1.28,.48,.04);
 float3 hotCol  =blueJet ? float3(1.20,1.36,1.60) : float3(1.62,1.42,1.00);
 float3 sideColor=heatBand<.50
  ? mix(outerCol,midCol,heatBand/.50)
  : mix(midCol,hotCol,(heatBand-.50)/.50);
 return float4(sideColor*alpha,alpha);
}
)MSL";

class MissileTrailVfx {
    struct Puff { simd_float3 origin, drift, axis; double birth; float life, size, seed; float density=1.f; MissileVfxType type; };
    struct Flash { simd_float3 position; double birth; MissileVfxType type; };
    // Nine one-second cohorts cover the maximum eight-second lifetime,
    // including both partially occupied end seconds.
    static constexpr size_t cohortCount=9;
    static constexpr size_t spatialHashSize=2048;
    struct SpatialEntry { uint64_t key=0; uint32_t slot=0; int64_t second=INT64_MIN; };
    struct Cohort { int64_t second=INT64_MIN; std::vector<Puff> puffs; };
    std::array<Cohort,cohortCount> cohorts{}; size_t count=0;
    std::array<SpatialEntry,spatialHashSize> spatialGrid{};
    std::vector<MissileVfxSprite> heads{}; size_t secondaryCount=0, shockCount=0;
    bool canAddHead() const {
        const size_t cap = activeVisualEffectBudget().trailHeadLimit();
        return cap == 0 || heads.size() < cap;
    }
    bool canAddSecondary() const {
        const size_t cap = activeVisualEffectBudget().trailHeadLimit();
        return cap == 0 || (heads.size() < cap && secondaryCount < cap / 2);
    }
    bool canAddShock() const {
        const size_t cap = activeVisualEffectBudget().trailHeadLimit();
        return cap == 0 || (canAddSecondary() && shockCount < 160);
    }
    std::vector<Flash> flashes{};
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
            count-=cohort.puffs.size(); cohort.puffs.clear(); cohort.second=second;
        }
        // O(1) spatial coalescence: when salvos emit overlapping puffs into the
        // same 3D cell within the same age cohort, fold mass into the existing
        // puff (smooth radius growth + saturating optical density) instead of
        // stacking redundant billboards and burning GPU fillrate.
        const uint64_t key=spatialKey(p.origin,p.type);
        auto &cell=spatialGrid[key&(spatialHashSize-1)];
        if(cell.second==second && cell.key==key) {
            const size_t existingBucket=size_t(cell.slot>>24);
            const size_t existingIndex=size_t(cell.slot&0xFFFFFFu);
            if(existingBucket==bucket && existingIndex<cohort.puffs.size()) {
                auto &existing=cohort.puffs[existingIndex];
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
        // Finite budgets reject excess arrivals instead of evicting live puffs.
        // Unlimited mode (cohortLimit == 0) keeps every emitted puff.
        const size_t cohortLimit=activeVisualEffectBudget().trailCohortLimit();
        if(cohortLimit!=0 && cohort.puffs.size()>=cohortLimit) return;
        const size_t index=cohort.puffs.size();
        cohort.puffs.push_back(p);
        ++count;
        const uint32_t slot=uint32_t((bucket<<24)|(index&0xFFFFFFu));
        cell={key,slot,second};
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
    void beginFrame(float dt) {
        if(std::isfinite(dt)&&dt>0) {
            clock+=dt;
            reentryClock=std::fmod(reentryClock+dt,1024.0);
            std::erase_if(flashes,[&](const Flash &f){ return clock-f.birth>=.45; });
            if(clock-lastEmission>=8.f) {
                for(auto &c:cohorts){ c.second=INT64_MIN; c.puffs.clear(); }
                spatialGrid={}; count=0; flashes.clear();
            }
        }
        heads.clear(); secondaryCount=shockCount=0;
    }
    void clear() {
        for(auto &c:cohorts){ c.second=INT64_MIN; c.puffs.clear(); }
        spatialGrid={}; count=0; heads.clear(); flashes.clear();
        secondaryCount=shockCount=0; clock=0; lastEmission=-100.f;
    }
    size_t storedCount() const { return count; }
    size_t activeHeadCount() const { return heads.size(); }
    bool hasVisible() const { return !heads.empty() || (count && clock-lastEmission<8.f) || (!flashes.empty() && clock-lastEmission<.45f); }
    // One-shot launch/ignition cloud. The cloud stays in world space and is
    // independent of the missile; call flash() separately while the flash lives.
    // Contact/separation flashes have no exhaust. Only ignition makes launch smoke.
    void burstFlash(simd_float3 position, MissileVfxType type) {
        if(!finite(position)) return;
        const size_t flashLimit=activeVisualEffectBudget().trailFlashLimit();
        if(flashLimit!=0 && flashes.size()>=flashLimit) return;
        lastEmission=clock; flashes.push_back({position,clock,type});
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
            const int columnCount = blastPlume ? std::clamp(int(6.f + s * .65f), 6, 12) : std::clamp(int(5.f + s * .5f), 5, 10);
            for(int i=0;i<columnCount;++i) {
                const float f=float(i)/float(columnCount-1);
                const float a=random()*6.2831853f;
                // Keep column puffs anchored around the true center (r <= 0.42*s) so large impacts
                // form a solid full-width central geyser instead of a hollow ring around a tiny dot.
                const float radial=(.08f+.38f*(1.f-f))*s;
                Puff p{};
                p.origin=position+simd_make_float3(std::cos(a)*radial,.20f+f*2.6f*s*colScale,std::sin(a)*radial);
                const float up=(9.5f+13.5f*f+random()*3.5f)*velScale*colScale;
                p.drift=colAxis*up+simd_make_float3(std::cos(a)*1.4f*velScale,0.f,std::sin(a)*1.4f*velScale);
                p.axis=colAxis*(1.6f+.45f*f);
                p.birth=clock+double(i)*.012;
                p.life=(1.30f+.75f*f+.25f*random())*lifeScale*(.55f+.45f*colScale);
                p.size=(1.85f+1.35f*(1.f-f*.30f))*s*(.85f+.3f*random());
                p.seed=random()*6.2831853f;
                p.density=blastPlume ? 1.12f : 1.25f;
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
    void motor(simd_float3 tail, simd_float3 direction, MissileVfxType type, float phase, float heat=1.f, unsigned style=1, uint32_t seed=0, simd_float3 bend={0,0,0}, float jetSpeed=-1.f, float jetAge=0.f, float bodyRadius=.6f, float altitude=0.f) {
        if(!canAddHead()||!finite(tail)||!finite(direction)||!std::isfinite(phase)) return;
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
            if (!canAddShock()) return;
            // Transonic Prandtl-Glauert vapor cone around Mach 0.90..1.35; dissolves cleanly once supersonic.
            float alt = altitude > 0.f ? altitude : tail.y;
            float speedOfSound = std::max(295.f, 340.f - 4.1f * std::min(11.f, std::max(0.f, alt) / 1000.f));
            float mach = std::clamp(phase, 0.f, 12000.f) / speedOfSound;
            float airDensity = std::exp(-std::max(0.f, alt) / 8500.f);
            if (mach < .88f || mach > 1.38f || airDensity < .18f) return;
            float onset = std::clamp((mach - .88f) / .08f, 0.f, 1.f);
            onset = onset * onset * (3.f - 2.f * onset);
            float dissolve = std::clamp((1.38f - mach) / .14f, 0.f, 1.f);
            dissolve = dissolve * dissolve * (3.f - 2.f * dissolve);
            float transonic = std::exp(-std::pow((mach - 1.02f) / .14f, 2.f));
            float visibility = transonic * onset * dissolve * airDensity;
            if (visibility <= .03f) return;
            float radiusScale = std::clamp(bodyRadius / .60f, .45f, 2.0f);
            float phaseTime = float(reentryClock)*(6.2831853f/1024.f)*310.f;
            float pulse = .96f + .04f * std::sin(phaseTime + direction.x * 2.f + direction.z);
            float length = (4.2f + 2.8f * transonic) * radiusScale * pulse;
            float sweep = std::clamp((mach - .90f) / .38f, 0.f, 1.f);
            float width = (1.9f - .45f * sweep) * radiusScale;
            const float hot = std::isfinite(heat) ? std::clamp(heat, 0.f, 1.f) : 0.f;
            const auto color = simd_make_float3(.92f, .96f, 1.f)*(1.f-hot*.22f) + simd_make_float3(1.f, .86f, .74f)*(hot*.22f);
            float baseAlpha = .26f * visibility * (1.f - .35f * hot);
            heads.push_back({simd_make_float4(tail - direction * (length * .52f), width),
                simd_make_float4(direction, length * .50f), {0, 1, 4, phaseTime}, simd_make_float4(color, baseAlpha)});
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
            float scale=(.35f+.65f*heat) * std::clamp(bodyRadius / .60f, .55f, 2.4f);
            float lenScale = std::clamp(jetAge > 0.f ? jetAge / 10.f : 1.f, .6f, 2.2f);
            float length=(style==0?3.8f+6.0f*load:5.2f+12.0f*load)*scale*lenScale*(.84f+.32f*proportion);
            float width=(.95f+1.65f*load)*scale*(.88f+.24f*shape);
            float opacity=std::clamp(load*2.f,0.f,1.f)*flicker*heat*(.88f+.12f*pulse);
            float hot=std::clamp((heat-.08f)/.78f,0.f,1.f);
            hot=hot*hot*(3.f-2.f*hot);
            simd_float3 cold={.70f,.04f,.01f};
            simd_float3 mid={1.f,.36f,.04f};
            simd_float3 bright=style==0?simd_make_float3(1.f,.82f,.68f):simd_make_float3(1.f,.96f,.84f);
            auto tint = hot < .5f
                ? cold + (mid - cold) * (hot * 2.f)
                : mid + (bright - mid) * ((hot - .5f) * 2.f);
            tint.y*=.94f+.06f*tone; tint.z*=.92f+.08f*tone;
            heads.push_back({simd_make_float4(tail-direction*(length*.36f),width),simd_make_float4(direction,length*.5f),{shape,hot,6,anim*.05f+proportion*6.2831853f},simd_make_float4(tint,.92f*opacity)});
            ++secondaryCount;
            return;
        }
        float length=type==MissileVfxType::KalibrEject?5.5f:type==MissileVfxType::Fragment?1.6f:type==MissileVfxType::OreshnikCarrier?36.f:type==MissileVfxType::Patriot?16.f:type==MissileVfxType::Kinzhal?28.f:type==MissileVfxType::Kalibr?10.5f:15.f;
        // The shader's nozzle half-width is .42 of this billboard width.
        // Scale plume width realistically above nozzle diameter so supersonic jets read clearly.
        float width=type==MissileVfxType::KalibrEject?.95f:type==MissileVfxType::Fragment?.36f:type==MissileVfxType::OreshnikCarrier?4.4f:type==MissileVfxType::Patriot?1.35f:type==MissileVfxType::Interceptor?.85f:type==MissileVfxType::Kinzhal?1.85f:type==MissileVfxType::Kalibr?1.60f:2.55f;
        simd_float4 color=type==MissileVfxType::Kalibr?simd_make_float4(.40f,.68f,1.f,.85f):simd_make_float4(1.f,.30f,.035f,.9f);
        if(type==MissileVfxType::Patriot) color={1.f,.53f,.15f,.96f};
        if (type!=MissileVfxType::Fragment && std::isfinite(heat) && heat<1.f) {
            const float throttle=std::clamp(heat,0.f,1.f);
            if (throttle<=0.f) return;
            length*=.25f+.75f*throttle;
            width*=.5f+.5f*throttle;
            color.w*=.30f+.70f*throttle;
        }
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
        // Always use 3D volumetric raymarched fire (params.z == 5) — never 2D camera-facing strips
        // even for slow/damaged/tumbling fragments.
        const float boxWidth = type==MissileVfxType::Fragment ? width*1.05f : width*1.15f;
        heads.push_back({simd_make_float4(tail-direction*(length*.5f+.05f),boxWidth),simd_make_float4(direction,length*.5f),{formation,1,5,phase},color,simd_make_float4(0,0,0,mach)});
    }
    // Heat is accumulated and cooled by the caller, not by this renderer.
    void reentry(simd_float3 head, simd_float3 direction, float speed, float heat, unsigned style, uint32_t seed, float bodyLength, float bodyRadius) {
        if(style>1) return;
        motor(head,direction,MissileVfxType::OreshnikReentry,speed,heat,style,seed,{0,0,0},-1.f,bodyLength,bodyRadius,head.y);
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
        heads.push_back({simd_make_float4(head-axis*(length*.36f),width),simd_make_float4(axis,length*.5f),
            {.4f,hot,6,motion},{1.f,.38f+.46f*glow,.14f+.36f*glow,.44f*glow}});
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
        heads.push_back({simd_make_float4(position+axis*jetLength*.5f,.42f+.22f*strength),
            simd_make_float4(-axis,jetLength*.5f),{.85f,1,5,phase},{1.f,.64f,.25f,.85f*strength},simd_make_float4(0,0,0,1.2f)});
        ++secondaryCount;
    }
    // Explicit launch or ignition flash: call each frame with event age in
    // seconds. The caller owns crossing detection and keeps the event position.
    void flash(simd_float3 position, float age, MissileVfxType type) {
        if(!canAddSecondary()||!finite(position)||!std::isfinite(age)||age<0||age>=.45f)return;
        float scale=type==MissileVfxType::Kinzhal?11.f:type==MissileVfxType::Kalibr?7.f:5.f;
        float size=scale*(.35f+age*2.f), alpha=.9f*(1.f-age/.45f);
        heads.push_back({simd_make_float4(position,size),simd_make_float4(0,1,0,size),{age,.45f,2,0},{1.f,.31f,.045f,alpha}});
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
        sprites.reserve(count+heads.size()+flashes.size());
        sortKeys.reserve(count+heads.size()+flashes.size());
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
        const int64_t currentSecond=static_cast<int64_t>(std::floor(clock));
        for(int64_t second=currentSecond-int64_t(cohortCount)+1;second<=currentSecond;second++) {
            const size_t bucket=size_t((second%int64_t(cohortCount)+int64_t(cohortCount))%int64_t(cohortCount));
            const auto &cohort=cohorts[bucket]; if(cohort.second!=second) continue;
            for(size_t j=0;j<cohort.puffs.size();j++) { const size_t slot=(bucket<<24)|j; appendPuff(cohort.puffs[j],slot,1.f); }
        }
        for(const auto &f:flashes) { float age=clock-f.birth; if(age<0||age>=.45f)continue;
            float scale=f.type==MissileVfxType::Kinzhal?11.f:f.type==MissileVfxType::Kalibr?7.f:5.f;
            float size=scale*(.35f+age*2.f),alpha=.9f*(1.f-age/.45f);
            const auto p=f.position+worldOrigin;
            pushSprite({simd_make_float4(p,size),simd_make_float4(0,1,0,size),{age,.45f,2,0},{1.f,.31f,.045f,alpha}}, simd_length_squared(p-eye));
        }
        for(const auto &head:heads) if(head.params.z<=3.5f) {
            auto sprite=head; sprite.positionSize.xyz+=worldOrigin;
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
        sortedSprites.reserve(coneStart+heads.size());
        for(size_t i=0;i<coneStart;++i) {
            spriteDistSq[i]=sortKeys[i].distSq;
            sortedSprites.push_back(sprites[sortKeys[i].index]);
        }
        for(const auto &head:heads) if(head.params.z>3.5f && head.params.z<6.5f) { auto vol=head; vol.positionSize.xyz+=worldOrigin; sortedSprites.push_back(vol); }
        if(sortedSprites.empty())return batch;
        // Render copies only, after rebasing. The shader premultiplies once.
        for(auto& sprite:sortedSprites) {
            const auto center=sprite.positionSize.xyz;
            if(sprite.params.z<.5f || (sprite.params.z>3.5f && sprite.params.z<4.5f)) {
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
            [e setFragmentBuffer:batch.buffer offset:batch.bufferOffset+beginSprite*sizeof(MissileVfxSprite) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:endSprite-beginSprite];
        }
        if(wantCones) {
            [e setVertexBuffer:batch.buffer offset:batch.bufferOffset+batch.spriteCount*sizeof(MissileVfxSprite) atIndex:1];
            [e setFragmentBuffer:batch.buffer offset:batch.bufferOffset+batch.spriteCount*sizeof(MissileVfxSprite) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:36 instanceCount:batch.coneCount];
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
