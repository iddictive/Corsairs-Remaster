#pragma once

#include "v_sound_service.h"
#include "third_party/miniaudio.h"
#include "audio_voice_policy.h"
#include "environment_cue_policy.h"
#include "acoustic_environment_bus.h"
#include "environment_variation.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class INIFILE;

class SoundService final : public VSoundService
{
  public:
    SoundService();
    ~SoundService() override;

    bool Init() override;
    uint32_t RunSection() override { return SECTION_EXECUTE; }
    void RunStart() override;
    void RunEnd() override {}

    TSD_ID SoundPlay(const char *, eSoundType, eVolumeType, bool, bool, bool, int32_t, const CVECTOR *, float,
                     float, int32_t, float, int32_t) override;
    TSD_ID SoundDuplicate(TSD_ID) override;
    void SoundSet3DParam(TSD_ID, eSoundMessage, const void *) override;
    bool SoundTrackMotor(TSD_ID, const CVECTOR &) override;
    void SoundStop(TSD_ID, int32_t) override;
    void SoundRelease(TSD_ID) override;
    void SoundSetVolume(TSD_ID, float) override;
    bool SoundIsPlaying(TSD_ID) override;
    int32_t SoundGetPosition(TSD_ID) override;
    void SoundRestart(TSD_ID) override;
    void SoundResume(TSD_ID, int32_t) override;
    void SetMasterVolume(float, float, float) override;
    void GetMasterVolume(float *, float *, float *) override;
    void SetPitch(float) override;
    float GetPitch() override { return pitch_; }
    void SetCameraPosition(const CVECTOR &) override;
    void SetCameraOrientation(const CVECTOR &, const CVECTOR &) override;
    void ResetScheme() override;
    bool SetScheme(const char *) override;
    bool AddScheme(const char *) override;
    void SetEnabled(bool) override;
    void LoadAliasFile(const char *) override;
    void SetActiveWithFade(bool) override;

  private:
    using AudioClock = std::chrono::steady_clock;
    struct MotorTrace {
        struct Emission { CVECTOR world; AudioClock::time_point time; };
        std::array<Emission, 48> samples{};
        size_t head{}, count{};
        uint64_t revision{};
        bool interceptor{};
        bool kalibr{};
        bool ownShip{};
        float nearRange{-1.f}, farRange{-1.f}, reportSpread{};
        AudioClock::time_point refreshed{};
        bool arrived{};
    };
    struct Slot {
        ma_sound sound{};
        std::unique_ptr<MotorTrace> motor;
        std::string path;
        std::string impactAlias;
        std::string cannonAlias;
        CVECTOR impactPosition{};
        std::chrono::steady_clock::time_point impactStarted{};
        std::optional<AudioClock::time_point> environmentArrival;
        uint64_t environmentPauseRevision{};
        std::chrono::steady_clock::time_point cannonStarted{};
        eSoundType type{};
        eVolumeType volumeType{};
        float volume{1.0f};
        float aliasVolume{1.0f};
        float mixGain{1.0f};
        float loopMixGain{1.f};
        float pitchVariation{1.0f};
        float distanceGain{1.f};
        float fadeNear{-1.f}, fadeFar{-1.f}, reportSpread{};
        storm::metal::audio::VoiceClass voiceClass{storm::metal::audio::VoiceClass::ordinary};
        uint16_t stamp{};
        bool initialized{};
        bool looped{};
        bool paused{};
        bool masterPaused{};
        bool timeScalePaused{};
        bool terminalStopping{};
        bool focusSuspended{};
        bool volumeSuspended{};
        bool underwaterAmbience{};
        bool fireLoop{};
        bool cinematicTail{};
        bool ownShipCannon{};
        bool movingFlyby{};
        CVECTOR flybyCenter{}, flybyDirection{};
        float flybySeconds{1.5f}, flybyGain{1.f};
        ma_uint64 flybyStartFrame{};
    };

