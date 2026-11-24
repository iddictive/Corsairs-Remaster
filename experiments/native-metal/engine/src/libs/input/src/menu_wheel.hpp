#pragma once

#include <algorithm>
#include <cstdint>

namespace storm
{
// Menu rows are discrete selections, not a continuously scrolling viewport.
// Never queue a fling to keep changing the selection after a finger stops.
struct MenuWheelGesture
{
    float points = 0.f;
    uint32_t lastInput = 0, lastRow = 0;
    int direction = 0;
    bool stepped = false;

    constexpr int direct(float delta, uint32_t now, bool began)
    {
        if (began || now - lastInput > 180) *this = {};
        lastInput = now;
        if (!delta) return 0;
        const int sign = delta > 0.f ? 1 : -1;
        if (direction != sign) { points = 0.f; stepped = false; }
        direction = sign;
        constexpr float rowPoints = 42.f;
        constexpr uint32_t rowIntervalMs = 120;
        points = std::min(rowPoints, points + delta * sign);
        if (points < rowPoints || (stepped && now - lastRow < rowIntervalMs)) return 0;
        points = 0.f;
        lastRow = now;
        stepped = true;
        return sign;
    }
};

int CocoaMenuWheelRows(MenuWheelGesture &gesture, int fallback, float sdlY, uint32_t timestamp);
} // namespace storm
