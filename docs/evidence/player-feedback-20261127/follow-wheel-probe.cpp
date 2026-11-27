// Test the exact production sampler, including continuing and accumulated wheel input.
#include "phonk_spectator_camera.hpp"
#include <cassert>
#include <limits>

int main()
{
    using storm::spectator_camera::zoomSteps;
    using storm::spectator_camera::keyboardLogDelta;
    int direction = 0;
    assert(keyboardLogDelta(true, false, 0.f, direction) == -.10f);
    assert(keyboardLogDelta(true, false, .05f, direction) == -.10f);
    assert(keyboardLogDelta(false, false, .05f, direction) == 0.f);
    assert(keyboardLogDelta(false, true, 0.f, direction) == .10f);
    assert(keyboardLogDelta(false, true, .05f, direction) == .10f);
    assert(keyboardLogDelta(true, true, .05f, direction) == 0.f);
    assert(keyboardLogDelta(false, true, .5f, direction) == .30f);
    assert(keyboardLogDelta(false, false, .05f, direction) == 0.f);
    const auto signedSteps = [](bool inDn, bool inHeld, float in, bool outDn, bool outHeld, float out) {
        return zoomSteps(outDn, outHeld, out) - zoomSteps(inDn, inHeld, in);
    };
    assert(signedSteps(true, false, 12, false, false, 0) == -1);
    assert(signedSteps(false, true, 24, false, false, 0) == -2);
    assert(signedSteps(false, false, 0, true, false, 12) == 1);
    assert(signedSteps(false, false, 0, false, true, 36) == 3);
    assert(signedSteps(false, true, 24, false, true, 24) == 0);
    assert(signedSteps(true, false, 1, false, false, 0) == -1);
    assert(signedSteps(false, true, 1, false, false, 0) == 0); // existing key edge
    assert(zoomSteps(false, false, 48) == 0); // release/locked frame
    assert(zoomSteps(true, false, 0) == 0);
    assert(zoomSteps(true, true, std::numeric_limits<float>::infinity()) == 0);
    assert(zoomSteps(true, true, std::numeric_limits<float>::quiet_NaN()) == 0);
    // The oldest close view's neutral 35 was already clipped to 45. Both
    // directions must move immediately from the displayed distance, not 35.
    using storm::spectator_camera::orbitRadius;
    constexpr float delta = storm::spectator_camera::logWheelStep;
    constexpr float shownNeutral = 45.f;
    assert(orbitRadius(shownNeutral, 0.f, 24.f, 6000.f) == 45.f);
    assert(orbitRadius(shownNeutral, -delta, 24.f, 6000.f) < 45.f);
    assert(orbitRadius(shownNeutral, delta, 24.f, 6000.f) > 45.f);
    assert(orbitRadius(shownNeutral, -1.25f, 24.f, 6000.f) == 24.f);
    assert(orbitRadius(3000.f, 1.25f, 24.f, 6000.f) == 6000.f);
}
