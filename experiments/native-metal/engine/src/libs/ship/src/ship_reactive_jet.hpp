#pragma once
#include "reactive_body.hpp"
#include "ship_base.h"
#include "ship_reactive_landing.hpp"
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
    bool submarine = false, submarineLatch = false;
    ReactiveLanding landing;
    float buoyancy = 1.f, installedThrust = 0.f;
    uint64_t terrainStamp = 0;
    CVECTOR terrainCenter = CVECTOR(0.f);
    float terrainRadius = 0.f;
};
}
