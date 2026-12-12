#pragma once

#include <cstddef>
#include <cstdlib>

namespace storm_metal {

struct VisualEffectBudget {
    std::size_t maximumActive;
    std::size_t distantThreshold;

    // A full pool rejects new work; it never clears an existing effect.
    constexpr bool canAdmit(std::size_t active) const noexcept
    {
        return maximumActive == 0 || active < maximumActive;
    }

    constexpr bool checkDistant(std::size_t active) const noexcept
    {
        return distantThreshold != 0 && active >= distantThreshold;
    }
};

constexpr VisualEffectBudget visualEffectBudget(const char* setting) noexcept
{
    if (!setting || !setting[0] || setting[1])
        return {8192, 1800};
    switch (setting[0]) {
    case '0': return {4096, 900};
    case '2': return {16384, 3600};
    case '3': return {0, 0};
    default: return {8192, 1800};
    }
}

// The launch environment is immutable while the renderer is running.
inline const VisualEffectBudget& activeVisualEffectBudget() noexcept
{
    static const auto budget = visualEffectBudget(std::getenv("STORM_METAL_PARTICLE_BUDGET"));
    return budget;
}

} // namespace storm_metal
