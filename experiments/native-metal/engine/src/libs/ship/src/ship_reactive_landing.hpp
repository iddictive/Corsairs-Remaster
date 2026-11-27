#pragma once
#include <algorithm>
#include <cmath>

namespace storm::ship::phonk
{
// Contact, powered flight and the key latch are independent. Immersion is
// relative to the retained hull's floating displacement, not its mesh bounds.
struct ReactiveLanding
{
    static constexpr float departureSeconds = .075f;
    bool airborne = false, captured = false, waitForRelease = false;
    float clearSeconds = 0.f, settledSeconds = 0.f;

    bool powered(bool held) const { return held && !captured && !waitForRelease; }
    void observeKey(bool held) { if (!held) waitForRelease = false; }
    void interrupt() { clearSeconds = settledSeconds = 0.f; }
    void complete(bool held) { *this = {}; waitForRelease = held; }
    bool advance(float support, float incomingNormalSpeed, float normalSpeed, float alignment,
                 float tiltRateSq, float seconds, bool thrust, bool held)
    {
        const float dt = std::clamp(seconds, 0.f, .1f);
        const bool dry = support < .02f;
        clearSeconds = dry ? std::min(departureSeconds, clearSeconds + dt) : 0.f;
        if (captured && clearSeconds >= departureSeconds)
        {
            // The hull bounced clear without settling. Keep the resolved
            // pose and release only input capture. A held key from before
            // contact cannot re-enable thrust without a release/re-press.
            captured = false;
            settledSeconds = 0.f;
            return false;
        }
        if (!captured)
        {
            airborne |= clearSeconds >= departureSeconds;
            // Permit lifting out of the initial water contact. A descending,
            // loaded hull can then begin settling even if Ctrl is still held.
            if (support >= .22f && (!thrust || (airborne && incomingNormalSpeed <= 0.f)))
            {
                captured = true;
                waitForRelease = held;
            }
        }
        if (!captured) return false;
        const bool stable = support >= .40f && alignment > .9396926f &&
            std::abs(normalSpeed) <= 3.5f && tiltRateSq <= .64f;
        if (stable) settledSeconds += dt;
        else if (dry) settledSeconds = 0.f;
        else settledSeconds = std::max(0.f, settledSeconds - 2.f * dt);
        return settledSeconds >= .14f;
    }
};
}
