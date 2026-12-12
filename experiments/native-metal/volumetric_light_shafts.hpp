#pragma once

#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "light_shaft_apertures.hpp"

namespace storm_metal {

struct LightShaftOpening {
  // The producer submits these in authored model/node space. The renderer works in
  // a camera-relative frame whose origin is rebased on every SetCamera, so the live
  // frame origin is added when the frame uniforms are built (see encode). Baking it
  // at submission time anchors the aperture to one camera position instead.
  simd_float3 center{};
  simd_float3 right{};
  simd_float3 up{};
  float halfWidth = 0.0f;
  float halfHeight = 0.0f;
  uint64_t authoredId = 0;
};

struct LightShaftQuality {
  unsigned divisor;
};

class LightShaftBudget {
 public:
  const LightShaftQuality &quality() const { return tiers_[tier_]; }
  unsigned tier() const { return tier_; }

  bool observeFrameGPU(double milliseconds) {
    if (!(milliseconds >= 0.0) || !std::isfinite(milliseconds)) return false;
    filteredMs_ += (milliseconds - filteredMs_) * 0.08;
    const unsigned before = tier_;
    if (filteredMs_ > 8.15) fastFrames_ = 0;
    if (filteredMs_ < 6.15) slowFrames_ = 0;
    if (filteredMs_ > 8.15 && ++slowFrames_ >= 10) {
      tier_ = std::min<unsigned>(tier_ + 1, tiers_.size() - 1);
      slowFrames_ = fastFrames_ = 0;
    } else if (filteredMs_ < 6.15 && ++fastFrames_ >= 180) {
      tier_ = tier_ ? tier_ - 1 : 0;
      slowFrames_ = fastFrames_ = 0;
    } else if (filteredMs_ >= 6.15 && filteredMs_ <= 8.15) {
      slowFrames_ = fastFrames_ = 0;
    }
    return before != tier_;
  }

