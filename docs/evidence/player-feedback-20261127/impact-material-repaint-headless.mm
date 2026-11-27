// No AppKit/SDL. Build from an isolated output directory on the Mac with the
// installed read-only assets. Before invoking clang, create baseline.hpp as:
// git show c106cfd:experiments/native-metal/cluster_impact_render.hpp |
//   sed 's/namespace storm_metal {/namespace storm_metal_previous {/' > "$TMP/baseline.hpp"
// In the baseline only, freeze focused lifetime to .30f as compiled at c106cfd.
// For texture-readiness parity, generate baseline.hpp from b596db2 instead,
// do not freeze the lifetime, and compile with -DCHECK_TEXTURE_READINESS.
// For the close shoreline replay, use the same b596db2 baseline but compile
// with -DREVIEW_SHORELINE; select "shore" or "cost" as the second argument.
// That baseline was shown pixel-identical to 9471703c in the atlas readback.
// Keep probe.mm next to baseline.hpp; compile with -std=c++20 -fobjc-arc -O1,
// -I experiments/native-metal and the following frameworks: Metal, MetalFX,
// Foundation, CoreGraphics, ImageIO. Pass one existing output directory.
// This runs the production shader and upscaler but uses synthetic depth/scene,
// not a game session, user preferences, saves, or performance acceptance.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include "baseline.hpp"
#include "cluster_impact_render.hpp"
#include "metalfx.hpp"
#include <array>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>

