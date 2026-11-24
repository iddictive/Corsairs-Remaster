#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

namespace storm::metal::audio
{
enum class EnvironmentCueProfile : uint8_t { none, transient, filtered };

constexpr EnvironmentCueProfile ParseEnvironmentCueProfile(std::string_view name)
{
    if (name == "environment_transient") return EnvironmentCueProfile::transient;
    if (name == "environment_filter_only") return EnvironmentCueProfile::filtered;
    return EnvironmentCueProfile::none;
}

constexpr bool AllowsEnvironmentCue(EnvironmentCueProfile profile, bool positionedFX, bool looped, bool cached)
{
    return profile != EnvironmentCueProfile::none && positionedFX && !looped && !cached;
}

struct EnvironmentCueProcessing {
    uint16_t delayMs{};
    uint8_t lowPassBand{}; // Zero keeps the original mix path.
};

constexpr std::array<float, 4> kEnvironmentLowPassHz{14000.f, 8600.f, 4800.f, 2500.f};
constexpr uint16_t kMaxEnvironmentDelayMs = 360;
constexpr size_t kMaxPendingEnvironmentCues = 16;

constexpr bool CanQueueEnvironmentCue(EnvironmentCueProcessing cue, size_t pending, bool sceneRunning)
{
    return !cue.delayMs || (sceneRunning && pending < kMaxPendingEnvironmentCues);
}

constexpr EnvironmentCueProcessing EnvironmentCueAtDistance(EnvironmentCueProfile profile, float distance,
                                                            float nearDistance, float farDistance)
{
    if (profile == EnvironmentCueProfile::none || !(nearDistance >= 0.f) ||
        !(farDistance > nearDistance && farDistance < std::numeric_limits<float>::max()) ||
        !(distance >= 0.f && distance <= std::numeric_limits<float>::max())) return {};

    // An authored play curve in normalized scene distance, not a speed of sound.
    const float range = farDistance - nearDistance;
    const float relative = std::clamp((distance - nearDistance) / range, 0.0f, 1.0f);
    const float t = std::clamp((relative - .12f) / .88f, 0.0f, 1.0f);
    const float eased = t * t * (3.0f - 2.0f * t);
    uint8_t band = 0;
    if (relative >= .82f) band = 4;
    else if (relative >= .64f) band = 3;
    else if (relative >= .42f) band = 2;
    else if (relative >= .20f) band = 1;

    const auto delay = profile == EnvironmentCueProfile::transient ?
        static_cast<uint16_t>(kMaxEnvironmentDelayMs * eased + .5f) : uint16_t{0};
    return {delay, band};
}

constexpr uint64_t EnvironmentDelayFrames(uint16_t delayMs, uint32_t sampleRate)
{
    return uint64_t{sampleRate} * delayMs / 1000;
}
} // namespace storm::metal::audio
