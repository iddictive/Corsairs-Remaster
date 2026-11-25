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
    uint32_t delayMs{};
    uint8_t lowPassBand{}; // Zero keeps the original mix path.
};

constexpr std::array<float, 4> kEnvironmentLowPassHz{14000.f, 8600.f, 4800.f, 2500.f};
constexpr uint16_t kMaxEnvironmentDelayMs = 360;
constexpr size_t kMaxPendingEnvironmentCues = 32;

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

// The impact rumble is an authored game-space layer. Hand it off
// continuously instead of randomly choosing a close or distant recording.
struct ImpactAcousticMix { float direct{1.f}; float rumble{}; uint16_t delayMs{}; };
constexpr ImpactAcousticMix ImpactAcoustics(float distance, float nearStart, float nearEnd, float farEnd, float gain)
{
    if (!(distance >= nearStart && nearStart > 0.f && nearEnd > nearStart && farEnd > nearEnd &&
          farEnd <= 1000000.f && gain > 0.f && gain <= 1.f)) return {};
    const auto smooth=[](float t) { t=std::clamp(t,0.f,1.f); return t*t*(3.f-2.f*t); };
    const float blend=smooth((distance-nearStart)/(nearEnd-nearStart));
    const float far=std::clamp((distance-nearEnd)/(farEnd-nearEnd),0.f,1.f);
    const float rolloff=(1.f-smooth(std::clamp((far-.72f)/.28f,0.f,1.f)))/(1.f+2.8f*far);
    return {1.f-blend, gain*blend*rolloff, static_cast<uint16_t>(120.f+1380.f*smooth(far))};
}
// Fictional presentation timing. A 1.5km game-space report should take
// about 1.1 seconds, not fall several seconds behind the visible battle.
// Keep direct one-shots and powered moving emissions on the same time law.
inline constexpr float kGameAudioTravelUnitsPerSecond = 1372.f;
inline constexpr uint32_t kMotorEmissionIntervalMs = 26;
constexpr uint32_t GameSoundPropagationMs(float distance, float nearField)
{
    if (!(distance > nearField && nearField >= 0.f && distance < 1000000.f)) return 0;
    return static_cast<uint32_t>(std::min(120000.f, (distance-nearField)*(1000.f/kGameAudioTravelUnitsPerSecond)) + .5f);
}
constexpr float FlybyTailGain(float phase)
{
    const float t=std::clamp((phase-.83f)/.17f,0.f,1.f);
    return (1.f-t)*(1.f-t)*(1.f+2.f*t);
}

constexpr uint64_t EnvironmentDelayFrames(uint16_t delayMs, uint32_t sampleRate)
{
    return uint64_t{sampleRate} * delayMs / 1000;
}
} // namespace storm::metal::audio
