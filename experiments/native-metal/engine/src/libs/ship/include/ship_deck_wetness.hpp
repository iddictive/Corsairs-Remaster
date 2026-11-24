#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace storm::ship::deck_wetness
{
// Two float4s, copied into the Metal draw scope. All distances are in the
// hull model's local metres. wet is the combined visible liquid and dampness;
// film is only the surface liquid and drains faster.
struct Patch
{
    float x = 0.f, y = 0.f, z = 0.f, wet = 0.f;
    float radius = 0.f, flowX = 0.f, flowZ = 0.f, film = 0.f;
};
static_assert(sizeof(Patch) == 8 * sizeof(float));
using Patches = std::array<Patch, 4>;

// A root-local height query is prepared once, at hull admission. The four
// edge-splash patches retain their old meaning; a downpour can also wet
// the broad, highest exposed timber aft and amidships. No per-frame rays.
struct RainSurface
{
    static constexpr unsigned width = 5, depth = 12, samples = width * depth;
    float x0 = 0.f, z0 = 0.f, invX = 0.f, invZ = 0.f;
    std::array<float,samples> roof{};
    float liquid = 0.f, damp = 0.f;
    void advance(float dt, float rain, float slopeX, float slopeZ)
    {
        if (!(dt > 0.f) || !(invX > 0.f) || !(invZ > 0.f)) return;
        rain = std::isfinite(rain) ? std::clamp(rain,0.f,1.f) : 0.f;
        if (!rain && !liquid && !damp) return;
        const float slope = std::hypot(slopeX,slopeZ);
        const float drain = .19f + .64f*(std::isfinite(slope) ? std::min(slope,1.f) : 0.f);
        auto fill = [dt](float old, float input, float out) {
            const float equilibrium = input/(input+out);
            return equilibrium+(old-equilibrium)*std::exp(-(input+out)*dt);
        };
        liquid = fill(liquid,.72f*rain,drain);
        damp = fill(damp,.15f*rain,.016f);
        if (liquid < .0003f && !rain) liquid = 0.f;
        if (damp < .0003f && !rain) damp = 0.f;
    }
};

struct Cell
{
    float liquid = 0.f, damp = 0.f, flowX = 0.f, flowZ = 0.f;
    float priorLevel = 0.f;
    bool sampled = false;
};

inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float smooth(float x) { x = unit(x); return x*x*(3.f - 2.f*x); }

inline float deposition(Cell &cell, float dt, float level, float deckY,
                        float speed, float beam, float waveSplash)
{
    if (!(dt > 0.f) || !std::isfinite(level))
    {
        cell.sampled = false;
        return 0.f;
    }
    if (!std::isfinite(speed)) speed = 0.f;
    const float rise = cell.sampled ? (level - cell.priorLevel) / dt : 0.f;
    cell.sampled = true;
    cell.priorLevel = level;
    const float pressure = smooth((rise - .32f) / 2.1f);
    const float speedLoad = smooth((speed - .55f) / 7.2f);
    const float scale = std::clamp(std::sqrt(std::max(1.f, beam) / 10.f), .72f, 1.65f);
    // Same physical rise and forward loading used by ordinary bow spray, but
    // not its camera-dependent particle quota. Spray must reach deck height.
    const float climb = scale * (.15f + speedLoad * 1.4f + pressure * (.75f + .70f * speedLoad)
                                 + 2.4f * waveSplash);
    const float reachesDeck = smooth((level + climb - deckY + .12f) / .85f);
    return reachesDeck * (pressure * (.55f + speedLoad * .95f) + 2.0f * waveSplash);
}

inline void advance(Cell &cell, Patch &patch, float dt, float flux, float slopeX, float slopeZ)
{
    if (!(dt > 0.f) || !(patch.radius > 0.f)) return;
    if (!std::isfinite(slopeX)) slopeX = 0.f;
    if (!std::isfinite(slopeZ)) slopeZ = 0.f;
    // Film drains quickly, wood darkening lingers. Exact constant-input
    // reservoir updates avoid stronger deposition at a higher frame rate.
    const float fall = std::clamp(std::hypot(slopeX, slopeZ), 0.f, 1.f);
    const float drain = .31f + 1.1f * fall;
    const auto reservoir = [dt](float amount, float input, float out) {
        const float balance = input / (input + out);
        return unit(balance + (amount - balance) * std::exp(-(input + out) * dt));
    };
    cell.liquid = reservoir(cell.liquid, flux * 2.6f, drain);
    cell.damp = reservoir(cell.damp, flux * 1.6f, .075f);
    patch.wet = unit(.72f * cell.liquid + .48f * cell.damp);
    patch.film = cell.liquid;
    const float chase = 1.f - std::exp(-1.6f * dt);
    const float travel = patch.radius * 2.1f * cell.liquid;
    cell.flowX += (-slopeX * travel - cell.flowX) * chase;
    cell.flowZ += (-slopeZ * travel - cell.flowZ) * chase;
    patch.flowX = cell.flowX;
    patch.flowZ = cell.flowZ;
    if (patch.wet < .005f) patch.wet = 0.f;
}
}

#ifdef STORM_METAL_RENDERER_CONSUMERS
extern "C" bool StormMetalBeginShipDeckSurface(void* device, const float* rootWorld, const char* modelName,
                                              const storm::ship::deck_wetness::Patch* patches, uint32_t count,
                                              const storm::ship::deck_wetness::RainSurface* rain);
extern "C" void StormMetalEndShipDeckSurface(void* device);
#endif
