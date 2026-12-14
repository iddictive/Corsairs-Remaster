#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <simd/simd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "sea_geomorph.h"
#include "sea_shaders.hpp"
#include "sea_ship_wake.hpp"
#include "sea_swell.hpp"
#include "sky_fog.hpp"

namespace {

struct SeaVertexHost {
    float x, y, z;
    float nx, ny, nz;
    float tu, tv;
    float eventMaterial[5];
    float ordinaryHeight, ordinaryActive;
    float wakeTurbulence;
};
static_assert(sizeof(SeaVertexHost) == 64);

simd_float4x4 makePerspForward(float fovY, float aspect, float zn, float zf) {
    float ys = 1.f / std::tan(fovY * 0.5f);
    float xs = ys / aspect;
    float zs = zf / (zf - zn);
    simd_float4x4 m{};
    m.columns[0] = {xs, 0, 0, 0};
    m.columns[1] = {0, ys, 0, 0};
    m.columns[2] = {0, 0, zs, 1};
    m.columns[3] = {0, 0, -zn * zs, 0};
    return m;
}

simd_float4x4 makeLookAtLH(simd_float3 eye, simd_float3 target, simd_float3 up) {
    simd_float3 f = simd_normalize(target - eye);
    simd_float3 r = simd_normalize(simd_cross(up, f));
    simd_float3 u = simd_cross(f, r);
    simd_float4x4 m = matrix_identity_float4x4;
    m.columns[0] = {r.x, u.x, f.x, 0};
    m.columns[1] = {r.y, u.y, f.y, 0};
    m.columns[2] = {r.z, u.z, f.z, 0};
    m.columns[3] = {-simd_dot(r, eye), -simd_dot(u, eye), -simd_dot(f, eye), 1};
    return m;
}

void initBaseUniforms(SeaUniform& u, int W, int H, simd_float3 camPos, simd_float3 targetPos) {
    std::memset(&u, 0, sizeof(u));
    u.stride = 64;
    u.fogEnabled = 1;
    u.bumpIsVolume = 1;
    u.fogColor = {0.45f, 0.58f, 0.72f, 1.f};
    u.bump1 = {0.08f, 0, 0, 0.08f};
    u.bump3 = {0.05f, 0, 0, 0.05f};
    u.viewport = {0, 0, float(W), float(H)};
    u.sceneSize = {float(W), float(H), 1.f / W, 1.f / H};
    u.depthRefractionEnabled = 1;
    u.sceneReverseZ = 0;
    u.cameraMedium = 0;

    simd_float4x4 proj = makePerspForward(1.0f, float(W) / float(H), 0.5f, 4000.f);
    simd_float4x4 view = makeLookAtLH(camPos, targetPos, simd_make_float3(0.f, 1.f, 0.f));
    simd_float4x4 wvp = simd_mul(proj, view);
    simd_float4x4 wvpT = simd_transpose(wvp);
    u.projection = proj;
    u.inverseProjection = simd_inverse(proj);
    u.viewMatrix = view;
    for (int i = 0; i < 4; ++i) u.vc[24 + i] = wvpT.columns[i];

    u.vc[0] = {0.f, 1.f, 0.5f, -0.04f};
    u.vc[1] = {2.f, -1.f, 0.000366f, 0.0002f};
    u.vc[2] = {0.1f, 0.25f, 0.5f, 1.f};
    u.vc[3] = {3.0f, 0.35f, 0.4f, 6.0f};
    u.vc[23] = {camPos.x, camPos.y, camPos.z, 1.f};
    u.vc[28] = {1.f, 0.f, 0.f, 1.f};
    u.vc[29] = {0.04f, 0.20f, 0.32f, 1.f};
    u.vc[30] = {0.6f, 0.75f, 0.9f, 1.f};
    u.vc[33] = {1.f, 0.f, 0.f, 1.f};
    u.vc[34] = {0.5f, 1.f, 0.5f, 1.f};
    u.vc[36] = {1.f, 0.f, 0.f, 1.f};
    u.vc[37] = {0.f, 1.f, 0.f, 1.f};
    u.vc[38] = {0.f, 0.f, 1.f, 1.f};
    u.vc[58] = {0.f, 1.f, 0.f, 1.f};

    u.vc[224] = {1.5f, 1.2f, -0.9f, 1.7f};
    u.vc[225] = {1.f, 1.8f, 1.f, 0.f};
    u.vc[226] = {0.6f, 1.5f, 1.8f, 1.4f};
    u.vc[240] = {1.f, 0.f, 0.f, 0.f};
    u.vc[243] = {0.f, 0.f, 0.f, 1.f};
    u.vc[247] = {1.f, 1.8f, 0.f, 1.f};
    u.vc[248] = {0.08f, 1.f, 0.4f, 0.f};

    u.waterIrradiance = {0.65f, 0.72f, 0.80f, 1.f};
    u.weatherWater = {0.05f, 0.22f, 0.34f, 0.85f};
    u.weatherFoam = {0.82f, 0.86f, 0.90f, 1.f};
    u.solarSpectrum = {1.f, 0.96f, 0.88f, 1.f};
    u.pc[31] = {0.3f, 0.35f, 0.887f, 0.8f};
    u.seaOpticsParams = {10.f, 0.45f, 0.20f, 1.f};
}

int runCpuInvariants() {
    int failures = 0;

    // 1. SeaMorphGrid seam convergence l=4..18 up to 100 km & monotonic effectiveStep
    {
        const float gridStep = 0.081f;
        const float lodScale = 0.399f;
        const float fBlockSize = 32768.0f * gridStep;
        double maxSeamGap = 0.0;
        int seamViolations = 0;
        int monoViolations = 0;

        for (double rawBase : {0.0, 10000.0, 50000.0, 100000.0, -75000.0}) {
            const double baseCoord = std::floor(rawBase / fBlockSize) * fBlockSize;
            const float camX = float(rawBase);
            const float camZ = float(rawBase);
            for (int l = 4; l <= 14; ++l) {
                const double coarseStep = double(gridStep) * std::ldexp(1.0, l + 1);
                for (int k = 1; k <= 20; ++k) {
                    const float vx0 = float(baseCoord + coarseStep * k);
                    const float vz0 = float(baseCoord);
                    float xA = vx0, zA = vz0, xB = vx0, zB = vz0;
                    SeaMorphGrid(xA, zA, camX, 15.f, camZ, l, gridStep, lodScale);
                    SeaMorphGrid(xB, zB, camX, 15.f, camZ, l + 1, gridStep, lodScale);
                    double gap = std::hypot(double(xA) - double(xB), double(zA) - double(zB));
                    maxSeamGap = std::max(maxSeamGap, gap);
                    if (gap > std::max(1e-4, std::abs(baseCoord) * 2e-6)) ++seamViolations;
                }
            }
            for (int l = 15; l <= 18; ++l) {
                const double coarseStep = double(gridStep) * std::ldexp(1.0, l + 1);
                const double alignedBase = std::floor(rawBase / coarseStep) * coarseStep;
                const float vx0 = float(alignedBase + coarseStep * 2.0);
                const float vz0 = float(alignedBase);
                float xA = vx0, zA = vz0, xB = vx0, zB = vz0;
                SeaMorphGrid(xA, zA, camX, 15.f, camZ, l, gridStep, lodScale);
                SeaMorphGrid(xB, zB, camX, 15.f, camZ, l + 1, gridStep, lodScale);
                double gap = std::hypot(double(xA) - double(xB), double(zA) - double(zB));
                maxSeamGap = std::max(maxSeamGap, gap);
                if (gap > std::max(1e-4, std::abs(alignedBase) * 2e-6)) ++seamViolations;
            }
            float prevEff = 0.f;
            for (int d = 0; d <= 5000; d += 5) {
                float x = camX + float(d), z = camZ, eff = 0.f;
                SeaMorphGrid(x, z, camX, 10.f, camZ, 4, gridStep, lodScale, &eff);
                if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(eff) || eff + 1e-5f < prevEff) {
                    ++monoViolations;
                }
                prevEff = eff;
            }
        }
        float gx = 100.f, gz = 200.f, geff = 99.f;
        SeaMorphGrid(gx, gz, 0.f, 0.f, 0.f, 4, 0.f, 0.4f, &geff);
        if (geff != 0.f || gx != 100.f) ++failures;
        if (seamViolations || monoViolations) {
            std::printf("FAIL SeaMorphGrid: maxGap=%.6f seamViolations=%d monoViolations=%d\n",
                        maxSeamGap, seamViolations, monoViolations);
            failures += seamViolations + monoViolations;
        } else {
            std::printf("PASS SeaMorphGrid l=4..18 (0..100km): maxSeamGap=%.6f\n", maxSeamGap);
        }
    }

