#pragma once

#include <algorithm>
#include <cmath>

namespace storm::spectator_camera {

// PCS reports 12 units per wheel notch, even when consecutive frames both
// carry wheel motion and the state is ACTIVE; a remapped key has one edge.
inline float zoomSteps(bool activated, bool active, float value)
{
    if ((!activated && !active) || !std::isfinite(value) || value <= 0.f)
        return 0.f;
    if (value >= 12.f)
        return value / 12.f;
    return activated ? 1.f : 0.f;
}

inline constexpr float logWheelStep = .18f;

// User-chosen magnification belongs to the spectator, not to the current
// viewed object. Only the rendered transition is reseeded at a new view.
struct Dolly {
    float chosen = 0.f;
    float displayed = 0.f;

    void beginView() { displayed = chosen; }

    void advance(float keyDelta, float wheel, float seconds)
    {
        chosen = std::clamp(chosen + keyDelta + logWheelStep * wheel, -1.25f, 1.25f);
        displayed += (chosen - displayed) * (1.f - std::exp(-14.f * seconds));
    }
};

inline float keyboardLogDelta(bool closer, bool farther, float seconds, int &previousDirection)
{
    const int direction = int(farther) - int(closer);
    const bool edge = direction != 0 && direction != previousDirection;
    previousDirection = direction;
    const float dt = std::isfinite(seconds) ? std::clamp(seconds, 0.f, .1f) : 0.f;
    return float(direction) * (2.f * dt + (edge ? .10f : 0.f));
}

inline float orbitRadius(float neutralRadius, float logZoom, float minimum, float maximum)
{
    return std::clamp(neutralRadius * std::exp(logZoom), minimum, maximum);
}

// Game-view interpolation only. Manual aiming does not pass through this blend.
inline float clusterFollowBlend(float seconds, bool followingGroup)
{
    const float dt = std::clamp(seconds, 0.f, .1f);
    return 1.f - std::exp(-(followingGroup ? 7.f : 3.5f) * dt);
}

}
