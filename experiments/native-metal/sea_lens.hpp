#pragma once

#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace storm_metal {

// Published by the water draw, not by the later HUD camera.
struct SeaLensInput {
    simd_float4 source{}; // UV, angular falloff scale, direction strength
    simd_float4 tint{};   // sun RGB, glow gain
    static SeaLensInput make(simd_float4 sun, simd_float3 spectrum, float energy,
                             float storm, float projectionY, bool cinematic, bool shafts) {
        SeaLensInput u{};
        if (cinematic) u.tint.w = .095f;
        if (!shafts || sun.z < .5f || !std::isfinite(sun.x + sun.y + energy + projectionY) ||
            energy <= 0.f || std::abs(projectionY) < .01f) return u;
        // Only integrate in-frame sources. An offscreen clamped texel is not sky.
        const float edge = std::min({sun.x,sun.y,1.f-sun.x,1.f-sun.y});
        if (edge <= 0.f) return u;
        const float f = std::clamp(edge * 12.f, 0.f, 1.f);
        const float strength = f*f*(3.f-2.f*f) * std::clamp((energy-.12f)*1.6f,0.f,1.f)
                               * (1.f-std::clamp(storm,0.f,1.f));
        u.source = {sun.x,sun.y,2.f/std::abs(projectionY),strength};
        u.tint.xyz = simd_clamp(spectrum,0.f,1.f);
        return u;
    }
};

inline constexpr const char *seaLensMSL = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct LensInput { float4 source, tint; };
constexpr sampler smoothLight(coord::normalized,address::clamp_to_edge,filter::linear);
constexpr sampler depthTap(coord::normalized,address::clamp_to_edge,filter::nearest);

// One group meters the ungraded frame. Bound both tails in log space:
// black sky and a handful of hot pixels must not drive exposure.
kernel void seaMeter(texture2d<float> scene [[texture(0)]],
                     device float& gain [[buffer(0)]], constant float2& timing [[buffer(1)]],
                     uint i [[thread_index_in_threadgroup]]) {
    threadgroup float2 sums[256];
    float2 total=0.f;
    for(uint j=i;j<1024;j+=256) {
        float2 uv=(float2(j%32,j/32)+.5f)/32.f;
        float3 c=scene.sample(smoothLight,uv,level(0)).rgb;
        float y=dot(c,float3(.2126f,.7152f,.0722f));
        float2 d=uv-.5f;
        float weight=1.f-1.65f*dot(d,d);
        total+=float2(log2(clamp(y,.018f,.40f)),1.f)*weight;
    }
    sums[i]=total;
    for(uint stride=128;stride;stride>>=1) {
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if(i<stride)sums[i]+=sums[i+stride];
    }
    if(i==0) {
        float key=exp2(sums[0].x/sums[0].y);
        // Display-encoded input: +1 stop in light is about 1.41 in RGB.
        float target=1.f+.46f*timing.y*(1.f-smoothstep(.024f,.135f,key));
        float last=timing.x<0.f?1.f:gain;
        float dt=timing.x<0.f?0.f:min(timing.x,.1f);
        gain=mix(last,target,1.f-exp(-dt*(target>last?.85f:3.5f)));
    }
}

