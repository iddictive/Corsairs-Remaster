#pragma once
#include "cloud_visibility_msl.hpp"
#include "sky_fog.hpp"
#include <cstdint>
#include <cstddef>
#include <string>
#include "anti_tiling_msl.hpp"
#include "shared/sea_whirlpool.hpp"

// Exact FNV-1a fingerprints of the shipped shader token streams, including END.
// Unknown shaders stay unsupported: no heuristic substitution of unrelated effects.
enum class SeaShaderKind : uint32_t { None=0, Sea2=1, Sea3=2, Foam=3, Sun=4 };
inline uint64_t seaShaderFingerprint(const uint32_t* words) {
    if (!words) return 0;
    uint64_t hash=14695981039346656037ull;
    for(size_t i=0;i<4096;++i) {
        uint32_t w=words[i];
        for(unsigned b=0;b<4;++b) { hash^=(w>>(8*b))&255;hash*=1099511628211ull; }
        if(i && w==0x0000ffffu) return hash;
    }
    return 0;
}
inline SeaShaderKind identifySeaVertexShader(const uint32_t* words) {
    switch(seaShaderFingerprint(words)) {
        case 0x3acf95ada782c00cull:return SeaShaderKind::Sea2;
        case 0x0d45297e604043caull:return SeaShaderKind::Sea3;
        case 0x7d7a4a582888cd4aull:return SeaShaderKind::Foam;
        case 0x3fb348e8c056a4d7ull:return SeaShaderKind::Sun;
        default:return SeaShaderKind::None;
    }
}
inline SeaShaderKind identifySeaPixelShader(const uint32_t* words) {
    switch(seaShaderFingerprint(words)) {
        case 0x3fe8cb1430afb9bfull:return SeaShaderKind::Sea2;
        case 0x337d507d3e2deb7eull:return SeaShaderKind::Sea3;
        case 0x6e856569b902869cull:return SeaShaderKind::Foam;
        case 0x98ee8718a3bdead1ull:return SeaShaderKind::Sun;
        default:return SeaShaderKind::None;
    }
}
inline const char* seaVertexFunction(SeaShaderKind k) {
    switch(k) {case SeaShaderKind::Sea2:return "sea2_vs";case SeaShaderKind::Sea3:return "sea3_vs";case SeaShaderKind::Foam:return "seafoam_vs";case SeaShaderKind::Sun:return "seasun_vs";default:return nullptr;}
}
inline const char* seaPixelFunction(SeaShaderKind k) {
    switch(k) {case SeaShaderKind::Sea2:return "sea2_fs";case SeaShaderKind::Sea3:return "sea3_fs";case SeaShaderKind::Foam:return "seafoam_fs";case SeaShaderKind::Sun:return "seasun_fs";default:return nullptr;}
}

