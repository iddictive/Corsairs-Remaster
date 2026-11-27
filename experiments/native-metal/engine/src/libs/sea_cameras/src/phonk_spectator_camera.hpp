#pragma once

#include <algorithm>
#include <cmath>

namespace storm::spectator_camera {

// Game-view interpolation only. Manual aiming does not pass through this blend.
inline float clusterFollowBlend(float seconds, bool followingGroup)
{
    const float dt = std::clamp(seconds, 0.f, .1f);
    return 1.f - std::exp(-(followingGroup ? 7.f : 3.5f) * dt);
}

}
