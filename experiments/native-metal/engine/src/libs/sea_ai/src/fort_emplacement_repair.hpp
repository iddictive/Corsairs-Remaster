#pragma once

#include <cstdint>

namespace storm::fort
{
class EmplacementRepair
{
public:
    static constexpr uint32_t IntervalMs = 60'000;

    // Use only active sea-scene time. Do not bank downtime or catch up a
    // backlog: any completed interval can attempt one repair at most.
    constexpr bool Tick(uint32_t elapsedMs, bool eligible)
    {
        if (!eligible)
        {
            Reset();
            return false;
        }
        if (!observedDamage)
        {
            observedDamage = true;
            return false;
        }
        if (elapsedMs < remainingMs)
        {
            remainingMs -= elapsedMs;
            return false;
        }
        remainingMs = IntervalMs;
        return true;
    }

    constexpr void Reset()
    {
        observedDamage = false;
        remainingMs = IntervalMs;
    }

private:
    uint32_t remainingMs = IntervalMs;
    bool observedDamage = false;
};
} // namespace storm::fort
