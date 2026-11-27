#pragma once
#import <Metal/Metal.h>
#include "engine/src/libs/shared_headers/include/shared/sea_ai/focused_contact_art.hpp"
#include "engine/src/libs/shared_headers/include/shared/sea_ai/phonk_warhead.hpp"
#include <simd/simd.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <zlib.h>
#include "cluster_impact_smoke_flow_data.hpp"

namespace storm_metal {
inline constexpr unsigned thermobaricWarhead = storm::ship::phonk::thermobaricWarhead;
inline constexpr unsigned tandemWarhead = storm::ship::phonk::tandemWarhead;
inline constexpr unsigned focusedContactStyle = storm::focused_contact_art::style;
static_assert(thermobaricWarhead == 6, "Update the Metal warhead wire value too");

// A stateless, depth-occluded impact volume. The caller owns impact lifetimes,
// ordering, visibility and a frame-wide budget. Coordinates follow the existing
// nuclear renderer: center is game space, worldOrigin is the renderer's rebase.
enum class ClusterImpactSurface : unsigned { Sea = 0, Land = 1, Air = 2 };
inline constexpr float clusterImpactLifetime = 4.0f;
inline constexpr float clusterImpactLife(unsigned warhead) {
    return warhead == focusedContactStyle ? storm::focused_contact_art::lifetime : warhead == 4 ? 6.5f :
           warhead == thermobaricWarhead ? 5.f : warhead == tandemWarhead ? clusterImpactLifetime + storm::ship::phonk::tandemDelay : clusterImpactLifetime;
}

inline constexpr const char *clusterImpactMSL = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct ClusterImpactUniforms { float4x4 inverseVP, viewProjection; float4 eye, centerRadius, params, viewport, incoming, volumeParams, waveParams; };
vertex float4 cluster_impact_vs(uint i [[vertex_id]]) {
    constexpr float2 p[3]={float2(-1,-1),float2(3,-1),float2(-1,3)};
    return float4(p[i],0,1);
}
float3 ciUnproject(float2 pixel,float d,constant ClusterImpactUniforms &u) {
    float2 ndc=(pixel-u.viewport.xy)/u.viewport.zw*float2(2,-2)+float2(-1,1);
    float4 p=u.inverseVP*float4(ndc,d,1); return p.xyz/p.w;
}
// Brief velocity-aligned sparks, emitted into free space or above a surface.
uint ciBits(uint x) { x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x; }
float2 ciPair(uint x) { return float2(x&65535u,x>>16)*(1./65535.); }
float4 ciWarheadSparks(float3 origin,float3 ray,float stop,float age,float kind,float seed,bool air) {
    if(kind<2.5 || age>0.85) return 0;
    float light=0;
    for(uint j=0;j<24;j++) {
        if(kind>3.5 && j>=16) break;
        uint hash=ciBits(as_type<uint>(seed)^(j*0x9e3779b9u));
        float2 ra=ciPair(hash),rb=ciPair(ciBits(hash+1u)),rc=ciPair(ciBits(hash+2u));
        float2 re=ciPair(ciBits(hash+3u));
        float2 dir=normalize(ra*2.-1.+float2(1e-4,0));
        float delay=rc.x*.10, t=age-delay;
        float lifetime=.25+.40*re.x;
        if(t<=0. || t>=lifetime) continue;
        float speed=kind<3.5 ? 1.1+1.5*rb.x : .45+.75*rb.x;
        float vertical=air ? (rb.y*2.-1.) : (.2+.8*rb.y);
        float horizontal=sqrt(max(0.,1.-vertical*vertical));
        float3 initial=float3(dir.x*horizontal,vertical,dir.y*horizontal)*speed;
        float3 velocity=initial-float3(0.,1.4*t,0.);
        float3 point=initial*t-float3(0.,.7*t*t,0.);
        float streakLength=(.008+.022*rc.y)*min(length(velocity)/speed,1.);
        float3 trail=normalize(velocity+float3(1e-5))*streakLength;
        float3 start=point-trail,axis=trail;float3 w=origin-start;
        float b=dot(ray,axis),c=dot(axis,axis),d=dot(ray,w),e=dot(axis,w);
        float along=(b*e-c*d)/max(c-b*b,1e-6),h=clamp((e+b*along)/max(c,1e-6),0.,1.);
        along=dot(start+axis*h-origin,ray);
        if(along>0 && along<stop && (air || point.y>0)) {
            float dist=length(origin+ray*along-(start+axis*h));
            float width=.0015+.0015*re.y;
            float shape=1-smoothstep(width*.5,width*1.8,dist);
            float fade=smoothstep(0.,.025,t)*(1.-smoothstep(lifetime*.45,lifetime,t));
            light+=shape*fade*(.4+.6*rc.y)*smoothstep(0.,.08,stop-along);
        }
    }
    float alpha=1-exp(-light*.8); return float4(float3(3.5,1.25,.16)*alpha,alpha);
}
// Stylized directional impact flash, not a second explosion or penetration model.
// One bounded analytic ellipsoid follows the incoming visual axis; no VDB,
// smoke, pressure refraction or additional gameplay event is evaluated here.
float4 ciTandemPrecursor(float3 origin,float3 ray,float stop,float age,float3 incoming,float lifetime) {
    float pulse=smoothstep(0.,lifetime*.075,age)*(1.-smoothstep(lifetime*.28,lifetime,age));
    if(pulse<=0.)return 0;
    float3 axis=normalize(incoming);
    float3 q=origin+axis*.18;
    float along=dot(q,axis),direction=dot(ray,axis);
    float width=.10+.30*age;
    float3 o=(q-axis*along)/width+axis*(along/.65);
    float3 r=(ray-axis*direction)/width+axis*(direction/.65);
    float a=dot(r,r),b=dot(o,r),c=dot(o,o)-1.;
    float discriminant=b*b-a*c;
    if(discriminant<=0.||a<=1e-8)return 0;
    float root=sqrt(discriminant);
    float near=max(0.,(-b-root)/a),far=min(stop,(-b+root)/a);
    if(far<=near)return 0;
    float alpha=(1.-exp(-(far-near)*8.))*pulse;
    float3 color=mix(float3(3.8,.65,.08),float3(5.0,3.3,1.5),pulse*.65);
    return float4(color*alpha,alpha);
}
// An authored contact glint: one short ribbon terminating at the known
// scene point, not an actor, a flight simulation, or a second blast.
float ciFocusedChord(float3 origin,float3 ray,float stop,float3 axis,float back,float reach,float width) {
    float3 shifted=origin+axis*back;
    float axial=dot(shifted,axis),along=dot(ray,axis);
    float3 o=(shifted-axis*axial)/width+axis*(axial/reach);
    float3 r=(ray-axis*along)/width+axis*(along/reach);
    float a=dot(r,r),b=dot(o,r),c=dot(o,o)-1.f;
    float det=b*b-a*c;
    if(det<=0.f||a<=1.e-8f)return 0.f;
    float root=sqrt(det);
    float near=max(0.f,(-b-root)/a),far=min(stop,(-b+root)/a);
    if(far<=near)return 0.f;
    return saturate((far-near)*sqrt(a)*.5f);
}
float4 ciFocusedContact(float3 origin,float3 ray,float stop,float age,float3 axis,float life) {
    float phase=age/life;
    float pulse=smoothstep(0.f,.065f,phase)*(1.f-smoothstep(.15f,1.f,phase));
    if(pulse<=0.f)return 0.f;
    // A joined flame tongue with its tip at the same contact, never a
    // separate glowing bead. Retraction and opacity share one envelope.
    float retract=smoothstep(.09f,.91f,phase);
    float reach=mix(.36f,.12f,retract);
    float back=reach*.62f;
    float flame=ciFocusedChord(origin,ray,stop,axis,back,reach,mix(.105f,.057f,retract));
    float hot=ciFocusedChord(origin,ray,stop,axis,back*.8f,reach*.86f,.054f);
    float contact=ciFocusedChord(origin,ray,stop,axis,0.f,.082f,.096f);
    float warm=flame*.72f,bright=hot*.62f,tip=contact*.58f;
    // Flame colors only; one premultiplied depth-clipped flash.
    float3 color=float3(1.60f,.25f,.018f)*warm + float3(2.60f,1.34f,.16f)*bright + float3(2.8f,2.08f,1.30f)*tip;
    return float4(color*pulse,saturate(warm+bright+tip)*pulse);
}
// Cosmetic medium presets for the shared ordinary impact. Free-space still
// uses the separate authored midair volume and the same renderer/clock.
struct CiGroundArt { float fireWidth,fireHeight,fireEnergy,ashWidth,ashLift,ashOpacity,footSoftness; float3 ashLight,ashShadow; };
CiGroundArt ciGroundArt(bool water) {
    if(water) return {.31f,-.42f,1.30f,.13f,.08f,1.43f,.108f,float3(.44f,.52f,.57f),float3(.073f,.094f,.115f)};
    return {.20f,-.32f,1.45f,.095f,.13f,1.57f,.075f,float3(.51f,.449f,.385f),float3(.115f,.081f,.064f)};
}
float ciFlameLobe(float3 uv,float3 center,float3 scale) {
    float3 v=(uv-center)/scale;
    return 1.f-smoothstep(.30f,1.f,dot(v,v));
}
fragment float4 cluster_impact_fs(float4 pixel [[position]],constant ClusterImpactUniforms &u [[buffer(0)]],
                                  depth2d<float,access::read> depth [[texture(0)]],texture3d<float> volumeA [[texture(4)]],texture3d<float> volumeB [[texture(5)]],texture2d<float> background [[texture(6)]],texture3d<float> flowA [[texture(7)]],texture3d<float> flowB [[texture(8)]]) {
    uint2 ij=min(uint2(pixel.xy),uint2(depth.get_width()-1,depth.get_height()-1));
    float d=depth.read(ij), radius=u.centerRadius.w;
    bool reverseZ=u.waveParams.y>0.5;
    float3 ray=normalize(ciUnproject(pixel.xy,reverseZ?0.:1.,u)-u.eye.xyz);
    bool hasScene=reverseZ ? d>0. : d<1.;
    float stop=hasScene ? max(0.,dot(ciUnproject(pixel.xy,d,u)-u.eye.xyz,ray))/radius : 1e7;
    float3 origin=(u.eye.xyz-u.centerRadius.xyz)/radius;
    if(u.waveParams.z>0.f)return ciFocusedContact(origin,ray,stop,u.params.x,u.incoming.xyz,u.waveParams.z);
    if(u.incoming.w>0.)return ciTandemPrecursor(origin,ray,stop,u.params.x,u.incoming.xyz,u.incoming.w);
    float3 safe=select(ray,select(float3(-1e-6),float3(1e-6),ray>=0),abs(ray)<1e-6);
    bool air=u.params.y>1.5;
    bool thermo=u.params.w>5.5;
    bool midair=air;
    float age=u.params.x*(.78+.44*fract(abs(u.params.z)*.618));
    float expansion=min(1.2,.18+age*2.2), rise=max(0.,age-.55)*.09;
    float volumeBound=expansion*1.28;
    float shockBound=age<.48 ? .12+age*3.45 : 0.;
    float bound=midair ? max(1.3,thermo?0.:shockBound) : u.params.w==3 && u.params.x<1.4 ? clamp(.4+4.2*u.params.x,2.,4.) : 2.0;
    float airExtent=1.4*u.volumeParams.w;
    float lowY=midair ? (air ? -1.3 : -.2) : -.2;
    float highY=midair ? 1.3 : 2.8;
    float3 a=(float3(-bound,lowY,-bound)-origin)/safe, b=(float3(bound,highY,bound)-origin)/safe;
    float3 lo=min(a,b),hi=max(a,b);
    float near=max(0.,max(lo.x,max(lo.y,lo.z))),far=min(stop,min(hi.x,min(hi.y,hi.z)));
    if(far<=near) return 0;
    bool sampleVolume=true;
    bool ordinarySurface=!midair && u.params.w==1.;
    const CiGroundArt art=ciGroundArt(u.params.y<.5f);
    float ash=ordinarySurface ? smoothstep(.30,.83,age)*(1.-smoothstep(1.9,3.4,u.params.x)) : 0.;
    float fireForm=ordinarySurface ? (1.-smoothstep(.47,1.17,age)) : 0.;
    float blossom=smoothstep(.045f,.40f,age);
    // Early fire pushes out while it is low. Later ash is free to lift,
    // but the visible orange phase no longer grows into an upright torch.
    float horizontalShape=1.+art.ashWidth*ash+art.fireWidth*fireForm*blossom;
    float verticalShape=1.+art.fireHeight*fireForm+art.ashLift*ash;
    float angle=u.volumeParams.y,ca=cos(angle),sa=sin(angle);
    // Match the ray interval to the same authored UV box for both surface and
    // airborne volumes. Marching the larger spray/shock bounds wasted most of
    // the 16 density samples outside the surface texture, causing coarse bands.
    float3 vo=midair ? float3((ca*origin.x-sa*origin.z)/(1.4*u.volumeParams.z)+.5,(sa*origin.x+ca*origin.z)/(1.4/u.volumeParams.z)+.39,origin.y/u.volumeParams.w+.10) : float3((ca*origin.x-sa*origin.z)/(2.0*u.volumeParams.z)+.5,origin.y/(2.8*u.volumeParams.w),(sa*origin.x+ca*origin.z)/(2.0/u.volumeParams.z)+.5);
    float3 vr=midair ? float3((ca*ray.x-sa*ray.z)/(1.4*u.volumeParams.z),(sa*ray.x+ca*ray.z)/(1.4/u.volumeParams.z),ray.y/u.volumeParams.w) : float3((ca*ray.x-sa*ray.z)/(2.0*u.volumeParams.z),ray.y/(2.8*u.volumeParams.w),(sa*ray.x+ca*ray.z)/(2.0/u.volumeParams.z));
    if(ordinarySurface && (ash>0. || fireForm>0.)) {
        float3 form=float3(horizontalShape,verticalShape,horizontalShape);
        float3 groundCentered=float3(.5,0.,.5);
        vo=groundCentered+(vo-groundCentered)/form;
        vr/=form;
    }
    float3 vs=select(vr,select(float3(-1e-6),float3(1e-6),vr>=0),abs(vr)<1e-6);
    float3 t0=-vo/vs,t1=(1.-vo)/vs;
    float3 vl=min(t0,t1),vh=max(t0,t1);
    near=max(near,max(vl.x,max(vl.y,vl.z)));
    far=min(far,min(vh.x,min(vh.y,vh.z)));
    sampleVolume=far>near;
    constexpr sampler volumeSampler(coord::normalized,address::clamp_to_edge,filter::linear);
    // Let the ordinary surface effect read in three phases: a warm-white
    // center, the existing fire, then a distinct ash silhouette. All three
    // belong to the same depth-clipped footprint and the same two textures.
    float ashMin=1.-.25*ash, ashMax=1.+art.ashOpacity*ash;
    // Approximate self-shadowing from a nearby sample toward a common world
    // light, mapped into the very same authored volume and temporal key pair.
    // No additional texture resource, render pass, or real light source.
    float3 lightOffset=float3((ca*.072+sa*.046)/u.volumeParams.z,.087,(sa*.072-ca*.046)*u.volumeParams.z);
    float fireGrade=ordinarySurface ? smoothstep(.055,.18,age)*(1.-smoothstep(.45,.94,age)) : 0.;
    float off=.07f+.075f*blossom;
    float flankLift=.20f+.09f*blossom;
    float3 flank1=float3(.50f-off,flankLift,.50f+.037f*blossom);
    float3 flank2=float3(.50f+off,flankLift+.106f,.5f-.056f*blossom);
    float3 flankSpan=float3(.25f,.32f,.25f)*(.84f+.16f*blossom);
    float whiteCore=ordinarySurface ? 1.-smoothstep(.038,.15,age) : 0.;
    float3 flashColor=float3(5.,3.4,1.5)+float3(.42,1.04,1.43)*whiteCore;
    // A shallow close ray crosses many voxels under the bright lower edge.
    // Sixteen evenly spaced points projected that density as horizontal
    // slices. Integrate a bounded texel-relative interval on the close
    // ordinary effect; distant views and other styles keep their budget.
    // A negative special value means an optional authored smoke transport;
    // positive values remain exclusive to the short focused contact effect.
    const bool alignSmoke=ordinarySurface&&u.waveParams.z<0.f;
    float interval=far-near;
    const float rayStep=interval/16.f;
    const bool closeOrdinary=sampleVolume && ordinarySurface && u.waveParams.w>.16f;
    // The expanded volume can occupy hundreds of pixels even at Performance
    // scale. Only at that magnification reveal the interior fire filaments.
    const float nearFire=ordinarySurface ? smoothstep(.16f,.37f,u.waveParams.w)*fireGrade : 0.f;


    float detail=0.f, fineStep=rayStep;
    if(closeOrdinary) {
        detail=smoothstep(.16f,.33f,u.waveParams.w)*(1.f-smoothstep(.50f,.83f,abs(ray.y)));
        const float texelRate=max(abs(vr.x),max(abs(vr.y),abs(vr.z)))*64.f;
        const float stepByTexels=1.f/max(texelRate*.96f,1.e-5f);
        fineStep=clamp(stepByTexels,interval/48.f,rayStep);
    }
    float trans=1.; float3 color=0;
    const uint limit=closeOrdinary ? 48u : 16u;
    float traced=0.f;
    float lastLight=-1.e6f, obstruction=0.f;
    for(uint i=0;i<limit && sampleVolume;i++) {
        // Weight the final partial segment rather than redistributing every
        // sample when the camera or opaque depth crosses a voxel boundary.
        float step=rayStep;
        if(closeOrdinary) {
            float height=vo.y+vr.y*(near+traced+.5f*fineStep);
            // The long, shallow rays at the base are where the visible
            // staircase accumulates. Do not double the whole smoke bank.
            float base=1.f-smoothstep(.40f,.76f,height);
            // A few more texel-weighted intervals above the base are only
            // useful for a large and actively lit fire.
            base=max(base,nearFire*.64f*(1.f-smoothstep(.61f,.95f,height)));
            step=min(mix(rayStep,fineStep,detail*base),interval-traced);
        }
        if(step<=0.f) break;
        float t=near+(closeOrdinary ? traced+.5f*step : (float(i)+.5f)*step);
        traced+=step;
        float3 p=origin+ray*t;
        // One UV transform owns both bounds and integration; surface Y stays rooted.
        float3 uv=vo+vr*t;
        if(any(uv<0.)||any(uv>1.))continue;
        float3 ua=uv,ub=uv;
        if(alignSmoke) {
            // Pull both stored keys back along their local correspondence
            // vectors, with a contact-pinned base and exact key endpoints.
            float gain=-u.waveParams.z*(12.f/64.f)*smoothstep(.060f,.18f,uv.y);
            ua-=flowA.sample(volumeSampler,uv).rgb*(u.volumeParams.x*gain);
            ub-=flowB.sample(volumeSampler,uv).rgb*((1.f-u.volumeParams.x)*gain);
        }
        float2 f=mix(volumeA.sample(volumeSampler,ua).rg,volumeB.sample(volumeSampler,ub).rg,u.volumeParams.x)*float2(2.,midair?2.:8.);
        if(thermo && !air) f.x*=8.;
        f*=1.-smoothstep(u.params.w>3.5?5.8:3.3,u.params.w>3.5?6.5:4.0,u.params.x);
        // The luminous phase cools sooner than the authored soot so a rapid
        // chain keeps its newest flashes legible instead of a continuous slab.
        f.y*=exp(-age*(midair?1.5:u.params.w>3.5?.85:1.6));
        if(ordinarySurface && f.y>0.f) {
            // Shape the authored heat into three overlapping, seed-rotated
            // crowns. They share one source and change continuously with age.
            // The authored cool density proceeds independently into smoke.
            float core=ciFlameLobe(uv,float3(.5f,.27f,.5f),float3(.32f,.43f,.32f));
            float sides=max(ciFlameLobe(uv,flank1,flankSpan),ciFlameLobe(uv,flank2,flankSpan)*.86f);
            float lobes=saturate(max(.87f*core,sides)+.19f*min(core,sides));
            float2 radial=uv.xz-.5f;
            float anchored=1.f-smoothstep(.018f,.105f,dot(radial,radial));
            float floorFade=smoothstep(.015f,art.footSoftness,uv.y);
            // Preserve a compact contact foot and soften the broad plane cut
            // outside it rather than painting an orange decal on the water.
            float foot=mix(floorFade,mix(.68f,1.f,floorFade),anchored);
            f.y*=(.09f+.91f*lobes)*foot*(1.+art.fireEnergy*fireGrade-.55f*ash);
            if(nearFire>.02f && f.y>.16f) {
                // Band-limited density-linked strands in the volume's own
                // coordinates: no screen grain, extra sprites or texture
                // reads, and no visible pattern on distant effects.
                float3 q=uv*float3(98.f,69.f,87.f);
                float curl=sin(dot(q,float3(.61f,-.24f,.37f))-age*2.4f);
                float weave=sin(dot(q,float3(-.47f,.53f,.63f))+.91f*curl+age*3.1f);
                float grain=sin(dot(q,float3(.34f,.58f,-.45f))+weave*.71f);
                float detail=smoothstep(.13f,.65f,f.y)*nearFire;
                f.y*=1.f+detail*(.26f*weave+.16f*grain-.038f);
            }
        }
        // A short, spatial initiation flash covers the first simulated frames;
        // the authored volume remains the evolving body of the explosion.
        float3 flashOffset=p-float3(0,air?0.:.16,0);
        float flash=midair ? exp(-dot(flashOffset,flashOffset)*42.)*(1.-smoothstep(.025,.12,age))*2.0 :
                            exp(-dot(flashOffset,flashOffset)*12.)*(1.-smoothstep(.04,.22,age));
        if(ordinarySurface) {
            // Two joined, quickly lost lobes interrupt the pasted round halo.
            // The authored flame channel takes over rather than extending it.
            float3 roll=float3(ca*.075,.09,sa*.075);
            float3 aCore=(flashOffset-roll)*float3(3.2,4.9,3.2);
            float3 bCore=(flashOffset+roll*.68)*float3(4.5,3.3,4.5);
            float paired=max(saturate(1.-dot(aCore,aCore)),saturate(1.-dot(bCore,bCore))*.72);
            flash=paired*paired*(1.-smoothstep(.032,.163,age));
        }
        float soot=f.x*(midair?3.:3.2);
        float3 smoke=mix(float3(.24,.27,.30),float3(.30,.25,.20),min(u.params.y,1.))*(.55+.45*uv.y);
        if(thermo && !air) smoke=mix(float3(.44,.46,.47),float3(.47,.42,.36),u.params.y)*(.7+.3*uv.y);
        float3 smokeLight=smoke*f.x*(midair?3.:3.2);
        if(ordinarySurface && (ash>0. || fireGrade>0.) && soot>.022f) {
            // Integrate fine emission independently of lower-frequency sky
            // light. Do not repeat the same two shadow taps at every step.
            if(!closeOrdinary || t-lastLight>=rayStep*.94f) {
                float3 litUv=uv+lightOffset;
                obstruction=any(litUv<0.)||any(litUv>1.) ? 0. :
                    mix(volumeA.sample(volumeSampler,ua+lightOffset).r,volumeB.sample(volumeSampler,ub+lightOffset).r,u.volumeParams.x);
                lastLight=t;
            }
            float sky=(1.-saturate(obstruction*3.6));
            sky*=sky;
            float2 radial=uv.xz-.5f;
            float skirt=smoothstep(.10f,.24f,dot(radial,radial));
            float form=clamp(ashMin+(uv.y-.025)*9.7*ash,ashMin,ashMax)*(1.f-.58f*ash*skirt);
            const float shading=smoothstep(.022f,.076f,soot);
            soot*=mix(1.f,form,shading);
            float3 ashTone=mix(art.ashShadow,art.ashLight,sky)*(.66+.34*uv.y);
            float warmScatter=fireGrade*(1.-smoothstep(.23,.76,uv.y))*.17;
            smokeLight=(mix(smoke,ashTone,ash*shading)+float3(1.,.37,.12)*(warmScatter*shading))*soot;
        }
        float density=soot+f.y*(midair?.8:.35)+flash*1.5;
        float alpha=1-exp(-density*step);
        float3 emission=midair ? mix(float3(5.,1.6,.15),float3(9.,5.,1.),saturate(f.y)) : mix(float3(1.7,.18,.015),float3(4.0,2.2,.65),saturate(f.y*.3));
        emission*=u.params.w==2.?1.:thermo?1.18:u.params.w==4.?1.12:1.16;
        float3 light=smokeLight+emission*f.y*(midair?5.:.35)+flashColor*flash*1.5;
        color+=trans*alpha*light/max(density,1e-4); trans*=1-alpha;
        if(trans<.025)break;
    }
    // Preserve the brighter heat filaments before the UNORM write. Scale
    // the clipping channel gently; don't scale away differences in the
    // other channels that still describe the inner fire and lighter tips.
    if(ordinarySurface && age>.16f && age<.96f && color.r>color.b+.04f) {
        float knee=u.params.y<.5f?.75f:.71f;
        float e=max(0.f,color.r-knee);
        float red=knee+e/(1.f+e/(.135f+.03f*(1.f-trans)));
        float greenE=max(0.f,color.g-.86f);
        float green=.86f+greenE/(1.f+greenE/.102f);
        float ramp=smoothstep(.16f,.24f,age)*(1.f-smoothstep(.81f,.96f,age));
        color.r=mix(color.r,min(color.r,red),ramp);
        color.g=mix(color.g,min(color.g,min(green,color.r*.973f)),ramp);
    }
    float4 combined=float4(color,1-trans);
    // A brief, depth-tested compression shell. It adds no sampled image, so it
    // cannot project a shifted rectangular piece of the background.
    if(thermo && age<.30) {
        float front=.08+age*3.6, t=-dot(origin,ray);
        if(t>0. && t<stop) {
            float radial=length(origin+ray*t);
            float delta=(radial-front)/(.025+.025*front);
            float strength=.05*exp(-delta*delta)*smoothstep(.005,.04,age)*(1.-smoothstep(.12,.30,age));
            float4 shell=float4(float3(.72,.78,.80)*strength,strength);
            combined=shell+combined*(1.-shell.a);
        }
    }
    if(ordinarySurface && age<.48f) {
        // A subtle, local expanding accent instead of pulling a bright copy
        // of the surrounding scenery inward across the heat. Use the same
        // frame's depth, but do not read or smear the background color.
        float3 rel=origin-float3(0.f,.13f,0.f);
        // The cue stays near the local fire, with an incomplete edge instead
        // of a perfect screen-space dome. Fade through haze, not scene pixels.
        float3 flatRay=ray*float3(1.f,2.1f,1.f);
        float3 flatRel=rel*float3(1.f,2.1f,1.f);
        float t=-dot(flatRel,flatRay)/dot(flatRay,flatRay);
        float front=.12f+age*2.50f;
        if(t>0.f && t<stop) {
            float3 q=flatRel+flatRay*t;
            float edge=(length(q)-front)/(.045f+.10f*front);
            float side=smoothstep(.04f,.37f,q.y);
            float texture=smoothstep(-.42f,.36f,(q.x*ca+q.z*sa)*1.7f+q.y*.75f);
            float strength=.084f*exp(-edge*edge)*side*texture*smoothstep(.012f,.068f,age)*(1.f-smoothstep(.14f,.39f,age));
            float3 rim=u.params.y<.5f ? float3(.77f,.86f,.89f) : float3(.94f,.78f,.59f);
            float4 cue=float4(rim*strength,strength);
            combined=cue+combined*(1.f-cue.a);
        }
    }
    // A short expanding spherical pressure front bends a single pre-salvo
    // scene snapshot on adjacent styles only. Ordinary surface effects above
    // are independent of whatever other draws requested a snapshot.
    if(!ordinarySurface && !thermo && u.waveParams.x>.5 && age<.48) {
        float3 center=float3(0.,thermo?0.:.12,0.), rel=origin-center;
        float front=.12+age*3.45, b=dot(rel,ray),disc=b*b-dot(rel,rel)+front*front;
        if(disc>0.) {
            float root=sqrt(disc),t=-b-root;if(t<0.)t=-b+root;
            if(t>0. && t<stop) {
                float3 p=origin+ray*t,normal=normalize(p-center);
                float fade=(1.-smoothstep(.15,.48,age))*smoothstep(.01,.06,age);
                float4 a=u.viewProjection*float4(u.centerRadius.xyz+p*radius,1.);
                float4 bpos=u.viewProjection*float4(u.centerRadius.xyz+(p+normal*.045*fade)*radius,1.);
                if(a.w>1e-5 && bpos.w>1e-5) {
                    float2 size=float2(background.get_width(),background.get_height());
                    float2 uv=pixel.xy/size;
                    float2 shift=(bpos.xy/bpos.w-a.xy/a.w)*float2(.5,-.5)*u.viewport.zw/size;
                    constexpr sampler screenSampler(coord::normalized,address::clamp_to_edge,filter::linear);
                    float3 original=background.sample(screenSampler,uv).rgb;
                    float2 shifted=clamp(uv+shift,float2(0.),float2(1.)-1./size);
                    float shiftedDepth=depth.read(uint2(shifted*size));
                    bool shiftedHasScene=reverseZ ? shiftedDepth>0. : shiftedDepth<1.;
                    bool compatible=hasScene==shiftedHasScene;
                    if(compatible && hasScene)
                        compatible=length(ciUnproject(pixel.xy,d,u)-ciUnproject(shifted*size,shiftedDepth,u))<radius*2.;
                    if(compatible) {
                        float3 bent=background.sample(screenSampler,shifted).rgb;
                        combined.rgb+=(bent-original)*fade*(1.-combined.a);
                    }
                }
            }
        }
    }
    float4 sparks=thermo ? float4(0.) : ciWarheadSparks(origin,ray,stop,age,u.params.w,u.params.z,air);
    return sparks+combined*(1-sparks.a);
}
// One source-space field, with independently occupied heat and ash. Reuses the
// bounded front-to-back volume and depth contract of the legacy surface path.
float ciFrontNoise(float3 p) {
    float3 i=floor(p),t=fract(p);
    t=t*t*(3.-2.*t);
    uint3 a=as_type<uint3>(int3(i));
    uint h=a.x*1597334677u ^ a.y*3812015801u ^ a.z*2798796415u;
    auto n=[](uint v){return float(ciBits(v)&65535u)*(1./65535.);};
    // Offsets are integer coordinates before hashing, not discontinuous masks.
    uint hx=(a.x+1u)*1597334677u ^ a.y*3812015801u ^ a.z*2798796415u;
    uint hy=a.x*1597334677u ^ (a.y+1u)*3812015801u ^ a.z*2798796415u;
    uint hxy=(a.x+1u)*1597334677u ^ (a.y+1u)*3812015801u ^ a.z*2798796415u;
    uint oldZ=a.z*2798796415u,newZ=(a.z+1u)*2798796415u;
    float4 lo=float4(n(h),n(hx),n(hy),n(hxy));
    float4 hi=float4(n(h^oldZ^newZ),n(hx^oldZ^newZ),n(hy^oldZ^newZ),n(hxy^oldZ^newZ));
    return mix(mix(mix(lo.x,lo.y,t.x),mix(lo.z,lo.w,t.x),t.y),mix(mix(hi.x,hi.y,t.x),mix(hi.z,hi.w,t.x),t.y),t.z);
}
struct CiMotionLobe { float3 o, inv; float opacity, roll; };
float ciFrontDist(float3 p,thread const CiMotionLobe&v) {
    float3 q=(p-v.o)*v.inv;
    return dot(q,q);
}
float4 ciSurfaceBody(float3 origin,float3 ray,float3 safe,float stop,float age,
                    float ca,float sa,bool water,float projected,float renderRadius) {
    float3 a=(float3(-1.62f,.008f,-1.62f)-origin)/safe,b=(float3(1.62f,2.79f,1.62f)-origin)/safe;
    float3 entry=min(a,b),exit=max(a,b);
    float n=max(0.f,max(entry.x,max(entry.y,entry.z))),f=min(stop,min(exit.x,min(exit.y,exit.z)));
    if(f<=n) return 0.f;
    const float burnIn=smoothstep(.023f,.12f,age),burnOut=1.f-smoothstep(.34f,.79f,age);
    const float lightLife=burnIn*burnOut;
    // Cap the flame's artistic extent separately from soot.
    // View-independent: changing the camera does not resize the effect.
    const float flameScale=min(1.f,(water?4.15f:4.55f)/renderRadius);
    const float ashLife=smoothstep(.14f,.53f,age)*(1.f-smoothstep(2.55f,3.88f,age));
    const float pulse=(1.f-smoothstep(.010f,.085f,age));
    const float open=smoothstep(.022f,.51f,age);
    float3 axis=float3(ca,0.f,sa),side=float3(-sa,0.f,ca);
    float2 speed=water?float2(.93f,.79f):float2(.79f,1.03f);
    float s=1.f+open*.5f;
    thread CiMotionLobe fire[4]={
        { axis*(.06f+.27f*open)+float3(0.f,.185f+.26f*open,0.f),
          1.f/(float3(.23f,.34f,.23f)*s*float3(speed.x,speed.y,speed.x)),1.f,.21f},
        { -axis*(.07f+.36f*open)+side*.12f+float3(0.f,.115f+.28f*open,0.f),
          1.f/(float3(.21f,.35f,.21f)*s*float3(speed.x,speed.y,speed.x)),.91f,.61f},
        { side*(.04f+.36f*open)+float3(0.f,.115f+.15f*open,0.f),
          1.f/(float3(.192f,.26f,.192f)*s*float3(speed.x,speed.y,speed.x)),.77f,1.17f},
        { -side*(.04f+.26f*open)+axis*.1f+float3(0.f,.13f+.21f*open,0.f),
          1.f/(float3(.175f,.30f,.175f)*s*float3(speed.x,speed.y,speed.x)),.83f,1.51f}};
    const float lift=smoothstep(.08f,2.35f,age), spread=smoothstep(.10f,1.95f,age);
    float3 wind=axis*(.08f+.18f*lift)*lift;
    float heatFoot=(1.f-smoothstep(.53f,1.92f,age));
    for(uint i=0;i<4u;++i) {
        fire[i].o*=flameScale;
        fire[i].inv/=flameScale;
    }
    thread CiMotionLobe ash[5]={
        {wind+axis*(.15f+.20f*spread)+float3(0.f,.33f+.87f*lift,0.f),
         1.f/float3(.22f+.18f*spread,.32f+.09f*spread,.24f+.16f*spread),1.f,.39f},
        {wind-axis*(.08f+.30f*spread)+side*.14f+float3(0.f,.29f+1.10f*lift,0.f),
         1.f/float3(.25f+.19f*spread,.29f+.12f*spread,.24f+.15f*spread),.88f,.84f},
        {wind+side*(.19f+.18f*spread)+float3(0.f,.26f+.72f*lift,0.f),
         1.f/float3(.25f+.135f*spread,.28f+.11f*spread,.23f+.19f*spread),.81f,1.23f},
        {wind-side*(.10f+.20f*spread)+axis*.09f+float3(0.f,.25f+.79f*lift,0.f),
         1.f/float3(.19f+.18f*spread,.34f+.08f*spread,.20f+.16f*spread),.99f,1.65f},
        {wind*.36f+float3(0.f,.15f+.43f*lift,0.f),1.f/float3(.19f+.11f*spread,.29f+.20f*lift,.21f+.08f*spread),.65f*heatFoot,2.01f}};
    // Vary spacing continuously across distance. The last partial segment
    // has vanishing weight when a ray starts to take one more sample.
    const float wanted=mix(18.f,26.f,smoothstep(.12f,.36f,projected));
    const uint count=uint(ceil(wanted));
    const float step=(f-n)/wanted;
    float trans=1.f;float3 result=0.f;
    const float3 sky=water?float3(.385f,.435f,.465f):float3(.42f,.408f,.375f);
    const float3 dark=water?float3(.078f,.092f,.112f):float3(.085f,.070f,.061f);
    for(uint i=0;i<count&&trans>.035f;++i) {
        const float segment=n+float(i)*step;
        const float length=min(step,f-segment);
        float3 p=origin+ray*(segment+length*.5f);
        float heatDist=8.f,ashDist=8.f; float4 heatShape=0.f;
        if(lightLife>.002f) {
            for(uint j=0;j<4u;++j){
                float3 q=(p-fire[j].o)*fire[j].inv;
                q.xz-=side.xz*(q.y*q.y*.18f+q.y*(fire[j].roll-.6f)*.31f);
                float v=dot(q,q)+(1.f-fire[j].opacity)*.16f;
                heatShape[j]=v;heatDist=min(heatDist,v);
            }
        }
        if(ashLife>.002f) {
            for(uint j=0;j<5u;++j) ashDist=min(ashDist,ciFrontDist(p,ash[j]));
        }
        if(heatDist>1.49f&&ashDist>1.55f&&(pulse<.002f||dot(p,p)>.16f)) continue;
        // Advected coordinates continuously carry solid material breakup. No
        // per-frame seed, clip-space noise, interpolated sprite or stored key.
        float3 world=float3(dot(p,axis),p.y,dot(p,side));
        float3 q=world*float3(7.1f,5.6f,7.1f)-float3(.12f,.84f,.07f)*age;
        float large=ciFrontNoise(q);
        float high=ciFrontNoise(q*2.13f+17.3f);
        float rough=large*.72f+high*.28f-.50f;
        float density=0.f, flame=0.f;
        float3 flameTone=0.f, ashTone=0.f;
        if(heatDist<1.49f&&lightLife>.002f) {
            const float3 flameWorld=world/flameScale;
            float flameRough=rough;
            if(flameScale<1.f) {
                // Keep the fire's folds in its own smaller footprint. Soot
                // still uses the existing unscaled world coordinates.
                const float3 localQ=flameWorld*float3(7.1f,5.6f,7.1f)-float3(.12f,.84f,.07f)*age;
                flameRough=ciFrontNoise(localQ)*.72f+ciFrontNoise(localQ*2.13f+17.3f)*.28f-.50f;
            }
            float3 bend=flameWorld*float3(8.2f,9.1f,7.1f)+float3(0.f,-age*13.f,19.f);
            float twist=ciFrontNoise(bend)*.69f+ciFrontNoise(bend*2.11f+6.f)*.31f;
            float activator=smoothstep(.26f,.69f,twist+flameRough*.35f);
            float energy=0.f,interior=0.f,heatRidge=0.f;
            for(uint j=0;j<4u;++j){
                float roll=fire[j].roll;
                float tongue=sin(dot(flameWorld,float3(13.1f+roll,-13.8f,18.4f-roll))+roll*5.f-age*4.8f);
                float edge=heatShape[j]+flameRough*1.26f+(.23f+.12f*activator)*tongue+.27f*(1.f-activator);
                float contour=1.f-smoothstep(.58f,1.11f,edge);
                float glint=smoothstep(.22f,.62f,edge)*contour*smoothstep(.22f,.68f,twist);
                energy=max(energy,contour*(.43f+.67f*activator)+.23f*glint);
                heatRidge=max(heatRidge,glint);
                interior=max(interior,contour*(1.f-smoothstep(.16f,.74f,edge)));
            }
            float taper=smoothstep(.017f,.106f,p.y/flameScale);
            flame=energy*lightLife*taper;
            density+=lightLife*(.19f*interior)*taper;
            float warmth=smoothstep(.20f,.80f,energy*lightLife+heatRidge*.4f+flameRough*.50f);
            flameTone=mix(float3(.89f,.095f,.008f),float3(1.45f,.44f,.060f),warmth);
            flameTone=mix(flameTone,float3(1.53f,.88f,.31f),smoothstep(.63f,.99f,energy)*(.46f+.45f*heatRidge));
        }
        if(ashDist<1.55f&&ashLife>.002f) {
            // Sum smooth local occupancies and their light, rather than
            // assigning a shading normal to the nearest lobe. Equal-distance
            // boundaries must not turn into planar facets through the cloud.
            float lit=0.f,total=0.f;
            for(uint j=0;j<5u;++j){
                float3 local=(p-ash[j].o)*ash[j].inv;
                float edge=dot(local,local)+rough*1.52f;
                float curl=ciFrontNoise(local*2.35f+ash[j].roll*17.f+float3(.12f,-age*.35f,.21f));
                float shell=1.f-smoothstep(.38f,1.15f,edge+(curl-.5f)*.38f);
                float w=shell*ash[j].opacity;
                // Density is lighter at the lips. Shadow remains bound to
                // the same moving material rather than an on-screen slice.
                float phase=saturate(dot(local,float3(-.54f,.72f,.33f))*.93f+.35f);
                float rim=clamp(edge*.22f+.16f,0.f,.37f);
                lit+=w*saturate(phase+rim+(large-.49f)*.45f);
                total+=w;
            }
            float shape=1.f-exp(-total*1.26f);
            float soot=shape*ashLife*smoothstep(.022f,.123f,p.y);
            float relief=smoothstep(.02f,.94f,lit/max(total,.001f));
            ashTone=mix(dark,sky,relief*(.87f+.18f*high));
            ashTone+=float3(.26f,.118f,.030f)*lightLife*(1.f-smoothstep(.085f,.64f,p.y))*(.48f+.31f*relief);
            density+=soot*2.93f;
            ashTone*=soot*2.93f;
        }
        float init=0.f;
        if(pulse>.002f) {
            float3 o=(p/flameScale-float3(0.f,.135f,0.f))*float3(5.4f,7.1f,5.4f);
            init=(1.f-smoothstep(.14f,1.f,dot(o,o)))*pulse;
        }
        float ext=density+flame*2.66f+init*6.45f;
        if(ext<=.001f)continue;
        float3 radiance=ashTone+flameTone*flame*2.77f+float3(1.08f,.85f,.51f)*init*6.61f;
        const float alpha=1.f-exp(-ext*length);
        result+=trans*alpha*radiance/ext;
        trans*=1.f-alpha;
    }
    // Leave headroom for the narrow opening & flame contours on the sea target.
    return float4(result/(1.f+max(0.f,result.r-.93f)*.75f),1.f-trans);
}
fragment float4 cluster_surface_fs(float4 pixel [[position]],constant ClusterImpactUniforms &u [[buffer(0)]],
                                 depth2d<float,access::read> depth [[texture(0)]]) {
    uint2 ij=min(uint2(pixel.xy),uint2(depth.get_width()-1,depth.get_height()-1));
    float d=depth.read(ij), radius=u.centerRadius.w;
    bool reverseZ=u.waveParams.y>0.5;
    float3 ray=normalize(ciUnproject(pixel.xy,reverseZ?0.:1.,u)-u.eye.xyz);
    bool hasScene=reverseZ ? d>0. : d<1.;
    float stop=hasScene ? max(0.,dot(ciUnproject(pixel.xy,d,u)-u.eye.xyz,ray))/radius : 1e7;
    float3 origin=(u.eye.xyz-u.centerRadius.xyz)/radius;
    float3 safe=select(ray,select(float3(-1e-6),float3(1e-6),ray>=0),abs(ray)<1e-6);
    float age=u.params.x*(.78+.44*fract(abs(u.params.z)*.618));
    float angle=u.volumeParams.y,ca=cos(angle),sa=sin(angle);

    float3 a=(float3(-2.f,-.2f,-2.f)-origin)/safe, b=(float3(2.f,2.8f,2.f)-origin)/safe;
    float3 lo=min(a,b),hi=max(a,b);
    float near=max(0.f,max(lo.x,max(lo.y,lo.z))),far=min(stop,min(hi.x,min(hi.y,hi.z)));
    if(far<=near) return 0.f;
    float4 combined=ciSurfaceBody(origin,ray,safe,stop,age,ca,sa,u.params.y<.5f,u.waveParams.w,radius);
    if(age<.48f) {
        // A subtle, local expanding accent instead of pulling a bright copy
        // of the surrounding scenery inward across the heat. Use the same
        // frame's depth, but do not read or smear the background color.
        float3 rel=origin-float3(0.f,.13f,0.f);
        // The cue stays near the local fire, with an incomplete edge instead
        // of a perfect screen-space dome. Fade through haze, not scene pixels.
        float3 flatRay=ray*float3(1.f,2.1f,1.f);
        float3 flatRel=rel*float3(1.f,2.1f,1.f);
        float t=-dot(flatRel,flatRay)/dot(flatRay,flatRay);
        float front=.12f+age*2.50f;
        if(t>0.f && t<stop) {
            float3 q=flatRel+flatRay*t;
            float edge=(length(q)-front)/(.045f+.10f*front);
            float side=smoothstep(.04f,.37f,q.y);
            float texture=smoothstep(-.42f,.36f,(q.x*ca+q.z*sa)*1.7f+q.y*.75f);
            float strength=.084f*exp(-edge*edge)*side*texture*smoothstep(.012f,.068f,age)*(1.f-smoothstep(.14f,.39f,age));
            float3 rim=u.params.y<.5f ? float3(.77f,.86f,.89f) : float3(.94f,.78f,.59f);
            float4 cue=float4(rim*strength,strength);
            combined=cue+combined*(1.f-cue.a);
        }
    }
    return combined;
}
)MSL";

