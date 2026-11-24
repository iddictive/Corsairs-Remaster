#pragma once

#include <algorithm>
#include <cstdint>

namespace storm::ui
{
// Optional default stop in the same logical coordinates as the thumb.
struct SliderDefaultDetent
{
    float position = -1.f;
    float radius = 0.f;

    constexpr bool enabled() const { return position >= 0.f && position <= 1.f && radius > 0.f; }

    constexpr int32_t index(int32_t steps) const { return quantize(position, steps); }

    constexpr int32_t quantize(float fraction, int32_t steps) const
    {
        return static_cast<int32_t>(fraction * steps + (enabled() ? .5f : 0.f));
    }

    constexpr bool contains(float x, float center) const
    {
        return enabled() && x >= center - radius && x <= center + radius;
    }

    constexpr int32_t drag(float x, float first, float last, float center, int32_t steps) const
    {
        if (contains(x, center) || last <= first)
            return index(steps);
        return quantize(std::clamp((x - first) / (last - first), 0.f, 1.f), steps);
    }

    constexpr int32_t step(int32_t current, int32_t requested, int32_t steps) const
    {
        if (!enabled())
            return requested;
        const auto stop = index(steps);
        // Fast keyboard repeats pause at the exact default, but the next key
        // can leave it immediately. Fine adjustments never get trapped.
        if ((current < stop && requested > stop) || (current > stop && requested < stop))
            return stop;
        return requested;
    }
};
} // namespace storm::ui
