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
    static constexpr float maxCaptureSeconds = 1.15f;
    bool airborne = false, captured = false, waitForRelease = false;
    float clearSeconds = 0.f, settledSeconds = 0.f, capturedSeconds = 0.f;

    // Never trap Shift behind an endless capture; wait only for key release after explicit capture.
    bool powered(bool held) const { return held && !waitForRelease; }
    void observeKey(bool held) { if (!held) waitForRelease = false; }
    void forceRelease() { captured = false; clearSeconds = settledSeconds = capturedSeconds = 0.f; }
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
            captured = false;
            settledSeconds = 0.f;
            capturedSeconds = 0.f;
            return false;
        }
        if (!captured)
        {
            airborne |= clearSeconds >= departureSeconds;
            if (support >= .22f && (!thrust || (airborne && incomingNormalSpeed <= 0.f)))
            {
                captured = true;
                capturedSeconds = 0.f;
                waitForRelease = held;
            }
        }
        if (!captured) return false;
        capturedSeconds = dry ? 0.f : (capturedSeconds + dt);
        if (!dry && capturedSeconds >= maxCaptureSeconds && alignment > .70f)
            return true;
        const bool stable = support >= .40f && alignment > .9396926f &&
            std::abs(normalSpeed) <= 3.5f && tiltRateSq <= .64f;
        if (stable) settledSeconds += dt;
        else if (dry) settledSeconds = 0.f;
        else settledSeconds = std::max(0.f, settledSeconds - 1.5f * dt);
        return settledSeconds >= .12f;
    }
};
}
