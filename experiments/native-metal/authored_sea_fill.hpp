#pragma once
#include "authored_sky.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace storm_metal {
// RGB first-order Lambert irradiance/pi, in the same UNORM working space as
// Storm materials. The reflected lower sky is scenery, not a light emitter.
struct AuthoredSeaFill {
    float sh[4][3]{};
    // A rough, low-pass sky mirror for rainwater on timber. Each of the
    // existing 576 photographic samples contributes to exactly one cell.
    static constexpr unsigned around=12, high=3, bins=around*high;
    float radiance[bins][3]{};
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
            // Source alpha masks the direct solar disc and stars, not diffuse sky.
            const float moment[]={.5f,x,y,z};
            for (int k=0; k<3; ++k) {
                const float L=float((pixel>>(16-8*k))&255u)/(255.f*rows*columns);
                for (int b=0; b<4; ++b) result.sh[b][k]+=L*moment[b];
                const unsigned bin=(row*result.high/rows)*result.around+col*result.around/columns;
                result.radiance[bin][k]+=L*result.bins;
            }
        }
    }
    result.valid=true;
    return result;
}

inline AuthoredSeaFill seaFillSnapshot(const std::array<AuthoredSeaFill,4>& sets,
                                       const float (&weights)[4], float yaw, uint32_t ambient,
                                       uint32_t skyColor = 0xffffffffu) {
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
        for (unsigned b=0; b<out.bins; ++b) for (int k=0; k<3; ++k)
            out.radiance[b][k]+=sets[i].radiance[b][k]*weights[i]*tint[k];
    }
    const float c=std::cos(yaw), s=std::sin(yaw);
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
    if (!(budget>0.f && skyY>0.f)) return {};
    const float targetEnergy=std::max(budget,skyY*.85f);
    const float gain=.85f*std::min(1.f,targetEnergy/skyY);
    for (auto& band:out.sh) for (float& v:band) v*=gain;
    // Open-ocean horizon bounce lifts vertical hulls & coastal forts without
    // inventing a light floor at night (proportional to tinted sky energy).
    for (int k=0; k<3; ++k) out.sh[0][k]+=.12f*(out.sh[0][k]+out.sh[2][k]);
    for (auto& band:out.sh) for (float& v:band) {
        const int step=int(std::round(v*2048.f));
        v=float(step)/2048.f; // keep sub-code-value motion out of the CPU vertex cache
    }
    // Hand back energy the photograph did not supply. In particular, a near-
    // black photo must not remove most of the useful night/storm weather fill.
    float allocated=0.f;
    for (int k=0;k<3;++k) allocated+=Y[k]*(out.sh[0][k]+out.sh[2][k]);
    if (allocated<=0.f) return {};
    out.ambientRemainder=std::round(std::clamp(1.f-allocated/targetEnergy,.22f,1.f)*2048.f)/2048.f;
    out.yaw=yaw;
    // Keep the photographic contrast without allowing a daylight plate to
    // turn into a self-lit night reflection under a dark weather tint.
    for (auto &bin:out.radiance) for(float &v:bin) v*=std::min(1.f,targetEnergy/skyY);
    out.valid=true;
    return out;
}
}