// Direct transcription of RESOURCE/techniques/weather/sea_shaders.h.
// Positions/normals/UVs are the ORIGINAL CPU-generated animated SeaVertex mesh.
// Slots 0..7 retain 2D texture bindings; slot 8 is the original bump volume
// (stage 0 or stage 4 for foam), and slot 9 is the original stage-3 cube map.
inline const std::string seaShaderSourceStorage=std::string(antiTilingMSL)+storm_metal::cloudVisibilityMSL+storm_metal::skyFogMSL+R"MSL(
#include <metal_stdlib>
using namespace metal;
struct SeaU {
    float4 vc[256]; float4 pc[32]; float4 fogColor; float4 bump1; float4 bump3;
    uint stride; uint fogEnabled; uint bumpIsVolume; uint padding;
    float4x4 inverseProjection; float4x4 projection; float4x4 viewMatrix;
    float4 viewport; float4 sceneSize;
    uint depthRefractionEnabled; uint sceneReverseZ; uint depthPad1; uint depthPad2;
    float4 waterIrradiance; // RGB: actual weather ambient + enabled directional light; W: validity
    float4 weatherWater;    // RGB: display-space palette; W: broad reflection luminance ceiling/validity
    float4 weatherFoam;     // RGB: display-space palette; alpha remains texture/authored
    float4 solarDirectionBlend; // XYZ: active sun/moon direction (zero = authored sky); W: cloud cache blend
    float4 sunScreen;
    float4 solarSpectrum;   // same atmospheric spectrum as the clouds and geometry
    float4 reflectionCameraOffset; // main camera minus capture origin; W: current valid faces
    float4 logicalClipZRow; // forward WVP row 2, supplied separately for reverse-Z draws
    float4 reflectionFaceOffsets[6]; // main camera minus per-face capture origin; W: face has geometry
    uint reflectionGeometryMask; uint reflectionPad0; uint reflectionPad1; uint reflectionPad2;
};
struct SeaO {
    float4 position [[position]];
    float4 diffuse; float4 specular;
    float4 t0; float4 t1; float4 t2; float4 t3; float4 t4;
    float fog;
    float3 surfaceNormal; float3 viewToEye; float3 waterBody;
    float3 fogColor;
    float2 eventMaterial; float2 nuclearMaterial; float2 worldXZ;
};
struct SeaInput {float4 p;float3 n;float2 uv;float2 eventMaterial;float2 nuclearMaterial;float nuclearHeight;float ordinaryHeight;float ordinaryActive;};
SeaInput seaInput(const device uchar* bytes,uint index,uint stride,constant SeaU& u) {
    const device float* p=(const device float*)(bytes+index*stride);
    SeaInput v;v.p=float4(p[0],p[1],p[2],1);v.n=float3(p[3],p[4],p[5]);v.uv=float2(p[6],p[7]);
    // vc240.x declares native's extended layout even with an inactive wave.
    // The native SEA evaluator owns both values, including its event envelope.
    // Existing 32-byte fixture vertices retain their ordinary material contract.
    v.eventMaterial=(u.vc[240].x>.5f&&stride>=40u)?saturate(float2(p[8],p[9])):float2(0);
    v.nuclearMaterial=(u.vc[240].x>.5f&&stride>=48u)?saturate(float2(p[10],p[11])):float2(0);
    v.nuclearHeight=(u.vc[240].x>.5f&&stride>=52u)?p[12]:0.f;
    v.ordinaryHeight=(u.vc[240].x>.5f&&stride>=60u)?p[13]:0.f;
    v.ordinaryActive=(u.vc[240].x>.5f&&stride>=60u)?p[14]:0.f;
    return v;
}
float3 seaNormalize(float3 v) {return v*rsqrt(max(dot(v,v),1.e-20f));}
// Physical wave layers use positive, uncentered height samples. Their amplitudes
// already include the weather blend and shoreline limit. Read the native range
// instead of assuming a fixed tide, wind preset or world-height zero.
bool seaHasOrdinaryWaveFields(constant SeaU& u) {
    return u.vc[225].z==1.f&&u.stride>=60u&&u.vc[240].x>.5f;
}
float seaOrdinaryRange(constant SeaU& u) {
    if(!seaHasOrdinaryWaveFields(u))return 0.f;
    const uint count=uint(clamp(u.vc[225].x,0.f,7.f));
    float range=0.f;for(uint i=0;i<count;++i)range+=u.vc[226+i].z+u.vc[226+i].w;
    return range;
}
// Directional subsurface scattering on the simulated wave, after the peak /
// light / view model in The Technical Art of Sea of Thieves (SIGGRAPH 2018).
// Evaluated at vertices: no extra ocean pass, texture or per-pixel light loop.
float3 seaSwellBody(float3 deep,SeaInput v,constant SeaU& u,float3 viewToEye) {
    float range=seaOrdinaryRange(u);
    if(range<=.001f||u.weatherFoam.w<=0.f)return deep;
    float3 incident=pow(saturate(u.weatherFoam.rgb),float3(2.2f));
    float3 eye=seaNormalize(viewToEye),n=seaNormalize(v.n);
    float3 light=u.pc[31].xyz;
    float back=saturate(dot(-eye,light));
    // On a backlit swell, light travels through the crest into the face
    // turned toward the viewer. Overcast/no direct light retains sky fill.
    float lee=saturate(.5f-1.7f*dot(n.xz,light.xz));
    float daylight=saturate(u.pc[31].w);
    // The calm preset reaches 4.65 units of combined ordinary range, so a
    // low range threshold still lit its repeated short crests turquoise.
    // Require both a real swell and a thick, high crest. Keep the ordinary
    // normal, reflected sky and weak broad body scatter at every sea state.
    float high=smoothstep(.48f,.69f,v.ordinaryHeight/range)*saturate(v.ordinaryActive);
    float opticalCrest=min(smoothstep(4.7f,9.5f,range),smoothstep(3.4f,6.5f,v.ordinaryHeight));
    float crest=high*opticalCrest;
    float weight=crest*(.15f+daylight*(.16f+.80f*back*back)*lee);
    return deep*float3(.73f,.83f,.92f)+incident*(float3(.003f,.034f,.070f)+
           float3(.009f,.225f,.215f)*weight);
}
SeaO seaBase(SeaInput v,constant SeaU& u,thread float& logicalClipZ) {
    SeaO o;
    // m4x4 uses four constant rows; sea.cpp explicitly transposes the WVP.
    // vc[24..27] hold the physical WVP, formed from the physical projection
    // before multiplication by view/world; logicalClipZRow stays forward.
    o.position=float4(dot(v.p,u.vc[24]),dot(v.p,u.vc[25]),dot(v.p,u.vc[26]),dot(v.p,u.vc[27]));
    logicalClipZ=u.sceneReverseZ?dot(v.p,u.logicalClipZRow):o.position.z;
    o.fog=exp2(-logicalClipZ*u.vc[1].w);
    o.surfaceNormal=v.n;o.viewToEye=u.vc[23].xyz-v.p.xyz;
    o.eventMaterial=v.eventMaterial;o.nuclearMaterial=v.nuclearMaterial;o.worldXZ=v.p.xz+u.vc[241].xy;
    o.fogColor=u.fogColor.rgb;
    // The weather palette already combines authored pigment with the smoothed
    // visible fog/ambient state. Convert it once at vertex frequency. Preserve
    // the old illumination path as the exact fallback when the bridge is absent.
    if(u.weatherWater.w>0) o.waterBody=pow(saturate(u.weatherWater.rgb),float3(2.2f));
    else {
        float skyEnergy=clamp(dot(pow(max(u.vc[30].rgb,float3(0)),float3(2.2f)),float3(.2126f,.7152f,.0722f)),.015f,1.f);
        o.waterBody=mix(float3(.008f,.055f,.075f),pow(saturate(u.vc[29].rgb),float3(2.2f)),.24f)*skyEnergy;
        if(u.waterIrradiance.w>0) {
            float illumination=max(u.waterIrradiance.x,max(u.waterIrradiance.y,u.waterIrradiance.z));
            o.waterBody*=illumination;
        }
    }
    o.waterBody=seaSwellBody(o.waterBody,v,u,o.viewToEye);
    o.diffuse=float4(0);o.specular=float4(0);
    o.t0=float4(v.uv,u.vc[2].x,0);o.t1=o.t2=o.t3=o.t4=float4(0);
    o.t4.x=seaOrdinaryRange(u); // unused legacy interpolator: physical wave range for modern facets
    o.t4.y=saturate(v.ordinaryHeight/max(o.t4.x,.001f))*saturate(v.ordinaryActive);
    return o;
}
void seaColors(thread SeaO& o,SeaInput v,constant SeaU& u) {
    float3 normal=seaNormalize(v.n),ray=seaNormalize(v.p.xyz-u.vc[23].xyz);
    float cosine=-dot(ray,normal),eta=u.vc[34].x;
    float root=sqrt(max(1.f+eta*eta*(cosine*cosine-1.f),0.f));
    float a=(cosine-eta*root)/(cosine+eta*root);
    float b=(eta*cosine-root)/(eta*cosine+root);
    float fresnel=min((a*a+b*b)*u.vc[0].z,u.vc[34].y);
    float optical=exp2(-abs(u.vc[28].x/ray.y));
    float sky=dot(u.vc[58].xyz,normal)*u.vc[28].y*fresnel;
    // Legacy oD0/oD1 color outputs clamp before raster interpolation.
    o.diffuse=saturate(float4(sky*u.vc[30].xyz,(1.f-fresnel)*optical*u.vc[28].z));
    o.specular=saturate(float4((1.f-fresnel)*(1.f-optical)*u.vc[29].xyz,1));
}
void seaBasis(thread SeaO& o,SeaInput v,constant SeaU& u) {
    float3 n=seaNormalize(v.n),eye=-seaNormalize(v.p.xyz-u.vc[23].xyz);
    float3 tangent=seaNormalize(cross(n,u.vc[33].xyz));
    float3 bitangent=seaNormalize(cross(n,tangent));
    float3 third=cross(tangent,bitangent);
    o.t1=float4(dot(tangent,u.vc[36].xyz),dot(bitangent,u.vc[36].xyz),dot(third,u.vc[36].xyz),eye.x);
    o.t2=float4(dot(tangent,u.vc[37].xyz),dot(bitangent,u.vc[37].xyz),dot(third,u.vc[37].xyz),eye.y);
    o.t3=float4(dot(tangent,u.vc[38].xyz),dot(bitangent,u.vc[38].xyz),dot(third,u.vc[38].xyz),eye.z);
}
vertex SeaO sea2_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant SeaU& u [[buffer(1)]]) {
    SeaInput v=seaInput(bytes,id,u.stride,u);float logicalClipZ;SeaO o=seaBase(v,u,logicalClipZ);seaColors(o,v,u);seaBasis(o,v,u);return o;
}
vertex SeaO seasun_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant SeaU& u [[buffer(1)]]) {
    SeaInput v=seaInput(bytes,id,u.stride,u);float logicalClipZ;SeaO o=seaBase(v,u,logicalClipZ);seaBasis(o,v,u);return o;
}
vertex SeaO seafoam_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant SeaU& u [[buffer(1)]]) {
    SeaInput v=seaInput(bytes,id,u.stride,u);float logicalClipZ;SeaO o=seaBase(v,u,logicalClipZ);seaBasis(o,v,u);
    o.t0=o.t1;o.t1=o.t2;o.t2=o.t3;
    // Interpolate signed coverage; clipping at each vertex makes the foam
    // edge follow the large sea triangles when viewed from above.
    o.t3=float4(v.uv*u.vc[3].z,(v.p.y-v.nuclearHeight-u.vc[3].x)*u.vc[3].y,seaOrdinaryRange(u));
    o.t4=float4(o.worldXZ+v.n.xz*(3.f*u.vc[225].y),
                v.p.y-v.nuclearHeight-v.ordinaryHeight,v.ordinaryActive);return o;
}
vertex SeaO sea3_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant SeaU& u [[buffer(1)]]) {
    SeaInput v=seaInput(bytes,id,u.stride,u);float logicalClipZ;SeaO o=seaBase(v,u,logicalClipZ);seaColors(o,v,u);
    float3 logicalPosition=o.position.xyz;
    logicalPosition.z=logicalClipZ;
    float3 projected=logicalPosition/o.position.w*u.vc[0].z;
    projected.y*=u.vc[1].y;projected.xy+=u.vc[0].z+u.vc[0].w;
    o.t3=float4(projected,o.position.w);projected.xy+=v.n.xz;o.t1=float4(projected,o.position.w);o.t2=o.t0;return o;
}
float4 seaBump(float3 uv,constant SeaU& u,texture2d<float> flat,texture3d<float> volume,sampler s) {
    if(u.bumpIsVolume)return volume.sample(s,uv);
    return flat.sample(s,uv.xy);
}
// The CPU field owns displacement and coarse slopes. Advect only fine texture
// detail here, using its bounded current, not a second water-height evaluator.
)MSL"+SeaWhirlpoolMetalFlow+R"MSL(
float2 seaWhirlpoolUV(SeaO o,constant SeaU& u,float2 uv) {
    if(u.vc[245].w<=0.f)return uv;
    float2 delta=o.worldXZ-u.vc[245].xy;
    float radius=max(u.vc[245].z,1.f),r=length(delta),q=r/radius;
    if(q>=1.f)return uv;
    if(r<=.0001f)return uv;
    float3 flow=seaWhirlpoolFlow(r,radius,u.vc[245].w);
    // Inverse local-flow transport for fine detail; the shared profile owns
    // direction/speed and its stable rim, while the CPU owns all displacement.
    float age=u.vc[246].x,angle=-flow.y*age/r,c=cos(angle),s=sin(angle);
    float backRadius=clamp(r-flow.x*age,.0001f,radius);
    float2 transported=float2(c*delta.x-s*delta.y,s*delta.x+c*delta.y)*(backRadius/r);
    return uv+(transported-delta)*.07f;
}
float3 seaReflected(SeaO o,float3 sampled) {
    float3 bump=sampled*2.f-1.f;
    float3 n=float3(dot(o.t1.xyz,bump),dot(o.t2.xyz,bump),dot(o.t3.xyz,bump));
    float3 eye=float3(o.t1.w,o.t2.w,o.t3.w);
    // texm3x3vspec: reflection of interpolated eye vector in bump normal.
    return 2.f*dot(n,eye)/max(dot(n,n),1.e-20f)*n-eye;
}
float4 seaFog(float4 color,SeaO o,constant SeaU& u) {
    color=saturate(color);if(u.fogEnabled)color.rgb=mix(o.fogColor,color.rgb,saturate(o.fog));return color;
}
// The luminous patch belongs only to water actually drawn: no floating fan,
// captured duplicate, additional depth result, or change to ship occlusion.
float4 seaWaterHalo(float4 base,SeaO o,constant SeaU& u,float localTrans=1.f) {
    if(u.stride<60u||u.vc[233].w!=1.f||u.vc[233].z<=0.f)return base;
    float2 delta=-o.viewToEye.xz-u.vc[233].xy;
    float2 local=float2(dot(delta,u.vc[234].xy),dot(delta,u.vc[234].zw));
    float2 span=fwidth(local);
    float r2=dot(local,local);
    if(r2>=1.f||r2<=.32f*.32f)return base;
    float radius=sqrt(r2),pixel=max(span.x,span.y);
    float ring=smoothstep(.32f,.56f,radius)*(1.f-smoothstep(.78f,1.f,radius));
    ring*=u.vc[233].z*(1.f-smoothstep(.16f,.55f,pixel))*localTrans;
    if(u.fogEnabled)ring*=saturate(o.fog);
    base.rgb=saturate(base.rgb+float3(206.f/255.f,128.f/255.f,1.f)*ring);
    return base;
}
struct SeaAimOutput {float4 color [[color(0)]];float depth [[color(1)]];uint2 identity [[color(2)]];float receiverDepth [[depth(any)]];};
SeaAimOutput seaAimOutput(float4 color,SeaO o,uint2 identity) {return {color,o.position.z,identity,o.position.z};}
// Auxiliary receiver stamping must not shade water a second time.
fragment SeaAimOutput sea_identity_fs(SeaO o [[stage_in]],constant uint2& identity [[buffer(7)]]) {
    return seaAimOutput(float4(0),o,identity);
}
float4 sea2Color(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,texture3d<float> bump,texturecube<float> reflection,array<sampler,8> s) {
    float3 ray=seaReflected(o,seaBump(o.t0.xyz,u,t[0],bump,s[0]).rgb);
    float3 sky=reflection.sample(s[3],ray).rgb;
    return seaWaterHalo(seaFog(float4(o.diffuse.rgb*sky+o.specular.rgb,o.diffuse.a),o,u),o,u);
}
fragment float4 sea2_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]]) {
    return sea2Color(o,u,t,bump,reflection,s);
}
fragment SeaAimOutput sea2_fs_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],constant uint2& identity [[buffer(7)]]) {
    return seaAimOutput(sea2Color(o,u,t,bump,reflection,s),o,identity);
}
fragment float4 seasun_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]]) {
    float3 ray=seaReflected(o,seaBump(o.t0.xyz,u,t[0],bump,s[0]).rgb);
    return seaFog(reflection.sample(s[3],ray),o,u);
}
float4 seaTsunamiFoam(SeaO o,constant SeaU& u,texture2d<float> texture,sampler state) {
    // Adapt Crest's world-space black-point foam coverage; reuse the existing
    // derivative-safe sampler to break periodic cells without another asset.
    // This is a material mask over native geometry, never a wave evaluator.
    // Feature size follows native physical amplitude continuously, with no
    // second grade/severity table in the renderer.
    float foamScale=max(u.vc[240].w*(18.f/28.f),1.f);
    float2 uv=o.worldXZ/foamScale+float2(.021f,-.013f)*u.vc[240].z;
    // The four-tap blend leaves a regular contrast lattice even with random
    // image transforms. Bend its coordinates continuously with the authored
    // foam image; preserve density and explicit derivatives in the sampler.
    float2 domain=float2(texture.sample(state,uv*.117f+float2(.371f,.619f)).r,
                         texture.sample(state,uv*.193f+float2(.733f,.127f)).r)-.5f;
    uv+=domain*1.15f;
    // A smooth, crossed warp disrupts the sampler's regular cell grid without
    // another texture lookup or a discontinuous change as the wave moves.
    uv+=float2(sin(uv.y*.43f+sin(uv.x*.17f)),sin(uv.x*.37f+sin(uv.y*.19f)))*.8f;
    float4 pattern=antiTilingSampleNatural(texture,state,uv,0x5453554eu);
    // Native severity modulates the material continuously; it is not inferred
    // from damage or split into renderer-owned grades.
    float severity=saturate(u.vc[243].x);
    float density=min(saturate(o.eventMaterial.y)*mix(.72f,1.f,severity),.9f);
    float feather=max(.09f,fwidth(pattern.r)*1.25f);
    float coverage=smoothstep(1.f-density,1.f-density+feather,pattern.r);
    float3 tint=u.weatherFoam.w>0?u.weatherFoam.rgb:float3(1);
    float3 normal=seaNormalize(o.surfaceNormal);
    float illumination=.72f+.28f*saturate(normal.y);
    return seaFog(float4(tint*illumination,coverage),o,u);
}
float4 seaEventFoam(float4 authored,SeaO o,constant SeaU& u,texture2d<float> texture,sampler state) {
    float4 result=authored;
    if(u.vc[240].y>0.f)
        result=mix(result,seaTsunamiFoam(o,u,texture,state),smoothstep(0.f,.05f,o.eventMaterial.x));
    if(u.vc[245].w<=0.f)return result;
    float2 delta=o.worldXZ-u.vc[245].xy;
    float q=length(delta)/max(u.vc[245].z,1.f);
    // Evaluate texture derivatives coherently; blend is compact at the edge.
    float2 uv=seaWhirlpoolUV(o,u,o.worldXZ/5.5f);
    float4 pattern=antiTilingSampleNatural(texture,state,uv,0x56525458u);
    float density=min(o.eventMaterial.y,.86f);
    float feather=max(.1f,fwidth(pattern.r)*1.3f);
    float coverage=smoothstep(1.f-density,1.f-density+feather,pattern.r);
    float3 tint=u.weatherFoam.w>0?u.weatherFoam.rgb:float3(1);
    float3 n=seaNormalize(o.surfaceNormal);
    float4 vortex=seaFog(float4(tint*(.67f+.33f*saturate(n.y)),coverage),o,u);
    return mix(result,vortex,u.vc[245].w*(1.f-smoothstep(.86f,1.f,q)));
}
float4 seaNuclearFoam(float4 base,SeaO o,constant SeaU& u,texture2d<float> texture,sampler state) {
    // Nuclear foam is a separate additive contribution; ordinary event masks
    // and their material path stay independent when the events overlap.
    float2 uv=o.worldXZ/38.f;
    float2 bend=float2(texture.sample(state,uv*.13f+float2(.31f,.67f)).r,
                       texture.sample(state,uv*.19f+float2(.73f,.21f)).r)-.5f;
    float pattern=antiTilingSampleNatural(texture,state,uv+bend,0x4e55434cu).r;
    float coverage=o.nuclearMaterial.y*.65f*smoothstep(.3f,.75f,pattern);
    if (coverage<=0.f) return base;
    float3 tint=u.weatherFoam.w>0?u.weatherFoam.rgb:float3(1);
    float4 nuclear=seaFog(float4(tint*(.72f+.28f*saturate(seaNormalize(o.surfaceNormal).y)),coverage),o,u);
    float alpha=base.a+nuclear.a;
    return float4((base.rgb*base.a+nuclear.rgb*nuclear.a)/max(alpha,1.e-6f),min(alpha,1.f));
}
float4 seaCombinedFoam(float4 authored,SeaO o,constant SeaU& u,texture2d<float> texture,sampler state) {
    bool ordinaryEvent=u.vc[240].y>0.f||u.vc[245].w>0.f;
    if(u.vc[243].z>0.f&&u.stride>=48u&&!ordinaryEvent&&u.vc[243].w<=0.f) authored.a=0.f;
    float4 result=ordinaryEvent?seaEventFoam(authored,o,u,texture,state):authored;
    return u.vc[243].z>0.f&&u.stride>=48u?seaNuclearFoam(result,o,u,texture,state):result;
}
// Apply the weather's height threshold after interpolation. The existing
// foam texture gently breaks the boundary without a screen-space noise mask.
float seaOrdinaryFoamAlpha(SeaO o,constant SeaU& u,float pattern,texture3d<float> heights,bool breakingCrests=false) {
    if(u.vc[3].y<=0.f)return 0.f;
    float coverage=o.t3.z;
    if(u.bumpIsVolume&&u.vc[225].z==1.f&&u.stride>=60u) {
        constexpr sampler heightSampler(coord::normalized,address::repeat,filter::linear);
        float2 dimensions=float2(heights.get_width(),heights.get_height());
        float2 center=.5f/dimensions;
        float phaseCenter=.5f/float(heights.get_depth());
        float height=0.f;
        uint count=uint(clamp(u.vc[225].x,0.f,7.f));
        for(uint i=0;i<count;++i) {
            float4 p=u.vc[226+i];
            float2 uv1=(o.t4.xy+u.vc[224].xy)*p.x/dimensions+center;
            float2 uv2=(o.t4.xy+u.vc[224].zw)*p.y/dimensions+center;
            if(p.z!=0.f)height+=p.z*heights.sample(heightSampler,float3(uv1,u.vc[2].y+phaseCenter),level(0.f)).a;
            if(p.w!=0.f)height+=p.w*heights.sample(heightSampler,float3(uv2,u.vc[2].z+phaseCenter),level(0.f)).a;
        }
        coverage=((height*saturate(o.t4.w)+o.t4.z)-u.vc[3].x)*u.vc[3].y;
        if(breakingCrests&&o.t3.w>.001f) {
            // Break only high ridges of *ordinary* swells; amplitude is the
            // actual permitted sea state (not unclamped offshore storm wind).
            float rough=smoothstep(2.f,10.f,o.t3.w);
            // The procedural peak used to reach .83 at only .64 of a storm
            // swell, masking the authored threshold/gain (especially at
            // night). Supplement only the upper ridge and let the actual
            // weather's gain govern how much white coverage it can add.
            float peak=smoothstep(mix(.65f,.62f,rough),mix(.74f,.78f,rough),height/o.t3.w);
            float gain=mix(1.f,.42f+.58f*smoothstep(.02f,.10f,u.vc[3].y),rough);
            coverage=max(coverage,peak*(.44f+.24f*rough)*gain*smoothstep(2.2f,6.5f,o.t3.w));
        }
    }
    float width=clamp(fwidth(coverage),.015f,.08f);
    coverage+=(pattern-.5f)*width;
    float alpha=max(coverage,0.f)*smoothstep(-width,width,coverage);
    // The CPU disables ordinary waves beyond its distance limit per vertex.
    // Fade the ordinary material across those same boundary triangles; event
    // foam is composed separately and must not inherit this fade.
    if(u.bumpIsVolume&&u.vc[225].z==1.f&&u.stride>=60u)
        alpha*=smoothstep(0.f,1.f,saturate(o.t4.w));
    return alpha;
}
// Preserve the original near/grazing texture. At distance, reuse the shared
// anti-tiling taps and their explicit gradients to break the authored stripes.
float seaFoamAntitileBlend(SeaO o) {
    float distance=length(o.viewToEye);
    float overhead=abs(o.viewToEye.y)/max(distance,.001f);
    return smoothstep(90.f,220.f,distance)*smoothstep(.25f,.6f,overhead);
}
float4 seaOrdinaryFoamTexture(texture2d<float> texture,sampler state,float2 uv,float blend) {
    // Break the repeating texture lattice continuously without another sample.
    // Derivatives below include the warp, preserving mip selection.
    uv+=.32f*sin(uv.yx*.37f);
    float2 dx=dfdx(uv),dy=dfdy(uv);
    if(blend<=0.f)return texture.sample(state,uv,gradient2d(dx,dy));
    float2 centered=uv-.5f;
    int2 cell=int2(floor(centered));
    float2 w=smoothstep(0.f,1.f,fract(centered));
    constexpr uint seed=0x464f414du;
    float4 lower=mix(antiTilingSampleTap(texture,state,uv,dx,dy,antiTilingHash(cell,seed)),
                     antiTilingSampleTap(texture,state,uv,dx,dy,antiTilingHash(cell+int2(1,0),seed)),w.x);
    float4 upper=mix(antiTilingSampleTap(texture,state,uv,dx,dy,antiTilingHash(cell+int2(0,1),seed)),
                     antiTilingSampleTap(texture,state,uv,dx,dy,antiTilingHash(cell+int2(1,1),seed)),w.x);
    float4 natural=mix(lower,upper,w.y);
    if(blend>=1.f)return natural;
    return mix(texture.sample(state,uv,gradient2d(dx,dy)),natural,blend);
}
fragment float4 seafoam_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],array<sampler,8> s [[sampler(0)]],texture3d<float> heights [[texture(8)]]) {
    // Original ps_1_4 computes a perturbed normal in r5 but never consumes it.
    // Phase two samples the foam texture using unperturbed r3.xy, alpha=r3.z.
    // Uniform admission keeps derivative evaluation coherent across quads.
    float4 foam=seaOrdinaryFoamTexture(t[0],s[0],o.t3.xy,seaFoamAntitileBlend(o));
    float alpha=seaOrdinaryFoamAlpha(o,u,foam.r,heights);
    if(u.vc[240].x>.5f&&(u.vc[240].y>0.f||u.vc[245].w>0.f||u.vc[243].z>0.f)&&u.stride>=40u) {
        float4 authored=seaFog(float4(foam.rgb,alpha),o,u);
        return seaCombinedFoam(authored,o,u,t[0],s[0]);
    }
    return seaFog(float4(foam.rgb,alpha),o,u);
}
uint modernSeaProfileCount(constant SeaU& u) {
    return u.vc[247].w==1.f?uint(clamp(u.vc[247].x,0.f,7.f)):0u;
}
float2 modernSeaProfileSubstrate(SeaO o,constant SeaU& u) {
    // Undo authored horizontal mesh displacement before sampling fixed world
    // lattices. Blending their values must never stretch absolute-world UVs.
    return o.worldXZ+o.surfaceNormal.xz*(3.f*u.vc[247].y-5.3f);
}
float4 seaFoamModernColor(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,array<sampler,8> s,texture3d<float> heights) {
    const uint profiles=modernSeaProfileCount(u);
    float4 foam=float4(0);
    float antitileBlend=seaFoamAntitileBlend(o);
    if(profiles) {
        float2 substrate=modernSeaProfileSubstrate(o,u);
        const float waveRange=o.t3.w; // seafoam_vs packs the range here, not in t4.x
        if(waveRange>.001f) {
            // Bend the existing two reads across large, nonparallel wave
            // packets rather than laying identical normal tiles in rows.
            const float2 p=o.worldXZ;
            const float bend=mix(.42f,1.18f,smoothstep(.45f,7.5f,waveRange));
            substrate+=bend*float2(sin(dot(p,float2(.053f,.091f))),
                                   sin(dot(p,float2(.083f,-.047f))+2.06f));
        }
        for(uint i=0;i<profiles;++i) {
            float4 profile=u.vc[248+i];
            foam+=seaOrdinaryFoamTexture(t[0],s[0],substrate*(profile.x*profile.z),antitileBlend)*profile.y;
        }
    } else foam=seaOrdinaryFoamTexture(t[0],s[0],o.t3.xy,antitileBlend);
    float3 tint=u.weatherFoam.w>0?u.weatherFoam.rgb:float3(1);
    bool broken=u.bumpIsVolume&&u.vc[225].z==1.f&&u.stride>=60u;
    float alpha=seaOrdinaryFoamAlpha(o,u,foam.r,heights,broken);
    float3 pigment=foam.rgb;
    if(broken) {
        // Crest's black-point approach: image luminance controls the area of
        // aerated cells instead of tinting the whole ridge grey. Differentiated
        // threshold keeps subpixel cells stable; use the same authored sample.
        float amount=saturate(alpha),edge=mix(.82f,.19f,amount);
        float feather=max(.09f,fwidth(foam.r));
        float cells=smoothstep(edge-feather,edge+feather,foam.r);
        alpha=amount*(.13f+.87f*cells);
        pigment=mix(float3(.70f),float3(1.f),saturate(foam.r));
    }
    float4 ordinary=(o.viewToEye.y<0.f||u.depthPad1!=0u)?saturate(float4(pigment*tint,alpha*(u.fogEnabled?saturate(o.fog):1.f))):seaFog(float4(pigment*tint,alpha),o,u);
    if(u.vc[240].x>.5f&&(u.vc[240].y>0.f||u.vc[245].w>0.f||u.vc[243].z>0.f)&&u.stride>=40u)
        return seaCombinedFoam(ordinary,o,u,t[0],s[0]);
    return ordinary;
}
fragment float4 seafoam_modern_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],array<sampler,8> s [[sampler(0)]],texture3d<float> heights [[texture(8)]]) {return seaFoamModernColor(o,u,t,s,heights);}
float2 seaBumpOffset(float2 delta,float4 matrix) {return float2(dot(delta,matrix.xz),dot(delta,matrix.yw));}
float4 sea3Color(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,texture3d<float> bump,array<sampler,8> s) {
    // texbem uses the sampled channels directly (no _bx2 in the source).
    float2 normal0=seaBump(o.t0.xyz,u,t[0],bump,s[0]).rg;
    float2 normal2=seaBump(o.t2.xyz,u,t[2],bump,s[2]).rg;
    float3 reflected=t[1].sample(s[1],o.t1.xy+seaBumpOffset(normal0,u.bump1)).rgb;
    float3 sun=t[3].sample(s[3],o.t3.xy+seaBumpOffset(normal2,u.bump3)).rgb;
    return seaWaterHalo(seaFog(float4(o.diffuse.rgb*reflected+o.specular.rgb+sun,o.diffuse.a),o,u),o,u);
}
fragment float4 sea3_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]]) {
    return sea3Color(o,u,t,bump,s);
}
fragment SeaAimOutput sea3_fs_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]],constant uint2& identity [[buffer(7)]]) {
    return seaAimOutput(sea3Color(o,u,t,bump,s),o,identity);
}