#ifdef REVIEW_SHORELINE
static constexpr int W=960,H=602;
static constexpr bool closeShore=true;
#else
static constexpr int W=480,H=270;
static constexpr bool closeShore=false;
#endif
static constexpr const char *groundVS=R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Scene {float4x4 inverseVP,vp;float4 eye,raster;float water;};
vertex float4 positionVS(uint i [[vertex_id]]) { const float2 p[]={float2(-1,-1),float2(3,-1),float2(-1,3)};return float4(p[i],0,1);}
struct Output {float4 color [[color(0)]];float depth [[depth(any)]];};
fragment Output sceneFS(float4 p [[position]],constant Scene &u [[buffer(0)]]) {
 const float2 xy=(p.xy/u.raster.xy)*float2(2,-2)+float2(-1,1);
 const float4 q=u.inverseVP*float4(xy,1,1);
 const float3 ray=normalize(q.xyz/q.w-u.eye.xyz);
 if(u.raster.z>.5f) {
  const float waterT=ray.y<-.0001 ? -u.eye.y/ray.y : 1.e5;
  const float shore=-.36;
  const float slopeT=(shore*u.eye.z-u.eye.y)/(ray.y-shore*ray.z);
  const bool terrace=u.water<.5f && slopeT>0. && slopeT<waterT && u.eye.z+slopeT*ray.z<=0.;
  const float t=terrace ? slopeT : waterT;
  Output out;
  if(t>0.&&t<70.f) {
   const float3 hit=u.eye.xyz+t*ray;const float4 d=u.vp*float4(hit,1);
   const float material=.5+.5*sin(hit.x*2.2+sin(hit.z*1.4))*sin(hit.z*2.1);
   out.depth=d.z/d.w;out.color=float4((terrace?float3(.22,.21,.17):float3(.12,.19,.23))+material*.045,1);
  } else {out.depth=1.;out.color=float4(mix(float3(.35,.39,.42),float3(.17,.25,.33),clamp(ray.y*1.6,0.,1.)),1);}
  return out;
 }
 const float slope=(1.-u.water)*.14;
 const float t=(slope*u.eye.z-u.eye.y)/(ray.y-slope*ray.z);
 Output out;
 if(t>0.&&ray.y-slope*ray.z<-.0001) {
  const float3 hit=u.eye.xyz+t*ray;const float4 d=u.vp*float4(hit,1);
  const float material=.5+.5*sin(hit.x*2.2+sin(hit.z*1.4))*sin(hit.z*2.1);
  out.depth=d.z/d.w;out.color=float4(mix(float3(.22,.17,.13),float3(.06,.15,.21),u.water)+material*.045,1);
 } else {out.depth=1.;out.color=float4(mix(float3(.35,.39,.42),float3(.17,.25,.33),clamp(ray.y*1.6,0.,1.)),1);}
 return out;
}
)MSL";
struct Scene {simd_float4x4 inverseVP,vp;simd_float4 eye,raster;float water;};
static void require(bool b,const char *why){if(!b){fprintf(stderr,"FAIL %s\n",why);exit(1);}}
static simd_float4x4 look(simd_float3 eye,simd_float3 target){
 auto z=simd_normalize(eye-target),x=simd_normalize(simd_cross(simd_make_float3(0,1,0),z)),y=simd_cross(z,x);
 return simd_matrix(simd_make_float4(x.x,y.x,z.x,0),simd_make_float4(x.y,y.y,z.y,0),simd_make_float4(x.z,y.z,z.z,0),
                    simd_make_float4(-simd_dot(x,eye),-simd_dot(y,eye),-simd_dot(z,eye),1));
}
static simd_float4x4 perspective(){
 const float g=1.f/tanf(55.f*3.14159265f/360.f), n=.1f, far=150.f;
 return simd_matrix(simd_make_float4(g*(float(H)/W),0,0,0),simd_make_float4(0,g,0,0),
                    simd_make_float4(0,0,far/(n-far),-1),simd_make_float4(0,0,n*far/(n-far),0));
}
static id<MTLTexture> atlas(id<MTLDevice> d,NSString *path){
 auto src=CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path],nullptr);
 if(!src)return nil;auto im=CGImageSourceCreateImageAtIndex(src,0,nullptr);CFRelease(src);if(!im)return nil;
 const size_t w=CGImageGetWidth(im),h=CGImageGetHeight(im);std::vector<unsigned char> buf(w*h*4);
 auto space=CGColorSpaceCreateDeviceRGB();
 auto ctx=CGBitmapContextCreate(buf.data(),w,h,8,w*4,space,kCGImageAlphaPremultipliedLast);CGColorSpaceRelease(space);
 if(!ctx){CGImageRelease(im);return nil;}
 CGContextDrawImage(ctx,CGRectMake(0,0,w,h),im);CGContextRelease(ctx);CGImageRelease(im);
 auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
 desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
 auto tex=[d newTextureWithDescriptor:desc];[tex replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:buf.data() bytesPerRow:w*4];return tex;
}
static void ppm(const std::string& p,const std::vector<uint32_t>& pixels){
 FILE *f=fopen(p.c_str(),"wb");require(f,"ppm");fprintf(f,"P6\n%d %d\n255\n",W,H);
 for(unsigned n:pixels){ unsigned char v[3]={static_cast<unsigned char>(n>>16),static_cast<unsigned char>(n>>8),static_cast<unsigned char>(n)};fwrite(v,1,3,f); }
 fclose(f);
}
struct Reading {std::vector<uint32_t> pixels;double gpuMs;};
struct Detail {unsigned contrast24=0, peak=0;unsigned long long contrast=0;};
static Detail compare(const std::vector<uint32_t>& a,const std::vector<uint32_t>& b){
 Detail m;require(a.size()==b.size(),"equal size");
 for(size_t i=0;i<a.size();++i){ unsigned v=0;for(unsigned shift:{0,8,16})v=std::max(v,unsigned(abs(int((a[i]>>shift)&255)-int((b[i]>>shift)&255))));m.peak=std::max(m.peak,v);m.contrast24+=v>=24;m.contrast+=v;}
 return m;
}
int main(int argc,char **argv){ @autoreleasepool {
 require(argc==2 || argc==3,"output path [sequence | shore | cost]");const std::string dir=argv[1];
 id<MTLDevice> dev=MTLCreateSystemDefaultDevice();require(dev,"device");
 auto queue=[dev newCommandQueue];require(queue,"queue");
 NSString *assets=@"/Applications/Corsairs Iddictive Remaster.app/Contents/Resources/RESOURCE/Textures/PhonkVFX";
 id<MTLTexture> a=atlas(dev,[assets stringByAppendingPathComponent:@"Explosion00_5x5.png"]),
                b=atlas(dev,[assets stringByAppendingPathComponent:@"Explosion01_5x5.png"]),
                c=atlas(dev,[assets stringByAppendingPathComponent:@"Explosion02_5x5.png"]),
                spray=atlas(dev,[assets stringByAppendingPathComponent:@"WispySmoke02_8x8.png"]);
 require(a&&b&&c&&spray,"installed textures");
 auto ground=[NSData dataWithContentsOfFile:[assets stringByAppendingPathComponent:@"GroundExplosion64.rg8"]];
 auto air=[NSData dataWithContentsOfFile:[assets stringByAppendingPathComponent:@"MidairExplosion64.rg8"]];
 storm_metal_previous::ClusterImpactRenderer oldArt;storm_metal::ClusterImpactRenderer newArt;
 auto setup=[&](auto &fx){require(fx.setVolumeData(dev,ground.bytes,ground.length)&&fx.setVolumeData(dev,air.bytes,air.length,true),"volumes");};
 setup(oldArt); setup(newArt);
 oldArt.setImpactAtlases(a,b,c,spray);
#ifdef CHECK_TEXTURE_READINESS
 storm_metal::ClusterImpactRenderer missing;
 require(!missing.ready(dev,MTLPixelFormatBGRA8Unorm),"missing required ground still rejects");
 const unsigned char damaged[16]{};
 require(!missing.setVolumeData(dev,damaged,sizeof damaged),"reject malformed data");
 require(newArt.ready(dev,MTLPixelFormatBGRA8Unorm),"volumes only, no unrelated atlases");
#endif
 NSError *err=nil;auto sl=[dev newLibraryWithSource:[NSString stringWithUTF8String:groundVS] options:nil error:&err];
 if(!sl){fprintf(stderr,"%s\n",err.localizedDescription.UTF8String);return 2;}
 auto pp=[MTLRenderPipelineDescriptor new];pp.vertexFunction=[sl newFunctionWithName:@"positionVS"];pp.fragmentFunction=[sl newFunctionWithName:@"sceneFS"];
 pp.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;pp.depthAttachmentPixelFormat=MTLPixelFormatDepth32Float;
 auto pipeline=[dev newRenderPipelineStateWithDescriptor:pp error:&err];require(pipeline,"scene pipeline");
 auto sd=[MTLDepthStencilDescriptor new];sd.depthCompareFunction=MTLCompareFunctionAlways;sd.depthWriteEnabled=YES;
 auto depthMode=[dev newDepthStencilStateWithDescriptor:sd];
 auto colorDesc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
 colorDesc.storageMode=MTLStorageModeShared;colorDesc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
 auto depthDesc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:W height:H mipmapped:NO];
 depthDesc.storageMode=MTLStorageModePrivate;depthDesc.usage=colorDesc.usage;
 auto mainColor=[dev newTextureWithDescriptor:colorDesc],mainDepth=[dev newTextureWithDescriptor:depthDesc];
 require(mainColor&&mainDepth,"full buffers");
#ifdef CHECK_TEXTURE_READINESS
 auto wrongDepth=[dev newTextureWithDescriptor:
   [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:12 height:10 mipmapped:NO]];
 auto declined=[queue commandBuffer];
 auto camera=look(simd_make_float3(2,3.7,10.5),simd_make_float3(0,1.3,0));
 require(!newArt.encode(dev,declined,mainColor,wrongDepth,camera,perspective(),{0,0,0},{0,0,W,H},
   {0,0,0},1.14f,.33f,storm_metal::ClusterImpactSurface::Sea,.23f,{1.f,-.11f,.12f}),
   "incorrect real depth still declines");
#endif
 storm_metal::MetalFXScene metalfx;
 auto proj=perspective();
 auto render=[&](auto &renderer,auto surface,unsigned style,float age,unsigned n,int mode,bool distant,bool collect)->Reading{
  @autoreleasepool {
   auto cmd=[queue commandBuffer];
   id<MTLTexture> color=mainColor,z=mainDepth;
   if(mode!=0){require(metalfx.prepare(dev,W,H,mode),"MetalFX ready");color=metalfx.slots[0].color;z=metalfx.slots[0].depth;}
   float rw=float(color.width),rh=float(color.height);require(rw==(mode==3?W/2:W)&&rh==(mode==3?H/2:H),"scaled input");
   const simd_float3 eye=closeShore ? (distant?simd_make_float3(3.8,1.05,10.9):simd_make_float3(1.3,.78,5.9)) :
                                      (distant?simd_make_float3(4,6,24):simd_make_float3(2,3.7,10.5));
   auto view=look(eye,simd_make_float3(0,closeShore?1.35f:1.3f,0));auto vp=simd_mul(proj,view);
   Scene su={simd_inverse(vp),vp,simd_make_float4(eye,1),{rw,rh,float(closeShore),0},unsigned(surface)==0?1.f:0.f};
   auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
   pass.colorAttachments[0].texture=color;pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
   pass.depthAttachment.texture=z;pass.depthAttachment.loadAction=MTLLoadActionDontCare;pass.depthAttachment.storeAction=MTLStoreActionStore;
   auto e=[cmd renderCommandEncoderWithDescriptor:pass];[e setRenderPipelineState:pipeline];[e setDepthStencilState:depthMode];
   [e setFragmentBytes:&su length:sizeof(su) atIndex:0];[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];
   const bool canRefraction=n&&style!=storm_metal::focusedContactStyle&&age<.62;
   require(renderer.captureBackground(dev,cmd,color,canRefraction),"snapshot");
   if(n){
    auto batch=renderer.beginBatch(dev,cmd,color);require(batch,"shared batch");
    for(unsigned i=0;i<n;++i){
     const simd_float3 center={n==1?0.f:float(i%4)*2.4f-3.6f,unsigned(surface)==2?2.4f:0.f,n==1?0.f:float(i/4)*3.f};
     const simd_float3 incoming={1.f,-.11f,.12f};
     require(renderer.encode(dev,cmd,color,z,view,proj,{0,0,0},{0,0,rw,rh},center,1.14f,age,surface,float(i)*.41f+.23f,incoming,style,batch),"encode");
    }
    [batch endEncoding];
   }
   if(mode)require(metalfx.encode(cmd,metalfx.slots[0],mainColor,mainDepth),"real upscale");
   [cmd commit];[cmd waitUntilCompleted];require(cmd.status==MTLCommandBufferStatusCompleted,"GPU submission");
   Reading r{{},(cmd.GPUEndTime-cmd.GPUStartTime)*1000};
   if(collect){r.pixels.resize(W*H);[mainColor getBytes:r.pixels.data() bytesPerRow:W*4 fromRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0];}
   return r;
  }
 };
 if(argc==3 && std::string(argv[2])=="cost"){
  require(closeShore,"compile with REVIEW_SHORELINE");
  for(int mode:{0,3})for(unsigned events:{1,8})for(unsigned n=0;n<24;n++){
   const bool multi=events==8;
   const float age=multi?1.30f:.61f;
   auto before=[&](){return render(oldArt,storm_metal_previous::ClusterImpactSurface::Land,1,age,events,mode,multi,false).gpuMs;};
   auto after=[&](){return render(newArt,storm_metal::ClusterImpactSurface::Land,1,age,events,mode,multi,false).gpuMs;};
   double x,y;if(n%2){ y=after();x=before(); } else { x=before();y=after(); }
   if(n>3)printf("cost %d %u %.6f %.6f\n",mode,events,x,y);
  }
  return 0;
 }
 if(argc==3 && std::string(argv[2])=="shore"){
  require(closeShore,"compile with REVIEW_SHORELINE");
  for(int mode:{0,3})for(unsigned surface:{0,1,2})for(bool far:{false,true})for(float age:{.23f,.44f,.61f,.78f,1.30f,2.2f}){
   if(far&&age!=.61f)continue;
   const auto surfOld=static_cast<storm_metal_previous::ClusterImpactSurface>(surface);
   const auto surfNew=static_cast<storm_metal::ClusterImpactSurface>(surface);
   auto before=render(oldArt,surfOld,1,age,1,mode,far,true);
   auto after=render(newArt,surfNew,1,age,1,mode,far,true);
   if(surface==2 && before.pixels!=after.pixels){
    const auto delta=compare(before.pixels,after.pixels);
    printf("air parity mode=%d far=%d age=%.2f peak=%u sum=%llu\n",mode,far,age,delta.peak,delta.contrast);
    require(delta.peak<=(mode==3?10u:1u) && delta.contrast<=(mode==3?550u:42u),"adjacent airborne impact unchanged");
   }
   char n[72];snprintf(n,sizeof n,"/shore-%d-%u-%d-%.2f",mode,surface,far,age);
   ppm(dir+n+"-before.ppm",before.pixels);ppm(dir+n+"-after.ppm",after.pixels);
   printf("shore %d %u %d %.2f %.4f %.4f\n",mode,surface,far,age,before.gpuMs,after.gpuMs);
  }
  return 0;
 }
 if(argc==3){
  require(std::string(argv[2])=="sequence","known run mode");
  // Dense normal/Performance comparison; normal fixture still covers full matrix.
  for(int mode:{0,3}) for(unsigned surf:{0,1}){
   const auto oldSurface=static_cast<storm_metal_previous::ClusterImpactSurface>(surf);
   const auto newSurface=static_cast<storm_metal::ClusterImpactSurface>(surf);
   for(unsigned i=0;i<=96;i++){
    auto a=render(oldArt,oldSurface,1,float(i)/24.f,1,mode,false,true);
    auto b=render(newArt,newSurface,1,float(i)/24.f,1,mode,false,true);
    char f[70];snprintf(f,sizeof f,"/seq-%d-%u-%03u",mode,surf,i);
    // Same camera and linear pixel values across before/after. Centered crop
    // for contact detail with no added interpolation/blur.
    FILE *file=fopen((dir+f+".ppm").c_str(),"wb");require(file,"sequence frame");
    constexpr unsigned CW=256,CH=192,Y0=closeShore?245:45;
    fprintf(file,"P6\n%u %u\n255\n",CW*2,CH);
    for(unsigned y=Y0;y<Y0+CH;++y){
     for(const auto *view:{&a.pixels,&b.pixels})for(unsigned x=(W-CW)/2;x<(W+CW)/2;++x){
      unsigned n=(*view)[y*W+x]; unsigned char rgb[]={static_cast<unsigned char>(n>>16),static_cast<unsigned char>(n>>8),static_cast<unsigned char>(n)}; fwrite(rgb,1,3,file);
     }
    }
    fclose(file);
   }
  }
  return 0;
 }
 puts("mode,surface,style,wide,age,prevStrong,nextStrong,prevPeak,nextPeak,prevContrast,nextContrast");
 for(int mode:{0,3}) for(unsigned surface:{0,1,2}) for(bool wide:{false,true}){
  const auto oldSurface=static_cast<storm_metal_previous::ClusterImpactSurface>(surface);
  const auto newSurface=static_cast<storm_metal::ClusterImpactSurface>(surface);
  const auto background=render(oldArt,oldSurface,1,0,0,mode,wide,true);
  if(surface==0&&!wide) ppm(dir+"/blank-"+std::to_string(mode)+".ppm",background.pixels);
  auto check=[&](unsigned style,float age,bool unaffected){
   auto old=render(oldArt,oldSurface,style,age,1,mode,wide,true);
   auto now=render(newArt,newSurface,style,age,1,mode,wide,true);
#ifdef CHECK_TEXTURE_READINESS
   require(old.pixels==now.pixels,"atlas removal changed exact output");
#endif
   if(unaffected && old.pixels!=now.pixels) {
    auto diff=compare(old.pixels,now.pixels);
    printf("ADJACENT mode=%d surface=%u style=%u wide=%d age=%.3f peak=%u sum=%llu\n",
           mode,surface,style,wide,age,diff.peak,diff.contrast);
    require(diff.peak<=1 && diff.contrast<20,"neighboring appearance changed");
   }
   if(style==storm_metal::focusedContactStyle && (age==0.f || age>=.22f)) require(background.pixels==now.pixels,"short flash endpoint");
   const auto x=compare(background.pixels,old.pixels),y=compare(background.pixels,now.pixels);
   printf("%d,%u,%u,%d,%.3f,%u,%u,%u,%u,%llu,%llu\n",mode,surface,style,wide,age,x.contrast24,y.contrast24,x.peak,y.peak,x.contrast,y.contrast);
   if(surface==0&&!wide){
    char s[96];snprintf(s,sizeof s,"/mode%d-style%u-%.3f-",mode,style,age);
    ppm(dir+s+"before.ppm",old.pixels);ppm(dir+s+"after.ppm",now.pixels);
   }
  };
  for(float age:{.065f,.44f,.78f,1.30f,2.20f,3.55f,4.f}) check(1,age,surface==2||age>=3.55f);
  check(2,.78f,true);
  for(float age:{0.f,.03f,.065f,.12f,.18f,.22f,.30f}) check(storm_metal::focusedContactStyle,age,false);
 }
 puts("gpu_sample,mode,previous_ms,next_ms");
 for(int mode:{0,3}){
  for(unsigned i=0;i<21;++i){
   auto drawOld=[&](){return render(oldArt,storm_metal_previous::ClusterImpactSurface::Sea,1,1.30f,8,mode,true,false).gpuMs;};
   auto drawNew=[&](){return render(newArt,storm_metal::ClusterImpactSurface::Sea,1,1.30f,8,mode,true,false).gpuMs;};
   double x=0,y=0;if(i%2){y=drawNew();x=drawOld();}else{x=drawOld();y=drawNew();}
   if(i>0)printf("sample,%d,%.6f,%.6f\n",mode,x,y);
  }
 }
 return 0;
} }
