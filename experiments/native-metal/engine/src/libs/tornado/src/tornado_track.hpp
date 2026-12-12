#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace tornado_track
{
// The foot sways by up to 121 m on *each* axis; spray adds another
// 25 m of orbit and 13 m of sprite radius. Reserve the full envelope,
// not just the current tip, plus two cells for sampling and drift.
constexpr float sway = 110.f;
constexpr float step = 20.f;
constexpr float clearance = std::numbers::sqrt2_v<float> * (10.f + sway + 1.2f) + 38.f + 2 * step;

struct Water
{
    uint64_t islandId = 0;
    float checkedX = 0, checkedZ = 0;

    template <class Island>
    bool offshore(Island *island, float x, float z)
    {
        if (!island)
        {
            islandId = 0;
            return true;
        }
        if (islandId && islandId == island->GetId() && std::hypot(x - checkedX, z - checkedZ) < step)
            return true;

        // Query the root island's resident depth maps even before the first
        // draw and beyond the camera's coast cache. Reuse the cleared area.
        auto land = [island](float px, float pz) {
            float depth;
            return island->GetDepthFast(px, pz, &depth) && depth >= -1.8f;
        };
        if (land(x, z))
            return false;
        constexpr float limit = int(clearance / step) * step;
        for (float dz = -limit; dz <= limit; dz += step)
            for (float dx = -limit; dx <= limit; dx += step)
                if (dx * dx + dz * dz <= clearance * clearance && land(x + dx, z + dz))
                    return false;
        islandId = island->GetId();
        checkedX = x;
        checkedZ = z;
        return true;
    }

    template <class Island>
    bool place(Island *island, float &x, float &z)
    {
        if (offshore(island, x, z))
            return true;
        for (float radius = clearance; radius <= 6400.f; radius *= 1.5f)
            for (int i = 0; i < 16; ++i)
            {
                const float angle = i * std::numbers::pi_v<float> / 8.f;
                const float px = x + radius * std::sin(angle), pz = z + radius * std::cos(angle);
                if (offshore(island, px, pz))
                {
                    x = px;
                    z = pz;
                    return true;
                }
            }
        return false;
    }

    template <class Island>
    void drift(Island *island, float dt, float &x, float &z, float &dx, float &dz)
    {
        const float speed = std::hypot(dx, dz);
        // Never jump across a headland in accelerated time.
        const int steps = island ? std::max(1, int(std::ceil(speed * dt / step))) : 1;
        for (int i = 0; i < std::min(steps, 128); ++i)
        {
            const float t = dt / steps;
            if (!offshore(island, x + dx * t, z + dz * t))
            {
                // Prefer bending along the shoreline to reversing course.
                bool clear = false;
                for (int turn : {1, -1, 2, -2, 3, -3, 4})
                {
                    const float a = turn * std::numbers::pi_v<float> / 4.f;
                    const float vx = dx * std::cos(a) - dz * std::sin(a);
                    const float vz = dx * std::sin(a) + dz * std::cos(a);
                    if (!offshore(island, x + vx * t, z + vz * t))
                        continue;
                    dx = vx;
                    dz = vz;
                    clear = true;
                    break;
                }
                if (!clear)
                    return;
            }
            x += dx * t;
            z += dz * t;
        }
    }
};
}
