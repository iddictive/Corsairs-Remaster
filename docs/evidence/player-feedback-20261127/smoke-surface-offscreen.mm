// Standalone synthetic renderer fixture. No engine, saves, or gameplay logic.
// From the repository root, under the idle guard:
// clang++ -std=c++20 -fobjc-arc -I experiments/native-metal -framework Metal -framework AppKit docs/evidence/player-feedback-20261127/smoke-surface-offscreen.mm -o /tmp/surface-smoke-probe
// /tmp/surface-smoke-probe /absolute/output/directory
#import <Metal/Metal.h>
#import <AppKit/AppKit.h>
#include "phonk_ordnance_render.hpp"
#include <cstdio>
#include <vector>
#include <algorithm>
#include <cmath>
using namespace storm_metal;
static const char *sceneMSL=R"MSL(
#include <metal_stdlib>
using namespace metal;
struct U { float4x4 inverseVP, vp; float4 eye,viewport; float land; };
vertex float4 scene_vs(uint i [[vertex_id]]) { constexpr float2 p[3]={float2(-1,-1),float2(3,-1),float2(-1,3)}; return float4(p[i],0,1); }
struct Out { float4 color [[color(0)]]; float depth [[depth(any)]]; };
fragment Out scene_fs(float4 pix [[position]],constant U &u [[buffer(0)]]) {
 float2 ndc=(pix.xy/u.viewport.xy)*float2(2,-2)+float2(-1,1);
 float4 q=u.inverseVP*float4(ndc,1,1); float3 ray=normalize(q.xyz/q.w-u.eye.xyz);
 float3 floorNormal=normalize(float3(-.20*u.land,1,0));
 float denom=dot(floorNormal,ray),t=-dot(floorNormal,u.eye.xyz)/denom; Out o;
 if(t>0 && denom<-.0001) { float3 p=u.eye.xyz+ray*t; float4 clip=u.vp*float4(p,1); o.depth=clip.z/clip.w;
  float wave=.5+.5*sin(p.x*2.2+sin(p.z*1.4))*sin(p.z*2.1);
  o.color=float4(mix(float3(.025,.09,.14)+wave*.035,float3(.20,.16,.105)+wave*.035,u.land),1);
 } else { o.depth=1; float k=clamp(ray.y*1.8,0.,1.); o.color=float4(mix(float3(.48,.55,.58),float3(.20,.29,.38),k),1); }
 return o;
}
)MSL";
struct SceneUniform { simd_float4x4 inverseVP,vp; simd_float4 eye,viewport; float land; };
static simd_float4x4 look(simd_float3 eye,simd_float3 target) {
 auto z=simd_normalize(eye-target); auto x=simd_normalize(simd_cross(simd_make_float3(0,1,0),z)); auto y=simd_cross(z,x);
 return simd_matrix(simd_make_float4(x.x,y.x,z.x,0),simd_make_float4(x.y,y.y,z.y,0),simd_make_float4(x.z,y.z,z.z,0),simd_make_float4(-simd_dot(x,eye),-simd_dot(y,eye),-simd_dot(z,eye),1));
}
static simd_float4x4 perspective(float aspect) {
 float f=1.f/tanf(55.f*3.14159265f/360.f), n=.1f, far=100.f;
 return simd_matrix(simd_make_float4(f/aspect,0,0,0),simd_make_float4(0,f,0,0),simd_make_float4(0,0,far/(n-far),-1),simd_make_float4(0,0,n*far/(n-far),0));
}
static bool png(id<MTLTexture> texture, NSString *path) {
 NSUInteger w=texture.width,h=texture.height; std::vector<unsigned char> bytes(w*h*4);
 [texture getBytes:bytes.data() bytesPerRow:w*4 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
 NSBitmapImageRep *im=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:w*4 bitsPerPixel:32];
 memcpy(im.bitmapData,bytes.data(),bytes.size()); return [[im representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}
int main(int argc,char **argv) { @autoreleasepool {
 if(argc != 2) return 2;
 NSString *dir=[NSString stringWithUTF8String:argv[1]];
 id<MTLDevice> device=MTLCreateSystemDefaultDevice(); if(!device)return 2;
 NSError *err=nil; auto lib=[device newLibraryWithSource:[NSString stringWithUTF8String:sceneMSL] options:nil error:&err];
 if(!lib){fprintf(stderr,"scene shader: %s\n",err.localizedDescription.UTF8String);return 1;}
 auto pd=[MTLRenderPipelineDescriptor new]; pd.vertexFunction=[lib newFunctionWithName:@"scene_vs"]; pd.fragmentFunction=[lib newFunctionWithName:@"scene_fs"]; pd.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm; pd.depthAttachmentPixelFormat=MTLPixelFormatDepth32Float;
 auto pipeline=[device newRenderPipelineStateWithDescriptor:pd error:&err]; if(!pipeline)return 1;
 auto ds=[MTLDepthStencilDescriptor new];ds.depthWriteEnabled=YES;ds.depthCompareFunction=MTLCompareFunctionAlways; auto state=[device newDepthStencilStateWithDescriptor:ds];
 constexpr int w=640,h=360; auto cd=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];cd.storageMode=MTLStorageModeShared;cd.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
 auto zd=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:w height:h mipmapped:NO];zd.storageMode=MTLStorageModePrivate;zd.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
 auto color=[device newTextureWithDescriptor:cd],depth=[device newTextureWithDescriptor:zd];
 auto queue=[device newCommandQueue]; PhonkNuclearRenderer renderer;
 for(unsigned surface:{1u,2u,0u}) for(bool light:{false,true}) for(float age:{.065f,.20f,.64f,1.35f,2.7f,5.6f,8.5f}) {
  if(light&&age!=.64f)continue;
  const simd_float3 eye={.8f,1.26f,6.6f}; auto view=look(eye,simd_make_float3(0,1.22f,0)),projection=perspective(float(w)/h),vp=simd_mul(projection,view);
  SceneUniform su{};su.vp=vp;su.inverseVP=simd_inverse(vp);su.eye=simd_make_float4(eye,1);su.viewport={float(w),float(h),0,0};su.land=surface==2?1.f:0.f;
  const float center[]={0.f,surface==0?.82f:0.f,0.f};
  for(bool anchored:{false,true}) { @autoreleasepool {
   auto cmd=[queue commandBuffer]; auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=color;pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.depthAttachment.texture=depth;pass.depthAttachment.loadAction=MTLLoadActionClear;pass.depthAttachment.storeAction=MTLStoreActionStore;pass.depthAttachment.clearDepth=1;
   auto e=[cmd renderCommandEncoderWithDescriptor:pass];[e setRenderPipelineState:pipeline];[e setDepthStencilState:state];[e setFragmentBytes:&su length:sizeof(su) atIndex:0];[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];
   if(!renderer.encode(device,cmd,color,depth,view,projection,{0,0,0},{0,0,w,h},center,1.1f,age,4.f,.7f*age,2.25f,light,anchored?surface:0u))return 1;
   [cmd commit];[cmd waitUntilCompleted];if(cmd.status!=MTLCommandBufferStatusCompleted){fprintf(stderr,"GPU: %s\n",cmd.error.localizedDescription.UTF8String);return 1;}
   NSString *name=[NSString stringWithFormat:@"surface%u-%0.3f-%@-%@.png",surface,age,light?@"lite":@"full",anchored?@"contact":@"old"];
   if(!png(color,[dir stringByAppendingPathComponent:name]))return 1;
   printf("surface=%u age=%.3f lite=%d contact=%d gpu_ms=%.3f\n",surface,age,light,anchored,(cmd.GPUEndTime-cmd.GPUStartTime)*1000.);
  }}
 }
 return 0;
} }
