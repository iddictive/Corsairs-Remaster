#pragma once
#import <Metal/Metal.h>
#import <AppKit/AppKit.h>
#include <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "ship_fire_shaders.hpp"
#include "phonk_ordnance_shaders.hpp"
#include "phonk_nuclear_smoke_data.hpp"

namespace storm_metal
{
struct PhonkNuclearUniforms
{
    simd_float4x4 inverseViewProjection, viewProjection;
    simd_float4 eye, sourceRadius, params, viewport, depthConvention;
};
static_assert(sizeof(PhonkNuclearUniforms) == 208);
class PhonkNuclearRenderer
{
    id<MTLLibrary> library = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    id<MTLRenderPipelineState> compositePipeline = nil;
    id<MTLTexture> noise = nil;
    id<MTLTexture> smokeSprite = nil;
    id<MTLTexture> scene = nil;
    id<MTLTexture> halfTarget = nil;
    MTLPixelFormat format = MTLPixelFormatInvalid;
    bool prepare(id<MTLDevice> device, MTLPixelFormat requested)
    {
        if (pipeline && requested == format) return true;
        NSError *error = nil;
        if (!smokeSprite) {
            // Embed the authored smoke so installed/offline builds use the
            // exact same asset, without a working-directory resource path.
            NSData *data=[[NSData alloc] initWithBase64EncodedString:
                [NSString stringWithUTF8String:nuclearSmokePNG] options:0];
            NSBitmapImageRep *bitmap=[NSBitmapImageRep imageRepWithData:data];
            CGImageRef image=bitmap.CGImage;
            if(!image)return false;
            const auto width=CGImageGetWidth(image),height=CGImageGetHeight(image);
            std::vector<uint8_t> values(width*height*4);
            CGColorSpaceRef colorSpace=CGColorSpaceCreateDeviceRGB();
            CGContextRef context=CGBitmapContextCreate(values.data(),width,height,8,width*4,
                colorSpace,kCGImageAlphaPremultipliedLast|kCGBitmapByteOrder32Big);
            CGColorSpaceRelease(colorSpace);
            if(!context)return false;
            CGContextDrawImage(context,CGRectMake(0,0,width,height),image);
            CGContextRelease(context);
            auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
                MTLPixelFormatRGBA8Unorm width:width height:height mipmapped:NO];
            descriptor.storageMode=MTLStorageModeShared;descriptor.usage=MTLTextureUsageShaderRead;
            smokeSprite=[device newTextureWithDescriptor:descriptor];if(!smokeSprite)return false;
            [smokeSprite replaceRegion:MTLRegionMake2D(0,0,width,height) mipmapLevel:0
                withBytes:values.data() bytesPerRow:width*4];
        }
        if (!noise) {
            // One immutable 64^3 scalar lattice replaces repeated ALU hashes
            // in both the view and light marches; no simulation/history state.
            constexpr unsigned side=64;
            std::vector<uint8_t> values(side*side*side);
            uint32_t seed=0x6d2b79f5u;
            for(auto &value:values) { seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;value=uint8_t(seed>>24); }
            auto descriptor=[MTLTextureDescriptor new];descriptor.textureType=MTLTextureType3D;
            descriptor.pixelFormat=MTLPixelFormatR8Unorm;descriptor.width=descriptor.height=descriptor.depth=side;
            descriptor.storageMode=MTLStorageModeShared;descriptor.usage=MTLTextureUsageShaderRead;
            noise=[device newTextureWithDescriptor:descriptor];if(!noise)return false;
            [noise replaceRegion:MTLRegionMake3D(0,0,0,side,side,side) mipmapLevel:0 slice:0
                withBytes:values.data() bytesPerRow:side bytesPerImage:side*side];
        }
        if (!library)
        {
            const auto source = std::string(shipFireCommonMSL) + phonkNuclearMSL;
            library = [device newLibraryWithSource:[NSString stringWithUTF8String:source.c_str()] options:nil error:&error];
            if (!library) { fprintf(stderr,"[StormMetal] nuclear shader: %s\n",error.localizedDescription.UTF8String); return false; }
        }
        auto descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = [library newFunctionWithName:@"phonk_nuclear_vs"];
        descriptor.fragmentFunction = [library newFunctionWithName:@"phonk_nuclear_fs"];
        auto color = descriptor.colorAttachments[0];
        color.pixelFormat = requested;
        color.blendingEnabled = YES;
        color.sourceRGBBlendFactor = color.sourceAlphaBlendFactor = MTLBlendFactorOne;
        color.destinationRGBBlendFactor = color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        pipeline = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (!pipeline) { fprintf(stderr,"[StormMetal] nuclear pipeline: %s\n",error.localizedDescription.UTF8String); return false; }
        auto compDesc = [MTLRenderPipelineDescriptor new];
        compDesc.vertexFunction = [library newFunctionWithName:@"phonk_nuclear_comp_vs"];
        compDesc.fragmentFunction = [library newFunctionWithName:@"phonk_nuclear_comp_fs"];
        auto compColor = compDesc.colorAttachments[0];
        compColor.pixelFormat = requested;
        compColor.blendingEnabled = YES;
        compColor.sourceRGBBlendFactor = compColor.sourceAlphaBlendFactor = MTLBlendFactorOne;
        compColor.destinationRGBBlendFactor = compColor.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        compositePipeline = [device newRenderPipelineStateWithDescriptor:compDesc error:&error];
        if (!compositePipeline) { fprintf(stderr,"[StormMetal] nuclear composite pipeline: %s\n",error.localizedDescription.UTF8String); return false; }
        format = requested;
        return true;
    }
  public:
    bool encode(id<MTLDevice> device,id<MTLCommandBuffer> command,id<MTLTexture> target,id<MTLTexture> depth,
                const simd_float4x4 &view,const simd_float4x4 &projection,simd_float3 worldOrigin,
                simd_float4 viewport,const float *center,float radius,float age,float seed,float pressureFront,float pressureLife,
                bool light=false,unsigned smokeSurface=0)
    {
        if (!device || !command || !target || !depth || !center || target.sampleCount != 1 ||
            depth.sampleCount != 1 || target.width != depth.width || target.height != depth.height ||
            !std::isfinite(radius) || radius <= 0.f || !std::isfinite(age) || age < 0.f || age >= std::max(9.f,pressureLife) ||
            !std::isfinite(seed) || !std::isfinite(pressureFront) || pressureFront < 0.f ||
            !std::isfinite(pressureLife) || pressureLife <= 0.f) return false;
        for (unsigned n=0;n<3;++n) if (!std::isfinite(center[n])) return false;
        PhonkNuclearUniforms uniform{};
        uniform.viewProjection = simd_mul(projection,view);
        const float determinant = simd_determinant(uniform.viewProjection);
        if (!std::isfinite(determinant) || std::abs(determinant)<1.e-12f) return false;
        uniform.inverseViewProjection = simd_inverse(uniform.viewProjection);
        uniform.eye = simd_inverse(view).columns[3];
        // One metre-based band owner feeds both the material and raster crop.
        uniform.eye.w = (8.f+std::min(age,8.f)*2.5f)/radius;
        uniform.sourceRadius = simd_make_float4(simd_make_float3(center[0],center[1],center[2])+worldOrigin,radius);
        // Water-adjacent condensation/refraction is decorative. Fade it
        // independently of the receiving event so almost-invisible air does
        // not keep copying the scene. The plume, sea height and game clock
        // still consume their original state.
        constexpr float waterOpticsLife = 1.75f;
        const float opticsLife = smokeSurface==1u ? std::min(pressureLife,waterOpticsLife) : pressureLife;
        uniform.params = {age,pressureFront/radius,light ? -opticsLife : opticsLife,seed};
        uniform.viewport = viewport;
        // The perspective projection passed here must match the attached depth.
        const bool reverseZ=projection.columns[3].z>0.f;
        uniform.depthConvention = {reverseZ?1.f:0.f,smokeSurface<=2?float(smokeSurface):0.f,0,0};
        if (viewport.z<=0.f || viewport.w<=0.f || !prepare(device,target.pixelFormat)) return false;
        float minX=viewport.x+viewport.z,minY=viewport.y+viewport.w,maxX=viewport.x,maxY=viewport.y;
        bool crossesNear=false;
        const float band=uniform.eye.w;
        const float horizontal=age<opticsLife?std::max(1.65f,pressureFront/radius+2.85f*band):1.65f;
        const float lowY=age<opticsLife?std::min(-.26f,-.15f*band):-.26f;
        const float highY=age<opticsLife?std::max(3.2f,3.05f*band):3.2f;
        for (float x:{-horizontal,horizontal}) for (float y:{lowY,highY}) for (float z:{-horizontal,horizontal})
        {
            const auto corner=uniform.sourceRadius.xyz+simd_make_float3(x,y,z)*radius;
            const auto clip=simd_mul(uniform.viewProjection,simd_make_float4(corner,1.f));
            if (clip.w<=1.e-5f || (reverseZ?clip.z>=clip.w:clip.z<=0.f)) { crossesNear=true; continue; }
            const float px=viewport.x+(clip.x/clip.w*.5f+.5f)*viewport.z;
            const float py=viewport.y+(.5f-clip.y/clip.w*.5f)*viewport.w;
            minX=std::min(minX,px);minY=std::min(minY,py);maxX=std::max(maxX,px);maxY=std::max(maxY,py);
        }
        if (crossesNear) {
            minX=viewport.x;minY=viewport.y;maxX=viewport.x+viewport.z;maxY=viewport.y+viewport.w;
        }
        const auto left=NSUInteger(std::clamp(std::floor(minX)-2.f,0.f,float(target.width)));
        const auto top=NSUInteger(std::clamp(std::floor(minY)-2.f,0.f,float(target.height)));
        const auto right=NSUInteger(std::clamp(std::ceil(maxX)+2.f,0.f,float(target.width)));
        const auto bottom=NSUInteger(std::clamp(std::ceil(maxY)+2.f,0.f,float(target.height)));
        if (right<=left || bottom<=top) return true;
        // Pressure is clear refracting air with condensation, so retain the
        // current scene rather than painting an opaque ring over its detail.
        if (age<opticsLife && !light) {
            if (!scene || scene.width!=target.width || scene.height!=target.height || scene.pixelFormat!=target.pixelFormat) {
                auto snapshot=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:target.pixelFormat
                    width:target.width height:target.height mipmapped:NO];
                snapshot.storageMode=MTLStorageModePrivate;snapshot.usage=MTLTextureUsageShaderRead;
                scene=[device newTextureWithDescriptor:snapshot];if(!scene)return false;
            }
            const auto padX=NSUInteger(std::ceil(0.013f*float(target.width)))+4u;
            const auto padY=NSUInteger(std::ceil(0.013f*float(target.height)))+4u;
            const auto copyLeft=left>padX?left-padX:NSUInteger(0);
            const auto copyTop=top>padY?top-padY:NSUInteger(0);
            const auto copyRight=std::min(target.width,right+padX);
            const auto copyBottom=std::min(target.height,bottom+padY);
            auto blit=[command blitCommandEncoder];if(!blit)return false;
            [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(copyLeft,copyTop,0)
                sourceSize:MTLSizeMake(copyRight-copyLeft,copyBottom-copyTop,1) toTexture:scene destinationSlice:0
                destinationLevel:0 destinationOrigin:MTLOriginMake(copyLeft,copyTop,0)];
            [blit endEncoding];
        }
        const NSUInteger hw = std::max<NSUInteger>(1, target.width / 2);
        const NSUInteger hh = std::max<NSUInteger>(1, target.height / 2);
        if (!halfTarget || halfTarget.width != hw || halfTarget.height != hh || halfTarget.pixelFormat != target.pixelFormat) {
            auto hDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:target.pixelFormat width:hw height:hh mipmapped:NO];
            hDesc.storageMode = MTLStorageModePrivate;
            hDesc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
            halfTarget = [device newTextureWithDescriptor:hDesc];
            if (!halfTarget) return false;
        }
        const float sx = float(hw) / float(target.width), sy = float(hh) / float(target.height);
        uniform.viewport = {viewport.x * sx, viewport.y * sy, std::max(1.f, viewport.z * sx), std::max(1.f, viewport.w * sy)};
        const auto hLeft = NSUInteger(std::clamp(std::floor(float(left) * sx) - 1.f, 0.f, float(hw)));
        const auto hTop = NSUInteger(std::clamp(std::floor(float(top) * sy) - 1.f, 0.f, float(hh)));
        const auto hRight = NSUInteger(std::clamp(std::ceil(float(right) * sx) + 1.f, 0.f, float(hw)));
        const auto hBottom = NSUInteger(std::clamp(std::ceil(float(bottom) * sy) + 1.f, 0.f, float(hh)));
        if (hRight <= hLeft || hBottom <= hTop) return true;
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=halfTarget;
        pass.colorAttachments[0].loadAction=MTLLoadActionClear;
        pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,0);
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        auto encoder=[command renderCommandEncoderWithDescriptor:pass];
        if (!encoder) return false;
        [encoder setRenderPipelineState:pipeline];
        [encoder setViewport:MTLViewport{uniform.viewport.x,uniform.viewport.y,uniform.viewport.z,uniform.viewport.w,0,1}];
        [encoder setScissorRect:MTLScissorRect{hLeft,hTop,hRight-hLeft,hBottom-hTop}];
        [encoder setFragmentBytes:&uniform length:sizeof(uniform) atIndex:0];
        [encoder setFragmentTexture:depth atIndex:0];
        [encoder setFragmentTexture:noise atIndex:1];
        [encoder setFragmentTexture:smokeSprite atIndex:2];
        [encoder setFragmentTexture:scene atIndex:3];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [encoder endEncoding];
        auto compPass = [MTLRenderPassDescriptor renderPassDescriptor];
        compPass.colorAttachments[0].texture = target;
        compPass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        compPass.colorAttachments[0].storeAction = MTLStoreActionStore;
        auto comp = [command renderCommandEncoderWithDescriptor:compPass];
        if (!comp) return false;
        [comp setRenderPipelineState:compositePipeline];
        [comp setViewport:MTLViewport{viewport.x,viewport.y,viewport.z,viewport.w,0,1}];
        [comp setScissorRect:MTLScissorRect{left,top,right-left,bottom-top}];
        [comp setFragmentTexture:halfTarget atIndex:0];
        [comp drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [comp endEncoding];
        return true;
    }
};
}
