#pragma once
#include "c_vector.h"
#include <cstdint>

// Main-thread handoff: the displayed sea camera is borrowed for REALIZE only.
// World simulation restores its own view for EXECUTE; audio must not borrow that
// transient view for pass detection or for the mix. No audio callback reads this.
namespace storm::sea_observer_listener {
struct Snapshot {
    CVECTOR position{}, angles{};
    uint64_t revision{};
    bool active{};
};
inline Snapshot displayed{};
inline void clear() { displayed.active = false; }
inline void publish(const CVECTOR &position, const CVECTOR &angles, uint64_t revision)
{
    displayed = {position, angles, revision, true};
}
inline bool read(CVECTOR &position, CVECTOR &angles, uint64_t revision)
{
    if (!displayed.active || displayed.revision != revision) return false;
    position = displayed.position;
    angles = displayed.angles;
    return true;
}
}