    // 2. SeaShipWake bounds [0,1], recenter(), clear(), taper, NaN/Inf resilience
    {
        SeaShipWake wake;
        const float inf = std::numeric_limits<float>::infinity();
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        std::vector<SeaShipWake::Source> sources = {
            {100.f, 100.f, 1.f, 0.f, 60.f, 14.f, 12.f, 0.2f, -0.1f},
            {200.f, 150.f, 0.f, 1.f, 50.f, 12.f, 0.f, 0.f, 0.f},
            {260.f, 150.f, 0.6f, 0.8f, 50.f, 12.f, -25.f, 0.f, 0.f},
            {320.f, 200.f, 1.f, 0.f, 70.f, 16.f, 5000.f, 0.5f, 0.5f},
            {qnan, 100.f, 1.f, 0.f, 50.f, 12.f, 10.f, 0.f, 0.f},
            {100.f, 100.f, 1.f, 0.f, 50.f, 12.f, inf, 0.f, 0.f},
        };
        for (int step = 0; step < 60; ++step) wake.advance(1.f / 60.f, 150.f, 150.f, sources);
        if (!wake.snapshot) {
            std::printf("FAIL SeaShipWake snapshot null\n");
            ++failures;
        } else {
            float minT = 1e9f, maxT = -1e9f;
            int nonFinite = 0;
            for (size_t i = 0; i < wake.snapshot->turb.size(); ++i) {
                float t = wake.snapshot->turb[i], h = wake.snapshot->h[i];
                if (!std::isfinite(t) || !std::isfinite(h)) ++nonFinite;
                minT = std::min(minT, t);
                maxT = std::max(maxT, t);
            }
            float ox = float(wake.snapshot->ox) * SeaShipWake::DX;
            float oz = float(wake.snapshot->oz) * SeaShipWake::DX;
            auto sEdge = wake.snapshot->sample(ox + 1.0f * SeaShipWake::DX, oz + 128.f * SeaShipWake::DX);
            auto sOOB = wake.snapshot->sample(ox - 10.f, oz - 10.f);
            if (nonFinite || minT < 0.f || maxT > 1.f || sEdge.h != 0.f || sEdge.turbulence != 0.f ||
                sOOB.h != 0.f || sOOB.turbulence != 0.f) {
                std::printf("FAIL SeaShipWake bounds/taper: min=%.4f max=%.4f nonFinite=%d\n", minT, maxT, nonFinite);
                ++failures;
            } else {
                std::printf("PASS SeaShipWake bounds/taper/NaN-resilience: turb=[%.4f, %.4f]\n", minT, maxT);
            }
        }
        SeaShipWake w2;
        w2.recenter(0.f, 0.f);
        int ix0 = 100 - w2.ox, iz0 = 100 - w2.oz;
        w2.cur[iz0 * SeaShipWake::N + ix0] = 0.77f;
        w2.turb[iz0 * SeaShipWake::N + ix0] = 0.42f;
        w2.recenter(80.f, 80.f);
        int ix1 = 100 - w2.ox, iz1 = 100 - w2.oz;
        if (std::abs(w2.cur[iz1 * SeaShipWake::N + ix1] - 0.77f) > 1e-6f ||
            std::abs(w2.turb[iz1 * SeaShipWake::N + ix1] - 0.42f) > 1e-6f) {
            std::printf("FAIL SeaShipWake recenter alignment\n");
            ++failures;
        }
        w2.clear();
        if (SeaShipWake::maxAbs(w2.turb) != 0.f || w2.snapshot != nullptr || w2.positioned) {
            std::printf("FAIL SeaShipWake clear()\n");
            ++failures;
        }
    }