// Optional modern material. Original entries above remain pixel-fixture compatible.
// Only resources already produced by the game are sampled: animated normal volume,
// geometric wave normals, camera, weather colors, reflection and sun-road targets.
// The scene beneath water already exists in the color target (ships/animals draw
// before sea). Transmission uses the existing ONE/SRCALPHA blend contract.
// No depth texture exists: attenuation below is angular, not a depth estimate.
// Wind-scale patches stay in world space across camera moves. In calm
// water the low part has true glassy gaps, not just quieter frog-skin detail.
float modernSeaRippleEnvelope(SeaO o,constant SeaU& u) {
    // Native amplitude can legitimately be zero. Only an absent vertex ABI
    // uses the uniformly rippled compatibility material.
    if(!seaHasOrdinaryWaveFields(u))return 1.f;
    const float2 p=o.worldXZ;
    const float footprint=max(length(dfdx(p)),length(dfdy(p)));
    const float patch=.57f*sin(dot(p,float2(.121f,.081f)))+
                      .43f*sin(dot(p,float2(.039f,-.173f))+1.41f);
    const float quiet=smoothstep(-.28f,.58f,patch);
    const float weather=smoothstep(3.5f,13.f,o.t4.x);
    const float base=mix(quiet,mix(.62f,1.f,quiet),weather);
    // In calm water the small slopes should not turn each distant texture
    // repeat into a distinct reflected pinprick. Fade only the added ripple,
    // leaving the geometric surface, rain and authored reflection untouched.
    const float breeze=smoothstep(.5f,3.5f,o.t4.x);
    const float resolved=1.f-smoothstep(.20f,.85f,footprint);
    return base*mix(.68f*resolved,1.f,breeze);
}
float3 modernSeaNormal(SeaO o,float3 coarse,float3 detail,float envelope) {
    float3 n=seaNormalize(o.surfaceNormal);
    float2 ripples=(coarse.xz*.32f+detail.xz*.075f)*envelope;
    return seaNormalize(float3(n.x+ripples.x,max(n.y,.08f),n.z+ripples.y));
}
// Rain perturbs the existing reflecting surface, rather than adding bright
// painted circles. vc244 is published by SEA from the smoothed rain snapshot
// and its existing wrapped normal-animation phase. No extra pass or history.
float2 seaRainImpactSlope(float2 world,float phase,uint salt,float footprint) {
    const float spacing=1.1f;
    float2 cell=floor(world/spacing),local=world-cell*spacing;
    uint2 key=uint2(int2(cell));
    uint h=key.x*0x8da6b343u^key.y*0xd8163841u^salt;
    h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
    float2 center=(float2(float(h&65535u),float(h>>16))/65535.f*.34f+.33f)*spacing;
    float age=fract(phase+float((h>>8)&65535u)/65535.f);
    float2 delta=local-center;
    float radius=length(delta),q=radius-(.026f+.275f*age);
    // Filter a broader expanding meniscus rather than dropping a 1.5 cm
    // ridge before it spans a pixel at normal deck/chase distance.
    const float width=.033f,k=61.f;
    float w2=width*width+.20f*footprint*footprint;
    float envelope=exp(-q*q/w2)*(width*rsqrt(w2));
    float life=smoothstep(0.f,.11f,age)*(1.f-smoothstep(.30f,1.f,age));
    float packet=k*cos(q*k)-2.f*q/w2*sin(q*k);
    float edge=1.f-smoothstep(.305f,.35f,radius);
    return delta/max(radius,.001f)*(.00165f*life*envelope*packet*edge);
}
float3 modernSeaRainNormal(SeaO o,constant SeaU&u,float3 normal,thread float &returnLight) {
    returnLight=0.f;
    // Uniform dry/missing-state rejection preserves the exact previous normal.
    if(u.vc[244].w<.5f||u.vc[244].x<=0.f)return normal;
    float footprint=max(length(dfdx(o.worldXZ)),length(dfdy(o.worldXZ)));
    float strength=saturate(u.vc[244].x)*(1.f-smoothstep(.033f,.115f,footprint));
    strength*=1.f-smoothstep(32.f,90.f,length(o.viewToEye));
    strength*=smoothstep(.05f,.3f,normal.y);
    if(strength<=.0001f)return normal;
    // Two staggered orientations conceal the square admission lattice. Each
    // pixel evaluates two compact packets; distant/subpixel rain costs none.
    float2 slope=seaRainImpactSlope(o.worldXZ,u.vc[244].y,0x5241494eu,footprint);
    float2 rotated=float2(.8f*o.worldXZ.x-.6f*o.worldXZ.y,.6f*o.worldXZ.x+.8f*o.worldXZ.y);
    float2 second=seaRainImpactSlope(rotated,u.vc[244].y+.37f,0x44524f50u,footprint);
    slope+=float2(.8f*second.x+.6f*second.y,-.6f*second.x+.8f*second.y);
    slope=clamp(slope,float2(-.17f),float2(.17f))*strength;
    // The aerated impact lip returns a small fraction of the incident sky.
    // This still reads against a featureless overcast reflection; it isn't
    // an additive white circle or an independent nighttime light source.
    returnLight=.032f*saturate(dot(slope,slope)*95.f);
    return seaNormalize(float3(normal.x-slope.x,normal.y,normal.z-slope.y));
}
void seaRainBody(thread SeaO& o,constant SeaU&u,float returnLight) {
    if(returnLight>0.f&&u.weatherFoam.w>0.f)
        o.waterBody=mix(o.waterBody,pow(saturate(u.weatherFoam.rgb),float3(2.2f)),returnLight);
}
float3 modernSeaLinear(float3 color) {return pow(max(color,float3(0)),float3(2.2f));}
float3 modernSeaDisplay(float3 color) {return pow(max(color,float3(0)),float3(1.f/2.2f));}
float3 weatherBoundedReflection(float3 value,constant SeaU&u) {
    if(u.weatherWater.w<=0)return value;
    // Scale chroma-preservingly instead of channel clipping. This bounds every
    // horizon-facing cube term against the current visible atmosphere.
    float valueY=dot(value,float3(.2126f,.7152f,.0722f));
    float ceiling=u.weatherWater.w;
    return value*min(1.f,ceiling/max(valueY,.0001f));
}
float4 modernSeaMaterial(SeaO o,constant SeaU& u,float3 normal,float3 eye,float3 reflection) {
    float facing=saturate(dot(normal,eye));
    float grazing=1.f-facing,g2=grazing*grazing;
    float fresnel=.02037f+.97963f*g2*g2*grazing;
    float3 body=o.waterBody*(.72f+.28f*saturate(normal.y));
    // A bounded surface transmission lobe: no invented seabed/keel distance.
    // It vanishes at the horizon, preserving the reflecting opaque silhouette.
    float transmission=.45f*facing*facing*(1.f-fresnel);
    return float4(body*(1.f-fresnel)+modernSeaLinear(reflection)*fresnel,transmission);
}
float4 modernSeaComposite(float4 material,SeaO o,constant SeaU& u,float3 additiveSun) {
    // Existing blend is source ONE + destination SRCALPHA. Premultiply the
    // surface contribution by opacity and put TRANSMISSION in source alpha.
    // The authored sun road remains independent of underwater transmission.
    float3 color=modernSeaDisplay(material.rgb)*(1.f-material.a)+additiveSun;
    float4 output=seaFog(float4(color,material.a),o,u);
    if(u.fogEnabled)output.a*=saturate(o.fog);
    return output;
}
// Reconstruct the ACTUAL view-space position from the pre-water depth target.
float3 modernSeaViewPosition(float2 pixel,float depth,constant SeaU&u) {
    float2 screen=(pixel-u.viewport.xy)/u.viewport.zw;
    float4 view=u.inverseProjection*float4(screen.x*2.f-1.f,1.f-screen.y*2.f,depth,1);
    return view.xyz/view.w;
}
float modernSeaFresnel(float cosine) {
    float g=1.f-saturate(cosine),g2=g*g;
    return .02037f+.97963f*g2*g2*g;
}
float3 modernSeaLocalContribution(float3 water,float3 coverage,float4 transport) {
    if(transport.a==1.f&&all(transport.rgb==float3(0)))return water;
    // The snapshot already owns the transmitted scene's atmospheric transport.
    // Transport only the fraction replaced by water, in the shared fog space.
    float3 source=modernSeaDisplay(water/max(coverage,float3(1.e-6f)));
    return modernSeaLinear(source*transport.a+transport.rgb)*coverage;
}
bool seaSceneClearDepth(float depth,constant SeaU&u) {
    return u.sceneReverseZ?depth<=0.f:depth>=1.f;
}
struct SeaUnderwaterOptics {
    bool active;
    float3 refl;
    float3 trans;
    float3 tirColor;
    float3 tRayR;
    float3 tRayG;
    float3 tRayB;
};
bool seaUnderSurface(SeaO o,constant SeaU&u) {
    return o.viewToEye.y<0.f||u.depthPad1!=0u;
}
SeaUnderwaterOptics evalSeaUnderwaterOptics(SeaO o,constant SeaU&u,float3 normal) {
    SeaUnderwaterOptics out{false,float3(0.f),float3(0.f),float3(0.f),float3(0.f),float3(0.f),float3(0.f)};
    if(!seaUnderSurface(o,u))return out;
    out.active=true;
    float3 eye=seaNormalize(o.viewToEye);
    float3 nFace=-normal;
    float3 I=-eye;
    float3 tirRay=reflect(I,nFace);
    float tirHorizon=1.f-saturate(-tirRay.y);
    float3 body=o.waterBody*(.72f+.28f*saturate(normal.y));
    out.tirColor=body*mix(.18f,.70f,tirHorizon)+float3(.003f,.026f,.042f)*(.25f+.75f*tirHorizon);
    if(o.viewToEye.y>=0.f) {
        out.refl=float3(1.f);
        out.trans=float3(0.f);
        out.tRayR=out.tRayG=out.tRayB=tirRay;
        return out;
    }
    float cosI=saturate(dot(nFace,eye));
    const float3 etaRGB=float3(1.320f,1.334f,1.352f);
    for(uint c=0u;c<3u;++c) {
        float eta=etaRGB[c];
        float sin2T=eta*eta*max(0.f,1.f-cosI*cosI);
        float k=1.f-sin2T;
        float R=1.f;
        float3 tRay=tirRay;
        if(k>0.f) {
            float cosT=sqrt(k);
            tRay=seaNormalize(eta*I+(eta*cosI-cosT)*nFace);
            if(tRay.y<.002f)tRay=seaNormalize(float3(tRay.x,.002f,tRay.z));
            float rs=(eta*cosI-cosT)/max(eta*cosI+cosT,1.e-5f);
            float rp=(cosI-eta*cosT)/max(cosI+eta*cosT,1.e-5f);
            R=saturate(.5f*(rs*rs+rp*rp));
        }
        out.refl[c]=R;
        out.trans[c]=1.f-R;
        if(c==0u)out.tRayR=tRay;
        else if(c==1u)out.tRayG=tRay;
        else out.tRayB=tRay;
    }
    return out;
}
float4 modernSeaDepthComposite(SeaO o,constant SeaU&u,float3 normal,float3 env,float3 sun,
                               texture2d<float> scene,depth2d<float> depth,float cell,float4 localTransport=float4(0,0,0,1)) {
    constexpr sampler depthSampler(coord::normalized,address::clamp_to_edge,filter::nearest);
    constexpr sampler sceneSampler(coord::normalized,address::clamp_to_edge,filter::linear);
    float2 pixel=o.position.xy,uv=pixel*u.sceneSize.zw;
    float depth0=depth.sample(depthSampler,uv);
    float3 eye=seaNormalize(o.viewToEye);
    if(seaUnderSurface(o,u)) {
        SeaUnderwaterOptics optics=evalSeaUnderwaterOptics(o,u,normal);
        float3 refractedSky=modernSeaLinear(env)*optics.trans;
        float3 airLight=refractedSky;
        bool behindWater=!seaSceneClearDepth(depth0,u)&&(u.sceneReverseZ?depth0<=o.position.z:depth0>=o.position.z);
        if(behindWater&&any(optics.trans>0.f)) {
            float3 sceneCol=float3(0.f);
            float3 viewDeflR=(u.viewMatrix*float4(optics.tRayR+eye,0.f)).xyz;
            float3 viewDeflG=(u.viewMatrix*float4(optics.tRayG+eye,0.f)).xyz;
            float3 viewDeflB=(u.viewMatrix*float4(optics.tRayB+eye,0.f)).xyz;
            float2 shifts[3]={
                clamp(float2(viewDeflR.x,-viewDeflR.y)*.10f,float2(-.035f),float2(.035f)),
                clamp(float2(viewDeflG.x,-viewDeflG.y)*.10f,float2(-.035f),float2(.035f)),
                clamp(float2(viewDeflB.x,-viewDeflB.y)*.10f,float2(-.035f),float2(.035f))
            };
            float3 centerScene=modernSeaLinear(scene.sample(sceneSampler,uv,level(0.f)).rgb);
            for(uint c=0u;c<3u;++c) {
                if(optics.trans[c]<=0.f)continue;
                float2 uvC=clamp(uv+shifts[c],float2(.001f),float2(.999f));
                float dC=depth.sample(depthSampler,uvC);
                if(!seaSceneClearDepth(dC,u)) {
                    bool behindC=u.sceneReverseZ?dC<=o.position.z:dC>=o.position.z;
                    sceneCol[c]=behindC?modernSeaLinear(scene.sample(sceneSampler,uvC,level(0.f)).rgb)[c]:centerScene[c];
                } else {
                    sceneCol[c]=refractedSky[c]/max(optics.trans[c],1.e-5f);
                }
            }
            airLight=sceneCol*optics.trans;
        }
        float3 newWater=optics.tirColor*optics.refl+airLight+modernSeaLinear(sun);
        return float4(saturate(modernSeaDisplay(newWater)),0);
    }
    // Macro grazing still reflects when fine ripples temporarily face the eye.
    float fresnel=max(modernSeaFresnel(dot(normal,eye)),modernSeaFresnel(dot(seaNormalize(o.surfaceNormal),eye)));
    float3 transmission=float3(0),transmitted=float3(0);
    float contactFoam=0.f;
    float3 body=o.waterBody*(.72f+.28f*saturate(normal.y));
    // Sky and MSAA foreground silhouettes have no submerged receiver. Formerly
    // assigned a 10,000-unit path (zero transmission), they need neither two
    // inverse projections nor a scene-colour sample. Preserve real far depths.
    bool bottom=!seaSceneClearDepth(depth0,u)&&(u.sceneReverseZ?depth0<=o.position.z:depth0>=o.position.z);
    if(bottom) {
        float thickness=length(modernSeaViewPosition(pixel,depth0,u)-modernSeaViewPosition(pixel,o.position.z,u));
        float3 beam=exp(-float3(.14f,.055f,.025f)*thickness);
        transmission=beam*(1.f-fresnel);
        // Keep geometry on its own image ray. A refracted offset can import
        // dry ship/shore pixels across a silhouette a snapshot cannot resolve.
        float3 background=modernSeaLinear(scene.sample(sceneSampler,uv,level(0.f)).rgb);
        transmitted=background*transmission;
        if(u.stride>=60u&&u.vc[225].z==1.f) {
            // Bounced light from the actual visible bottom colours the shelf.
            // Dark keels stay dark, distant ocean and zero depth add nothing.
            float returned=4.f*beam.g*(1.f-beam.g)*dot(background,float3(.213f,.715f,.072f));
            body+=returned*float3(.014f,.29f,.22f);
            // Contact wash is defined only where the pre-water scene returns
            // a real submerged shore or hull. Convert same-ray length to
            // vertical water depth so a rotating camera does not widen it.
            // No scene-neighbour taps, no screen-space outlines or extra pass.
            if(u.bumpIsVolume&&o.t4.x>.1f&&eye.y>.015f) {
                float crest=smoothstep(.39f,.64f,o.t4.y);
                float reach=(.24f+.145f*min(o.t4.x,12.f))*(.45f+.85f*crest);
                float shore=1.f-smoothstep(.14f*reach,reach,thickness*eye.y);
                float bubbles=smoothstep(.42f,.60f,cell+.045f*crest);
                contactFoam=shore*bubbles*(.24f+.47f*crest);
            }
        }
    }
    float3 newWater=modernSeaLinear(env)*fresnel+body*(float3(1.f-fresnel)-transmission)+modernSeaLinear(sun);
    if(contactFoam>0.f) {
        float3 froth=modernSeaLinear(saturate(u.weatherFoam.rgb))*.80f;
        newWater=mix(newWater,froth,contactFoam);
        transmission*=1.f-contactFoam;transmitted*=1.f-contactFoam;
    }
    // Opaque scene color already contains its fog. Fog only NEW water energy,
    // weighted by its complement, so transmitted geometry is never fogged twice.
    float fog=u.fogEnabled?saturate(o.fog):1.f;
    float3 water=newWater*fog+modernSeaLinear(o.fogColor)*(1.f-fog)*(1.f-transmission);
    water=modernSeaLocalContribution(water,1.f-transmission,localTransport);
    float3 result=water+transmitted;
    // Entire scene composite is explicit; do not also blend destination again.
    return float4(saturate(modernSeaDisplay(result)),0);
}