 private:
  inline static constexpr std::array<LightShaftQuality, 4> tiers_{{
      {4}, {6}, {8}, {10}}};
  unsigned tier_ = 0, slowFrames_ = 0, fastFrames_ = 0;
  double filteredMs_ = 6.0;
};

inline bool lightShaftsEnabled(bool globallyEnabled, bool locationActive,
                               bool indoor, unsigned openingCount,
                               bool depthReadable) {
  return globallyEnabled && locationActive && indoor && openingCount &&
         depthReadable;
}

// Rows of the world -> swept-aperture transform. x and y are in pane
// half-widths, z in metres along the beam. w contains the camera offset.
struct LightShaftGPUOpening { simd_float4 x, y, z, params; };
struct LightShaftUniforms {
  simd_float4x4 inverseViewProjection;
  simd_float4 camera, dimensions, incident;
  LightShaftGPUOpening openings[lightShaftOpeningLimit]{};
};

inline constexpr const char *lightShaftShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Opening { float4 x,y,z,params; };
struct U { float4x4 invVP; float4 camera, dimensions, incident; Opening openings[16]; };
vertex float4 shaft_vs(uint id [[vertex_id]]) {
  const float2 p[3]={float2(-1,-1),float2(3,-1),float2(-1,3)};
  return float4(p[id],0,1);
}
float3 shaftRay(float2 uv, float z, constant U&u) {
  float4 h=u.invVP*float4(uv.x*2.f-1.f,1.f-uv.y*2.f,z,1.f);
  return h.xyz/max(abs(h.w),1.e-6f)-u.camera.xyz;
}
float aperture(float3 p,float2 invSize) {
  // Penumbra grows from the pane, not from the viewer. Use both axes
  // independently so corners soften and adjacent panes can merge.
  float2 blur=clamp((.022f+.012f*max(p.z,0.f))*invSize+.055f,.08f,.65f);
  float2 fall=1.f-smoothstep(1.f-blur,1.f+.35f*blur,abs(p.xy));
  return fall.x*fall.y*smoothstep(0.f,.14f,p.z)/(1.f+.018f*p.z*p.z);
}
fragment half4 shaft_accumulate(float4 position [[position]],texture2d<float,access::read> depth [[texture(0)]],
                                constant U&u [[buffer(0)]]) {
  float2 uv=position.xy/u.dimensions.xy;
  uint2 pixel=uint2(uv*u.dimensions.zw);
  float z=depth.read(pixel).r;
  float3 ray=shaftRay((float2(pixel)+.5f)/u.dimensions.zw,z,u);
  float lengthM=length(ray);
  if(lengthM<.001f || !isfinite(lengthM)) return half4(0.h);
  float3 dir=ray/lengthM;
  float volume=0.f, surface=0.f;
  for(uint i=0;i<uint(u.incident.w);++i){
    constant Opening& op=u.openings[i];
    float3 start=float3(op.x.w,op.y.w,op.z.w);
    float3 slope=float3(dot(dir,op.x.xyz),dot(dir,op.y.xyz),dot(dir,op.z.xyz));
    float3 end=start+lengthM*slope;
    // Clip the finite camera-to-depth segment against the three slabs.
    // No frame jitter or temporal reprojection, including at grazing angles.
    float3 inv=select(float3(-1.f),float3(1.f),slope>=0.f)/max(abs(slope),float3(1.e-6f));
    float3 a=(float3(-1.22f,-1.22f,0.f)-start)*inv;
    float3 b=(float3( 1.22f, 1.22f,24.f)-start)*inv;
    float3 lo=min(a,b), hi=max(a,b);
    float enter=max(0.f,max(lo.x,max(lo.y,lo.z)));
    float leave=min(lengthM,min(hi.x,min(hi.y,hi.z)));
    if(leave<=enter) continue;
    float3 mid=start+slope*(.5f*(leave+enter));
    float3 span=slope*(.28867513f*(leave-enter));
    float density=.5f*(aperture(mid-span,op.params.xy)+aperture(mid+span,op.params.xy));
    volume=max(volume,op.params.z*(leave-enter)*density);
    if(z!=u.camera.w && end.z<24.f)
      surface=max(surface,op.params.z*aperture(end,op.params.xy));
  }
  return half4(half(volume/(1.f+.21f*volume)),half(surface),half(min(lengthM,4096.f)),1.h);
}
fragment half4 shaft_composite(float4 position [[position]],half4 scene [[color(0)]],
                               texture2d<half> shafts [[texture(0)]],texture2d<float,access::read> depth [[texture(1)]],
                               constant U&u [[buffer(0)]],sampler linearClamp [[sampler(0)]]) {
  float2 uv=position.xy/u.dimensions.zw;
  half3 mask=shafts.sample(linearClamp,uv).rgb;
  if(mask.x+mask.y<=0.h) return scene;
  // Do not smear the low-resolution receiver onto a character in front of it.
  float dist=length(shaftRay(uv,depth.read(uint2(position.xy)).r,u));
  float match=1.f-smoothstep(.08f,.18f,abs(float(mask.z)-dist)/max(dist,1.f));
  float3 base=float3(scene.rgb);
  float3 haze=.019f*float(mask.r)*min(1.f,dist/max(.001f,float(mask.z)));
  float3 reflected=.58f*float(mask.g)*match*base;
  float3 rgb=base+(1.f-base)*u.incident.rgb*(haze+reflected);
  return half4(half3(rgb),scene.a);
}
)MSL";

class VolumetricLightShafts {
 public:
  const LightShaftBudget &budget() const { return budget_; }
  uint64_t encodedFrames() const { return encodedFrames_; }
  void observeFrameGPU(double ms) { budget_.observeFrameGPU(ms); }

