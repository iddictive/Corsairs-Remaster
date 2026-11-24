#pragma once
#import <Metal/Metal.h>
#include <algorithm>
#include <cstdint>

// Display-space adjustment: no exposure conversion, blur, bloom or black crush.
// Multiplication by c*(1-c) fixes black and white and bounds every channel delta.
inline const char* cinematicShaderSource=R"MSL(
#include <metal_stdlib>
using namespace metal;
vertex float4 cinematic_vs(uint id [[vertex_id]]) {
 const float2 p[3]={float2(-1,-1),float2(3,-1),float2(-1,3)};
 return float4(p[id],0,1);
}
fragment float4 cinematic_fs(float4 position [[position]],texture2d<float,access::read> scene [[texture(0)]],
                            constant uint2 &mode [[buffer(0)]],constant ushort *ramp [[buffer(1)]]) {
 float4 pixel=scene.read(uint2(position.xy));float3 c=pixel.rgb;
 if(mode.x){
  float luminance=dot(c,float3(.2126,.7152,.0722));
  float shadows=.06f*(1-luminance)*(1-luminance);
  float3 balance=float3(.025,.006,-.012)+shadows+.025f*(luminance-.5f);
  c=clamp(c+c*(1-c)*balance,0.0f,1.0f);
 }
 if(mode.y){
  // The window ramp is a 256-step display-code lookup per RGB channel.
  // Never remap alpha, scene-linear lighting, the HUD input, or MSAA samples.
  uint3 i=uint3(clamp(c,0.f,1.f)*255.f+.5f);
  c=float3(ramp[i.r],ramp[i.g],ramp[i.b])*(1.f/65535.f);
 }
 return float4(c,pixel.a);
}
)MSL";

inline id<MTLRenderPipelineState> makeCinematicPipeline(id<MTLDevice> device,
 MTLPixelFormat format,NSError** error){
 auto library=[device newLibraryWithSource:[NSString stringWithUTF8String:cinematicShaderSource] options:nil error:error];
 if(!library)return nil;
 auto descriptor=[MTLRenderPipelineDescriptor new];
 descriptor.vertexFunction=[library newFunctionWithName:@"cinematic_vs"];
 descriptor.fragmentFunction=[library newFunctionWithName:@"cinematic_fs"];
 descriptor.colorAttachments[0].pixelFormat=format;
 return [device newRenderPipelineStateWithDescriptor:descriptor error:error];
}

// Same encoder path is used by real Present and the offscreen GPU fixture.
inline bool encodeCinematicPresent(id<MTLCommandBuffer> command,id<MTLTexture> source,
 id<MTLTexture> destination,id<MTLRenderPipelineState> pipeline,bool enabled,const uint16_t *colorRamp=nullptr){
 if(!command||!source||!destination||source==destination||source.pixelFormat!=destination.pixelFormat)return false;
 NSUInteger width=std::min(source.width,destination.width),height=std::min(source.height,destination.height);
 if(!enabled&&!colorRamp){
  auto blit=[command blitCommandEncoder];
  [blit copyFromTexture:source sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(width,height,1) toTexture:destination destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
  [blit endEncoding];return true;
 }
 if(!pipeline)return false;
 auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=destination;
 pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);pass.colorAttachments[0].storeAction=MTLStoreActionStore;
 auto encoder=[command renderCommandEncoderWithDescriptor:pass];if(!encoder)return false;[encoder setRenderPipelineState:pipeline];
 const uint32_t mode[]{uint32_t(enabled),uint32_t(colorRamp!=nullptr)};
 static constexpr uint16_t unusedRamp[256]{};
 [encoder setFragmentBytes:mode length:sizeof(mode) atIndex:0];
 [encoder setFragmentBytes:colorRamp?colorRamp:unusedRamp length:sizeof(unusedRamp) atIndex:1];
 [encoder setViewport:MTLViewport{0,0,double(width),double(height),0,1}];[encoder setFragmentTexture:source atIndex:0];
 [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[encoder endEncoding];return true;
}
