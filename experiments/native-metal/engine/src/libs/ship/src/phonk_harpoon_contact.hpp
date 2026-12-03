#pragma once

#include <cmath>
#include <cstdint>

namespace storm::ship::phonk {

inline bool preferHarpoonTrace(float fraction, std::uint64_t actor, float bestFraction, std::uint64_t bestActor)
{
    return std::isfinite(fraction) && fraction >= 0.f && fraction <= 1.f &&
        (fraction < bestFraction || (fraction == bestFraction && actor < bestActor));
}

}