  bool encode(id<MTLDevice> device, id<MTLCommandBuffer> command,
              id<MTLTexture> depth, id<MTLTexture> target,
              const LightShaftOpening *openings, unsigned openingCount,
              simd_float4x4 viewProjection, simd_float3 cameraPosition,
              simd_float3 worldOrigin, simd_float3 lightDirection,
              bool globallyEnabled, bool locationActive, bool indoor, bool reverseZ=false,
              simd_float3 incident={1.f,.97f,.93f}) {
    const auto quality=budget_.quality();
    if (!lightShaftsEnabled(globallyEnabled,locationActive,indoor,openingCount,
                            depth && depth.pixelFormat==MTLPixelFormatDepth32Float) ||
        !target || !command || !openings || simd_length(lightDirection)<1.e-5f ||
        simd_reduce_max(incident)<=0.f) return false;
    const unsigned width=std::max(1ul,target.width/quality.divisor),height=std::max(1ul,target.height/quality.divisor);
    LightShaftUniforms u{};
    u.inverseViewProjection=simd_inverse(viewProjection);
    u.camera=simd_make_float4(cameraPosition,reverseZ?0.f:1.f);
    u.dimensions={float(width),float(height),float(target.width),float(target.height)};
    u.incident=simd_make_float4(simd_clamp(incident,0.f,1.f),0.f);
    const auto beam=simd_normalize(lightDirection);
    unsigned count=0;
    for(unsigned i=0;i<openingCount && count<lightShaftOpeningLimit;++i){
      const auto&o=openings[i];
      if(!(o.halfWidth>.001f && o.halfHeight>.001f && simd_length(o.right)>.001f && simd_length(o.up)>.001f))continue;
      const auto right=simd_normalize(o.right),up=simd_normalize(o.up);
      const auto normal=simd_cross(right,up);
      const float facing=simd_dot(normal,beam);
      if(!(std::abs(facing)>.025f))continue;
      const auto plane=normal/facing;
      const auto offset=cameraPosition-(o.center+worldOrigin);
      auto row=[&](simd_float3 axis){return simd_make_float4(axis,simd_dot(axis,offset));};
      auto&gpu=u.openings[count++];
      gpu.x=row((right-plane*simd_dot(right,beam))/o.halfWidth);
      gpu.y=row((up-plane*simd_dot(up,beam))/o.halfHeight);
      gpu.z=row(plane);
      gpu.params={1.f/o.halfWidth,1.f/o.halfHeight,std::abs(facing),0.f};
    }
    if(!count || !prepare(device,target.pixelFormat) || !allocate(device,width,height))return false;
    u.incident.w=float(count);
    encodePass(command,current_,accumulate_,depth,nil,u,false);
    encodePass(command,target,composite_,current_,depth,u,true);
    ++encodedFrames_;
    return true;
  }

 private:
  bool prepare(id<MTLDevice> device, MTLPixelFormat targetFormat) {
    if (composite_ && accumulate_ && compositeFormat_==targetFormat) return true;
    NSError*error=nil;
    auto library=[device newLibraryWithSource:[NSString stringWithUTF8String:lightShaftShaderSource] options:nil error:&error];
    if(!library){NSLog(@"Light shaft shader failed: %@",error);return false;}
    auto make=[&](NSString*name,MTLPixelFormat format){
      auto d=[MTLRenderPipelineDescriptor new];
      d.vertexFunction=[library newFunctionWithName:@"shaft_vs"];
      d.fragmentFunction=[library newFunctionWithName:name];
      d.colorAttachments[0].pixelFormat=format;
      return [device newRenderPipelineStateWithDescriptor:d error:&error];
    };
    accumulate_=make(@"shaft_accumulate",MTLPixelFormatRGBA16Float);
    composite_=make(@"shaft_composite",targetFormat);
    if(!accumulate_||!composite_){NSLog(@"Light shaft pipeline failed: %@",error);return false;}
    auto s=[MTLSamplerDescriptor new];
    s.minFilter=s.magFilter=MTLSamplerMinMagFilterLinear;
    s.sAddressMode=s.tAddressMode=MTLSamplerAddressModeClampToEdge;
    sampler_=[device newSamplerStateWithDescriptor:s];
    compositeFormat_=targetFormat;
    return true;
  }
  bool allocate(id<MTLDevice>device,unsigned width,unsigned height){
    if(current_&&current_.width==width&&current_.height==height)return true;
    auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:width height:height mipmapped:NO];
    d.storageMode=MTLStorageModePrivate;
    d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
    current_=[device newTextureWithDescriptor:d];
    return current_!=nil;
  }
  void encodePass(id<MTLCommandBuffer>command,id<MTLTexture>dst,id<MTLRenderPipelineState>pipeline,
                  id<MTLTexture>a,id<MTLTexture>b,const LightShaftUniforms&u,bool load){
    auto p=[MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture=dst;
    p.colorAttachments[0].loadAction=load?MTLLoadActionLoad:MTLLoadActionDontCare;
    p.colorAttachments[0].storeAction=MTLStoreActionStore;
    auto e=[command renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:pipeline];
    [e setFragmentTexture:a atIndex:0];
    [e setFragmentTexture:b atIndex:1];
    [e setFragmentBytes:&u length:sizeof(u) atIndex:0];
    [e setFragmentSamplerState:sampler_ atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
  }
  LightShaftBudget budget_;
  id<MTLRenderPipelineState> accumulate_,composite_;
  id<MTLSamplerState> sampler_;
  id<MTLTexture> current_;
  MTLPixelFormat compositeFormat_=MTLPixelFormatInvalid;
  uint64_t encodedFrames_=0;
};
}
