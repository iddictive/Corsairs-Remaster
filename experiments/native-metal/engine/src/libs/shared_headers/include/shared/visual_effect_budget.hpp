#pragma once

#include <cstddef>
#include <cstdlib>

namespace storm_metal {

struct VisualEffectBudget {
    std::size_t maximumActive;
    std::size_t distantThreshold;

    // A full pool rejects new work; it never clears an existing effect.
    constexpr bool isUnlimited() const noexcept
    {
        return maximumActive == 0;
    }

    constexpr bool canAdmit(std::size_t active) const noexcept
    {
        return maximumActive == 0 || active < maximumActive;
    }

    constexpr bool checkDistant(std::size_t active) const noexcept
    {
        return distantThreshold != 0 && active >= distantThreshold;
    }

    constexpr std::size_t clusterImpactLimit() const noexcept
    {
        if (maximumActive == 0) return 0;
        return maximumActive <= 4096 ? 24 : (maximumActive <= 8192 ? 48 : 96);
    }

    constexpr std::size_t trailCohortLimit() const noexcept
    {
        if (maximumActive == 0) return 0;
        return maximumActive <= 4096 ? 1024 : (maximumActive <= 8192 ? 2048 : 4096);
    }

    constexpr std::size_t trailFlashLimit() const noexcept
    {
        if (maximumActive == 0) return 0;
        return maximumActive <= 4096 ? 256 : (maximumActive <= 8192 ? 512 : 1024);
    }

    constexpr std::size_t trailHeadLimit() const noexcept
    {
        if (maximumActive == 0) return 0;
        return maximumActive <= 4096 ? 2048 : (maximumActive <= 8192 ? 4096 : 8192);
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
