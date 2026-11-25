#pragma once

#include "v_sound_service.h"
#include "third_party/miniaudio.h"
#include "audio_voice_policy.h"
#include "environment_cue_policy.h"
#include "acoustic_environment_bus.h"
#include "environment_variation.hpp"

#include <array>
#include <chrono>
#include <optional>
#include <memory>
#include <string>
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
        bool terminalStopping{};
        bool focusSuspended{};
        bool volumeSuspended{};
        bool underwaterAmbience{};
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
    ma_engine engine_{};
    storm::metal::audio::AcousticEnvironmentBus acousticBus_, seaCombatBus_;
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
    bool stoppingAll_{};
    bool active_{true};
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
