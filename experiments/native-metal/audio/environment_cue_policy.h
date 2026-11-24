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

// Cinematic one-shots use game-authored distances and timing, not a
// propagation model. An overlap selects one recording, never two attacks.
struct CinematicTailMix { float gain{}; uint16_t delayMs{}; bool selected{}; };
constexpr CinematicTailMix CinematicTailAt(float distance, float start, float end, float gain, float pick, float nearEnd)
{
    if (!(start>0.f && end>start && end<std::numeric_limits<float>::max() &&
          distance>=start && gain>0.f && gain<=1.f)) return {};
    const auto smooth=[](float t) { t=std::clamp(t,0.f,1.f); return t*t*(3.f-2.f*t); };
    const float normalized=(distance-start)/(end-start);
    // End the overlap at the original near cue's reach, not a percentage
    // of the far range. Otherwise the near cutoff creates a silent annulus.
    const float authoredHandoff=nearEnd>start && nearEnd<end ? nearEnd : start;
    const bool selected=distance>=authoredHandoff ||
                        pick<smooth((distance-start)/(authoredHandoff-start));
    if (!selected) return {};
    if (normalized>=1.f) return {0.f,0,true};
    const float fade=1.f-smooth(normalized);
    return {gain*fade*fade, static_cast<uint16_t>(180.f + 1220.f*smooth(normalized)), true};
}

constexpr uint64_t EnvironmentDelayFrames(uint16_t delayMs, uint32_t sampleRate)
{
    return uint64_t{sampleRate} * delayMs / 1000;
}
} // namespace storm::metal::audio