    // 3. Swell (0.5 + 0.5*cos)^1.5 bounds & mean
    {
        SeaSwell swell;
        struct Slope { float x, y, z; };
        double sum = 0.0;
        const int M = 100000;
        for (int i = 0; i < M; ++i) {
            double phi = (2.0 * M_PI * i) / M;
            double u = std::max(0.0, 0.5 + 0.5 * std::cos(phi));
            sum += u * std::sqrt(u);
        }
        double meanErr = std::abs(sum / M - SeaSwell::mean);
        int outOfBounds = 0;
        for (float totalRange : {0.5f, 2.0f, 10.0f, 73.0f}) {
            for (float hFrac : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
                for (float effStep : {0.f, 1.f, 10.f, 30.f, 60.f, 120.f, 200.f}) {
                    for (int p = 0; p < 16; ++p) {
                        const float x = 13.f * p, z = 57.f - p;
                        const float base = totalRange * hFrac;
                        auto heightAt = [&](float px, float pz) {
                            float h = base;
                            swell.blend(px, pz, effStep, totalRange, h, static_cast<Slope *>(nullptr));
                            return h;
                        };
                        const float h = heightAt(x,z);
                        swell.turn(std::sin(p*.7f), std::cos(p*.7f), x, z);
                        float mesh = base;
                        Slope n{0,1,0};
                        swell.blend(x, z, effStep, totalRange, mesh, &n);
                        const float dx = (heightAt(x+.1f,z)-heightAt(x-.1f,z))*5.f;
                        const float dz = (heightAt(x,z+.1f)-heightAt(x,z-.1f))*5.f;
                        if (!(std::abs(mesh-h)<.0001f && std::abs(dx+n.x)<.0002f && std::abs(dz+n.z)<.0002f))
                            ++outOfBounds;
                        swell.advance(.16f);
                        if (!std::isfinite(h) || h < -1e-6f || h > totalRange + 1e-5f) ++outOfBounds;
                    }
                }
            }
        }
        if (meanErr > 1e-5 || outOfBounds > 0) {
            std::printf("FAIL Swell synthesis: meanErr=%.2e outOfBounds=%d\n", meanErr, outOfBounds);
            failures += outOfBounds + (meanErr > 1e-5 ? 1 : 0);
        } else {
            std::printf("PASS Swell synthesis: meanErr=%.2e outOfBounds=0\n", meanErr);
        }
    }

    return failures;
}

