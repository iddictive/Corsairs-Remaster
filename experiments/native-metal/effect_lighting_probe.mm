#include "missile_trail_vfx.hpp"
#include <cstdlib>
#include <memory>

using namespace storm_metal;

int main() { @autoreleasepool {
    auto device=MTLCreateSystemDefaultDevice();
    if (!device) return 1;
    auto queue=[device newCommandQueue];
    constexpr unsigned n=96;
    auto texture=[&](MTLPixelFormat format,bool privateDepth=false) {
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:n height:n mipmapped:NO];
        desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
        desc.storageMode=privateDepth?MTLStorageModePrivate:MTLStorageModeShared;
        return [device newTextureWithDescriptor:desc];
    };
    auto color=texture(MTLPixelFormatRGBA8Unorm);
    auto depth=texture(MTLPixelFormatDepth32Float,true);
    auto atlas=texture(MTLPixelFormatRGBA8Unorm);
    unsigned pixels[n*n];
    std::fill_n(pixels,n*n,0xffffffffu);
    [atlas replaceRegion:MTLRegionMake2D(0,0,n,n) mipmapLevel:0 withBytes:pixels bytesPerRow:4*n];
    auto fx=std::make_unique<MissileTrailVfx>();
    simd_float3 origin={-1040,0,260},center={1040,0,-160},eye={};
    simd_float4 viewport={0,0,n,n};
    simd_float3 right={1,0,0},up={0,1,0};
    auto vp=matrix_identity_float4x4;
    vp.columns[0].x=vp.columns[1].y=.08f;
    vp.columns[2].z=.005f;
    auto draw=[&](EffectLighting light,bool split=false) {
        auto cmd=[queue commandBuffer];
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=color;
        pass.colorAttachments[0].loadAction=MTLLoadActionClear;
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        pass.depthAttachment.texture=depth;
        pass.depthAttachment.clearDepth=1.;
        pass.depthAttachment.loadAction=MTLLoadActionClear;
        pass.depthAttachment.storeAction=MTLStoreActionStore;
        [[cmd renderCommandEncoderWithDescriptor:pass] endEncoding];
        if(split) {
            auto b=fx->prepareBatch(device,color,depth,atlas,eye,right,up,viewport,origin,nullptr,{0,0,1},light);
            auto half=b.spriteCount/2;
            if(!fx->encodePreparedRange(cmd,color,depth,atlas,vp,eye,right,up,viewport,false,b,0,half,false) ||
               !fx->encodePreparedRange(cmd,color,depth,atlas,vp,eye,right,up,viewport,false,b,half,b.spriteCount,true)) std::abort();
        } else if(!fx->encode(device,cmd,color,depth,atlas,vp,eye,right,up,viewport,origin,false,nullptr,light)) std::abort();
        [cmd commit]; [cmd waitUntilCompleted];
        if(cmd.status!=MTLCommandBufferStatusCompleted) std::abort();
        [color getBytes:pixels bytesPerRow:4*n fromRegion:MTLRegionMake2D(0,0,n,n) mipmapLevel:0];
        unsigned red=0;
        for(auto pixel:pixels) red+=pixel&255;
        return red;
    };
    EffectLighting day{},night{};
    night.incident={.06f,.09f,.14f};
    auto fog=night,pulse=night,spent=night;
    fog.extinction=.026f;
    if(day.smokeTint(0x7f664433,eye,center,false)!=0x7f664433 ||
       fog.smokeTint(0x7fffffff,eye,center,true)!=night.smokeTint(0x7fffffff,eye,center,false) ||
       (fog.smokeTint(0x7fffffff,eye,center,false)>>24)!=0) return 3;
    pulse.offer(1,center,20.f,0.f,1.f,eye-origin);
    spent.offer(1,center,20.f,1.f,1.f,eye-origin);
    fx->burst(center,MissileVfxType::Kinzhal);
    fx->beginFrame(.65f); // only cold smoke
    auto sun=draw(day),dark=draw(night),lit=draw(pulse),mist=draw(fog);
    std::printf("smoke red: day %u night %u pulse %u fog %u\n",sun,dark,lit,mist);
    if(!dark || dark>=sun/4 || lit<=dark || mist>=dark || draw(spent)!=dark ||
       draw(pulse,true)!=lit || draw(night,true)!=dark) return 2;
    fx->clear();
    fx->burstFlash(center,MissileVfxType::Kinzhal);
    fx->beginFrame(.08f);
    const auto hot=draw(day);
    std::printf("emission red: day %u night %u fog %u\n",hot,draw(night),draw(fog));
    return !hot || draw(night)!=hot || draw(fog)>=hot;
} }
