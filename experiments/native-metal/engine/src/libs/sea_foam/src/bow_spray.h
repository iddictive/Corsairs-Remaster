#pragma once

#include "dx9render.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Ordinary sailing only. Each launch is a matched port/starboard packet: a low
// sheet of entrained water and the finer spray peeling off its lip. Keep birth
// positions and velocities in WORLD space so the ship sails past shed water.
namespace bow_spray
{
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float smooth(float x) { x = unit(x); return x*x*(3.f-2.f*x); }
struct Tints
{
    uint32_t water{}, mist{};
    float fringeScale{1.f};
};
// The light direction is the direction in which sunlight travels, so looking
// into the sun makes it align with water-to-eye. Airborne droplets transmit
// much more light at that angle than the packed, low water lip.
inline Tints lightTints(uint32_t ambient, const storm_render::Light &light, CVECTOR waterToEye)
{
    float rim = 0.f;
    if (light.Type == storm_render::LightKind::Directional)
    {
        const CVECTOR direction(light.Direction.x, light.Direction.y, light.Direction.z);
        const float denom = (~direction) * (~waterToEye);
        if (denom > 1.e-6f && std::isfinite(denom))
        {
            const float mu = (direction | waterToEye) / std::sqrt(denom);
            rim = smooth((mu-.47f)/.45f);
        }
    }
    Tints result;
    const float diffuseSky = (.2126f*float((ambient>>16)&255u)+
        .7152f*float((ambient>>8)&255u)+.0722f*float(ambient&255u))/255.f;
    const float diffuseSun = unit(.2126f*light.Diffuse.r+.7152f*light.Diffuse.g+.0722f*light.Diffuse.b);
    const float scattering = unit(.88f*diffuseSky+(.39f+.64f*rim)*diffuseSun);
    for (unsigned i = 0; i < 3; ++i)
    {
        const unsigned shift = (2-i)*8;
        const float sky = float((ambient>>shift)&255u)/255.f;
        const float sun = std::max(0.f, i==0 ? light.Diffuse.r : i==1 ? light.Diffuse.g : light.Diffuse.b);
        const float fill=smooth((sky+sun)/.30f);
        result.water |= uint32_t(255.f*unit(.095f*fill+1.01f*sky+(.53f+.17f*rim)*sun))<<shift;
        // Airborne droplets scatter mixed sky light. Keep directional light
        // and darkness, but avoid repeating the colored water shadow in mist.
        const float direct=.075f*fill+.88f*sky+(.39f+.64f*rim)*sun;
        result.mist |= uint32_t(255.f*unit(std::lerp(direct,scattering+.075f*smooth(scattering/.30f),.55f)))<<shift;
    }
    const float luminance = unit(.2126f*light.Diffuse.r+.7152f*light.Diffuse.g+.0722f*light.Diffuse.b);
    result.fringeScale = 1.f+luminance*(.21f*rim-.11f);
    return result;
}
struct Packet
{
    CVECTOR origin, drift;
    float age, life, rise, size, rotation, spin, strength, texturePhase, aeration;
};
using Edges = std::array<std::array<CVECTOR,2>,2>; // [stem/shoulder][port/starboard]
struct State
{
    // A stationary or distant vessel never allocates a packet pool.
    static constexpr size_t capacity = 64;
    std::vector<Packet> active;
    uint32_t rng = 1;
    float carry = 0.f;
    bool tracked = false;
    Edges prior{};
    std::array<float,2> lastLevel{}, compression{};
    CVECTOR lastShipPosition{};
    bool motionTracked = false;
    void reset() { active.clear(); carry = 0.f; compression = {}; tracked = motionTracked = false; }
    float noise()
    {
        rng = 1664525u*rng + 1013904223u;
        return float(rng >> 8) * (1.f/16777216.f);
    }
};
inline float reach(float beam) { return std::clamp(beam*16.f, 110.f, 290.f); }

// Distances in metres, speed in m/s. No changes to ship state, no gameplay RNG
// calls or wave/collision queries. A shared quality budget falls continuously
// with apparent distance; no old drops are resurrected after a cut/teleport.
inline void simulate(State &s, uint32_t ms, const Edges &edge, const std::array<float,2> &level,
                     CVECTOR side, CVECTOR fore, float beam, float speed, float longitudinal, float crossFlow,
                     float visibility, bool roughWater=false)
{
    // A zero-delta redraw can have a different viewer. Its visibility must
    // not clear the live packet cloud or reset the next frame's water sample.
    if (!ms) return;
    const float dt = float(ms) * .001f;
    if (visibility <= 0.f || dt > .30f || (s.tracked && ~(edge[0][0]-s.prior[0][0]) > std::max(25.f,beam)*std::max(25.f,beam)))
        s.reset();
    if (visibility <= 0.f || dt > .30f) return;

    for (size_t i=0; i<s.active.size();)
    {
        auto &p = s.active[i];
        p.age += dt;
        if (p.age >= p.life) { p=s.active.back(); s.active.pop_back(); } else ++i;
    }
    if (!s.tracked) { s.prior = edge; s.lastLevel=level; s.tracked = true; }
    // Rise of the sampled waterline in hull coordinates is the compressing
    // crest. A 0.14 s low-pass gives a burst, not a noisy frame-to-frame flash.
    const float drive = smooth((speed-.55f)/7.2f);
    const float smoothing=1.f-std::exp(-7.f*dt);
    std::array<float,2> load{};
    for (unsigned k=0; k<2; ++k)
    {
        const float pressure=unit((level[k]-s.lastLevel[k])/(dt*2.2f));
        s.compression[k]+=(pressure-s.compression[k])*smoothing;
        const float towardSide=crossFlow*(k ? 1.f : -1.f);
        const float contactWeight=1.f-.84f*smooth(-towardSide);
        load[k]=std::max(drive*contactWeight,
            roughWater ? .46f*smooth((s.compression[k]-.16f)/.72f) : 0.f);
    }
    s.lastLevel=level;
    const float loading=std::max(load[0],load[1]);
    if (loading < .004f) { s.carry=0.f; s.prior=edge; return; }

    const float scale = std::clamp(std::sqrt(std::max(1.f,beam)/10.f), .72f, 1.65f);
    // Camera distance may reduce births, never enlarge a drop to compensate.
    const float pairsPerSecond = (6.f + loading*(21.f+4.f*std::max(s.compression[0],s.compression[1]))) * (.35f + .65f*visibility);
    const float births = dt*pairsPerSecond;
    const float credit = s.carry + births;
    const unsigned n = static_cast<unsigned>(credit);
    if (n && s.active.capacity()==0) s.active.reserve(State::capacity);
    for (unsigned j=0; j<n && s.active.size()+2 <= State::capacity; ++j)
    {
        const float framePhase = unit((float(j+1)-s.carry)/births);
        for (unsigned k=0; k<2; ++k)
        {
            // Coherent body with varied packet spacing/angle; no private RNG
            // stream leaks into ship or weather simulation.
            const float a=s.noise(), b=s.noise(), c=s.noise(), d=s.noise();
            if (load[k]<.004f) continue;
            Packet &p=s.active.emplace_back();
            const float sign=k ? 1.f : -1.f;
            const auto stem=s.prior[0][k]+(edge[0][k]-s.prior[0][k])*framePhase;
            const auto shoulder=s.prior[1][k]+(edge[1][k]-s.prior[1][k])*framePhase;
            const float along=std::lerp(d*d,d,std::abs(crossFlow));
            p.origin=stem+(shoulder-stem)*along;
            p.origin += side*(sign*scale*(.10f+.28f*b));
            p.origin.y += .07f*scale;
            p.drift=side*(sign*scale*(2.f+4.7f*load[k])*(.75f+.70f*a))
                  + fore*(std::clamp(longitudinal,-14.f,14.f)*(.20f+.27f*b));
            p.life=(.55f+.34f*load[k])*(.88f+.30f*c);
            p.rise=scale*(.23f+load[k]*(1.58f+.94f*s.compression[k]))*(.76f+.60f*b)*(1.f-.34f*along);
            p.size=scale*(.49f+1.32f*load[k])*(.80f+.45f*c);
            p.rotation=(a-.5f)*4.6f;
            p.spin=(b-.5f)*1.2f;
            p.strength=std::sqrt(load[k])*(.70f+.30f*a);
            p.texturePhase=d;
            // Steep crests throw a thin intermittent fringe, not a second
            // opaque copy of every low packet.
            p.aeration=roughWater ? smooth((s.compression[k]-.12f)/.72f) : 0.f;
            p.age=(1.f-framePhase)*dt;
        }
    }
    s.carry=credit-float(n);
    s.prior=edge;
}

inline void append(const State &s, float visibility, Tints tint, std::vector<RS_RECT> (&out)[2])
{
    for (const auto &p : s.active)
    {
        const float u=unit(p.age/p.life);
        // Fade continuously at birth and at surface return. The airy fringe
        // outlives the coherent face; both share the same source and transport.
        const float fade=smooth(u/.12f)*(1.f-smooth((u-.46f)/.54f))*p.strength*visibility;
        if (fade < .008f) continue;
        const CVECTOR travel=p.drift*p.age;
        const float arch=4.f*u*(1.f-u);
        auto &body=out[0].emplace_back();
        body.vPos=p.origin+travel;
        body.vPos.y += p.rise*arch*.37f;
        body.fSize=p.size*(.68f+.68f*u)*(1.f-.24f*p.aeration);
        body.fAngle=p.rotation+p.spin*p.age;
        body.dwColor=tint.water|(uint32_t(150.f*fade*(1.f-.19f*p.aeration))<<24); body.dwSubTexture=0;

        const float fringe=fade*smooth(u/.21f)*(.70f+.30f*p.texturePhase)*tint.fringeScale;
        if (p.aeration>.0f && p.texturePhase<.42f*p.aeration) continue;
        if (fringe < .015f) continue;
        auto &mist=out[1].emplace_back();
        mist.vPos=p.origin+travel*(1.12f+.32f*p.texturePhase);
        mist.vPos.y+=p.rise*arch*(1.1f+.29f*p.texturePhase);
        mist.fSize=p.size*(.52f+.69f*u)*(1.f-p.aeration*(.47f-.20f*p.texturePhase));
        mist.fAngle=-p.rotation+.35f*p.spin*p.age;
        mist.dwColor=tint.mist|(uint32_t(123.f*fringe*(1.f-.34f*p.aeration))<<24); mist.dwSubTexture=0;
    }
}
}
