#pragma once
#include "reactive_body.hpp"
#include "ship_base.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace storm::ship::phonk
{
struct JetHullCache
{
    std::shared_ptr<const contact::MaterialSnapshot> material;
    uint64_t revision = 0;
    uint64_t nativeStamp = 0;
};
// Contact, powered flight and the key latch are independent. Immersion is
// relative to the retained hull's floating displacement, not its mesh bounds.
struct ReactiveLanding
{
    static constexpr float departureSeconds = .075f;
    bool airborne = false, captured = false, waitForRelease = false;
    float clearSeconds = 0.f, settledSeconds = 0.f;

    bool powered(bool held) const { return held && !captured && !waitForRelease; }
    void observeKey(bool held) { if (!held) waitForRelease = false; }
    void interrupt() { clearSeconds = settledSeconds = 0.f; }
    void complete(bool held) { *this = {}; waitForRelease = held; }
    bool advance(float support, float incomingNormalSpeed, float normalSpeed, float alignment,
                 float tiltRateSq, float seconds, bool thrust)
    {
        const float dt = std::clamp(seconds, 0.f, .1f);
        const bool dry = support < .02f;
        if (!captured)
        {
            clearSeconds = dry ? std::min(departureSeconds, clearSeconds + dt) : 0.f;
            airborne |= clearSeconds >= departureSeconds;
        }
        // Permit lifting out of the initial water contact. Afterwards a
        // descending, loaded hull has landed even if Ctrl is still held.
        if (support >= .22f && (!thrust || (airborne && incomingNormalSpeed <= 0.f)))
            captured = true;
        if (!captured) return false;
        const bool stable = support >= .40f && alignment > .9396926f &&
            std::abs(normalSpeed) <= 3.5f && tiltRateSq <= .64f;
        if (stable) settledSeconds += dt;
        else if (dry) settledSeconds = 0.f;
        else settledSeconds = std::max(0.f, settledSeconds - 2.f * dt);
        return settledSeconds >= .14f;
    }
};

// Boost is a dry powered-flight input, not the water motor or a second
// steering owner. Braking wins, and release does not discard momentum.
inline bool ReactiveAirBoost(const ReactiveLanding &landing, bool wet, bool thrust, bool shift, bool brake)
{
    return landing.clearSeconds >= ReactiveLanding::departureSeconds && !landing.captured &&
        !wet && thrust && shift && !brake;
}

struct ReactiveJet
{
    std::shared_ptr<roundhouse::ReactiveWorld> world;
    JetHullCache hull;
    uint64_t nativeHullStamp = 0;
    float hullBottom = 0.f;
    std::unordered_map<entid_t, JetHullCache> neighbors;
    std::vector<roundhouse::ReactiveForce> forces;
    bool active = false, wet = false, preparationReported = false;
    ReactiveLanding landing;
    float buoyancy = 1.f, installedThrust = 0.f;
    uint64_t terrainStamp = 0;
    CVECTOR terrainCenter = CVECTOR(0.f);
    float terrainRadius = 0.f;
};
}
