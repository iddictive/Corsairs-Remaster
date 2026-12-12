#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "fxaa.hpp"
#include "sea_lens.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

void need(bool value, const char *message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

struct Image {
    NSUInteger width = 0;
    NSUInteger height = 0;
    std::vector<uint8_t> pixels;

    Image(NSUInteger w, NSUInteger h) : width(w), height(h), pixels(w * h * 4) {}

    uint8_t *at(NSUInteger x, NSUInteger y) { return pixels.data() + (y * width + x) * 4; }
    const uint8_t *at(NSUInteger x, NSUInteger y) const {
        return pixels.data() + (y * width + x) * 4;
    }
};

id<MTLTexture> makeTexture(id<MTLDevice> device, NSUInteger width,
                            NSUInteger height, MTLPixelFormat format = MTLPixelFormatRGBA8Unorm) {
    MTLTextureDescriptor *descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                           width:width
                                                          height:height
                                                       mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    return [device newTextureWithDescriptor:descriptor];
}

void upload(id<MTLTexture> texture, const Image &image) {
    [texture replaceRegion:MTLRegionMake2D(0, 0, image.width, image.height)
               mipmapLevel:0
                 withBytes:image.pixels.data()
               bytesPerRow:image.width * 4];
}

Image download(id<MTLTexture> texture) {
    Image result(texture.width, texture.height);
    [texture getBytes:result.pixels.data()
          bytesPerRow:result.width * 4
           fromRegion:MTLRegionMake2D(0, 0, result.width, result.height)
          mipmapLevel:0];
    return result;
}

void wait(id<MTLCommandBuffer> command) {
    [command commit];
    [command waitUntilCompleted];
    need(command.status == MTLCommandBufferStatusCompleted, "FXAA command completed");
}

Image run(storm_metal::FXAAPass &pass, id<MTLCommandQueue> queue,
          id<MTLTexture> source, const Image &input, bool enabled) {
    id<MTLTexture> target = makeTexture(queue.device, source.width, source.height);
    need(target != nil, "target texture");
    upload(source, input);
    id<MTLCommandBuffer> command = [queue commandBuffer];
    need(pass.encode(command, source, target, enabled), "FXAA encode");
    wait(command);
    return download(target);
}

void copyHudColumn(id<MTLCommandQueue> queue, id<MTLTexture> destination,
                   uint8_t red, NSUInteger x) {
    const NSUInteger height = destination.height;
    Image hud(1, height);
    for (NSUInteger y = 0; y < height; ++y) {
        auto pixel = hud.at(0, y);
        pixel[0] = red;
        pixel[1] = red;
        pixel[2] = red;
        pixel[3] = 255;
    }
    id<MTLTexture> texture = makeTexture(queue.device, 1, height);
    need(texture != nil, "HUD texture");
    upload(texture, hud);
    id<MTLCommandBuffer> command = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
    need(blit != nil, "HUD blit encoder");
    [blit copyFromTexture:texture
              sourceSlice:0
              sourceLevel:0
             sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(1, height, 1)
                toTexture:destination
         destinationSlice:0
         destinationLevel:0
        destinationOrigin:MTLOriginMake(x, 0, 0)];
    [blit endEncoding];
    wait(command);
}

// An illuminated sky, a dark sail to the right of the sun, and one hot
// reflection over a dark deck. Compare final pixels, not pipeline presence.
void verifySeaLens(id<MTLCommandQueue> queue) {
    constexpr unsigned w = 257, h = 129;
    storm_metal::FXAAPass pass;
    storm_metal::SeaLens lens;
    need(pass.initialize(queue.device, MTLPixelFormatBGRA8Unorm), "sea resolve");
    auto scene = makeTexture(queue.device, w, h, MTLPixelFormatRGBA16Float);
    auto target = makeTexture(queue.device, w, h, MTLPixelFormatBGRA8Unorm);
    auto depth = makeTexture(queue.device, w, h, MTLPixelFormatDepth32Float);
    std::vector<_Float16> rgb(w*h*4);
    std::vector<float> z(w*h);
    auto render = [&](bool shafts, bool bloom, bool reverse, bool covered) {
        for (unsigned y=0; y<h; ++y) for (unsigned x=0; x<w; ++x) {
            bool clear = y<96 && !(x>134 && x<155 && y>55 && y<74) &&
                         !(covered && x>116 && x<141 && y>52 && y<77);
            int i = int(y*w+x);
            z[i] = clear ? (reverse ? 0.f : 1.f) : .5f;
            float c = clear ? .75f : (x>115 && x<140 && y>104 && y<119 ? 2.f : .1f);
            rgb[4*i]=rgb[4*i+1]=rgb[4*i+2]=c;
            rgb[4*i+3]=.5f;
        }
        [scene replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:rgb.data() bytesPerRow:w*8];
        [depth replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:z.data() bytesPerRow:w*4];
        auto command = [queue commandBuffer];
        auto u = storm_metal::SeaLensInput::make({.5f,.5f,1,0},{1,.8f,.6f},1,0,2,bloom,shafts);
        auto light = lens.encode(command,scene,depth,u,reverse);
        need(bool(light)==(shafts||bloom), "optional sea lighting");
        need(pass.encode(command,scene,target,false,2,true,light), "sea composite");
        wait(command);
        return download(target);
    };
    const auto off=render(false,false,false,false);
    const auto rays=render(true,false,false,false);
    const auto hidden=render(true,false,false,true);
    const auto glow=render(false,true,false,false);
    need(rays.pixels==render(true,false,true,false).pixels, "sea optics depth convention");
    auto change=[&](const Image& image, int x, int y) {
        const auto p=image.at(x,y);
        need(p[3]==off.at(x,y)[3], "lens preserves alpha");
        return int(p[2])-off.at(x,y)[2];
    };
    need(change(rays,92,64)>change(rays,164,64) && change(rays,92,64)>0, "sail interrupts sunlight");
    need(change(hidden,92,64)==0, "fully occluded sun");
    need(change(glow,112,112)>0 && change(glow,20,112)==0, "bounded specular bloom");
}

void verifySeaAdaptation(id<MTLCommandQueue> queue) {
    storm_metal::FXAAPass pass;
    need(pass.initialize(queue.device, MTLPixelFormatBGRA8Unorm), "meter output");
    constexpr int w=64;
    auto scene=makeTexture(queue.device,w,w,MTLPixelFormatRGBA16Float);
    auto out=makeTexture(queue.device,w,w,MTLPixelFormatBGRA8Unorm);
    std::vector<simd_half4> pixels(w*w);
    auto run=[&](int hz,bool aa) {
        storm_metal::SeaLens lens;
        uint64_t frame=0;
        auto now=std::chrono::steady_clock::now();
        auto render=[&](float key,int count,float night) {
            std::fill(pixels.begin(),pixels.end(),simd_make_half4(key,key,key,.5f));
            for(int y=30;y<34;y++)for(int x=30;x<34;x++)
                pixels[y*w+x]=simd_make_half4(.07f,.07f,.07f,.5f);
            pixels[0]=simd_make_half4(0,0,0,.5f);
            pixels[1]=simd_make_half4(2,1,.5f,.5f);
            [scene replaceRegion:MTLRegionMake2D(0,0,w,w) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:w*8];
            auto cmd=[queue commandBuffer];
            id<MTLBuffer> gain=nil;
            for(int i=0;i<count;++i) {
                now+=std::chrono::nanoseconds(1000000000/hz);
                gain=lens.adapt(cmd,scene,night,++frame,now);
            }
            need(bool(gain)==(night>0.f),"night meter only");
            need(pass.encode(cmd,scene,out,aa,2,true,nil,gain),"adapted composite");
            wait(cmd);
            auto image=download(out);
            need(image.at(32,32)[3]==128,"preserve scene alpha");
            if(!aa)need(image.at(0,0)[2]==0 && image.at(1,0)[2]>225,"black and lamp core");
            return int(image.at(32,32)[1]);
        };
        int base=render(.025f,1,1), adapted=render(.025f,3*hz,1);
        int flash=render(.5f,1,1), bright=render(.5f,hz,1);
        need(adapted>base+3 && adapted<base*1.55f,"recover night detail, not daylight");
        need(flash>bright && flash<=adapted && bright<=base+1,"smooth flash recovery");
        need(render(.025f,hz,0)==base,"day remains authored");
        need(render(.025f,1,1)==base,"stale history is discarded");
        return adapted;
    };
    need(std::abs(run(10,false)-run(60,true))<=1,"same adaptation time with and without AA");
}

void verifySceneRange(id<MTLCommandQueue> queue) {
    storm_metal::FXAAPass pass;
    need(pass.initialize(queue.device, MTLPixelFormatBGRA8Unorm), "display output");
    auto scene = makeTexture(queue.device, 4, 1, MTLPixelFormatRGBA16Float);
    auto display = makeTexture(queue.device, 4, 1, MTLPixelFormatBGRA8Unorm);
    const _Float16 ramp[][4] = {{0,0,0,0}, {1,.5,0,.25}, {2,1,0,.5}, {3,1.5,0,1}};
    [scene replaceRegion:MTLRegionMake2D(0,0,4,1) mipmapLevel:0 withBytes:ramp bytesPerRow:sizeof(ramp)];
    auto command = [queue commandBuffer];
    need(pass.encode(command, scene, display, false, 0, true), "HDR resolve without FXAA");
    wait(command);
    auto mapped = download(display);
    int last = -1;
    for (int i = 0; i < 4; ++i) {
        auto p = mapped.at(i, 0);
        need(p[2] > last && p[0] == 0 && std::abs(p[2] - 2*p[1]) <= 1, "highlight steps and hue");
        need(p[3] == std::lround(255.f*ramp[i][3]), "tone curve never modifies alpha");
        last = p[2];
    }
    command = [queue commandBuffer];
    need(pass.encode(command, display, scene, false) && pass.encode(command, scene, display, false),
         "seed and resolve an unlit scene");
    wait(command);
    need(download(display).pixels == mapped.pixels, "no second grade on unlit pixels");
}

} // namespace