struct ClusterImpactUniforms {
    simd_float4x4 inverseVP, viewProjection;
    simd_float4 eye, centerRadius, params, viewport, incoming, volumeParams, waveParams;
};
static_assert(sizeof(ClusterImpactUniforms)==240);

class ClusterImpactRenderer {
    id<MTLLibrary> library = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    id<MTLRenderPipelineState> surfacePipeline = nil;
    id<MTLTexture> unsampledBackground = nil;
    std::array<id<MTLTexture>,19> volumeFrames{};
    std::array<unsigned,19> volumeTimes{};
    id<MTLDevice> volumeOwner = nil;
    std::array<id<MTLTexture>,10> smokeFlow{};
    id<MTLDevice> smokeFlowOwner = nil;
    std::array<id<MTLTexture>,19> midairFrames{};
    std::array<unsigned,19> midairTimes{};
    id<MTLDevice> midairOwner = nil;
    id<MTLTexture> background = nil;
    bool backgroundValid = false;
    id<MTLDevice> owner = nil;
    MTLPixelFormat format = MTLPixelFormatInvalid;
    bool prepare(id<MTLDevice> device, MTLPixelFormat requested) {
        if (owner != device) { owner=device; library=nil; pipeline=nil; surfacePipeline=nil; unsampledBackground=nil; format=MTLPixelFormatInvalid; }
        if (pipeline && format==requested) return true;
        NSError *error=nil;
        if (!unsampledBackground) {
            // Metal still expects this binding when the snapshot branch is off.
            // Do not bind the output attachment or load an unrelated sprite.
            auto t=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];
            t.storageMode=MTLStorageModeShared;t.usage=MTLTextureUsageShaderRead;
            unsampledBackground=[device newTextureWithDescriptor:t];if(!unsampledBackground)return false;
            constexpr uint32_t clear=0;
            [unsampledBackground replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:&clear bytesPerRow:sizeof(clear)];
        }
        if (!library) {
            library=[device newLibraryWithSource:[NSString stringWithUTF8String:clusterImpactMSL] options:nil error:&error];
            if (!library) { fprintf(stderr,"[StormMetal] cluster impact shader: %s\n",error.localizedDescription.UTF8String); return false; }
        }
        auto d=[MTLRenderPipelineDescriptor new];
        d.vertexFunction=[library newFunctionWithName:@"cluster_impact_vs"];
        d.fragmentFunction=[library newFunctionWithName:@"cluster_impact_fs"];
        auto c=d.colorAttachments[0]; c.pixelFormat=requested; c.blendingEnabled=YES;
        c.sourceRGBBlendFactor=c.sourceAlphaBlendFactor=MTLBlendFactorOne;
        c.destinationRGBBlendFactor=c.destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        pipeline=[device newRenderPipelineStateWithDescriptor:d error:&error];
        if(!pipeline) { fprintf(stderr,"[StormMetal] cluster impact pipeline: %s\n",error.localizedDescription.UTF8String); return false; }
        // The known, previously shipped pipeline stays intact (and available
        // as a compatibility fallback). Both PSOs warm on the sea-load worker.
        d.fragmentFunction=[library newFunctionWithName:@"cluster_surface_fs"];
        surfacePipeline=d.fragmentFunction?[device newRenderPipelineStateWithDescriptor:d error:&error]:nil;
        if(!surfacePipeline)fprintf(stderr,"[StormMetal] ordinary surface impact pipeline unavailable, retaining authored volume\n");
        format=requested; return true;
    }
    // Optional motion data. If the authored density changes or an allocation
    // is unavailable, the original fixed-place interpolation remains valid.
    void prepareSmokeFlow(id<MTLDevice> device, const uint8_t *ground,int stride) {
        uint64_t digest=14695981039346656037ULL;
        for(int i=7*stride;i<13*stride;++i)digest=(digest^ground[i])*1099511628211ULL;
        if(digest!=storm_metal::smoke_flow::keyDigest)return;
        std::unique_ptr<uint8_t[]> raw{new (std::nothrow) uint8_t[storm_metal::smoke_flow::unpackedBytes]};
        if(!raw)return;
        uLongf count=storm_metal::smoke_flow::unpackedBytes;
        if(uncompress(raw.get(),&count,storm_metal::smoke_flow::compressed,sizeof(storm_metal::smoke_flow::compressed))!=Z_OK||count!=storm_metal::smoke_flow::unpackedBytes)return;
        (void)setSmokeFlow(device,raw.get());
    }
    bool setSmokeFlow(id<MTLDevice> device,const uint8_t *data) {
        constexpr int width=16, bytes=width*width*width*4;
        auto d=[MTLTextureDescriptor new];
        d.textureType=MTLTextureType3D; d.pixelFormat=MTLPixelFormatRGBA8Snorm;
        d.width=d.height=d.depth=width; d.storageMode=MTLStorageModeShared; d.usage=MTLTextureUsageShaderRead;
        std::array<id<MTLTexture>,10> frames{};
        for(size_t i=0;i<frames.size();i++) {
           frames[i]=[device newTextureWithDescriptor:d]; if(!frames[i])return false;
           [frames[i] replaceRegion:MTLRegionMake3D(0,0,0,width,width,width) mipmapLevel:0 slice:0
                withBytes:data+i*bytes bytesPerRow:width*4 bytesPerImage:width*width*4];
        }
        smokeFlow=frames;smokeFlowOwner=device;return true;
    }
