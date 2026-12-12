#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ship_track_surface
{
// A moving hull leaves foam at fixed arc-length stations. Carry the remainder
// between frames instead of restarting a one-metre grid at each frame boundary.
struct Stations
{
    unsigned count = 0;
    double first = 0.0;
    double remainder = 0.0;
};

inline Stations stations(double remainder, double movement, double spacing)
{
    const double total = remainder + movement;
    const auto count = static_cast<unsigned>(total / spacing);
    return {count, spacing - remainder, total - count * spacing};
}

inline float smooth(float x)
{
    x = std::clamp(x, 0.f, 1.f);
    return x*x*(3.f-2.f*x);
}

// Follow both edges, even at distance. Refine a span only when it covers
// several surface samples, fading curvature in without changing the topology.
template<class Sample, class Mix, class Emit>
void projectRow(unsigned columns, float width, float range, Sample sample, Mix mix, Emit emit)
{
    const float spacing = std::max(1.f, range*.02f);
    const float last = float(columns-1);
    const auto left = sample(0.f), right = sample(1.f);
    emit(0u,0.f,left);
    emit(columns-1,1.f,right);
    const auto refine = [&](auto &self, unsigned lo, unsigned hi, const auto &a, const auto &b) -> void {
        if (hi-lo < 2) return;
        const unsigned mid = (lo+hi)/2;
        const float u = float(mid)/last;
        const float detail = smooth(width*float(hi-lo)/(last*spacing)-1.f);
        auto point = mix(a,b,float(mid-lo)/float(hi-lo));
        if (detail>0.f) point = mix(point,sample(u),detail);
        emit(mid,u,point);
        self(self,lo,mid,a,point);
        self(self,mid,hi,point,b);
    };
    refine(refine,0u,columns-1,left,right);
}

constexpr float sailingSpeed = 20.f;

inline float lifetimeScale(float speed)
{
    // Ordinary sailing keeps the authored persistence. At debug speeds foam
    // disperses faster so a bright ribbon doesn't extend for over a kilometre;
    // this only affects foam, not the propagating displacement field.
    return 1.f / std::sqrt(1.f + std::max(0.f, speed - sailingSpeed) / 65.f);
}

// The outer atlas's crests lie about two thirds of a tile apart. At high
// speed nominal spreading alone leaves both crests inside the narrow wash.
// Open them over the hull transit, then continue the authored lateral drift.
struct Release
{
    float inverseTransit, extraWidth;

    float widthGain(float age) const { return extraWidth * smooth(age * inverseTransit); }
    float onset(float age) const { return smooth(4.f * age * inverseTransit); }
};

inline Release release(float speed, float distanceToStern, float width = 0.f, float beam = 0.f)
{
    const float rate = std::max(sailingSpeed, speed);
    return {rate / std::max(1.f, distanceToStern),
            std::max(0.f, 1.5f*beam-width) * (1.f-sailingSpeed/rate)};
}

inline float ribbonCoverage(float turbulence)
{
    // The sea shader supplies broken surface froth, not an opaque decal.
    // Keep a continuous textured core through its gaps and at the handoff.
    return 1.f - .65f * smooth((turbulence-.03f)/.49f);
}

inline float evolveWidth(float initial, float lateralSpeed, float time, float life)
{
    return std::max(.1f, initial + lateralSpeed * time * (1.f - .5f * time / life));
}

inline float value(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return static_cast<float>(x >> 8) * (1.f / 16777216.f);
}

inline float coherent(double x, uint32_t seed)
{
    const auto i = static_cast<uint32_t>(x);
    const auto t = static_cast<float>(x - i);
    return std::lerp(value(i ^ seed), value((i + 1) ^ seed), t*t*(3.f - 2.f*t));
}

struct FoamCoordinates
{
    float u, v, coverage;
};

struct FoamRow
{
    float v, port, starboard, offset, decay;

    FoamCoordinates at(float across) const
    {
        const float side = std::lerp(port, starboard, across);
        const float interior = 4.f * across * (1.f - across);
        return {across + interior * offset,
                v + .19f * (side - .5f),
                1.f - decay * (.15f + .85f * (1.f - side) * (1.f - side))};
    }
};

inline FoamRow foam(double distance, double period, double wrapOrigin, float age, uint32_t seed)
{
    // The baked texture carries the crest detail, not the repeating rhythm.
    // A nonperiodic, bounded warp and different persistent coverage on either
    // side break up matching tiles without moving the vertices off the wake.
    const float longPatch = coherent(distance / (4.5 * period), seed);
    const float port = coherent(distance / 11., seed ^ 0x68bc21ebu);
    const float starboard = coherent(distance / 13., seed ^ 0x02e5be93u);
    return {static_cast<float>(distance / period - wrapOrigin) + .8f*longPatch,
            port, starboard, .11f*(port-starboard),
            std::lerp(.38f, .91f, std::clamp(age, 0.f, 1.f))};
}
} // namespace ship_track_surface
