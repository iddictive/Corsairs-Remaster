#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace storm::metal::audio
{
// Route only explicitly tagged, spatial ambience/FX. Speech can also be
// positional, so a 3D flag alone is not an admission signal.
enum class AcousticSpace : uint8_t { unknown, openWater, shoreline, interior, submerged, seaCombatWater };
enum class AcousticVoice : uint8_t { bypass, worldAmbience, worldEffect };

constexpr bool AllowsAcousticSend(AcousticVoice voice, bool spatial)
{
    return spatial && (voice == AcousticVoice::worldAmbience || voice == AcousticVoice::worldEffect);
}

// Stereo insert for the admitted world-only bus, post spatialization and
// upstream of the master endpoint. One owner runs Process and Reset on the
// audio thread (or while stopped). The scene passes a snapshot per callback.
class AcousticEnvironment
{
public:
    explicit AcousticEnvironment(uint32_t sampleRate)
        : enabled_(sampleRate >= 8000 && sampleRate <= 96000)
    {
        if (!enabled_) return;
        const auto delay = [sampleRate](uint32_t ms) { return (sampleRate * ms + 500) / 1000; };
        leftEarly_ = delay(17);
        rightEarly_ = delay(23);
        leftTail_ = delay(43);
        rightTail_ = delay(53);
        smooth_ = 1.f - std::exp(-1.f / (.035f * sampleRate));
        damping_ = 1.f - std::exp(-1.f / (.00013f * sampleRate));
    }

    void Reset()
    {
        cursor_ = available_ = 0;
        history_ = false;
        filterL_ = filterR_ = earlyGain_ = tailGain_ = 0.f;
    }

    void Process(float *stereo, size_t frames, AcousticSpace space, float waterGain = 1.f)
    {
        if (!enabled_ || !stereo) return;
        const float early = space == AcousticSpace::interior ? .16f : space == AcousticSpace::shoreline ? .095f :
                            space == AcousticSpace::seaCombatWater ? .064f * waterGain : 0.f;
        const float tail = space == AcousticSpace::interior ? .15f : space == AcousticSpace::shoreline ? .045f :
                           space == AcousticSpace::seaCombatWater ? .030f * waterGain : 0.f;
        const float feedback = space == AcousticSpace::interior ? .47f : space == AcousticSpace::seaCombatWater ? .19f : .26f;
        const bool excluded = space == AcousticSpace::submerged || space == AcousticSpace::unknown;
        if (excluded && !history_) return;
        if (excluded)
        {
            // Completely dry during exclusion, with no stale material from a
            // previous location becoming audible if a new bus starts quickly.
            Reset();
            return;
        }
        if (!history_ && early == 0.f) return;
        history_ = true;
        for (size_t i = 0; i < frames; ++i)
        {
            const auto tap = [this](uint32_t delay, uint32_t channel) {
                return delay <= available_ ? ring_[(cursor_ - delay) & mask][channel] : 0.f;
            };
            const auto eL = tap(leftEarly_, 0), eR = tap(rightEarly_, 1);
            filterL_ += damping_ * (tap(leftTail_, 0) - filterL_);
            filterR_ += damping_ * (tap(rightTail_, 1) - filterR_);
            earlyGain_ += smooth_ * (early - earlyGain_);
            tailGain_ += smooth_ * (tail - tailGain_);
            const float left = stereo[2*i], right = stereo[2*i+1];
            ring_[cursor_] = {left + feedback * filterR_, right - feedback * filterL_};
            stereo[2*i] = left + earlyGain_ * (.75f * eL + .25f * eR) + tailGain_ * filterL_;
            stereo[2*i+1] = right + earlyGain_ * (.75f * eR + .25f * eL) + tailGain_ * filterR_;
            cursor_ = (cursor_ + 1) & mask;
            if (available_ < mask) ++available_;
            if (early == 0.f && earlyGain_ < 1.e-5f && tailGain_ < 1.e-5f)
            {
                Reset();
                return;
            }
        }
    }

private:
    static constexpr uint32_t mask = 8191;
    bool enabled_ = false, history_ = false;
    uint32_t cursor_ = 0, available_ = 0, leftEarly_ = 0, rightEarly_ = 0, leftTail_ = 0, rightTail_ = 0;
    float smooth_ = 0.f, damping_ = 0.f, filterL_ = 0.f, filterR_ = 0.f, earlyGain_ = 0.f, tailGain_ = 0.f;
    std::array<std::array<float,2>,mask+1> ring_{};
};
} // namespace storm::metal::audio
