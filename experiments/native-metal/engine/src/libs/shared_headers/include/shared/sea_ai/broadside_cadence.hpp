#pragma once

#include <algorithm>
#include <cstddef>

namespace storm::sea_broadside {
// Elapsed simulation seconds. Each gun occupies its own short timing stratum
// and jiggles inside it, not by independently picking an unbounded delay.
constexpr float Spread(float crewWindow, std::size_t count)
{
    if (count < 2) return 0.f;
    const float intervals = float(count - 1);
    const float quality = (std::clamp(crewWindow, 3.5f, 10.f) - 3.5f) / 6.5f;
    return .028f + intervals * (.020f + .007f * quality) +
           std::min(.14f + .026f * intervals, .40f) * quality;
}

constexpr float GunDelay(float crewWindow, std::size_t index, std::size_t count, float jitter)
{
    if (count < 2) return .040f;
    const float step = Spread(crewWindow, count) / float(count - 1);
    return .026f + (float(index) + .26f * std::clamp(jitter, 0.f, 1.f)) * step;
}
}