int main() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        need(device != nil, "Metal device");
        id<MTLCommandQueue> queue = [device newCommandQueue];
        need(queue != nil, "Metal command queue");
        verifySceneRange(queue);
        verifySeaLens(queue);
        verifySeaAdaptation(queue);

        NSError *error = nil;
        storm_metal::FXAAPass pass;
        need(pass.initialize(device, MTLPixelFormatRGBA8Unorm, &error),
             error ? error.localizedDescription.UTF8String : "FXAA pipeline");

        constexpr NSUInteger W = 128;
        constexpr NSUInteger H = 96;
        id<MTLTexture> source = makeTexture(device, W, H);
        need(source != nil, "scene source texture");

        // Off is a copy of the private snapshot.  Its bytes, including alpha,
        // must remain exactly the authored scene.
        Image flat(W, H);
        for (NSUInteger y = 0; y < H; ++y)
            for (NSUInteger x = 0; x < W; ++x) {
                auto p = flat.at(x, y);
                p[0] = 91;
                p[1] = 112;
                p[2] = 137;
                p[3] = static_cast<uint8_t>((x * 17 + y * 11) & 255);
        }
        Image off = run(pass, queue, source, flat, false);
        need(off.pixels == flat.pixels, "Off is pixel-identical to the scene snapshot");
        Image flatOutput = run(pass, queue, source, flat, true);
        need(flatOutput.pixels == flat.pixels,
             "flat material takes the exact FXAA early exit");

        // The absolute floor rejects both a flat surface and a low-contrast
        // gradient before any diagonal samples are reconstructed.
        Image lowContrast(W, H);
        for (NSUInteger y = 0; y < H; ++y)
            for (NSUInteger x = 0; x < W; ++x) {
                auto p = lowContrast.at(x, y);
                const uint8_t value = static_cast<uint8_t>(120 + ((x + y) & 3));
                p[0] = value;
                p[1] = static_cast<uint8_t>(value + 1);
                p[2] = static_cast<uint8_t>(value + 2);
                p[3] = static_cast<uint8_t>((x * 13 + y * 7) & 255);
            }
        Image lowContrastOutput = run(pass, queue, source, lowContrast, true);
        need(lowContrastOutput.pixels == lowContrast.pixels,
             "flat and low-contrast material takes the exact early exit");

        // A one-pixel stair-step diagonal is the nearest meaningful negative
        // for an edge pass.  FXAA should create bounded intermediate coverage,
        // proving that the luma direction is reconstructed on the GPU.
        auto makeDiagonal = [=](bool descending) {
            Image result(W, H);
            for (NSUInteger y = 0; y < H; ++y)
                for (NSUInteger x = 0; x < W; ++x) {
                    auto p = result.at(x, y);
                    const float line = descending
                        ? static_cast<float>(W - 1 - x) * float(H - 1) / float(W - 1)
                        : static_cast<float>(x) * float(H - 1) / float(W - 1);
                    const bool white = std::abs(static_cast<float>(y) - line) < .62f;
                    p[0] = p[1] = p[2] = white ? 255 : 0;
                    p[3] = static_cast<uint8_t>((x + y * 3) & 255);
                }
            return result;
        };
        Image diagonal = makeDiagonal(false);
        Image diagonalOutput = run(pass, queue, source, diagonal, true);
        size_t partial = 0;
        for (NSUInteger y = 1; y + 1 < H; ++y)
            for (NSUInteger x = 1; x + 1 < W; ++x) {
                const uint8_t value = diagonalOutput.at(x, y)[0];
                if (value > 0 && value < 255) ++partial;
            }
        need(partial > W / 2, "diagonal aliasing receives bounded FXAA reconstruction");

        // The mirrored diagonal must produce the mirrored RGB response.  This
        // catches a one-sided reconstruction offset even when it creates many
        // partial pixels and therefore passes a weaker aliasing-only check.
        Image opposite = makeDiagonal(true);
        Image oppositeOutput = run(pass, queue, source, opposite, true);
        for (NSUInteger y = 1; y + 1 < H; ++y)
            for (NSUInteger x = 1; x + 1 < W; ++x) {
                const auto *left = diagonalOutput.at(x, y);
                const auto *right = oppositeOutput.at(W - 1 - x, y);
                for (unsigned channel = 0; channel < 3; ++channel)
                    need(std::abs(int(left[channel]) - int(right[channel])) <= 2,
                         "opposite diagonal receives a symmetric FXAA response");
            }

        // Alpha is never filtered or used as a coverage substitute: it is the
        // center pixel's alpha, even where RGB is reconstructed.
        for (NSUInteger y = 0; y < H; ++y)
            for (NSUInteger x = 0; x < W; ++x)
                need(diagonalOutput.at(x, y)[3] == diagonal.at(x, y)[3],
                     "FXAA preserves source alpha exactly");

        // Simulate the real ordering: FXAA finishes the scene, then a HUD
        // column is copied into the destination.  The one-pixel HUD edge stays
        // sharp because the pass has already ended before HUD composition.
        id<MTLTexture> hudScene = makeTexture(device, W, H);
        id<MTLTexture> hudTarget = makeTexture(device, W, H);
        need(hudScene && hudTarget, "HUD ordering textures");
        Image black(W, H);
        upload(hudScene, black);
        id<MTLCommandBuffer> sceneCommand = [queue commandBuffer];
        need(pass.encode(sceneCommand, hudScene, hudTarget, true),
             "scene FXAA before HUD");
        wait(sceneCommand);
        copyHudColumn(queue, hudTarget, 255, W / 2);
        Image hudOutput = download(hudTarget);
        for (NSUInteger y = 0; y < H; ++y) {
            const auto pixel = hudOutput.at(W / 2, y);
            need(pixel[0] == 255 && pixel[1] == 255 && pixel[2] == 255 &&
                     pixel[3] == 255,
                 "HUD edge remains sharp after scene FXAA");
        }

        // The pipeline has no size-specialized state.  Reusing it after a
        // reset-sized texture exercises the same path the backend uses when
        // its resize-aware scene snapshot is recreated.
        constexpr NSUInteger RW = 73;
        constexpr NSUInteger RH = 41;
        id<MTLTexture> resizedSource = makeTexture(device, RW, RH);
        id<MTLTexture> resizedTarget = makeTexture(device, RW, RH);
        need(resizedSource && resizedTarget, "resize/reset textures");
        Image resized(RW, RH);
        for (NSUInteger y = 0; y < RH; ++y)
            for (NSUInteger x = 0; x < RW; ++x) {
                auto p = resized.at(x, y);
                p[0] = static_cast<uint8_t>((x * 5) & 255);
                p[1] = static_cast<uint8_t>((y * 7) & 255);
                p[2] = 31;
                p[3] = 255;
            }
        upload(resizedSource, resized);
        id<MTLCommandBuffer> resizeCommand = [queue commandBuffer];
        need(pass.encode(resizeCommand, resizedSource, resizedTarget, true),
             "FXAA survives resized scene snapshot");
        wait(resizeCommand);
        Image resizedOutput = download(resizedTarget);
        need(resizedOutput.width == RW && resizedOutput.height == RH,
             "resized output keeps reset dimensions");
        need(resizedOutput.pixels != std::vector<uint8_t>(RW * RH * 4, 0),
             "resized FXAA output is written");

        std::printf("PASS: GPU FXAA diagonal reconstruction (%zu partial pixels), "
                     "flat/low-contrast early exit, exact Off copy, alpha, HUD sharpness, resize/reset\n",
                     partial);
    }
}