// Base water and its additive sun-road share one normal reconstruction.
float2 modernSeaBumpPhases(SeaO o,constant SeaU& u) {
    // Native publishes physical wave phases in the otherwise unused Y/Z lanes.
    // Old fixtures and the preblended 2D fallback retain their original phase.
    float2 phase=(u.bumpIsVolume&&u.vc[2].w==1.f)?u.vc[2].yz:float2(o.t0.z);
    return float2(phase.x,fract(phase.y+.231f));
}
struct SeaBumpSamples {float4 coarse;float4 fine;};
SeaBumpSamples modernSeaBumps(SeaO o,constant SeaU& u,texture2d<float> flat,
                             texture3d<float> bump,sampler sampleState) {
    float2 phase=modernSeaBumpPhases(o,u);
    const bool native=o.t4.x>.001f;
    // Cross the detail wave train against the primary train, rather than
    // doubling the same set of grooves. Undo this rotation on sampled slopes.

    const uint profiles=modernSeaProfileCount(u);
    SeaBumpSamples result{float4(0),float4(0)};
    if(profiles) {
        float2 substrate=modernSeaProfileSubstrate(o,u);
        for(uint i=0;i<profiles;++i) {
            float4 profile=u.vc[248+i];
            float2 uv=seaWhirlpoolUV(o,u,substrate*profile.x);
            result.coarse+=seaBump(float3(uv,phase.x),u,flat,bump,sampleState)*profile.y;
            float2 crossUV=native?float2(.8f*uv.x-.6f*uv.y,.6f*uv.x+.8f*uv.y):uv;
            result.fine+=seaBump(float3(crossUV*2.17f+float2(.137f,.319f),phase.y),u,flat,bump,sampleState)*profile.y;
        }
    } else {
        float2 uv=seaWhirlpoolUV(o,u,o.t0.xy);
        result.coarse=seaBump(float3(uv,phase.x),u,flat,bump,sampleState);
        float2 crossUV=native?float2(.8f*uv.x-.6f*uv.y,.6f*uv.x+.8f*uv.y):uv;
        result.fine=seaBump(float3(crossUV*2.17f+float2(.137f,.319f),phase.y),u,flat,bump,sampleState);
    }
    return result;
}
// Height-gradient superposition (GPU Gems, ch. 1). Retain world-space animated
// waves and the asset's two actual texture fetches. Cube volumes encode raw
// unit slopes; planar volumes are already amplified 100x by BuildVolumeTexture.
// Never apply the raw-cube gain to the planar path.
float2 seaDetailToWorld(float2 slope){return float2(.8f*slope.x+.6f*slope.y,-.6f*slope.x+.8f*slope.y);}
// A crossed short gravity-wave patch on the actual surface, not a tint or a
// screen overlay. Bending the primary train with a crossing train produces
// compressed crest facets and wider troughs as the sun/camera move. Work in
// world space after the native origin rebase and use its periodic wave clocks.
float2 modernSeaShortSlope(SeaO o,constant SeaU& u,float envelope) {
    if(o.t4.x<=.001f||u.vc[2].w!=1.f)return float2(0.f);
    // Evaluate derivatives before the per-pixel early-out. Reject the
    // steepest harmonic before it approaches one turn per two pixels.
    float footprint=max(length(dfdx(o.worldXZ)),length(dfdy(o.worldXZ)));
    float signal=(1.f-smoothstep(.09f,.21f,footprint))*
                 (1.f-smoothstep(45.f,105.f,length(o.viewToEye)));
    if(signal<=0.f||envelope<=0.f)return float2(0.f);
    const float tau=6.2831853f;
    float2 crossK=float2(-1.94f,3.40f),crestK=float2(4.59f,2.30f);
    float crossPhase=dot(o.worldXZ,crossK)-tau*u.vc[2].z;
    float crossCos=cos(crossPhase),crossSin=sin(crossPhase);
    float crestPhase=dot(o.worldXZ,crestK)-tau*u.vc[2].y+.52f*crossSin;
    float crestCos=cos(crestPhase),crestSin=sin(crestPhase);
    // Analytic gradient of a sharpened crest plus the crossing train. Keep
    // coarse wave motion/foam authored; the micro-normal only bends lighting.
    float2 slope=.012f*crestCos*(1.f+.38f*crestSin)*(crestK+.52f*crossCos*crossK)
                +.006f*crossCos*crossK;
    float rough=smoothstep(.25f,7.5f,o.t4.x);
    return slope*signal*envelope*mix(.25f,.82f,rough)*mix(.85f,1.16f,saturate(o.t4.y));
}
float3 modernSeaApplyShortSlope(float3 n,float2 slope) {
    return seaNormalize(float3(n.x+slope.x*n.y,n.y,n.z+slope.y*n.y));
}
float3 seaCubeFacetNormal(SeaO o,float3 broad,float3 fine,float envelope){
    if(o.t4.x<=.001f)return modernSeaNormal(o,broad,fine,envelope);
    float rough=smoothstep(1.2f,12.f,o.t4.x);
    float2 grad=broad.xz/max(broad.y,.32f)*mix(2.2f,3.6f,rough)
               +seaDetailToWorld(fine.xz)/max(fine.y,.32f)*mix(.69f,1.15f,rough);
    float3 n=seaNormalize(o.surfaceNormal);
    // Fade *extra* ripple contrast once a pixel covers the waves. Do not put
    // a flashing unfiltered normal lattice or a fixed LOD ring on the horizon.
    float footprint=max(length(dfdx(o.worldXZ)),length(dfdy(o.worldXZ)));
    grad*=(1.f-smoothstep(.20f,1.30f,footprint))*envelope;
    return seaNormalize(float3(n.x+grad.x*n.y,max(n.y,.08f),n.z+grad.y*n.y));
}
float3 modernSeaCubeNormal(SeaO o,constant SeaU& u,texture2d<float> flat,texture3d<float> bump,sampler sampleState,thread float &cell,thread float &returnLight) {
    SeaBumpSamples samples=modernSeaBumps(o,u,flat,bump,sampleState);
    cell=.58f*samples.coarse.a+.42f*samples.fine.a; // height already present in the two normal reads
    // BuildVolumeTexture writes ARGB(blue, green, red): restore world XYZ order.
    const float envelope=modernSeaRippleEnvelope(o,u);
    float3 n=seaCubeFacetNormal(o,samples.coarse.bgr*2.f-1.f,samples.fine.bgr*2.f-1.f,envelope);
    float2 shortSlope=modernSeaShortSlope(o,u,envelope);
    if(any(shortSlope!=float2(0.f)))n=modernSeaApplyShortSlope(n,shortSlope);
    return modernSeaRainNormal(o,u,n,returnLight);
}
// Preserve the depth of the existing same-frame cube capture, without rendering
// the scene again. The cube's 2D-array view shares its six R32F faces.
kernel void sea_reflection_depth(depth2d_array<float,access::read> source [[texture(0)]],
                                 texture2d_array<float,access::write> destination [[texture(1)]],
                                 texture2d_array<float,access::write> coarseDestination [[texture(2)]],
                                 texture2d_array<float,access::write> coarseTopDestination [[texture(3)]],
                                 constant float4x4& inverseProjection [[buffer(0)]],
                                 constant uint2& faceClear [[buffer(1)]],
                                 uint2 pixel [[thread_position_in_grid]],
                                 uint2 gid [[threadgroup_position_in_grid]],
                                 uint2 lid [[thread_position_in_threadgroup]],
                                 uint tid [[thread_index_in_threadgroup]]) {
    const uint face=faceClear.x;
    const bool clearOnly=faceClear.y!=0u;
    const uint2 dstSize=uint2(destination.get_width(),destination.get_height());
    const bool inBounds=all(pixel<dstSize);
    float distance=0.f;
    if(inBounds) {
        if(!clearOnly) {
            float z=source.read(pixel,face);
            if(z<1.f) {
                float2 uv=(float2(pixel)+.5f)/float2(dstSize);
                float4 p=inverseProjection*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,z,1);
                distance=length(p.xyz/p.w);
            }
        }
        destination.write(float4(distance),pixel,face);
    }
    threadgroup float tmin[256],tmax[256];
    tmin[tid]=(inBounds&&distance>0.f)?distance:1.e30f;
    tmax[tid]=inBounds?distance:0.f;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if((lid.x&1u)==0u&&(lid.y&1u)==0u) {
        tmin[tid]=min(min(tmin[tid],tmin[tid+1u]),min(tmin[tid+16u],tmin[tid+17u]));
        tmax[tid]=max(max(tmax[tid],tmax[tid+1u]),max(tmax[tid+16u],tmax[tid+17u]));
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if((lid.x&3u)==0u&&(lid.y&3u)==0u) {
        float m0=min(min(tmin[tid],tmin[tid+2u]),min(tmin[tid+32u],tmin[tid+34u]));
        float x0=max(max(tmax[tid],tmax[tid+2u]),max(tmax[tid+32u],tmax[tid+34u]));
        tmin[tid]=m0;tmax[tid]=x0;
        uint2 c4=pixel>>2u;
        if(all(c4<uint2(coarseDestination.get_width(),coarseDestination.get_height()))) {
            coarseDestination.write(float4(x0>0.f?m0:0.f,x0,0.f,0.f),c4,face);
        }
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if((lid.x&7u)==0u&&(lid.y&7u)==0u) {
        tmin[tid]=min(min(tmin[tid],tmin[tid+4u]),min(tmin[tid+64u],tmin[tid+68u]));
        tmax[tid]=max(max(tmax[tid],tmax[tid+4u]),max(tmax[tid+64u],tmax[tid+68u]));
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(tid==0u) {
        float m0=min(min(tmin[0u],tmin[8u]),min(tmin[128u],tmin[136u]));
        float x0=max(max(tmax[0u],tmax[8u]),max(tmax[128u],tmax[136u]));
        if(coarseTopDestination.get_width()<coarseDestination.get_width()&&
           all(gid<uint2(coarseTopDestination.get_width(),coarseTopDestination.get_height()))) {
            coarseTopDestination.write(float4(x0>0.f?m0:0.f,x0,0.f,0.f),gid,face);
        }
    }
}
uint seaCubeFace(float3 v) {
    float3 a=abs(v);
    if(a.x>=a.y&&a.x>=a.z)return v.x>=0.f?0u:1u;
    if(a.y>=a.z)return v.y>=0.f?2u:3u;
    return v.z>=0.f?4u:5u;
}
float3 seaClampMissingLowerCubeRay(float3 ray,uint mask,texturecube<float> background) {
    // A miss must reveal the captured sky/clouds, not the displaced finite
    // geometry in the old direction; that would leave a second ghost image.
    // The separate sky-only copy contains just the captured faces. Seamless
    // bilinear sampling can otherwise pull stale lower-face texels into the
    // last half-texel of an adjacent face, even if the centre ray is valid.
    if(!(mask&(1u<<3u)) && ray.y<0.f) {
        float side=max(abs(ray.x),abs(ray.z));
        ray.y=max(ray.y,-side*(1.f-1.f/float(background.get_width())));
    }
    return ray;
}
struct SeaCubeSample {
    uint face;
    bool valid;
    float3 p;
    float r;
};
inline SeaCubeSample seaEvalCubeSample(float3 origin0,float3 ray,float t,float r0,uint originFace,
                                       uint mask,constant SeaU&u,float3 viewToEye) {
    SeaCubeSample out;
    float3 dir0=origin0+ray*t;
    uint f=seaCubeFace(dir0);
    if(f==originFace){out.face=f;out.valid=(mask&(1u<<f))!=0u;out.p=dir0;out.r=r0;return out;}
    if(!(mask&(1u<<f))||u.reflectionFaceOffsets[f].w<=0.f){out.face=f;out.valid=false;out.p=dir0;out.r=r0;return out;}
    float3 pF=(u.reflectionFaceOffsets[f].xyz-viewToEye)+ray*t;
    uint f2=seaCubeFace(pF);
    if(f2==f){out.face=f;out.valid=true;out.p=pF;out.r=length(pF);return out;}
    if(!(mask&(1u<<f2))||u.reflectionFaceOffsets[f2].w<=0.f){out.face=f2;out.valid=false;out.p=pF;out.r=r0;return out;}
    float3 pF2=(u.reflectionFaceOffsets[f2].xyz-viewToEye)+ray*t;
    out.face=f2;out.valid=(seaCubeFace(pF2)==f2);out.p=pF2;out.r=length(pF2);
    return out;
}
float3 modernSeaCubeReflection(SeaO o,constant SeaU&u,float3 ray,float fresnel,float viewDist,
                             texturecube<float> color,texturecube<float> radialDepth,
                             texturecube<float> background,texturecube<float> radialDepthCoarse,sampler state) {
    uint mask=uint(u.reflectionCameraOffset.w);
    if(mask==0u)return color.sample(state,ray).rgb;
    uint initialFace=seaCubeFace(ray);
    float3 missRay=seaClampMissingLowerCubeRay(ray,mask,background);
    if(!(mask&(1u<<initialFace))&&initialFace!=3u)return color.sample(state,ray).rgb;
    if(u.fogEnabled&&saturate(o.fog)<=.015f)
        return background.sample(state,missRay).rgb;
    if(u.reflectionGeometryMask==0u)
        return background.sample(state,missRay).rgb;
    uint originFace=(mask&(1u<<initialFace))?initialFace:seaCubeFace(missRay);
    float3 originOff0=u.reflectionFaceOffsets[originFace].xyz;
    float3 origin=originOff0-o.viewToEye;
    if(!(mask&(1u<<3u))&&origin.y<=0.f&&ray.y<0.f)
        return background.sample(state,missRay).rgb;
    float r2=dot(origin,origin);
    float radius=sqrt(r2);
    if(radius<.01f)return (mask&(1u<<initialFace))?color.sample(state,ray).rgb:background.sample(state,missRay).rgb;
    float oDotR=dot(origin,ray);
    float c=clamp(oDotR/radius,-1.f,1.f);
    float angle=sqrt(max(0.f,2.f*(1.f-c)));
    float fineWidth=float(radialDepth.get_width());
    if(angle<.5f/fineWidth)return (mask&(1u<<initialFace))?color.sample(state,ray).rgb:background.sample(state,missRay).rgb;
    constexpr sampler depthState(coord::normalized,address::clamp_to_edge,filter::nearest,mip_filter::nearest);
    float maxDistance=8000.f+radius;
    if(!(mask&(1u<<3u))&&origin.y>0.f&&ray.y<-1.e-4f)
        maxDistance=min(maxDistance,-origin.y/ray.y);
    if(maxDistance<=0.f)return background.sample(state,missRay).rgb;
    float limit=maxDistance/(maxDistance+radius);
    uint mipCount=radialDepthCoarse.get_num_mip_levels();
    uint topLod=mipCount>0u?(mipCount-1u):0u;
    float topMip=float(topLod);
    float coarse4Width=float(radialDepthCoarse.get_width());
    float coarseTopWidth=float(radialDepthCoarse.get_width(topLod));
    uint outerSteps=uint(clamp(ceil(angle*coarseTopWidth),2.f,16.f));
    const float tPeak=-oDotR;
    const float rMinPeak=sqrt(max(0.f,r2-oDotR*oDotR));
    uint fineStepBudget=64u;
    uint fineDepthBudget=48u;
    float prevDepth=0.f,prevMidF=0.f,prevMidR=radius;
    uint prevFace=originFace;
    float outerPrevF=0.f,outerTa=0.f,outerRa=radius;
    float2 prevTop=float2(0.f);
    float prevTopShift=0.f;
    {
        SeaCubeSample sp0=seaEvalCubeSample(origin,ray,0.f,radius,originFace,mask,u,o.viewToEye);
        if(sp0.valid&&u.reflectionFaceOffsets[sp0.face].w>0.f) {
            prevTop=radialDepthCoarse.sample(depthState,sp0.p,level(topMip)).rg;
            if(sp0.face!=originFace)prevTopShift=length(u.reflectionFaceOffsets[sp0.face].xyz-originOff0);
        }
    }
    const bool wideAngle=(angle*coarseTopWidth)>float(outerSteps);
    for(uint step=1u;step<=outerSteps&&fineStepBudget>0u&&fineDepthBudget>0u;++step) {
        float outerCurrF=limit*float(step)/float(outerSteps);
        float outerTb=radius*outerCurrF/(1.f-outerCurrF);
        float outerRb=sqrt(max(0.f,fma(outerTb,outerTb+2.f*oDotR,r2)));
        float2 currTop=float2(0.f);
        float currTopShift=0.f;
        {
            SeaCubeSample spB=seaEvalCubeSample(origin,ray,outerTb,outerRb,originFace,mask,u,o.viewToEye);
            if(spB.valid&&u.reflectionFaceOffsets[spB.face].w>0.f) {
                currTop=radialDepthCoarse.sample(depthState,spB.p,level(topMip)).rg;
                if(spB.face!=originFace)currTopShift=length(u.reflectionFaceOffsets[spB.face].xyz-originOff0);
            }
        }
        float outerMin=1.e30f,outerMax=0.f,outerShift=max(prevTopShift,currTopShift);
        if(prevTop.y>0.f){outerMin=min(outerMin,prevTop.x);outerMax=max(outerMax,prevTop.y);}
        if(currTop.y>0.f){outerMin=min(outerMin,currTop.x);outerMax=max(outerMax,currTop.y);}
        if(wideAngle) {
            float midTopF=(outerPrevF+outerCurrF)*.5f;
            float tm=radius*midTopF/(1.f-midTopF);
            float rm=sqrt(max(0.f,fma(tm,tm+2.f*oDotR,r2)));
            SeaCubeSample spM=seaEvalCubeSample(origin,ray,tm,rm,originFace,mask,u,o.viewToEye);
            if(spM.valid&&u.reflectionFaceOffsets[spM.face].w>0.f) {
                float2 midTop=radialDepthCoarse.sample(depthState,spM.p,level(topMip)).rg;
                if(midTop.y>0.f){outerMin=min(outerMin,midTop.x);outerMax=max(outerMax,midTop.y);}
                if(spM.face!=originFace)outerShift=max(outerShift,length(u.reflectionFaceOffsets[spM.face].xyz-originOff0));
            }
        }
        float rLoOuter=min(outerRa,outerRb);
        if(outerTa<tPeak&&tPeak<outerTb)rLoOuter=min(rLoOuter,rMinPeak);
        rLoOuter-=outerShift;
        float rHiOuter=max(outerRa,outerRb)+outerShift;
        float outerTol=max(.1f,outerMax*2.f/fineWidth);
        if(outerMax>0.f&&rLoOuter<=outerMax+outerTol&&rHiOuter>=outerMin-outerTol) {
            float cosOuter=clamp((r2+oDotR*(outerTa+outerTb)+outerTa*outerTb)/max(outerRa*outerRb,1.e-8f),-1.f,1.f);
            float outerStepAngle=sqrt(max(0.f,2.f*(1.f-cosOuter)));
            uint midSteps=max(2u,uint(ceil(outerStepAngle*coarse4Width*1.1f)));
            float midPrevF=outerPrevF,midTa=outerTa,midRa=outerRa;
            float2 prevTile=float2(0.f);
            float prevTileShift=0.f;
            {
                SeaCubeSample spMA=seaEvalCubeSample(origin,ray,midTa,midRa,originFace,mask,u,o.viewToEye);
                if(spMA.valid&&u.reflectionFaceOffsets[spMA.face].w>0.f) {
                    prevTile=radialDepthCoarse.sample(depthState,spMA.p,level(0.f)).rg;
                    if(spMA.face!=originFace)prevTileShift=length(u.reflectionFaceOffsets[spMA.face].xyz-originOff0);
                }
            }
            for(uint m=1u;m<=midSteps&&fineStepBudget>0u&&fineDepthBudget>0u;++m) {
                float midCurrF=mix(outerPrevF,outerCurrF,float(m)/float(midSteps));
                float midTb=radius*midCurrF/(1.f-midCurrF);
                float midRb=sqrt(max(0.f,fma(midTb,midTb+2.f*oDotR,r2)));
                float2 currTile=float2(0.f);
                float currTileShift=0.f;
                {
                    SeaCubeSample spMB=seaEvalCubeSample(origin,ray,midTb,midRb,originFace,mask,u,o.viewToEye);
                    if(spMB.valid&&u.reflectionFaceOffsets[spMB.face].w>0.f) {
                        currTile=radialDepthCoarse.sample(depthState,spMB.p,level(0.f)).rg;
                        if(spMB.face!=originFace)currTileShift=length(u.reflectionFaceOffsets[spMB.face].xyz-originOff0);
                    }
                }
                float tileMin=1.e30f,tileMax=0.f,tileShift=max(prevTileShift,currTileShift);
                if(prevTile.y>0.f){tileMin=min(tileMin,prevTile.x);tileMax=max(tileMax,prevTile.y);}
                if(currTile.y>0.f){tileMin=min(tileMin,currTile.x);tileMax=max(tileMax,currTile.y);}
                float mLo=min(midRa,midRb);
                if(midTa<tPeak&&tPeak<midTb)mLo=min(mLo,rMinPeak);
                mLo-=tileShift;
                float mHi=max(midRa,midRb)+tileShift;
                float tileTol=max(.1f,tileMax*2.f/fineWidth);
                if(tileMax>0.f&&mLo<=tileMax+tileTol&&mHi>=tileMin-tileTol) {
                    float cosMid=clamp((r2+oDotR*(midTa+midTb)+midTa*midTb)/max(midRa*midRb,1.e-8f),-1.f,1.f);
                    float midStepAngle=sqrt(max(0.f,2.f*(1.f-cosMid)));
                    uint desiredSub=max(2u,uint(ceil(midStepAngle*fineWidth*1.1f)));
                    float subPrevF=midPrevF,tSubA=midTa,subRa=midRa;
                    for(uint sub=1u;sub<=desiredSub&&fineStepBudget>0u&&fineDepthBudget>0u;++sub) {
                        fineStepBudget--;
                        float subCurrF=mix(midPrevF,midCurrF,float(sub)/float(desiredSub));
                        float subMidF=(subPrevF+subCurrF)*.5f;
                        float tMid=radius*subMidF/(1.f-subMidF);
                        float rMid0=sqrt(max(0.f,fma(tMid,tMid+2.f*oDotR,r2)));
                        SeaCubeSample spMid=seaEvalCubeSample(origin,ray,tMid,rMid0,originFace,mask,u,o.viewToEye);
                        float tSubB=radius*subCurrF/(1.f-subCurrF);
                        float subRb=sqrt(max(0.f,fma(tSubB,tSubB+2.f*oDotR,r2)));
                        if(spMid.valid&&u.reflectionFaceOffsets[spMid.face].w>0.f) {
                            float depth=radialDepth.sample(depthState,spMid.p).r;
                            if(depth>0.f) {
                                fineDepthBudget--;
                                float stepRa=subRa,stepRb=subRb;
                                if(spMid.face!=originFace) {
                                    float3 originStep=u.reflectionFaceOffsets[spMid.face].xyz-o.viewToEye;
                                    stepRa=length(originStep+ray*tSubA);
                                    stepRb=length(originStep+ray*tSubB);
                                }
                                float rMin=min(stepRa,stepRb);
                                if(spMid.face==originFace&&tSubA<tPeak&&tPeak<tSubB)rMin=min(rMin,rMinPeak);
                                float rMax=max(stepRa,stepRb);
                                float tolerance=max(.1f,depth*2.f/fineWidth);
                                bool intervalHit=(rMin<=depth+tolerance)&&(rMax>=depth-tolerance);
                                float slopeLimit=max(.5f,min(prevDepth,depth)*8.f/fineWidth);
                                bool sameSurface=(prevFace==spMid.face&&prevDepth>0.f&&abs(prevDepth-depth)<=slopeLimit);
                                bool crossed=sameSurface&&
                                             ((prevMidR<=prevDepth+tolerance&&spMid.r>=depth-tolerance)||
                                              (prevMidR>=prevDepth-tolerance&&spMid.r<=depth+tolerance));
                                if(intervalHit||crossed) {
                                    float lo=(crossed&&!intervalHit)?min(prevMidF,subMidF):subPrevF;
                                    float hi=(crossed&&!intervalHit)?max(prevMidF,subMidF):subCurrF;
                                    float loDepth=(crossed&&!intervalHit)?prevDepth:depth;
                                    float hiDepth=depth;
                                    float tMidRef=radius*((lo+hi)*.5f)/(1.f-(lo+hi)*.5f);
                                    bool rInc=(tMidRef>=tPeak);
                                    float lastHitF=subMidF;
                                    for(uint refine=0u;refine<4u;++refine) {
                                        float f=(lo+hi)*.5f;
                                        float tf=radius*f/(1.f-f);
                                        float rf=sqrt(max(0.f,fma(tf,tf+2.f*oDotR,r2)));
                                        SeaCubeSample spF=seaEvalCubeSample(origin,ray,tf,rf,originFace,mask,u,o.viewToEye);
                                        float sampled=(spF.valid&&u.reflectionFaceOffsets[spF.face].w>0.f)?radialDepth.sample(depthState,spF.p).r:0.f;
                                        if(sampled>0.f) {
                                            lastHitF=f;
                                            bool goLeft=rInc?(spF.r>=sampled):(spF.r<=sampled);
                                            if(goLeft){hi=f;hiDepth=sampled;}
                                            else{lo=f;loDepth=sampled;}
                                        } else {
                                            if(f>lastHitF)hi=f;else lo=f;
                                        }
                                    }
                                    float f=(lo+hi)*.5f;
                                    float tf=radius*f/(1.f-f);
                                    float rf=sqrt(max(0.f,fma(tf,tf+2.f*oDotR,r2)));
                                    SeaCubeSample spFinal=seaEvalCubeSample(origin,ray,tf,rf,originFace,mask,u,o.viewToEye);
                                    float sampled=(spFinal.valid&&u.reflectionFaceOffsets[spFinal.face].w>0.f)?radialDepth.sample(depthState,spFinal.p).r:0.f;
                                    if(sampled>0.f) {
                                        float finalTol=max(.1f,sampled*2.f/fineWidth);
                                        if(abs(spFinal.r-sampled)<=finalTol)
                                            return color.sample(state,seaClampMissingLowerCubeRay(spFinal.p,mask,color)).rgb;
                                        float bracketLimit=max(.5f,min(loDepth,hiDepth)*8.f/fineWidth);
                                        if(loDepth>0.f&&hiDepth>0.f&&abs(loDepth-hiDepth)<=bracketLimit&&
                                           spFinal.r>=min(loDepth,hiDepth)-finalTol&&
                                           spFinal.r<=max(loDepth,hiDepth)+finalTol)
                                            return color.sample(state,seaClampMissingLowerCubeRay(spFinal.p,mask,color)).rgb;
                                    }
                                    if(intervalHit)
                                        return color.sample(state,seaClampMissingLowerCubeRay(spMid.p,mask,color)).rgb;
                                }
                                prevDepth=depth;
                                prevMidF=subMidF;
                                prevMidR=spMid.r;
                                prevFace=spMid.face;
                            } else {
                                prevDepth=0.f;
                            }
                        } else {
                            prevDepth=0.f;
                        }
                        subPrevF=subCurrF;
                        tSubA=tSubB;
                        subRa=subRb;
                    }
                } else {
                    prevDepth=0.f;
                }
                midPrevF=midCurrF;
                midTa=midTb;
                midRa=midRb;
                prevTile=currTile;
                prevTileShift=currTileShift;
            }
        } else {
            prevDepth=0.f;
        }
        outerPrevF=outerCurrF;
        outerTa=outerTb;
        outerRa=outerRb;
        prevTop=currTop;
        prevTopShift=currTopShift;
    }
    return background.sample(state,missRay).rgb;
}
float4 sea2ModernColor(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,texture3d<float> bump,texturecube<float> reflection,array<sampler,8> s,texture2d<float> scene,depth2d<float> sceneDepth,texturecube<float> reflectionDepth,texturecube<float> reflectionBackground,texturecube<float> reflectionDepthCoarse,float4 localTransport=float4(0,0,0,1)) {
    float cell,returnLight;float3 n=modernSeaCubeNormal(o,u,t[0],bump,s[0],cell,returnLight);
    seaRainBody(o,u,returnLight);
    float viewDist=length(o.viewToEye);
    float3 eye=o.viewToEye/max(viewDist,1.e-10f);
    if(seaUnderSurface(o,u)) {
        SeaUnderwaterOptics optics=evalSeaUnderwaterOptics(o,u,n);
        float3 env=float3(0.f);
        if(any(optics.trans>0.f)) {
            uint mask=uint(u.reflectionCameraOffset.w);
            float3 rayC=optics.trans.g>0.f?optics.tRayG:optics.tRayR;
            float3 envC=weatherBoundedReflection(modernSeaCubeReflection(o,u,rayC,1.f-optics.trans.g,viewDist,reflection,reflectionDepth,reflectionBackground,reflectionDepthCoarse,s[3]),u);
            float3 bgC=weatherBoundedReflection((mask?reflectionBackground:reflection).sample(s[3],seaClampMissingLowerCubeRay(rayC,mask,reflectionBackground)).rgb,u);
            float skyMatch=1.f-saturate(length(envC-bgC)*3.f);
            float bgR=optics.trans.r>0.f?weatherBoundedReflection((mask?reflectionBackground:reflection).sample(s[3],seaClampMissingLowerCubeRay(optics.tRayR,mask,reflectionBackground)).rgb,u).r:0.f;
            float bgB=optics.trans.b>0.f?weatherBoundedReflection((mask?reflectionBackground:reflection).sample(s[3],seaClampMissingLowerCubeRay(optics.tRayB,mask,reflectionBackground)).rgb,u).b:0.f;
            env.r=optics.trans.r>0.f?mix(envC.r,bgR,skyMatch):0.f;
            env.g=optics.trans.g>0.f?envC.g:0.f;
            env.b=optics.trans.b>0.f?mix(envC.b,bgB,skyMatch):0.f;
        }
        if(u.depthRefractionEnabled)return seaWaterHalo(modernSeaDepthComposite(o,u,n,env,float3(0),scene,sceneDepth,cell,localTransport),o,u,localTransport.a);
        return seaWaterHalo(float4(saturate(modernSeaDisplay(optics.tirColor*optics.refl+modernSeaLinear(env)*optics.trans)),0.f),o,u);
    }
    float fresnel=max(modernSeaFresnel(dot(n,eye)),modernSeaFresnel(dot(seaNormalize(o.surfaceNormal),eye)));
    float3 ray=reflect(-eye,n);
    float3 env=weatherBoundedReflection(modernSeaCubeReflection(o,u,ray,fresnel,viewDist,reflection,reflectionDepth,reflectionBackground,reflectionDepthCoarse,s[3]),u);
    if(u.depthRefractionEnabled)return seaWaterHalo(modernSeaDepthComposite(o,u,n,env,float3(0),scene,sceneDepth,cell,localTransport),o,u,localTransport.a);
    // SunRoad is still rendered by the unchanged subsequent additive pass.
    return seaWaterHalo(modernSeaComposite(modernSeaMaterial(o,u,n,eye,env),o,u,float3(0)),o,u);
}
fragment float4 sea2_modern_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texturecube<float> reflectionDepth [[texture(14)]],texturecube<float> reflectionBackground [[texture(15)]],texturecube<float> reflectionDepthCoarse [[texture(16)]]) {
    return sea2ModernColor(o,u,t,bump,reflection,s,scene,sceneDepth,reflectionDepth,reflectionBackground,reflectionDepthCoarse);
}
fragment SeaAimOutput sea2_modern_fs_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texturecube<float> reflectionDepth [[texture(14)]],texturecube<float> reflectionBackground [[texture(15)]],texturecube<float> reflectionDepthCoarse [[texture(16)]],constant uint2& identity [[buffer(7)]]) {
    return seaAimOutput(sea2ModernColor(o,u,t,bump,reflection,s,scene,sceneDepth,reflectionDepth,reflectionBackground,reflectionDepthCoarse),o,identity);
}
// Match the modern base-water reflection direction for the separate sun pass.
// Sun/moon radiance is a localized specular source, not the broad fog-colored
// environment. Apply water's Fresnel response without clipping it to fog energy.
float seaSolarVisibility(constant SeaU& u,depth2d<float> sceneDepth,texture2d<float> cloudFrom,texture2d<float> cloudTo) {
    float visibility=skySolarTransmission(u.solarDirectionBlend,cloudFrom,cloudTo);
    // SunRoad omits island geometry. Both water paths use the current scene
    // depth; offscreen sources retain the producer's collision-layer result.
    if(u.depthRefractionEnabled&&u.sunScreen.z>.5f&&all(u.sunScreen.xy>=0.f)&&all(u.sunScreen.xy<=1.f)){
        constexpr sampler depthSampler(coord::normalized,address::clamp_to_edge,filter::nearest);
        if(!seaSceneClearDepth(sceneDepth.sample(depthSampler,u.sunScreen.xy),u))visibility=0.f;
    }
    return visibility;
}
float4 seaSunModernColor(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,texture3d<float> bump,texturecube<float> reflection,array<sampler,8> s,texture2d<float> cloudFrom,texture2d<float> cloudTo,depth2d<float> sceneDepth) {
    float cell,returnLight;float3 n=modernSeaCubeNormal(o,u,t[0],bump,s[0],cell,returnLight);
    float visibility=seaSolarVisibility(u,sceneDepth,cloudFrom,cloudTo);
    float3 spec=u.solarSpectrum.w>0?u.solarSpectrum.rgb:float3(1);
    if(seaUnderSurface(o,u)) {
        SeaUnderwaterOptics optics=evalSeaUnderwaterOptics(o,u,n);
        if(!any(optics.trans>0.f))return float4(0.f);
        float3 sunRGB=float3(0.f);
        if(optics.trans.r>0.f)sunRGB.r=reflection.sample(s[3],optics.tRayR).r;
        if(optics.trans.g>0.f)sunRGB.g=reflection.sample(s[3],optics.tRayG).g;
        if(optics.trans.b>0.f)sunRGB.b=reflection.sample(s[3],optics.tRayB).b;
        return float4(saturate(modernSeaDisplay(modernSeaLinear(sunRGB)*spec*optics.trans*visibility)),0.f);
    }
    float3 eye=seaNormalize(o.viewToEye),ray=reflect(-eye,n);
    float4 sunRoad=reflection.sample(s[3],ray);
    const float sunFresnel=mix(.30f,1.f,modernSeaFresnel(dot(n,eye)));
    sunRoad.rgb=modernSeaDisplay(modernSeaLinear(sunRoad.rgb)*spec*sunFresnel*visibility);
    // The water body already contributes fog scattering. This additive pass
    // only transmits solar radiance; adding the fog color creates a second veil.
    sunRoad=saturate(sunRoad);
    if(u.fogEnabled)sunRoad.rgb*=saturate(o.fog);
    return sunRoad;
}
fragment float4 seasun_modern_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]],depth2d<float> sceneDepth [[texture(11)]]) {return seaSunModernColor(o,u,t,bump,reflection,s,cloudFrom,cloudTo,sceneDepth);}
float4 sea3ModernColor(SeaO o,constant SeaU& u,array<texture2d<float>,8> t,texture3d<float> bump,array<sampler,8> s,texture2d<float> scene,depth2d<float> sceneDepth,texture2d<float> cloudFrom,texture2d<float> cloudTo,float4 localTransport=float4(0,0,0,1)) {
    SeaBumpSamples samples=modernSeaBumps(o,u,t[0],bump,s[0]);
    // SimpleSea packs horizontal normal X in B and Z in R (R duplicated to G).
    float3 coarse=float3(samples.coarse.b*2.f-1.f,1,samples.coarse.r*2.f-1.f);
    float3 detail=float3(samples.fine.b*2.f-1.f,1,samples.fine.r*2.f-1.f);
    if(o.t4.x>.001f)detail.xz=seaDetailToWorld(detail.xz);
    const float envelope=modernSeaRippleEnvelope(o,u);
    float3 n=modernSeaNormal(o,coarse,detail,envelope);
    float2 perturb=(coarse.xz*.25f+detail.xz*.06f)*envelope;
    float2 shortSlope=modernSeaShortSlope(o,u,envelope);
    if(any(shortSlope!=float2(0.f))){
        float3 shortNormal=modernSeaApplyShortSlope(n,shortSlope);
        perturb+=shortNormal.xz-n.xz;
        n=shortNormal;
    }
    if(u.vc[244].w>=.5f&&u.vc[244].x>0.f) {
        float returnLight;
        float3 rainNormal=modernSeaRainNormal(o,u,n,returnLight);
        perturb+=rainNormal.xz-n.xz;
        n=rainNormal;
        seaRainBody(o,u,returnLight);
    }
    // Original projected coordinates/targets are retained, with centered distortion.
    float2 screenUV=(o.position.xy-u.viewport.xy)/u.viewport.zw;
    float visibility=seaSolarVisibility(u,sceneDepth,cloudFrom,cloudTo);
    float3 spec=u.solarSpectrum.w>0?u.solarSpectrum.rgb:float3(1);
    if(seaUnderSurface(o,u)) {
        SeaUnderwaterOptics optics=evalSeaUnderwaterOptics(o,u,n);
        float3 eye=seaNormalize(o.viewToEye);
        float3 env=float3(0.f),sunRGB=float3(0.f);
        if(any(optics.trans>0.f)) {
            float3 viewDeflR=(u.viewMatrix*float4(optics.tRayR+eye,0.f)).xyz;
            float3 viewDeflG=(u.viewMatrix*float4(optics.tRayG+eye,0.f)).xyz;
            float3 viewDeflB=(u.viewMatrix*float4(optics.tRayB+eye,0.f)).xyz;
            float2 shifts[3]={
                clamp(float2(viewDeflR.x,-viewDeflR.y)*.08f,float2(-.03f),float2(.03f)),
                clamp(float2(viewDeflG.x,-viewDeflG.y)*.08f,float2(-.03f),float2(.03f)),
                clamp(float2(viewDeflB.x,-viewDeflB.y)*.08f,float2(-.03f),float2(.03f))
            };
            float2 envBase=screenUV+o.surfaceNormal.xz*.25f+seaBumpOffset(perturb,u.bump1);
            float2 sunBase=screenUV+seaBumpOffset(perturb,u.bump3);
            for(uint c=0u;c<3u;++c) {
                if(optics.trans[c]<=0.f)continue;
                float2 uvEnv=clamp(envBase+shifts[c],float2(.001f),float2(.999f));
                float2 uvSun=clamp(sunBase+shifts[c],float2(.001f),float2(.999f));
                env[c]=weatherBoundedReflection(t[1].sample(s[1],uvEnv).rgb,u)[c];
                sunRGB[c]=t[3].sample(s[3],uvSun).rgb[c];
            }
        }
        float3 sun=modernSeaDisplay(modernSeaLinear(sunRGB)*spec*optics.trans*visibility);
        if(u.depthRefractionEnabled)return seaWaterHalo(modernSeaDepthComposite(o,u,n,env,sun,scene,sceneDepth,.58f*samples.coarse.a+.42f*samples.fine.a,localTransport),o,u,localTransport.a);
        return seaWaterHalo(float4(saturate(modernSeaDisplay(optics.tirColor*optics.refl+modernSeaLinear(env)*optics.trans+modernSeaLinear(sun))),0.f),o,u);
    }
    float3 env=weatherBoundedReflection(t[1].sample(s[1],screenUV+o.surfaceNormal.xz+seaBumpOffset(perturb,u.bump1)).rgb,u);
    float3 sun=t[3].sample(s[3],screenUV+seaBumpOffset(perturb,u.bump3)).rgb;
    sun=modernSeaDisplay(modernSeaLinear(sun)*spec*visibility);
    if(u.depthRefractionEnabled)return seaWaterHalo(modernSeaDepthComposite(o,u,n,env,sun,scene,sceneDepth,.58f*samples.coarse.a+.42f*samples.fine.a,localTransport),o,u,localTransport.a);
    float4 material=modernSeaMaterial(o,u,n,seaNormalize(o.viewToEye),env);
    // Preserve the previous linear-space sun energy without the redundant
    // display -> linear round trip, and without attenuating sun by water transmission.
    float3 withSun=modernSeaDisplay(material.rgb+modernSeaLinear(sun));
    float3 base=modernSeaDisplay(material.rgb);
    float4 output=seaFog(float4(withSun-base*material.a,material.a),o,u);
    if(u.fogEnabled)output.a*=saturate(o.fog);
    return seaWaterHalo(output,o,u);
}
fragment float4 sea3_modern_fs(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]]) {
    return sea3ModernColor(o,u,t,bump,s,scene,sceneDepth,cloudFrom,cloudTo);
}
fragment SeaAimOutput sea3_modern_fs_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],constant uint2& identity [[buffer(7)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]]) {
    return seaAimOutput(sea3ModernColor(o,u,t,bump,s,scene,sceneDepth,cloudFrom,cloudTo),o,identity);
}


