#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include "shared/vfx_light_message.hpp"

namespace storm_metal::sea_point_shadow {

struct LightSnapshot {
    uint64_t id{};
    float position[3]{};
    float range{};
    float color[3]{};
    bool enabled{};
    bool point{};
};

inline bool eligible(const LightSnapshot& light) {
    return light.id != 0 && light.enabled && light.point && light.range > .1f &&
           (light.color[0] > 0.f || light.color[1] > 0.f || light.color[2] > 0.f);
}

template <std::size_t Capacity>
std::size_t selectUnique(const LightSnapshot* snapshots, std::size_t count,
                         std::array<LightSnapshot, Capacity>& selected) {
    std::size_t written = 0;
    // Positions already share the receiver's camera origin. A distant
    // ship drawn first cannot monopolize the budget. Do not use the view
    // direction: a turn in place must not reassign shadow cubes.
    auto distance2 = [](const LightSnapshot& light) {
        const auto& p = light.position;
        return p[0]*p[0] + p[1]*p[1] + p[2]*p[2];
    };
    // Short-lived explosion sources must not lose all shadow slots to the
    // persistent lanterns on ships rendered earlier in the frame.
    for (unsigned pass = 0; pass != 2 && written < Capacity; ++pass) {
        const auto first = written;
        for (std::size_t slot = 0; slot < count; ++slot) {
            const auto& light = snapshots[slot];
            if (!eligible(light) || storm::vfx::isExplosionLight(light.id) != (pass == 0)) continue;
            bool duplicate = false;
            for (std::size_t previous = 0; previous < written; ++previous)
                duplicate |= selected[previous].id == light.id;
            if (duplicate) continue;
            auto index = written;
            while (index > first && distance2(light) < distance2(selected[index-1])) --index;
            if (index >= Capacity) continue;
            if (written < Capacity) ++written;
            for (auto i = written - 1; i > index; --i) selected[i] = selected[i-1];
            selected[index] = light;
        }
    }
    return written;
}

} // namespace storm_metal::sea_point_shadow