// Reduce in display-linear energy, not after the highlight shoulder. Alpha
// is the fraction of luminous open sky visible through the final geometry.
kernel void lensSources(texture2d<float> scene [[texture(0)]], depth2d<float> z [[texture(1)]],
                        texture2d<half,access::write> out [[texture(2)]],
                        constant uint &reverse [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {
    if(p.x>=out.get_width()||p.y>=out.get_height())return;
    float2 step=1.f/float2(out.get_width(),out.get_height());
    float4 light=0.f;
    for(uint i=0;i<4;++i){
        float2 uv=(float2(p)+.25f+.5f*float2(i&1,i>>1))*step;
        float3 c=clamp(scene.sample(smoothLight,uv).rgb,0.f,3.f);
        float depth=z.sample(depthTap,uv);
        float sky=float(reverse?depth<=0.f:depth>=1.f);
        float y=dot(c,float3(.2126f,.7152f,.0722f));
        light+=float4(c*c*smoothstep(.79f,1.24f,y),sky*smoothstep(.44f,.94f,y));
    }
    out.write(half4(light*.25f),p);
}

kernel void lensScatter(texture2d<half> field [[texture(0)]], texture2d<half,access::write> out [[texture(1)]],
                        constant LensInput &u [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {
    if(p.x>=out.get_width()||p.y>=out.get_height())return;
    float2 size=float2(out.get_width(),out.get_height()),uv=(float2(p)+.5f)/size;
    float3 light=0.f;
    if(u.tint.w>0.f){
        float2 d=float2(1.f/size.x,1.f/size.y);
        // Two radii, fixed cost. Keep the bloom isotropic across aspect ratios.
        half3 sum=half3(0);
        for(int i=-1;i<=1;i+=2)for(int j=-1;j<=1;j+=2){
            float2 k=d*float2(i,j);
            sum+=field.sample(smoothLight,uv+1.15f*k).rgb*.17h;
            sum+=field.sample(smoothLight,uv+float2(2.8f*k.x-k.y,k.x+2.8f*k.y)).rgb*.08h;
        }
        light=float3(sum)*u.tint.w;
    }
    if(u.source.w>0.f){
        float2 delta=u.source.xy-uv;
        float r=length(delta*float2(size.x/size.y,1.f))*u.source.z;
        float falloff=(1.f-smoothstep(.44f,.99f,r))/(1.f+10.f*r*r);
        if(falloff>0.f){
            // Integrate sky visibility along each ray. Broaden the footprint
            // with distance so narrow spars do not print a row of dark copies.
            float transmission=0.f;
            float2 across=float2(-delta.y,delta.x*size.x/size.y);
            across*=min(1.f,1.8f/max(length(across*size),.001f));
            for(uint i=0;i<24;i++){
                float f=(float(i)+.5f)/24.f;
                float2 q=uv+delta*f;
                float width=(1.f-f)*.8f;
                transmission+=float(field.sample(smoothLight,q+across*width).a)
                             +float(field.sample(smoothLight,q-across*width).a);
            }
            transmission*=1.f/48.f;
            // Average the solar aperture, so a single thin stay cannot
            // wink out the entire shaft field while the camera is moving.
            float2 radius=clamp(.009f/u.source.z*size.y,1.f,5.f)/size;
            float opening=float(field.sample(smoothLight,u.source.xy).a)*.36f;
            for(int i=-1;i<=1;i+=2)for(int j=-1;j<=1;j+=2)
                opening+=float(field.sample(smoothLight,u.source.xy+radius*float2(i,j)).a)*.16f;
            float background=float(field.sample(smoothLight,uv).a);
            // Foreground silhouettes receive only a small amount of airlight.
            float air=mix(.022f,1.f,smoothstep(.02f,.58f,background));
            light+=u.tint.rgb*u.tint.rgb*(.36f*u.source.w*falloff*opening*air*transmission);
        }
    }
    out.write(half4(half3(light),0.h),p);
}
)MSL";

struct SeaLens {
    id<MTLComputePipelineState> sources=nil, scatter=nil;
    id<MTLComputePipelineState> meter=nil;
    id<MTLBuffer> exposure=nil;
    uint64_t lastFrame=0;
    std::chrono::steady_clock::time_point lastTime{};
    id<MTLTexture> field=nil, radiance=nil;
    bool attempted=false;

    bool prepare(id<MTLDevice> device) {
        if(attempted)return sources && scatter;
        attempted=true;
        NSError *error=nil;
        id<MTLLibrary> lib=[device newLibraryWithSource:[NSString stringWithUTF8String:seaLensMSL]
                                                options:nil error:&error];
        if(lib) sources=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"lensSources"] error:&error];
        if(sources) scatter=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"lensScatter"] error:&error];
        if(!scatter) fprintf(stderr,"[StormMetal] Sea lens unavailable: %s\n",error.localizedDescription.UTF8String);
        if(scatter) {
            meter=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"seaMeter"] error:&error];
            if(!meter)fprintf(stderr,"[StormMetal] Sea meter unavailable: %s\n",error.localizedDescription.UTF8String);
        }
        return scatter!=nil;
    }

    // The same command queue writes and consumes the history. No readback,
    // GPU wait or exposure from a previous scene after a menu / submersion.
    id<MTLBuffer> adapt(id<MTLCommandBuffer> cmd,id<MTLTexture> color,float night,uint64_t frame,
                        std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now()) {
        if(!(night>0.f)||!cmd||!color||!prepare(cmd.device)||!meter)return nil;
        if(!exposure)exposure=[cmd.device newBufferWithLength:sizeof(float) options:MTLResourceStorageModePrivate];
        if(!exposure)return nil;
        auto enc=[cmd computeCommandEncoder];
        if(!enc)return nil;
        float dt=lastFrame && frame==lastFrame+1?std::chrono::duration<float>(now-lastTime).count():-1.f;
        const simd_float2 timing={dt,night};
        enc.label=@"Night eye adaptation";
        [enc setComputePipelineState:meter];
        [enc setTexture:color atIndex:0];
        [enc setBuffer:exposure offset:0 atIndex:0];
        [enc setBytes:&timing length:sizeof(timing) atIndex:1];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
        [enc endEncoding];
        lastTime=now;
        lastFrame=frame;
        return exposure;
    }

    id<MTLTexture> encode(id<MTLCommandBuffer> cmd,id<MTLTexture> color,id<MTLTexture> depth,
                          const SeaLensInput& u,bool reversed) {
        if((u.source.w<=0.f && u.tint.w<=0.f)||!cmd||!color||!depth||
           depth.pixelFormat!=MTLPixelFormatDepth32Float||depth.sampleCount!=1||
           depth.width!=color.width||depth.height!=color.height||!prepare(cmd.device))return nil;
        const NSUInteger w=(color.width+3)/4,h=(color.height+3)/4;
        if(!field||!radiance||field.width!=w||field.height!=h){
            auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                                                         width:w height:h mipmapped:NO];
            desc.storageMode=MTLStorageModePrivate;
            desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
            field=[cmd.device newTextureWithDescriptor:desc];
            radiance=[cmd.device newTextureWithDescriptor:desc];
            if(!field||!radiance)return nil;
        }
        const uint32_t reverse=reversed;
        auto enc=[cmd computeCommandEncoder];
        if(!enc)return nil;
        enc.label=@"Marine light transport";
        auto run=[&](id<MTLComputePipelineState> state){
            const auto x=state.threadExecutionWidth;
            [enc dispatchThreads:MTLSizeMake(w,h,1) threadsPerThreadgroup:MTLSizeMake(x,4,1)];
        };
        [enc setComputePipelineState:sources];
        [enc setTexture:color atIndex:0]; [enc setTexture:depth atIndex:1]; [enc setTexture:field atIndex:2];
        [enc setBytes:&reverse length:sizeof(reverse) atIndex:0];
        run(sources);
        [enc setComputePipelineState:scatter];
        [enc setTexture:field atIndex:0]; [enc setTexture:radiance atIndex:1]; [enc setTexture:nil atIndex:2];
        [enc setBytes:&u length:sizeof(u) atIndex:0];
        run(scatter);
        [enc endEncoding];
        return radiance;
    }
};

} // namespace storm_metal
