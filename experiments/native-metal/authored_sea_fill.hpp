#pragma once
#include "authored_sky.hpp"
#include "authored_light.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace storm_metal {
// Angular radiance of the air column. Low-order moments have no cube edges,
// individual clouds, or solar disc to project onto finite-depth surfaces.
struct alignas(16) AuthoredAir {
    float horizon[4]{}, east[4]{}, north[4]{}, dome[4]{};
    float tint[4]{}; // w: complete set
    bool operator==(const AuthoredAir&) const = default;
};
static_assert(sizeof(AuthoredAir)==80);

// RGB first-order Lambert irradiance/pi, in the same UNORM working space as
// Storm materials. The reflected lower sky is scenery, not a light emitter.
struct AuthoredSeaFill {
    float sh[4][3]{};
    AuthoredAir air{};
    // A rough, low-pass sky mirror for rainwater on timber. Each of the
    // existing 576 photographic samples contributes to exactly one cell.
    static constexpr unsigned around=12, high=3, bins=around*high;
    float radiance[bins][3]{},transmission[bins]{};
    float yaw=0.f;
    float ambientRemainder=1.f;
    bool valid = false;
};

// Run once at the five-face photo set's load boundary, with SKY's existing
// CPU locks. No new texture decode/readback, GPU pass or per-frame texel scan.
template<class Sample> AuthoredSeaFill projectSeaFill(Sample sample) {
    constexpr int rows=12, columns=48;
    constexpr float tau=6.28318530718f, border=1.f/1024.f;
    AuthoredSeaFill result{};
    for (int row=0; row<rows; ++row) {
        const float y=(row+.5f)/rows, r=std::sqrt(1.f-y*y);
        for (int col=0; col<columns; ++col) {
            const float phi=(col+.5f)*tau/columns, x=r*std::cos(phi), z=r*std::sin(phi);
            auto uv=authoredSkyCoordinate(x,y,z);
            uv.u=border+uv.u*(1.f-2.f*border);
            uv.v=border+uv.v*((uv.face==4?1.f-border:1.f)-border);
            const uint32_t pixel=sample(uv);
            // A raised cosine around the bearing integrates to one and
            // cannot ring negative. Include alpha as optical transmission,
            // not as a mask on diffuse light. Sample the lowest two rings.
            for (int k=0; k<4; ++k) {
                const float value=float((pixel>>(k==3?24:16-8*k))&255u)/(255.f*columns);
                if (row<2) {
                    const float w=value*(row==0?.75f:.25f);
                    result.air.horizon[k]+=w;
                    result.air.east[k]+=w*x/r;
                    result.air.north[k]+=w*z/r;
                }
                result.air.dome[k]+=value/rows;
            }
            // Source alpha masks the direct solar disc and stars, not diffuse sky.
            const unsigned bin=(row*result.high/rows)*result.around+col*result.around/columns;
            result.transmission[bin]+=float(pixel>>24)*result.bins/(255.f*rows*columns);
            const float moment[]={.5f,x,y,z};
            for (int k=0; k<3; ++k) {
                const float L=float((pixel>>(16-8*k))&255u)/(255.f*rows*columns);
                for (int b=0; b<4; ++b) result.sh[b][k]+=L*moment[b];
                result.radiance[bin][k]+=L*result.bins;
            }
        }
    }
    result.valid=true;
    return result;
}

inline AuthoredAir projectAir(const std::array<AuthoredSeaFill,4>& sets,
                              const float (&weights)[4], uint32_t skyColor) {
    AuthoredAir air{};
    for (int i=0;i<4;++i) {
        if (!std::isfinite(weights[i])) return {};
        if (weights[i]<=0.f) continue;
        if (!sets[i].valid) return {};
        const auto& source=sets[i].air;
        for(int k=0;k<4;++k) {
            air.horizon[k]+=weights[i]*source.horizon[k];
            air.east[k]+=weights[i]*source.east[k];
            air.north[k]+=weights[i]*source.north[k];
            air.dome[k]+=weights[i]*source.dome[k];
        }
    }
    for(int k=0;k<3;++k) air.tint[k]=float((skyColor>>(16-8*k))&255u)/255.f;
    air.tint[3]=1.f;
    return air;
}

