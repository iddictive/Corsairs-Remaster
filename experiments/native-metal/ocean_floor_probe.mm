// clang++ -std=c++20 -O2 -fobjc-arc ocean_floor_probe.mm -framework Metal -framework Foundation
#import <Foundation/Foundation.h>
#include "ocean_floor.hpp"
#include <map>

using namespace storm_metal;

struct Headland {
    bool GetDepthFast(float x, float z, float *depth) {
        *depth = (x <= 0 && z <= 0) ? 0.f : -20.f;
        return true;
    }
};

// At a cell centre the two vertices of the shared diagonal have weight 1/2.
static auto collision(float centerX, float step) {
    struct V { float x,y,z; };
    std::vector<V> mesh;
    appendOceanFloorTriangles(mesh, centerX, 0.f, 144.f, step);
    std::map<std::pair<float, float>, float> samples;
    for (size_t i=0; i<mesh.size(); i+=6) {
        const auto &a = mesh[i], &b = mesh[i+1], &c = mesh[i+2];
        samples[{a.x,a.z}] = ((c.z == a.z ? b.y : a.y) + c.y) * .5f;
    }
    return samples;
}

int main() {
    @autoreleasepool {
        Headland shore;
        updateOceanCoast(&shore,0,0,1);
        float collisionDelta = 0;
        for (float step : {16.f,24.f}) {
            auto initial = collision(0,step);
            for (auto [cell,h] : collision(step,step))
                if (initial.contains(cell)) collisionDelta = std::max(collisionDelta,std::abs(h-initial.at(cell)));
        }
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        OceanFloorRenderer floor;
        auto queue = [device newCommandQueue];
        auto pso = floor.pipeline(device,1,MTLPixelFormatBGRA8Unorm,MTLPixelFormatDepth32Float);
        if (!pso) return 2;
        constexpr size_t n = 128;
        auto texture = [&](MTLPixelFormat fmt) {
            auto spec = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:n height:n mipmapped:NO];
            spec.usage = MTLTextureUsageRenderTarget;
            spec.storageMode = MTLStorageModePrivate;
            return [device newTextureWithDescriptor:spec];
        };
        auto color = texture(MTLPixelFormatBGRA8Unorm), depth = texture(MTLPixelFormatDepth32Float);
        auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = color;
        pass.depthAttachment.texture = depth;
        pass.depthAttachment.loadAction = MTLLoadActionClear;
        pass.depthAttachment.storeAction = MTLStoreActionStore;
        pass.depthAttachment.clearDepth = 1;
        auto render = [&](float x, float z, bool recenter = false) {
            auto &c = oceanCoastState();
            OceanFloorUniforms u{};
            // Orthographic depth view of the exact same 128m patch after recentering.
            u.viewProj.columns[0].x = u.viewProj.columns[2].y = 1.f/64.f;
            u.viewProj.columns[1].z = -1.f/128.f;
            u.viewProj.columns[3].w = 1;
            u.sunDirection = {0,1,0,1};
            u.gridSpec = {x,z,16,12};
            u.coastSpec = {c.originX,c.originZ,1.f/(c.kStep*c.kSize),1};
            auto cb = [queue commandBuffer];
            auto enc = [cb renderCommandEncoderWithDescriptor:pass];
            [enc setRenderPipelineState:pso];
            [enc setDepthStencilState:floor.depthState(false)];
            [enc setVertexBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [enc setVertexTexture:floor.syncCoastTexture(device) atIndex:0];
            [enc setVertexSamplerState:floor.coastSampler() atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:12*12*6];
            [enc endEncoding];
            auto read = [device newBufferWithLength:n*n*sizeof(float) options:MTLResourceStorageModeShared];
            auto copy = [cb blitCommandEncoder];
            [copy copyFromTexture:depth sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                      sourceSize:MTLSizeMake(n,n,1) toBuffer:read destinationOffset:0
                 destinationBytesPerRow:n*sizeof(float) destinationBytesPerImage:n*n*sizeof(float)];
            [copy endEncoding];
            if (recenter) {
                // First command buffer is still pending with the old coast origin.
                updateOceanCoast(&shore,1280,0,1);
                floor.syncCoastTexture(device);
            }
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.error) { NSLog(@"%@",cb.error); std::exit(2); }
            auto pixels = static_cast<float*>(read.contents);
            return std::vector<float>(pixels,pixels+n*n);
        };
        auto initial = render(-96,-96);
        float renderedDelta = 0;
        for (auto moved : {render(-80,-96),render(-96,-112),render(-96,-96,true),render(-96,-96)})
            for (size_t i=0;i<initial.size();++i)
                renderedDelta = std::max(renderedDelta,128.f*std::abs(initial[i]-moved[i]));
        auto corner = oceanFloorHeight(0,0);
        auto channel = oceanFloorHeight(40,0);
        printf("snap delta: collision %.4fm, Metal %.4fm; cliff %.2fm, channel %.2fm\n",
               collisionDelta,renderedDelta,corner,channel);
        return !(collisionDelta < .001f && renderedDelta < .001f && corner >= -3.f && corner < 0.f &&
                 channel < -14.f && oceanFloorHeight(-5000,-5000) < -35.f &&
                 *std::max_element(initial.begin(),initial.end()) < 1.f);
    }
}