    static constexpr size_t kSlots = 4095;
    std::array<Slot, kSlots> slots_{};
    storm::metal::audio::HullContactEpisodes<CVECTOR> hullContactEpisodes_;
    struct EnvironmentBus { ma_lpf_node node{}; bool attempted{}; bool attached{}; };
    std::array<EnvironmentBus, storm::metal::audio::kEnvironmentLowPassHz.size()*2> environmentBuses_{};
    size_t pendingEnvironmentCues_{};
    size_t motorVoices_{};
    size_t interceptorMotorVoices_{};
    struct PendingCinematicTail {
        std::string alias, path;
        CVECTOR position{};
        float gain{}, range{}, pitchVariation{1.f};
        AudioClock::time_point arrival{};
        uint64_t pauseRevision{};
    };
    std::array<PendingCinematicTail, 64> cinematicTails_{};
    size_t cinematicTailCount_{};
    void ClearCinematicTails();
    void AdvanceCinematicTails(AudioClock::time_point now);
    bool QueueCinematicTail(PendingCinematicTail);
    struct AirReport {
        std::string name;
        CVECTOR position{};
        eSoundType type{};
        int32_t fadeMs{};
        float nearRange{}, farRange{}, volume{}, rank{};
        AudioClock::time_point emitted{}, arrival{};
        uint64_t revision{};
        float freeNear{};
    };
    std::array<AirReport, 192> airReports_{};
    size_t airReportCount_{};
    void SyncListener();
    void ClearAirReports();
    void QueueAirReport(AirReport);
    void AdvanceAirReports(AudioClock::time_point);
    void UpdateFlyby(Slot &, ma_uint64 frame);
    TSD_ID Play(const char *, eSoundType, eVolumeType, bool, bool, bool, int32_t,
                const CVECTOR *, float, float, float, bool cinematicTail, float pitchVariation = 1.f, bool arrived = false);
    class FxLimiterBus final : private ma_node_base
    {
      public:
        FxLimiterBus() : ma_node_base{} {}
        FxLimiterBus(const FxLimiterBus &) = delete;
        FxLimiterBus &operator=(const FxLimiterBus &) = delete;

        bool Attach(ma_engine &engine, ma_sound &voice) { return AttachOutput(engine, &voice); }

