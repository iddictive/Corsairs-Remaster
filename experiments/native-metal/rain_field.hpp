#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace storm_metal::rain {
// Four interleaved populations, including larger/faster drops and two ranges.
// Only the phase of each population is simulated. The eye chooses a periodic
// image, never the position of a live drop. No per-drop CPU records or uploads.
struct Lane { float shift[4], velocity[4]; };
struct Draw {
    Lane lanes[4]{};
    float sky[4]{}, sun[4]{}, towardSun[4]{};
};
static_assert(sizeof(Draw) == 176);

struct Field {
    static constexpr uint32_t limit = 5000;
    static constexpr float spanXZ[4] = {38.f, 84.f, 38.f, 84.f};
    static constexpr float spanY[4] = {28.f, 54.f, 28.f, 54.f};
    static constexpr float fall[4] = {19.0f, 22.5f, 25.0f, 21.0f};
    static constexpr float drift[4] = {.55f, .48f, .42f, .52f};
    std::array<std::array<double,3>,4> phase{};

    static float wind(float speed) { return std::isfinite(speed) ? std::clamp(speed, 0.f, 42.f) : 0.f; }
    void advance(uint32_t ms, float wx, float wz) {
        const double dt = double(ms) * .001;
        for (unsigned i=0; i<4; ++i) {
            auto &p = phase[i];
            p[0] = std::remainder(p[0] + wx*drift[i]*dt, double(spanXZ[i]));
            p[1] = std::remainder(p[1] - fall[i]*dt, double(spanY[i]));
            p[2] = std::remainder(p[2] + wz*drift[i]*dt, double(spanXZ[i]));
        }
    }
    Draw draw(float x, float y, float z, float wx, float wz) const {
        Draw d;
        for (unsigned i=0; i<4; ++i) {
            const auto &p = phase[i];
            d.lanes[i] = {
                {float(std::remainder((p[0]-x)/spanXZ[i],1.)+.5),
                 float(std::remainder((p[1]-y)/spanY[i],1.)+.5),
                 float(std::remainder((p[2]-z)/spanXZ[i],1.)+.5), spanXZ[i]},
                {wx*drift[i], -fall[i], wz*drift[i], spanY[i]}
            };
        }
        return d;
    }
};

inline constexpr char shader[] = R"MSL(
struct RainLane { float4 shift, velocity; };
struct RainDraw { RainLane lanes[4]; float4 sky, sun, towardSun; };
struct RainOut { float4 p [[position]]; float4 tint; float2 uv; };
uint rainMix(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16);
}
float rainUnit(uint n) { return float(n >> 8)*0x1.0p-24f; }
vertex RainOut rain_field_vs(uint id [[vertex_id]], const device RainDraw &d [[buffer(0)]],
                            constant BridgeU &b [[buffer(2)]]) {
    uint n=id/6, lane=n&3u;
    const device RainLane &l=d.lanes[lane];
    uint key=rainMix(n+31271u);
    float3 seed=float3(rainUnit(key),rainUnit(rainMix(key+1u)),rainUnit(rainMix(key+2u)));
    float size=rainUnit(rainMix(key+3u));
    float3 unit=fract(seed+l.shift.xyz)-.5f;
    float3 head=unit*float3(l.shift.w,l.velocity.w,l.shift.w);
    // Fade the old and new images to zero *before* each individual wrap.
    float edge=1.f-smoothstep(.36f,.49f,max(max(abs(unit.x),abs(unit.z)),abs(unit.y)));
    float distance=length(head);
    float admission=b.params.w*edge*smoothstep(.55f,1.8f,distance)*saturate(b.params.x-float(n));
    RainOut o={}; o.p=float4(2.f,2.f,0.f,1.f);
    if (admission<=0.f) return o;
    // Wind shear varies with world-space drop identity, not screen pixels.
    // Floaters close to the lens are broad and defocused, not bright wires.
    float flutter=seed.z-.5f;
    float exposure=mix(.006f,.019f,size*size);
    float3 velocity=l.velocity.xyz;
    velocity.y*=.91f+.18f*seed.x;
    velocity.xz+=float2(flutter,seed.y-.5f)*1.4f;
    float3 eyeHead=(b.view*float4(head,0.f)).xyz;
    float3 eyeTail=eyeHead-(b.view*float4(velocity,0.f)).xyz*exposure;
    float4 h=b.projection*float4(eyeHead,1.f), t=b.projection*float4(eyeTail,1.f);
    if (min(h.w,t.w)<.22f) return o;
    float2 viewport=max(b.params.yz,float2(1.f));
    float2 segment=(h.xy/h.w-t.xy/t.w)*viewport*.5f;
    float segmentPx=length(segment);
    float2 axis=segmentPx>.001f?segment/segmentPx:float2(0.f,1.f);
    float2 side=float2(-axis.y,axis.x);
    float opticalRadius=mix(.0035f,.010f,size);
    float footprint=opticalRadius*abs(b.projection[1].y)*viewport.y*.5f/h.w;
    float blur=1.f-smoothstep(1.6f,6.f,distance);
    float width=clamp(footprint+.5f,.72f,2.2f)+blur*1.25f;
    float2 q=bridgeCorner(id); float atHead=q.y*.5f+.5f;
    o.p=mix(t,h,atHead);
    o.p.xy+=(side*(q.x*width)+axis*(q.y*.48f))*(2.f/viewport)*o.p.w;
    float toward=saturate(dot(head/max(.001f,distance),d.towardSun.xyz));
    float3 light=sqrt(max(d.sky.rgb,float3(0.f)))*float3(.90f,.96f,1.f)
                 +d.sun.rgb*(.09f+.82f*toward*toward*toward*toward);
    // Unresolved streaks lose energy; looking along a falling drop still
    // gives a small glint rather than exploding a degenerate projected quad.
    o.tint=float4(min(light,float3(1.f)),admission*exp(-d.sky.w*distance)*mix(.34f,.76f,size)*
                  saturate(footprint/width)*(1.f-.64f*blur));
    o.uv=float2(q.x,atHead); return o;
}
fragment float4 rain_field_fs(RainOut o [[stage_in]]) {
    float across=saturate(1.f-o.uv.x*o.uv.x);
    float tail=smoothstep(0.f,.78f,o.uv.y);
    float cap=1.f-smoothstep(.78f,1.f,o.uv.y);
    return float4(o.tint.rgb,o.tint.a*across*across*(.07f+.93f*tail)*cap);
}
)MSL";
}

extern "C" bool StormMetalDrawRainField(void *device, const storm_metal::rain::Draw *draw, float drops);