int runMetalInvariants() {
    int failures = 0;
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    if (!dev) {
        std::printf("FAIL no Metal device available\n");
        return 1;
    }

    NSError* error = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:seaShaderSource] options:nil error:&error];
    if (!lib) {
        std::printf("FAIL Metal shader compile: %s\n", error ? error.localizedDescription.UTF8String : "unknown");
        return 1;
    }

    const char* vsNames[] = {"sea2_vs", "seasun_vs", "seafoam_vs", "sea3_vs"};
    for (const char* n : vsNames) {
        if (![lib newFunctionWithName:[NSString stringWithUTF8String:n]]) {
            std::printf("FAIL missing VS %s\n", n);
            ++failures;
        }
    }
    const char* fsNames[] = {
        "sea_identity_fs", "sea2_fs", "sea2_fs_aim", "seasun_fs", "seafoam_fs",
        "seafoam_modern_fs", "sea3_fs", "sea3_fs_aim",
        "sea2_modern_fs", "sea2_modern_fs_aim", "seasun_modern_fs",
        "sea3_modern_fs", "sea3_modern_fs_aim",
        "seafoam_modern_fs_skyfog", "sea2_modern_fs_skyfog", "sea2_modern_fs_skyfog_aim",
        "seasun_modern_fs_skyfog", "sea3_modern_fs_skyfog", "sea3_modern_fs_skyfog_aim"
    };
    for (const char* n : fsNames) {
        id<MTLFunction> fn = [lib newFunctionWithName:[NSString stringWithUTF8String:n]];
        bool isAim = strstr(n, "_aim") != nullptr || strcmp(n, "sea_identity_fs") == 0;
        bool isSea3 = strncmp(n, "sea3", 4) == 0;
        bool isSun = strncmp(n, "seasun", 6) == 0;
        bool isFoam = strncmp(n, "seafoam", 7) == 0;
        const char* vsName = isSea3 ? "sea3_vs" : isSun ? "seasun_vs" : isFoam ? "seafoam_vs" : "sea2_vs";
        MTLRenderPipelineDescriptor* desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = [lib newFunctionWithName:[NSString stringWithUTF8String:vsName]];
        desc.fragmentFunction = fn;
        desc.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
        if (isAim) {
            desc.colorAttachments[1].pixelFormat = MTLPixelFormatR32Float;
            desc.colorAttachments[2].pixelFormat = MTLPixelFormatRG32Uint;
            desc.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        }
        NSError* pErr = nil;
        if (!fn || ![dev newRenderPipelineStateWithDescriptor:desc error:&pErr]) {
            std::printf("FAIL PSO %s: %s\n", n, pErr ? pErr.localizedDescription.UTF8String : "missing");
            ++failures;
        }
    }
    if (![dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"sea_reflection_depth"] error:nil]) {
        std::printf("FAIL compute sea_reflection_depth\n");
        ++failures;
    }
    std::printf("PASS Metal compile/link 4-VS + 19-FS + sea_reflection_depth (failures=%d)\n", failures);

    // Helper library to test modernSeaShortSlope directly in fragment shader
    NSString* slopeSrc = [NSString stringWithFormat:@"%s\n%@", seaShaderSource, @R"MSL(
fragment float4 probe_short_slope_fs(SeaO o [[stage_in]],
                                     constant SeaU& u [[buffer(1)]],
                                     texture3d<float> bump [[texture(8)]],
                                     sampler s [[sampler(0)]]) {
    SeaFootprint fp = modernSeaFootprint(o.worldXZ);
    float2 sl = modernSeaShortSlope(o, u, bump, s, 1.0f, fp);
    return float4(sl, 0.f, 1.f);
}
fragment float4 probe_ripple_fs(SeaO o [[stage_in]], constant SeaU& u [[buffer(1)]],
    texture2d<float> flat [[texture(0)]],texture3d<float> bump [[texture(8)]],sampler s [[sampler(0)]]) {
    SeaFootprint fp=modernSeaFootprint(o.worldXZ);
    float envelope=modernSeaRippleEnvelope(o,u,fp);
    float2 slope=modernSeaWindSlope(o,u,envelope,fp);
    SeaBumpSamples atlas=modernSeaBumps(o,u,flat,bump,s);
    return float4(slope,atlas.coarse.rb);
}
)MSL"];
    NSError* sErr = nil;
    id<MTLLibrary> slopeLib = [dev newLibraryWithSource:slopeSrc options:nil error:&sErr];
    if (!slopeLib) {
        std::printf("FAIL slopeLib compile: %s\n", sErr ? sErr.localizedDescription.UTF8String : "unknown");
        return 1;
    }

    const int W = 64, H = 64;
    auto rtDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:W height:H mipmapped:NO];
    rtDesc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> rtTex = [dev newTextureWithDescriptor:rtDesc];

    id<MTLTexture> flatTex = [dev newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:16 height:16 mipmapped:NO]];
    {
        std::vector<uint8_t> buf(16 * 16 * 4);
        for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
            int i = (y * 16 + x) * 4;
            uint8_t v = uint8_t(128 + 90 * std::sin(x * 0.8f) * std::cos(y * 0.8f));
            buf[i] = v; buf[i+1] = v; buf[i+2] = v; buf[i+3] = v;
        }
        [flatTex replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 withBytes:buf.data() bytesPerRow:16*4];
    }

    auto d3 = [MTLTextureDescriptor new];
    d3.textureType = MTLTextureType3D;
    d3.pixelFormat = MTLPixelFormatRGBA8Unorm;
    d3.width = 16; d3.height = 16; d3.depth = 16;
    id<MTLTexture> bumpVol = [dev newTextureWithDescriptor:d3];
    {
        std::vector<uint8_t> buf(16 * 16 * 16 * 4);
        for (int z = 0; z < 16; ++z) for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
            int i = ((z * 16 + y) * 16 + x) * 4;
            float sx = 0.45f * std::sin(x * 0.7854f + y * 0.3927f + z * 0.3927f);
            float sz = 0.45f * std::cos(y * 0.7854f - x * 0.3927f + z * 0.3927f);
            float sy = std::sqrt(std::max(0.01f, 1.f - sx*sx - sz*sz));
            buf[i+0] = uint8_t((sx * 0.5f + 0.5f) * 255.f);
            buf[i+1] = uint8_t((sy * 0.5f + 0.5f) * 255.f);
            buf[i+2] = uint8_t((sz * 0.5f + 0.5f) * 255.f);
            buf[i+3] = uint8_t(128 + 90 * std::sin(x * 0.7f + y * 0.7f));
        }
        [bumpVol replaceRegion:MTLRegionMake3D(0, 0, 0, 16, 16, 16) mipmapLevel:0 slice:0 withBytes:buf.data() bytesPerRow:16*4 bytesPerImage:16*16*4];
    }

    auto makeCube = [&](uint8_t r, uint8_t g, uint8_t b) {
        auto c = [dev newTextureWithDescriptor:[MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm size:16 mipmapped:NO]];
        std::vector<uint8_t> buf(16 * 16 * 4);
        for (int i = 0; i < 16*16; ++i) { buf[i*4]=r; buf[i*4+1]=g; buf[i*4+2]=b; buf[i*4+3]=255; }
        for (int f = 0; f < 6; ++f) [c replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 slice:f withBytes:buf.data() bytesPerRow:16*4 bytesPerImage:0];
        return c;
    };
    id<MTLTexture> brightSkyCube = makeCube(220, 235, 250);
    id<MTLTexture> darkCube = makeCube(0, 0, 0);
    id<MTLTexture> bgCube = makeCube(200, 220, 245);
    id<MTLTexture> reflDepthCube = [dev newTextureWithDescriptor:[MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatR32Float size:16 mipmapped:NO]];
    id<MTLTexture> reflCoarseCube = [dev newTextureWithDescriptor:[MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatRG32Float size:4 mipmapped:NO]];
    id<MTLTexture> sceneTex = [dev newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:W height:H mipmapped:NO]];
    id<MTLTexture> lampMap = [dev newTextureWithDescriptor:
        [MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatDepth32Float size:4 mipmapped:NO]];
    auto setLampDepth = [&](float depth) {
        float face[16]; std::fill_n(face, 16, depth);
        for (unsigned i = 0; i < 6; ++i)
            [lampMap replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 slice:i
                         withBytes:face bytesPerRow:16 bytesPerImage:64];
    };
    auto depthDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:W height:H mipmapped:NO];
    depthDesc.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> depthClearTex = [dev newTextureWithDescriptor:depthDesc];
    {
        std::vector<float> z(W * H, 1.f);
        [depthClearTex replaceRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0 withBytes:z.data() bytesPerRow:W*4];
    }
    id<MTLTexture> coastTex = [dev newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG32Float width:160 height:160 mipmapped:NO]];
    {
        std::vector<float> c(160 * 160 * 2, 0.f);
        for (int z = 0; z < 160; ++z) for (int x = 0; x < 160; ++x) {
            c[(z * 160 + x) * 2 + 0] = std::max(0.f, (float(x) - 80.f) * 40.f);
            c[(z * 160 + x) * 2 + 1] = (x < 80) ? 1.f : 0.f;
        }
        [coastTex replaceRegion:MTLRegionMake2D(0, 0, 160, 160) mipmapLevel:0 withBytes:c.data() bytesPerRow:160*8];
    }

    id<MTLTexture> skyFogEnv = [dev newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:16 height:16 mipmapped:NO]];
    auto vol3Desc = [MTLTextureDescriptor new];
    vol3Desc.textureType = MTLTextureType3D;
    vol3Desc.pixelFormat = MTLPixelFormatRGBA16Float;
    vol3Desc.width = 8; vol3Desc.height = 8; vol3Desc.depth = 4;
    id<MTLTexture> localVol = [dev newTextureWithDescriptor:vol3Desc];

    MTLSamplerDescriptor* sDesc = [MTLSamplerDescriptor new];
    sDesc.minFilter = MTLSamplerMinMagFilterLinear; sDesc.magFilter = MTLSamplerMinMagFilterLinear;
    sDesc.sAddressMode = MTLSamplerAddressModeRepeat; sDesc.tAddressMode = MTLSamplerAddressModeRepeat; sDesc.rAddressMode = MTLSamplerAddressModeRepeat;
    id<MTLSamplerState> samp = [dev newSamplerStateWithDescriptor:sDesc];
    id<MTLCommandQueue> queue = [dev newCommandQueue];
    id<MTLBuffer> uniforms = [dev newBufferWithLength:sizeof(SeaUniform) options:MTLResourceStorageModeShared];
    if (!uniforms) return 1;

    auto makePSO = [&](id<MTLLibrary> l, const char* vs, const char* fs) {
        MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [l newFunctionWithName:[NSString stringWithUTF8String:vs]];
        d.fragmentFunction = [l newFunctionWithName:[NSString stringWithUTF8String:fs]];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
        return [dev newRenderPipelineStateWithDescriptor:d error:nil];
    };
    id<MTLRenderPipelineState> psoSea2 = makePSO(lib, "sea2_vs", "sea2_modern_fs");
    id<MTLRenderPipelineState> psoSea2Sky = makePSO(lib, "sea2_vs", "sea2_modern_fs_skyfog");
    id<MTLRenderPipelineState> psoSun = makePSO(lib, "seasun_vs", "seasun_modern_fs");
    id<MTLRenderPipelineState> psoFoam = makePSO(lib, "seafoam_vs", "seafoam_modern_fs");
    id<MTLRenderPipelineState> psoSlope = makePSO(slopeLib, "sea2_vs", "probe_short_slope_fs");

    auto renderQuad = [&](id<MTLRenderPipelineState> pso, const SeaUniform& u, const std::vector<SeaVertexHost>& verts,
                          id<MTLTexture> reflCube, id<MTLTexture> cTex) {
        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = rtTex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(-999, -999, -999, -999);
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:pso];
        // Each draw completes before the next one reuses the shared constants.
        std::memcpy(uniforms.contents, &u, sizeof(u));
        [enc setVertexBuffer:uniforms offset:0 atIndex:1];
        [enc setFragmentBuffer:uniforms offset:0 atIndex:1];
        std::vector<uint8_t> packed(verts.size() * u.stride);
        for (size_t i = 0; i < verts.size(); ++i)
            std::memcpy(packed.data() + i * u.stride, &verts[i], u.stride);
        [enc setVertexBytes:packed.data() length:packed.size() atIndex:0];
        storm_metal::SkyFogDraw fogDraw = storm_metal::makeSkyFogDraw(simd_inverse(simd_mul(u.projection, u.viewMatrix)), u.viewport, true, false, false);
        [enc setFragmentBytes:&fogDraw length:sizeof(fogDraw) atIndex:9];
        for (int s = 0; s < 8; ++s) { [enc setFragmentTexture:flatTex atIndex:s]; [enc setFragmentSamplerState:samp atIndex:s]; }
        [enc setFragmentTexture:bumpVol atIndex:8];
        [enc setFragmentTexture:reflCube atIndex:9];
        [enc setFragmentTexture:sceneTex atIndex:10];
        [enc setFragmentTexture:depthClearTex atIndex:11];
        [enc setFragmentTexture:flatTex atIndex:12];
        [enc setFragmentTexture:flatTex atIndex:13];
        [enc setFragmentTexture:reflDepthCube atIndex:14];
        [enc setFragmentTexture:bgCube atIndex:15];
        [enc setFragmentTexture:reflCoarseCube atIndex:16];
        [enc setFragmentTexture:cTex atIndex:17];
        [enc setFragmentTexture:depthClearTex atIndex:18];
        [enc setFragmentTexture:depthClearTex atIndex:19];
        static id<MTLTexture> specDummy = nil;
        if (!specDummy) {
            auto sd = [MTLTextureDescriptor new];
            sd.textureType = MTLTextureType2DArray; sd.pixelFormat = MTLPixelFormatRGBA16Float;
            sd.width = 1; sd.height = 1; sd.arrayLength = 3; sd.mipmapLevelCount = 1;
            sd.storageMode = MTLStorageModeShared; sd.usage = MTLTextureUsageShaderRead;
            specDummy = [dev newTextureWithDescriptor:sd];
        }
        [enc setFragmentTexture:specDummy atIndex:20];
        for (unsigned i = 0; i < u.lampCount; ++i) [enc setFragmentTexture:lampMap atIndex:28+i];
        [enc setFragmentTexture:skyFogEnv atIndex:26];
        [enc setFragmentTexture:localVol atIndex:27];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:verts.size()];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        std::vector<simd_float4> out(W * H);
        if (cmd.status != MTLCommandBufferStatusCompleted) {
            std::printf("FAIL Metal draw: %s\n", cmd.error.localizedDescription.UTF8String);
            ++failures;
            return out;
        }
        [rtTex getBytes:out.data() bytesPerRow:W * 16 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
        return out;
    };

    auto makePatch = [&](float x0, float z0, float x1, float z1, float wakeT = 0.f, float ordH = 1.6f,
                         float ev0 = 0.f, float nx = 0.f, float ny = 1.f, float nz = 0.f) {
        auto v = [&](float x, float z) -> SeaVertexHost {
            return {x, 0.f, z, nx, ny, nz, x * 0.08f, z * 0.08f, {ev0, ev0, 0.f, 0.f, 0.f}, ordH, 1.f, wakeT};
        };
        return std::vector<SeaVertexHost>{v(x0, z0), v(x1, z0), v(x1, z1), v(x0, z0), v(x1, z1), v(x0, z1)};
    };

    auto checkFinite = [&](const char* label, const std::vector<simd_float4>& px, int& outRendered, float& outMax) {
        int nf = 0; outRendered = 0; outMax = 0.f;
        for (const auto& p : px) {
            if (p.x == -999.f && p.y == -999.f) continue;
            ++outRendered;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(p.w)) ++nf;
            else outMax = std::max({outMax, p.x, p.y, p.z});
        }
        if (nf > 0) { std::printf("FAIL %s nonFinite=%d\n", label, nf); ++failures; }
    };

    // A wind update must not sweep kilometres of world coordinates through
    // the same water patch. Compare at the pivot and keep its real drift live.
    {
        auto ripple = makePSO(slopeLib, "sea2_vs", "probe_ripple_fs");
        SeaUniform u;
        initBaseUniforms(u,W,H,simd_make_float3(0.f,2.f,-2.f),simd_make_float3(0.f));
        u.vc[241].xy=simd_make_float2(9100.f,-4600.f);
        u.seaOpticsParams={1.f,.7f,1.f,1.f};
        auto patch=makePatch(-6,-2,6,7);
        u.vc[236]={0.f,1.f,0.f,1.f};
        auto a=renderQuad(ripple,u,patch,brightSkyCube,coastTex);
        const float dx=std::sin(.001f),dz=std::cos(.001f);
        u.vc[236]={dx,dz,.001f,1.f};
        const auto shift=seaWindShift(dx,dz-1.f,u.vc[241].x,u.vc[241].y);
        u.vc[223]={float(shift.x),float(shift.y),0.f,1.f};
        auto b=renderQuad(ripple,u,patch,brightSkyCube,coastTex);
        u.seaOpticsParams.x+=.5f;
        auto c=renderQuad(ripple,u,patch,brightSkyCube,coastTex);
        auto tilt=renderQuad(ripple,u,makePatch(-6,-2,6,7,0,1.6f,0,.35f,.9367f,0),brightSkyCube,coastTex);
        float turn=0,drift=0,warp=0; int count=0;
        for(int y=H/4;y<3*H/4;++y)for(int x=W/4;x<3*W/4;++x){
            int i=y*W+x;if(a[i].x==-999.f)continue;
            turn+=simd_length(a[i].xy-b[i].xy);
            drift+=simd_length(b[i].xy-c[i].xy);
            warp+=simd_length(c[i].zw-tilt[i].zw);
            ++count;
        }
        if(!count){std::printf("FAIL no offshore water samples\n");return failures+1;}
        bool ok=drift>.001f*count && turn<drift*.1f && warp<.0001f*count;
        if(!ok)++failures;
        std::printf("%s offshore ripple turn=%g drift=%g macro warp=%g\n",
                    ok?"PASS":"FAIL",turn/count,drift/count,warp/count);
    }

    // 1. dynamic_sky=0 day (pc[31].w=0.8) vs moonless night (pc[31].w=0.0)
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 12.f, -20.f), simd_make_float3(0.f, 0.f, 60.f));
        u.pc[31] = simd_make_float4(simd_normalize(simd_make_float3(0.f, 0.28f, 0.96f)), 0.8f);
        auto patch = makePatch(-200.f, -10.f, 200.f, 400.f);
        int rDay = 0, rNight = 0; float maxDay = 0.f, maxNight = 0.f;
        checkFinite("dynamic_sky=0 day", renderQuad(psoSun, u, patch, darkCube, coastTex), rDay, maxDay);
        u.pc[31].w = 0.0f;
        checkFinite("dynamic_sky=0 night", renderQuad(psoSun, u, patch, darkCube, coastTex), rNight, maxNight);
        if (rDay == 0 || maxDay <= 0.05f || rNight == 0 || maxNight > 1e-4f) {
            std::printf("FAIL dynamic_sky=0 sun/night: dayMax=%.4f nightMax=%.6f\n", maxDay, maxNight);
            ++failures;
        } else {
            std::printf("PASS dynamic_sky=0 sun/night: dayMax=%.4f nightMax=%.6f\n", maxDay, maxNight);
        }
    }

    // No celestial or sky signal: only the unoccluded, nearby lamp may add light.
    {
        SeaUniform u;
        initBaseUniforms(u,W,H,simd_make_float3(0.f,4.f,-10.f),simd_make_float3(0.f));
        u.pc[31]={}; u.solarDirectionBlend={}; u.fogEnabled=0;
        auto patch=makePatch(-12,-8,12,22);
        auto render=[&]{return renderQuad(psoSea2,u,patch,darkCube,coastTex);};
        auto off=render();
        u.lampCount=1;
        u.lampFromEye[0]={0,0,20,15};
        u.lampColor[0]={1,.59f,.24f,1};
        u.lampFalloff[0]={1,.16f,.035f,0};
        setLampDepth(1);
        auto lit=render();
        u.lampFromEye[0].w=2;
        auto far=render();
        u.lampFromEye[0].w=15;
        setLampDepth(0);
        auto blocked=render();
        float peak=0, leak=0;
        for(size_t i=0;i<off.size();++i) {
            peak=std::max(peak,lit[i].x-off[i].x);
            leak=std::max({leak,simd_length(blocked[i]-off[i]),simd_length(far[i]-off[i])});
        }
        bool ok=peak>.025f&&peak<.9f&&leak<.0001f;
        std::printf("%s water lamp peak=%.4f blocked/out-of-range=%.5f\n",ok?"PASS":"FAIL",peak,leak);
        if(!ok)++failures;
    }

    // 2. Sea2 + SunRoad off-peak & specular alignment bounded (<= 1.0) + dynamic_sky=1 bounds
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 8.f, -20.f), simd_make_float3(0.f, 0.f, 20.f));
        u.reflectionCameraOffset = {0.f, 0.f, 0.f, float(0x37u)};
        u.pc[31] = simd_make_float4(simd_normalize(simd_make_float3(0.f, 8.f, 40.f)), 0.9f);
        u.vc[226] = {0.20f, 1.0f, 6.0f, 4.0f};
        u.seaOpticsParams = {1.0f, 0.5f, 0.25f, 1.f};
        auto patch = makePatch(-40.f, -5.f, 40.f, 60.f, 0.f, 8.5f);
        auto s2 = renderQuad(psoSea2, u, patch, brightSkyCube, coastTex);
        auto sr = renderQuad(psoSun, u, patch, darkCube, coastTex);
        float maxComb = 0.f; int over = 0, cnt = 0;
        for (size_t i = 0; i < s2.size(); ++i) {
            if (s2[i].x == -999.f || sr[i].x == -999.f) continue;
            ++cnt;
            float m = std::max({s2[i].x + sr[i].x, s2[i].y + sr[i].y, s2[i].z + sr[i].z});
            maxComb = std::max(maxComb, m);
            if (m > 1.0f) ++over;
        }

        // dynamic_sky=1 display-encoded waterIrradiance & skyPalette.foam
        u.solarDirectionBlend = simd_make_float4(simd_normalize(simd_make_float3(0.f, 8.f, 40.f)), 0.f);
        u.pc[31].w = 0.95f;
        u.waterIrradiance = {0.929f, 0.929f, 0.929f, 1.f};
        u.weatherWater = {0.06f, 0.24f, 0.36f, 0.85f};
        u.weatherFoam = {0.85f, 0.86f, 0.88f, 1.f};
        auto s2d = renderQuad(psoSea2, u, patch, brightSkyCube, coastTex);
        auto srd = renderQuad(psoSun, u, patch, darkCube, coastTex);
        float maxDyn = 0.f; int overDyn = 0;
        for (size_t i = 0; i < s2d.size(); ++i) {
            if (s2d[i].x == -999.f || srd[i].x == -999.f) continue;
            float m = std::max({s2d[i].x + srd[i].x, s2d[i].y + srd[i].y, s2d[i].z + srd[i].z});
            maxDyn = std::max(maxDyn, m);
            if (m > 1.0f) ++overDyn;
        }

        if (cnt == 0 || over > 0 || overDyn > 0) {
            std::printf("FAIL Sea2+SunRoad bounds: dyn0=%.4f(%d) dyn1=%.4f(%d)\n", maxComb, over, maxDyn, overDyn);
            ++failures;
        } else {
            std::printf("PASS Sea2+SunRoad specular-aligned: dyn0=%.4f dyn1=%.4f (0 > 1.0)\n", maxComb, maxDyn);
        }
    }

    // A storm can erase the island's contrast without clearing its depth.
    // Compare otherwise identical water pixels against the empty sky cube.
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 8.f, -20.f), simd_make_float3(0.f, 0.f, 20.f));
        u.reflectionCameraOffset.w = 63.f;
        u.reflectionGeometryMask = 63u;
        u.vc[238].x = 16000.f;
        const auto patch = makePatch(-40.f, -5.f, 40.f, 60.f);
        auto contrast = [&](float distance, float extinction) {
            u.airExtinction = extinction;
            std::vector<float> depths(16*16, distance);
            std::vector<float> coarse(4*4*2, distance);
            for (int f = 0; f < 6; ++f) {
                [reflDepthCube replaceRegion:MTLRegionMake2D(0,0,16,16) mipmapLevel:0 slice:f
                                   withBytes:depths.data() bytesPerRow:16*4 bytesPerImage:0];
                [reflCoarseCube replaceRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0 slice:f
                                    withBytes:coarse.data() bytesPerRow:4*8 bytesPerImage:0];
            }
            auto sky = renderQuad(psoSea2, u, patch, bgCube, coastTex);
            auto land = renderQuad(psoSea2, u, patch, darkCube, coastTex);
            float peak = 0.f;
            for (size_t i = 0; i < sky.size(); ++i)
                peak = std::max(peak, std::abs(sky[i].y - land[i].y));
            return peak;
        };
        const float clear = contrast(9000.f, .00004f);
        const float near = contrast(250.f, .00030f);
        const float hidden = contrast(9000.f, .00030f);
        const bool ok = clear > .01f && near > .01f && hidden < 1.f/255.f;
        std::printf("%s reflected contrast: clear %.4f near %.4f hidden %.4f\n", ok?"PASS":"FAIL", clear, near, hidden);
        if (!ok) ++failures;
    }

    // 3. coastSpec.w = 1 vs 0 & OOB worldXZ
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(100.f, 25.f, 0.f), simd_make_float3(100.f, 0.f, 80.f));
        u.coastSpec = {-3200.f, -3200.f, 1.f / (160.f * 40.f), 1.f};
        auto nearCoast = makePatch(20.f, -10.f, 220.f, 200.f);
        auto px1 = renderQuad(psoSea2, u, nearCoast, brightSkyCube, coastTex);
        u.coastSpec = {0.f, 0.f, 0.f, 0.f};
        auto px0 = renderQuad(psoSea2, u, nearCoast, brightSkyCube, coastTex);
        initBaseUniforms(u, W, H, simd_make_float3(9100.f, 25.f, 9000.f), simd_make_float3(9100.f, 0.f, 9100.f));
        u.coastSpec = {-3200.f, -3200.f, 1.f / (160.f * 40.f), 1.f};
        auto pxOOB = renderQuad(psoSea2, u, makePatch(9000.f, 9000.f, 9200.f, 9200.f), brightSkyCube, coastTex);
        int r1=0, r0=0, rO=0; float m1=0, m0=0, mO=0;
        checkFinite("coast=1", px1, r1, m1);
        checkFinite("coast=0", px0, r0, m0);
        checkFinite("coast OOB", pxOOB, rO, mO);
        double g1 = 0, g0 = 0; int cnt = 0;
        for (size_t i = 0; i < px1.size(); ++i) {
            if (px1[i].x != -999.f && px0[i].x != -999.f) { g1 += px1[i].y; g0 += px0[i].y; ++cnt; }
        }
        if (cnt == 0 || rO == 0 || g1 <= g0) {
            std::printf("FAIL coastSpec check: g1=%.4f g0=%.4f\n", g1/std::max(1,cnt), g0/std::max(1,cnt));
            ++failures;
        } else {
            std::printf("PASS coastSpec: G1=%.4f > G0=%.4f, OOB rendered=%d\n", g1/cnt, g0/cnt, rO);
        }
    }

    // 4. seafoam_modern_fs discard vs stride=32 vs active tsunami
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 15.f, -20.f), simd_make_float3(0.f, 0.f, 40.f));
        auto patch = makePatch(-100.f, -10.f, 100.f, 150.f);
        int rDis = 0, r32 = 0, rEv = 0; float mDis = 0, m32 = 0, mEv = 0;
        checkFinite("foam discard", renderQuad(psoFoam, u, patch, brightSkyCube, coastTex), rDis, mDis);
        u.stride = 32;
        checkFinite("foam stride32", renderQuad(psoFoam, u, patch, brightSkyCube, coastTex), r32, m32);
        // Hold the surface at half coverage: the palette changes foam pigment, never alpha.
        auto foam = u;
        foam.fogEnabled = 0;
        foam.vc[3].x = -1.f;
        foam.vc[3].y = .5f;
        foam.weatherFoam = {1.f, 1.f, 1.f, 0.f};
        const auto plain = renderQuad(psoFoam, foam, patch, brightSkyCube, coastTex);
        foam.weatherFoam = {.25f, .5f, .75f, 1.f};
        const auto tinted = renderQuad(psoFoam, foam, patch, brightSkyCube, coastTex);
        bool changed = false, valid = true;
        for (size_t i = 0; i < plain.size(); ++i) {
            if (plain[i].x == -999.f && tinted[i].x == -999.f) continue;
            valid &= plain[i].w > .48f && plain[i].w < .52f &&
                     std::abs(plain[i].w - tinted[i].w) < 1.e-5f;
            changed |= tinted[i].x < plain[i].x - .05f;
        }
        if (!changed || !valid) {
            std::puts("FAIL weather tint must change pigment but preserve half-covered foam");
            ++failures;
        }
        u.stride = 64; u.vc[240].y = 1.f;
        checkFinite("foam tsunami", renderQuad(psoFoam, u, makePatch(-100.f, -10.f, 100.f, 150.f, 0.f, 1.6f, 0.8f), brightSkyCube, coastTex), rEv, mEv);
        if (rDis != 0 || r32 == 0 || rEv == 0) {
            std::printf("FAIL seafoam_modern_fs: discard=%d stride32=%d tsunami=%d\n", rDis, r32, rEv);
            ++failures;
        } else {
            std::printf("PASS seafoam_modern_fs: discard=0, stride32=%d, tsunami=%d\n", r32, rEv);
        }
    }

    // 5. modernSeaShortSlope invariance to surfaceNormal.xz swing (+-0.35) & phase.x wrap (0.9995 -> 0.0005)
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 8.f, -20.f), simd_make_float3(0.f, 0.f, 20.f));
        u.vc[2].y = 0.25f;
        auto pxNeg = renderQuad(psoSlope, u, makePatch(-40.f, -5.f, 40.f, 60.f, 0.f, 2.0f, 0.f, -0.35f, 0.9367f, 0.f), brightSkyCube, coastTex);
        auto pxPos = renderQuad(psoSlope, u, makePatch(-40.f, -5.f, 40.f, 60.f, 0.f, 2.0f, 0.f,  0.35f, 0.9367f, 0.f), brightSkyCube, coastTex);
        float maxSwingDiff = 0.f; int cnt = 0;
        for (size_t i = 0; i < pxNeg.size(); ++i) {
            if (pxNeg[i].x == -999.f || pxPos[i].x == -999.f) continue;
            ++cnt;
            maxSwingDiff = std::max(maxSwingDiff, std::hypot(pxNeg[i].x - pxPos[i].x, pxNeg[i].y - pxPos[i].y));
        }
        u.vc[2].y = 0.9995f;
        auto pxWrapA = renderQuad(psoSlope, u, makePatch(-40.f, -5.f, 40.f, 60.f, 0.f, 2.0f), brightSkyCube, coastTex);
        u.vc[2].y = 0.0005f;
        auto pxWrapB = renderQuad(psoSlope, u, makePatch(-40.f, -5.f, 40.f, 60.f, 0.f, 2.0f), brightSkyCube, coastTex);
        float maxWrapDiff = 0.f;
        for (size_t i = 0; i < pxWrapA.size(); ++i) {
            if (pxWrapA[i].x == -999.f || pxWrapB[i].x == -999.f) continue;
            maxWrapDiff = std::max(maxWrapDiff, std::hypot(pxWrapA[i].x - pxWrapB[i].x, pxWrapA[i].y - pxWrapB[i].y));
        }
        if (cnt == 0 || maxSwingDiff > 1e-5f || maxWrapDiff > 0.01f) {
            std::printf("FAIL modernSeaShortSlope: swingDiff=%.6f wrapDiff=%.6f\n", maxSwingDiff, maxWrapDiff);
            ++failures;
        } else {
            std::printf("PASS modernSeaShortSlope (%d px): swingDiff=%.6f wrapDiff=%.6f\n", cnt, maxSwingDiff, maxWrapDiff);
        }
    }

    // 6. Wake turbulence=1.0 vs 0.0 + extreme grazing / altitude / seaPhaseSeconds=6283.185
    {
        SeaUniform u;
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 10.f, -15.f), simd_make_float3(0.f, 0.f, 35.f));
        auto w0 = renderQuad(psoSea2, u, makePatch(-60.f, -5.f, 60.f, 100.f, 0.0f), brightSkyCube, coastTex);
        auto w1 = renderQuad(psoSea2, u, makePatch(-60.f, -5.f, 60.f, 100.f, 1.0f), brightSkyCube, coastTex);
        int rw0 = 0, rw1 = 0; float mw0 = 0.f, mw1 = 0.f;
        checkFinite("wake0", w0, rw0, mw0);
        checkFinite("wake1", w1, rw1, mw1);
        if (rw1 == 0 || mw1 >= 0.995f) {
            std::printf("FAIL wakeTurbulence=1.0 clipped: max=%.4f\n", mw1);
            ++failures;
        }

        initBaseUniforms(u, W, H, simd_make_float3(0.f, 0.5f, 0.f), simd_make_float3(0.f, 0.45f, 500.f));
        auto farPatch = makePatch(-4000.f, 10.f, 4000.f, 4000.f);
        int rg = 0, rgs = 0, ra = 0, rp = 0; float mg = 0, mgs = 0, ma = 0, mp = 0;
        checkFinite("grazing sea2", renderQuad(psoSea2, u, farPatch, brightSkyCube, coastTex), rg, mg);
        checkFinite("grazing skyfog", renderQuad(psoSea2Sky, u, farPatch, brightSkyCube, coastTex), rgs, mgs);
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 2000.f, 0.f), simd_make_float3(0.f, 0.f, 200.f));
        checkFinite("altitude sea2", renderQuad(psoSea2, u, makePatch(-15000.f, -15000.f, 15000.f, 15000.f), brightSkyCube, coastTex), ra, ma);
        initBaseUniforms(u, W, H, simd_make_float3(0.f, 10.f, -20.f), simd_make_float3(0.f, 0.f, 40.f));
        u.seaOpticsParams.x = 6283.185f;
        checkFinite("phase=6283.185", renderQuad(psoSea2, u, makePatch(-50.f, -10.f, 50.f, 80.f), brightSkyCube, coastTex), rp, mp);
        if (!rg || !rgs || !ra || !rp) ++failures;
        else std::printf("PASS wake/grazing/altitude/wrap: wakeMax=%.4f grazMax=%.4f altMax=%.4f\n", mw1, mg, ma);
    }

    return failures;
}

} // namespace

int main() {
    @autoreleasepool {
        const int cpuFailures = runCpuInvariants();
        const int gpuFailures = runMetalInvariants();
        const int total = cpuFailures + gpuFailures;
        std::printf("water_optics-probe %s (cpuFailures=%d gpuFailures=%d)\n",
                    total == 0 ? "PASSED" : "FAILED", cpuFailures, gpuFailures);
        return total == 0 ? 0 : 1;
    }
}