        bool AttachOutput(ma_engine &engine, ma_node *upstream)
        {
            if (!attached_)
            {
                const auto channels = ma_engine_get_channels(&engine);
                const auto rate = ma_engine_get_sample_rate(&engine);
                if (channels != 2 || rate < 8000 || rate > 96000) return false;
                static const ma_node_vtable vtable{Process, nullptr, 1, 1,
                    MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};
                auto config = ma_node_config_init();
                config.vtable = &vtable;
                config.pInputChannels = &channels;
                config.pOutputChannels = &channels;
                if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, this) != MA_SUCCESS)
                    return false;
                if (ma_node_attach_output_bus(this, 0, ma_engine_get_endpoint(&engine), 0) != MA_SUCCESS)
                {
                    ma_node_uninit(this, nullptr);
                    return false;
                }
                attack_ = 1.f - std::exp(-1.f / (0.0003f * static_cast<float>(rate)));
                release_ = 1.f - std::exp(-1.f / (0.085f * static_cast<float>(rate)));
                env_ = 0.f;
                attached_ = true;
            }
            return ma_node_attach_output_bus(upstream, 0, this, 0) == MA_SUCCESS;
        }

        void Uninit()
        {
            if (!attached_) return;
            ma_node_uninit(this, nullptr);
            attached_ = false;
            env_ = 0.f;
        }

      private:
        static float SoftClipSample(float x)
        {
            constexpr float knee = 0.88f;
            constexpr float ceiling = 0.98f;
            const float ax = std::abs(x);
            if (ax <= knee) return x;
            const float y = knee + (ceiling - knee) * std::tanh((ax - knee) / (ceiling - knee));
            return x < 0.f ? -y : y;
        }

        static void Process(ma_node *node, const float **input, ma_uint32 *read,
                            float **output, ma_uint32 *written)
        {
            auto &bus = *static_cast<FxLimiterBus *>(static_cast<ma_node_base *>(node));
            const auto frames = std::min(*read, *written);
            if (!input || !input[0])
            {
                std::fill_n(output[0], frames * 2, 0.f);
                if (bus.env_ > 1.e-6f)
                {
                    bus.env_ *= std::pow(1.f - bus.release_, static_cast<float>(frames));
                    if (bus.env_ <= 1.e-6f) bus.env_ = 0.f;
                }
                *read = *written = frames;
                return;
            }
            const float *in = input[0];
            float *out = output[0];
            constexpr float threshold = 0.85f;
            for (ma_uint32 i = 0; i < frames; ++i)
            {
                const float l = in[2 * i];
                const float r = in[2 * i + 1];
                const float level = std::max(std::abs(l), std::abs(r));
                const float coeff = level > bus.env_ ? bus.attack_ : bus.release_;
                bus.env_ += coeff * (level - bus.env_);
                const float gain = bus.env_ > threshold ? threshold / bus.env_ : 1.f;
                out[2 * i] = SoftClipSample(l * gain);
                out[2 * i + 1] = SoftClipSample(r * gain);
            }
            *read = *written = frames;
        }

        float attack_{};
        float release_{};
        float env_{};
        bool attached_{};
    };

    class SeaCombatFxBus final : private ma_node_base
    {
      public:
        SeaCombatFxBus() : ma_node_base{} {}
        SeaCombatFxBus(const SeaCombatFxBus &) = delete;
        SeaCombatFxBus &operator=(const SeaCombatFxBus &) = delete;

        void SetScene(storm::metal::audio::AcousticSpace space, uint64_t location, float reflection = 1.f)
        {
            if (location != location_) { location_ = location; ++generation_; }
            reflection_.store(reflection, std::memory_order_relaxed);
            scene_.store((generation_ << 3) | static_cast<uint32_t>(space), std::memory_order_relaxed);
        }

        bool Attach(ma_engine &engine, FxLimiterBus &sink, ma_sound &voice) { return AttachOutput(engine, sink, &voice); }

        bool AttachOutput(ma_engine &engine, FxLimiterBus &sink, ma_node *upstream)
        {
            if (!attached_)
            {
                const auto channels = ma_engine_get_channels(&engine);
                const auto rate = ma_engine_get_sample_rate(&engine);
                if (channels != 2 || rate < 8000 || rate > 96000) return false;
                static const ma_node_vtable vtable{Process, nullptr, 1, 1,
                    MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};
                auto config = ma_node_config_init();
                config.vtable = &vtable;
                config.pInputChannels = &channels;
                config.pOutputChannels = &channels;
                effect_.emplace(rate);
                if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, this) != MA_SUCCESS)
                {
                    effect_.reset();
                    return false;
                }
                if (!sink.AttachOutput(engine, this))
                {
                    ma_node_uninit(this, nullptr);
                    effect_.reset();
                    return false;
                }
                attached_ = true;
            }
            return ma_node_attach_output_bus(upstream, 0, this, 0) == MA_SUCCESS;
        }

        void Uninit()
        {
            if (!attached_) return;
            ma_node_uninit(this, nullptr);
            attached_ = false;
            effect_.reset();
        }

      private:
        static void Process(ma_node *node, const float **input, ma_uint32 *read,
                            float **output, ma_uint32 *written)
        {
            auto &bus = *static_cast<SeaCombatFxBus *>(static_cast<ma_node_base *>(node));
            const auto scene = bus.scene_.load(std::memory_order_relaxed);
            if (scene >> 3 != bus.observedGeneration_)
            {
                bus.observedGeneration_ = scene >> 3;
                bus.effect_->Reset();
            }
            const auto frames = std::min(*read, *written);
            if (input && input[0])
                std::memcpy(output[0], input[0], frames * 2 * sizeof(float));
            else
                std::fill_n(output[0], frames * 2, 0.f);
            bus.effect_->Process(output[0], frames, static_cast<storm::metal::audio::AcousticSpace>(scene & 7u),
                bus.reflection_.load(std::memory_order_relaxed));
            *read = *written = frames;
        }

        std::optional<storm::metal::audio::AcousticEnvironment> effect_;
        std::atomic<uint32_t> scene_{0};
        std::atomic<float> reflection_{1.f};
        uint64_t location_{0};
        uint32_t generation_{0}, observedGeneration_{0};
        bool attached_{false};
    };

    // Only the opt-in tour records the engine mix. The callback owns the
    // cursor until ma_engine_uninit joins it; no disk I/O on the audio thread.
    bool muteOutput_ = false;
    std::vector<float> tourMix_;
    size_t tourSamples_ = 0;
    ma_engine engine_{};
    FxLimiterBus fxBus_;
    storm::metal::audio::AcousticEnvironmentBus acousticBus_;
    SeaCombatFxBus seaCombatBus_;
    bool seaCombatScene_{};
    storm::metal::audio::AcousticSpace acousticSpace_{};
    bool initialized_{};
    bool enabled_{true};
    float fxVolume_{0.5f};
    float musicVolume_{0.5f};
    float speechVolume_{0.5f};
    float pitch_{1.0f};
    float underwaterBlend_{};
    float combatBedGain_{1.f};
    float combatBedHoldSeconds_{};
    void NoteForegroundCombat(float audibleLevel);
    bool AdvanceCombatBed(float seconds);
    TSD_ID underwaterAmbience_{SOUND_INVALID_ID};
    uint32_t underwaterRetryMs_{};
    bool underwaterAmbienceStopped_{};
    bool soundsStopped_{};
    bool timeScalePaused_{};
    bool stoppingAll_{};
    bool active_{true};
    AudioClock::time_point gameNow_{};
    AudioClock::time_point lastWallNow_{};
    AudioClock::time_point AdvanceAudioClock();
    bool HasSchemeChannel(std::string_view aliasName) const;
    struct Choice { std::string name; float weight{1}; };
    struct Alias {
        std::vector<Choice> choices, cinematicTails;
        float cinematicStart{-1}, cinematicEnd{-1}, cinematicGain{.27f};
        float minDistance{-1}, maxDistance{-1}, volume{-1}, loopMixGain{1.f};
        float startOffset{}, playbackPitch{1.f};
        int priority{128};
        bool variation{};
        bool authoredDistanceFade{};
        bool airPropagation{};
        storm::metal::audio::VariationState variationState{}, tailVariationState{};
        storm::metal::audio::EnvironmentCueProfile environmentProfile{};
    };
    struct SchemeChannel { std::string name; int minDelay{}; int maxDelay{}; int remaining{}; float volume{1}; bool looped{}; TSD_ID id{}; };
    std::unordered_map<std::string, Alias> aliases_;
    std::vector<SchemeChannel> schemes_;

    Slot *Find(TSD_ID);
    void Release(Slot &, bool rebalance = true);
    void StopVoice(Slot &, int32_t fadeMs);
    void ClearEnvironmentArrival(Slot &);
    bool AdvanceEnvironmentArrival(Slot &, AudioClock::time_point now, uint64_t pauseRevision, bool sceneRunning);
    bool AttachEnvironmentFilter(ma_sound &, uint8_t band, bool seaCombat = false);
    void ApplyEnvironmentCue(Slot &, storm::metal::audio::EnvironmentCueProcessing, bool seaCombat);
    bool AdvanceMotorVoice(Slot &, AudioClock::time_point now, const ma_vec3f &worldListener);
    bool RefreshAuthoredDistance(Slot &, const ma_vec3f &listener);
    float EffectiveVolume(const Slot &) const;
    void ApplyVolumeLifecycle(Slot &, bool allowOneShotStart = false);
    void PrepareChargeReplacement();
    void RetireCannonVoice(Slot &);
    void RebalanceCannonVoices();
    void RebalanceImpactVoices(const Slot *excluded = nullptr);
    std::string ResolvePath(const char *) const;
    void InitAliases();
    void AddAlias(INIFILE &, const char *);
    std::string Select(const std::vector<Choice> &) const;
    bool AddSchemeChannel(const char *, bool);
    void ProcessSchemes();
};