inline AuthoredSeaFill seaFillSnapshot(const std::array<AuthoredSeaFill,4>& sets,
                                       const float (&weights)[4], float yaw, uint32_t ambient,
                                       uint32_t skyColor, simd_float3 source, float hour, float storm) {
    AuthoredSeaFill out{};
    if (!std::isfinite(yaw)) return {};
    const float tint[3]={
        float((skyColor>>16)&255u)/255.f,
        float((skyColor>>8)&255u)/255.f,
        float(skyColor&255u)/255.f
    };
    for (int i=0; i<4; ++i) {
        if (!std::isfinite(weights[i])) return {};
        if (weights[i]<=0.f) continue;
        if (!sets[i].valid) return {};
        for (int b=0; b<4; ++b) for (int k=0; k<3; ++k)
            out.sh[b][k]+=sets[i].sh[b][k]*weights[i]*tint[k];
        for (unsigned b=0; b<out.bins; ++b) {
            out.transmission[b]+=sets[i].transmission[b]*weights[i];
            for (int k=0; k<3; ++k) out.radiance[b][k]+=sets[i].radiance[b][k]*weights[i];
        }
    }
    const float c=std::cos(yaw), s=std::sin(yaw);
    // Keep the high-resolution Lambert projection. Integrate only the
    // relighting delta over the same 36 sky cells that illuminate wet wood.
    // Move the source into the local photograph before rotating SH to world.
    static const auto directions=[] {
        std::array<simd_float3,AuthoredSeaFill::bins> d{};
        for (unsigned b=0;b<d.size();++b) {
            float y=(b/AuthoredSeaFill::around+.5f)/AuthoredSeaFill::high;
            float phi=(b%AuthoredSeaFill::around+.5f)*6.28318530718f/AuthoredSeaFill::around;
            float r=std::sqrt(1.f-y*y);
            d[b]={r*std::cos(phi),y,r*std::sin(phi)};
        }
        return d;
    }();
    simd_float3 light={source.x*c-source.z*s,source.y,source.x*s+source.z*c};
    auto phase=panoramaPhase(hour,true);
    for(unsigned b=0;b<out.bins;++b) {
        auto& rgb=out.radiance[b];
        const simd_float4 plate={rgb[0],rgb[1],rgb[2],out.transmission[b]};
        const auto d=directions[b];
        const auto lit=photo::lightAuthoredPanorama(plate,d,light,phase,storm);
        const float moment[]={.5f,d.x,d.y,d.z};
        for(int k=0;k<3;++k) {
            float delta=(lit[k]-rgb[k])*tint[k]/out.bins;
            for(int m=0;m<4;++m) out.sh[m][k]+=delta*moment[m];
            rgb[k]=lit[k]*tint[k];
        }
    }
    constexpr float Y[]={.2126f,.7152f,.0722f};
    float skyY=0.f, budget=0.f;
    for (int k=0; k<3; ++k) {
        const float x=out.sh[1][k], z=out.sh[3][k];
        // In SKY's lookup, local azimuth = world azimuth + yaw.
        out.sh[1][k]=c*x+s*z; out.sh[3][k]=c*z-s*x;
        skyY+=Y[k]*(out.sh[0][k]+out.sh[2][k]);
        budget+=Y[k]*float((ambient>>(16-8*k))&255u)/255.f;
    }
    // Match the actual visible (Sky.Color-tinted) sky brightness rather than
    // crushing daylight/sunset islands & hulls down to legacy Sun.Ambient.
    if (!(budget>0.f && skyY>=0.f)) return {};
    const float targetEnergy=std::max(budget,skyY*.85f);
    const float exposure=skyY>targetEnergy?targetEnergy/skyY:1.f;
    const float gain=.85f*exposure;
    for (auto& band:out.sh) for (float& v:band) v*=gain;
    // Open-ocean horizon bounce lifts vertical hulls & coastal forts without
    // inventing a light floor at night (proportional to tinted sky energy).
    for (int k=0; k<3; ++k) out.sh[0][k]+=.12f*(out.sh[0][k]+out.sh[2][k]);
    for (auto& band:out.sh) for (float& v:band) {
        const int step=int(std::round(v*2048.f));
        v=float(step)/2048.f; // keep sub-code-value motion out of the CPU vertex cache
    }
    // The clear-night palette includes a visibility boost, not a second
    // sky. Returning its full deficit on a black panorama lights the shore
    // like dawn. Keep some diffuse adaptation; moonlight, lamps and the
    // storm palette (including lightning) have their own energy.
    float allocated=0.f;
    for (int k=0;k<3;++k) allocated+=Y[k]*(out.sh[0][k]+out.sh[2][k]);
    const float residual=std::clamp(1.f-allocated/targetEnergy,.22f,1.f);
    const float clearNight=phase.z*(1.f-std::clamp(storm,0.f,1.f));
    const float adapted=residual*(1.f-.70f*clearNight*residual);
    out.ambientRemainder=std::round(adapted*2048.f)/2048.f;
    out.yaw=yaw;
    // Keep the photographic contrast without allowing a daylight plate to
    // turn into a self-lit night reflection under a dark weather tint.
    for (auto &bin:out.radiance) for(float &v:bin) v*=exposure;
    out.valid=true;
    return out;
}
}