// The shared angular fog owns the distant sea/sky boundary. Finite
// terrain-weather scatter belongs to the portion of water still visible
// through it, never to the fully extinguished terminal background.
float seaVisibleSurface(SeaO o,constant SeaU&u) {
    return u.fogEnabled?smoothstep(.02f,.50f,saturate(o.fog)):1.f;
}
float3 seaAngularFog(SeaO o,constant SeaU&u,constant SkyFogDraw&fogDraw,texture2d<float>field) {
    // Visible water receives directional grazing light. As water vanishes,
    // converge on the very same lower-air field drawn behind it. The wave
    // normal and reflection cube still own the actual cloud reflections.
    return skyFogColor(o.position.xy,u.fogColor.rgb,fogDraw,field,true,seaVisibleSurface(o,u));
}
float4 seaLocalTransport(SeaO o,constant SeaU&u,constant SkyFogDraw&fogDraw,texture3d<float>localVolume) {
    const float visible=seaVisibleSurface(o,u);
    const float4 clear=float4(0,0,0,1);
    if(visible<=0.f)return clear;
    const float4 local=skyLocalMedium(o.position.xyz,fogDraw,localVolume);
    return visible>=1.f?local:mix(clear,local,visible);
}
float4 seaLocalFallback(float4 color,float4 transport,bool additive=false) {
    color.rgb=color.rgb*transport.a+(additive?float3(0):transport.rgb);
    return color;
}
fragment float4 seafoam_modern_fs_skyfog(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],array<sampler,8> s [[sampler(0)]],texture3d<float> heights [[texture(8)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]]) {
    o.fogColor=skyFogColor(o.position.xy,u.fogColor.rgb,fogDraw,fogEnvironment);
    float4 foam=seaFoamModernColor(o,u,t,s,heights);
    return seaUnderSurface(o,u)?foam:skyLocalComposite(foam,o.position.xyz,fogDraw,localVolume,true);
}
fragment float4 sea2_modern_fs_skyfog(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texturecube<float> reflectionDepth [[texture(14)]],texturecube<float> reflectionBackground [[texture(15)]],texturecube<float> reflectionDepthCoarse [[texture(16)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]]) {
    o.fogColor=seaAngularFog(o,u,fogDraw,fogEnvironment);
    bool under=seaUnderSurface(o,u);
    float4 transport=under?float4(0,0,0,1):seaLocalTransport(o,u,fogDraw,localVolume);
    float4 color=sea2ModernColor(o,u,t,bump,reflection,s,scene,sceneDepth,reflectionDepth,reflectionBackground,reflectionDepthCoarse,transport);
    return (u.depthRefractionEnabled||under)?color:seaLocalFallback(color,transport);
}
fragment SeaAimOutput sea2_modern_fs_skyfog_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texturecube<float> reflectionDepth [[texture(14)]],texturecube<float> reflectionBackground [[texture(15)]],texturecube<float> reflectionDepthCoarse [[texture(16)]],constant uint2& identity [[buffer(7)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]]) {
    o.fogColor=seaAngularFog(o,u,fogDraw,fogEnvironment);
    bool under=seaUnderSurface(o,u);
    float4 transport=under?float4(0,0,0,1):seaLocalTransport(o,u,fogDraw,localVolume);
    float4 color=sea2ModernColor(o,u,t,bump,reflection,s,scene,sceneDepth,reflectionDepth,reflectionBackground,reflectionDepthCoarse,transport);
    return seaAimOutput((u.depthRefractionEnabled||under)?color:seaLocalFallback(color,transport),o,identity);
}
fragment float4 seasun_modern_fs_skyfog(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],texturecube<float> reflection [[texture(9)]],array<sampler,8> s [[sampler(0)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]],depth2d<float> sceneDepth [[texture(11)]]) {
    o.fogColor=skyFogColor(o.position.xy,u.fogColor.rgb,fogDraw,fogEnvironment);
    float4 sun=seaSunModernColor(o,u,t,bump,reflection,s,cloudFrom,cloudTo,sceneDepth);
    return seaUnderSurface(o,u)?sun:skyLocalComposite(sun,o.position.xyz,fogDraw,localVolume,true);
}
fragment float4 sea3_modern_fs_skyfog(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]]) {
    o.fogColor=seaAngularFog(o,u,fogDraw,fogEnvironment);
    bool under=seaUnderSurface(o,u);
    float4 transport=under?float4(0,0,0,1):seaLocalTransport(o,u,fogDraw,localVolume);
    float4 color=sea3ModernColor(o,u,t,bump,s,scene,sceneDepth,cloudFrom,cloudTo,transport);
    return (u.depthRefractionEnabled||under)?color:seaLocalFallback(color,transport,true);
}
fragment SeaAimOutput sea3_modern_fs_skyfog_aim(SeaO o [[stage_in]],constant SeaU& u [[buffer(1)]],array<texture2d<float>,8> t [[texture(0)]],texture3d<float> bump [[texture(8)]],array<sampler,8> s [[sampler(0)]],texture2d<float> scene [[texture(10)]],depth2d<float> sceneDepth [[texture(11)]],constant uint2& identity [[buffer(7)]],texture2d<float> cloudFrom [[texture(12)]],texture2d<float> cloudTo [[texture(13)]],constant SkyFogDraw&fogDraw [[buffer(9)]],texture2d<float>fogEnvironment [[texture(26)]],texture3d<float>localVolume [[texture(27)]]) {
    o.fogColor=seaAngularFog(o,u,fogDraw,fogEnvironment);
    bool under=seaUnderSurface(o,u);
    float4 transport=under?float4(0,0,0,1):seaLocalTransport(o,u,fogDraw,localVolume);
    float4 color=sea3ModernColor(o,u,t,bump,s,scene,sceneDepth,cloudFrom,cloudTo,transport);
    return seaAimOutput((u.depthRefractionEnabled||under)?color:seaLocalFallback(color,transport,true),o,identity);
}
)MSL";
inline const char* seaShaderSource=seaShaderSourceStorage.c_str();
