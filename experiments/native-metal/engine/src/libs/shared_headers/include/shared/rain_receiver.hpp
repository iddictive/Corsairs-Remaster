#pragma once
#include <algorithm>
#include <cmath>

namespace storm::rain {
inline float rate(float visualDrops) {
    return std::isfinite(visualDrops) && visualDrops >= 1.f ? std::min(visualDrops / 5000.f,1.f) : 0.f;
}

// These quantities belong to the person, not their current position on the
// ground. Shelter stops deposition; entering it does not instantly dry a coat.
struct Body {
    float film = 0.f, absorbed = 0.f;
    void advance(float dt, float incident) {
        if (!(dt > 0.f) || !std::isfinite(dt)) return;
        incident = std::isfinite(incident) ? std::clamp(incident,0.f,1.f) : 0.f;
        if (!incident && !film && !absorbed) return;
        auto reservoir = [=](float old,float capture,float drain) {
            const float input = incident * capture, balance = input/(input+drain);
            const float result = balance + (old-balance)*std::exp(-(input+drain)*dt);
            return !incident && result < .001f ? 0.f : result;
        };
        film = reservoir(film,.88f,.31f);
        absorbed = reservoir(absorbed,.29f,.026f);
    }
};

// Shared synchronous renderer bridge; an annotated animated body, never the
// global animation technique, enrolls its draw. Shadow/ID passes never step it.
extern "C" bool StormMetalBeginRainBody(void *device, float film, float absorbed);
extern "C" void StormMetalEndRainBody(void *device);
}