public:
    // Packed CIVDB01: magic, 19 little-endian frame numbers, then 19 64³ RG8 grids.
    // No partial state is published if validation or allocation fails.
    bool setVolumeData(id<MTLDevice> device,const void *bytes,size_t length,bool midair=false) {
        constexpr size_t count=19, header=12+count*4, frameBytes=64*64*64*2;
        if(!device||!bytes||length!=header+count*frameBytes)return false;
        auto data=static_cast<const uint8_t *>(bytes);
        if(std::memcmp(data,"CIVDB01\0",8)!=0)return false;
        auto read32=[](const uint8_t *p){return unsigned(p[0])|(unsigned(p[1])<<8)|(unsigned(p[2])<<16)|(unsigned(p[3])<<24);};
        if(read32(data+8)!=count)return false;
        std::array<unsigned,count> times{}; std::array<id<MTLTexture>,count> textures{};
        for(size_t i=0;i<count;i++) {
            times[i]=read32(data+12+i*4);
            if(times[i]>199||(i&&times[i]<=times[i-1]))return false;
        }
        if(times.front()!=0||times.back()!=199)return false;
        auto desc=[MTLTextureDescriptor new];desc.textureType=MTLTextureType3D;desc.pixelFormat=MTLPixelFormatRG8Unorm;
        desc.width=desc.height=desc.depth=64;desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
        for(size_t i=0;i<count;i++) {
            textures[i]=[device newTextureWithDescriptor:desc];if(!textures[i])return false;
            [textures[i] replaceRegion:MTLRegionMake3D(0,0,0,64,64,64) mipmapLevel:0 slice:0
                withBytes:data+header+i*frameBytes bytesPerRow:128 bytesPerImage:8192];
        }
        if(midair) { midairFrames=textures;midairTimes=times;midairOwner=device; }
        else {
            volumeFrames=textures;volumeTimes=times;volumeOwner=device;
            smokeFlowOwner=nil;smokeFlow={};
            constexpr std::array<unsigned,6> flowKeys{30u,40u,50u,60u,75u,90u};
            if(std::equal(flowKeys.begin(),flowKeys.end(),times.begin()+7))
                prepareSmokeFlow(device,data+header,frameBytes);
        }
        return true;
    }
    bool ready(id<MTLDevice> device,MTLPixelFormat color) {
        if(!device||color==MTLPixelFormatInvalid||volumeOwner!=device||!volumeFrames[0]) return false;
        return prepare(device,color);
    }
    // Called once per impact batch, before its render encoder opens.
    bool captureBackground(id<MTLDevice> device,id<MTLCommandBuffer> command,id<MTLTexture> target,bool needed) {
        backgroundValid=false;
        if(!needed)return true;
        if(!device||!command||!target||target.sampleCount!=1)return false;
        if(!background||background.device!=device||background.width!=target.width||background.height!=target.height||background.pixelFormat!=target.pixelFormat) {
            auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:target.pixelFormat width:target.width height:target.height mipmapped:NO];
            d.storageMode=MTLStorageModePrivate;d.usage=MTLTextureUsageShaderRead;background=[device newTextureWithDescriptor:d];
        }
        if(!background)return false;
        auto blit=[command blitCommandEncoder];if(!blit)return false;
        [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
            sourceSize:MTLSizeMake(target.width,target.height,1) toTexture:background destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
        [blit endEncoding];backgroundValid=true;return true;
    }
    id<MTLRenderCommandEncoder> beginBatch(id<MTLDevice> device,id<MTLCommandBuffer> command,id<MTLTexture> target) {
        if(!device||!command||!target||!ready(device,target.pixelFormat))return nil;
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=target;pass.colorAttachments[0].loadAction=MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        return [command renderCommandEncoderWithDescriptor:pass];
    }
    // Call after opaque scene/depth is complete, outside any open encoder.
    // radius is metres; age seconds; seed is stable for the impact lifetime.
    // Returns false on invalid input or GPU setup failure, true for a culled draw.
    bool encode(id<MTLDevice> device,id<MTLCommandBuffer> command,id<MTLTexture> target,id<MTLTexture> depth,
                const simd_float4x4 &view,const simd_float4x4 &projection,simd_float3 worldOrigin,
                simd_float4 viewport,simd_float3 center,float radius,float age,ClusterImpactSurface surface,float seed,simd_float3 incoming,unsigned warhead=1,id<MTLRenderCommandEncoder> batch=nil,bool precursorFlash=false) {
        if(!device||!command||!target||!depth||!std::isfinite(seed)) return false;
        const bool focused=warhead==focusedContactStyle;
        if(target.sampleCount!=1||depth.sampleCount!=1||
           target.width!=depth.width||target.height!=depth.height||!std::isfinite(radius)||radius<=0||
           !std::isfinite(age)||age<0||!std::isfinite(seed)||
           (surface!=ClusterImpactSurface::Sea&&surface!=ClusterImpactSurface::Land&&surface!=ClusterImpactSurface::Air)||warhead<1||(warhead>4&&warhead!=thermobaricWarhead&&warhead!=tandemWarhead&&!focused)) return false;
        for(int i=0;i<3;i++) if(!std::isfinite(center[i])||!std::isfinite(worldOrigin[i])||!std::isfinite(incoming[i])) return false;
        float directionLength=simd_length(incoming); if(!std::isfinite(directionLength)||directionLength<1e-5f) return false;
        for(int i=0;i<4;i++) if(!std::isfinite(viewport[i])) return false;
        if(viewport.z<=0||viewport.w<=0) return false;
        if(age>=clusterImpactLife(warhead)) return true;
        if(warhead==tandemWarhead) {
            // One bounded impact slot, non-overlapping flash/main draws. Both use the
            // same simulation age (including slow motion), depth and rebase.
            const auto precursor=storm::ship::phonk::tandemPrecursor(age);
            const auto main=storm::ship::phonk::tandemMain(age);
            bool ok=true;
            if(precursor.visible) ok=encode(device,command,target,depth,view,projection,worldOrigin,
                viewport,center,radius*precursor.radiusScale,precursor.age,surface,seed,incoming,1,batch,true);
            if(main.visible) {
                const bool mainOk=encode(device,command,target,depth,view,projection,worldOrigin,
                    viewport,center,radius*main.radiusScale,main.age,surface,seed,incoming,1,batch);
                ok=ok&&mainOk;
            }
            return ok;
        }
        auto vp=simd_mul(projection,view); float det=simd_determinant(vp), vdet=simd_determinant(view);
        if(!std::isfinite(det)||fabsf(det)<1e-12f||!std::isfinite(vdet)||fabsf(vdet)<1e-12f) return false;
        const float variation=std::fmod(std::fabs(seed)*.754877666f,1.f);
        // Visual extent is independent of the gameplay damage calculation.
        const float sizeVariation=warhead==2?.80f+.40f*variation:.90f+.20f*variation;
        if(!focused)radius*=(warhead==2?2.2f:warhead==1||warhead==3?3.4f:warhead==thermobaricWarhead?4.6f:2.0f)*sizeVariation;
        ClusterImpactUniforms u{}; u.inverseVP=simd_inverse(vp);u.viewProjection=vp;u.eye=simd_inverse(view).columns[3];
        const simd_float3 visualCenter = center + worldOrigin;
        u.centerRadius=simd_make_float4(visualCenter,radius);
        u.params={age,surface==ClusterImpactSurface::Air?2.f:surface==ClusterImpactSurface::Land?1.f:0.f,seed,float(warhead)}; u.viewport=viewport;u.incoming=simd_make_float4(incoming/directionLength,precursorFlash?storm::ship::phonk::tandemPrecursorLife:0.f);
        const bool thermo=warhead==thermobaricWarhead;
        const bool midair=surface==ClusterImpactSurface::Air;
        const auto &frames=midair?midairFrames:volumeFrames;
        const auto &times=midair?midairTimes:volumeTimes;
        if((midair?midairOwner:volumeOwner)!=device||!frames[0])return false;
        const float volumeAge=age*(.78f+.44f*std::fmod(std::fabs(seed)*.618f,1.f));
        const float frame=std::min(199.f,midair ? 30.f*(1.f-std::exp(-volumeAge*18.f))+volumeAge*82.f : volumeAge*((warhead==4||thermo)?20.f:39.f));
        size_t next=1;while(next+1<times.size()&&frame>times[next])++next;
        const size_t prev=next-1;
        const float mix=std::clamp((frame-times[prev])/float(times[next]-times[prev]),0.f,1.f);
        u.volumeParams={mix,seed*2.39996f,.80f+.40f*variation,.85f+.30f*std::fmod(std::fabs(seed)*.56984f,1.f)};
        // Perspective projections use a negative translation for forward Z;
        // the physical reverse-Z projection has the opposite sign.
        const bool reverseZ=projection.columns[3].z>0.f;
        u.waveParams={backgroundValid?1.f:0.f,reverseZ?1.f:0.f,focused?storm::focused_contact_art::lifetime:0.f,0.f};
        int flow=-1;
        if(!midair&&warhead==1u&&smokeFlowOwner==device&&prev>=7&&next<=12&&times[7]==30&&times[12]==90) {
            flow=int(prev-7)*2;
            auto ramp=[](float x){x=std::clamp(x,0.f,1.f);return x*x*(3.f-2.f*x);};
            u.waveParams.z=-ramp((frame-30.f)/8.f)*ramp((90.f-frame)/11.f);
        }

        float left=viewport.x+viewport.z,top=viewport.y+viewport.w,right=viewport.x,bottom=viewport.y;
        bool nearPlane=false;
        const float volumeBound=std::min(1.2f,.18f+volumeAge*2.2f)*1.28f;
        const float shockBound=volumeAge<.48f?.12f+volumeAge*3.45f:0.f;
        const float bound=focused?1.2f:precursorFlash?1.f:midair?std::max(1.3f,thermo?0.f:shockBound):warhead==3 && age<1.4f?std::clamp(.4f+4.2f*age,2.f,4.f):2.f;
        const float rise=warhead==thermobaricWarhead?std::max(0.f,volumeAge-.55f)*.09f:0.f;
        const float airExtent=1.4f*u.volumeParams.w;
        const float lowY=focused?-bound:precursorFlash?-1.f:midair?(surface==ClusterImpactSurface::Air?-1.3f:-.2f):-.2f;
        const float highY=focused?bound:precursorFlash?1.f:midair?1.3f:2.8f;
        for(float x:{-bound,bound}) for(float y:{lowY,highY}) for(float z:{-bound,bound}) {
            auto clip=simd_mul(vp,simd_make_float4(u.centerRadius.xyz+simd_make_float3(x,y,z)*radius,1));
            if(clip.w<=1e-5f||(reverseZ?clip.z>=clip.w:clip.z<=0)) { nearPlane=true; continue; }
            float px=viewport.x+(clip.x/clip.w*.5f+.5f)*viewport.z;
            float py=viewport.y+(.5f-clip.y/clip.w*.5f)*viewport.w;
            left=std::min(left,px);right=std::max(right,px);top=std::min(top,py);bottom=std::max(bottom,py);
        }
        if(nearPlane) { left=viewport.x;top=viewport.y;right=viewport.x+viewport.z;bottom=viewport.y+viewport.w; }
        left=std::clamp(floorf(left)-2,0.f,float(target.width)); right=std::clamp(ceilf(right)+2,0.f,float(target.width));
        top=std::clamp(floorf(top)-2,0.f,float(target.height)); bottom=std::clamp(ceilf(bottom)+2,0.f,float(target.height));
        if(right<=left||bottom<=top) return true;
        // The conservative scissor encloses the whole visual envelope and
        // overstates the apparent size at grazing views. Budget quality from
        // projected authored radius instead, independent of render scale.
        const auto projected=simd_mul(vp,simd_make_float4(visualCenter,1.f));
        u.waveParams.w=.5f*std::abs(projection.columns[0].x)*radius/std::max(.01f,projected.w);
        if(!prepare(device,target.pixelFormat)) return false;
        auto encoder=batch?batch:beginBatch(device,command,target); if(!encoder)return false;
        const bool ordinarySurface=!midair&&warhead==1u&&!precursorFlash;
        const bool useSurface=ordinarySurface&&surfacePipeline;
        [encoder setRenderPipelineState:useSurface?surfacePipeline:pipeline];
        [encoder setViewport:MTLViewport{viewport.x,viewport.y,viewport.z,viewport.w,0,1}];
        [encoder setScissorRect:MTLScissorRect{NSUInteger(left),NSUInteger(top),NSUInteger(right-left),NSUInteger(bottom-top)}];
        [encoder setFragmentBytes:&u length:sizeof(u) atIndex:0]; [encoder setFragmentTexture:depth atIndex:0];
        if(!useSurface) {
            [encoder setFragmentTexture:frames[prev] atIndex:4];[encoder setFragmentTexture:frames[next] atIndex:5];
            [encoder setFragmentTexture:backgroundValid?background:unsampledBackground atIndex:6];
            [encoder setFragmentTexture:flow<0?frames[prev]:smokeFlow[flow] atIndex:7];
            [encoder setFragmentTexture:flow<0?frames[next]:smokeFlow[flow+1] atIndex:8];
        }
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; if(!batch)[encoder endEncoding];
        return true;
    }
};
}
