#include "shared/perf_capture.hpp"
#include "sound_service.h"

#include "core.h"
#include "v_file_service.h"
#include "vma.hpp"
#include "dx9render.h"
#include "math3d/matrix.h"
#include "shared/sea_camera_medium.hpp"
#include "shared/sea_observer_listener.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <limits>

CREATE_SERVICE(SoundService)

static void ApplySpatialRange(ma_sound &sound)
{
    if (ma_sound_get_attenuation_model(&sound) != ma_attenuation_model_exponential) return;
    // Keep the tail decaying beyond authored maxDistance instead of clamping its gain.
    ma_sound_set_max_distance(&sound, std::numeric_limits<float>::max());
    // Exponential attenuation needs a positive reference distance; use the engine default.
    if (ma_sound_get_min_distance(&sound) <= 0.0f) ma_sound_set_min_distance(&sound, 1.0f);
}

static void FadeVoiceIn(ma_sound &sound, int32_t fadeMs)
{
    // The fader multiplies the slot gain; it is an envelope, not another mixer.
    if (fadeMs > 0) ma_sound_set_fade_in_milliseconds(&sound, 0.0f, 1.0f, fadeMs);
}

static void SetWorldVoicePosition(ma_sound &sound, const CVECTOR &position)
{
    const auto p = storm::metal::audio::ReflectAudioZ(position);
    ma_sound_set_position(&sound, p.x, p.y, p.z);
}

static float ListenerDistanceSquared(const CVECTOR &source, const ma_vec3f &listener)
{
    const float dx = source.x - listener.x;
    const float dy = source.y - listener.y;
    const float dz = source.z - listener.z;
    return dx * dx + dy * dy + dz * dz;
}

// Near-simultaneous splashes in one patch can share a sound. Separate
// bearings right beside the listener must remain audible in both channels.
static bool SameAcousticPatch(const CVECTOR &a, const CVECTOR &b, const ma_vec3f &ear, float radiusSquared)
{
    if ((~(a-b)) > radiusSquared) return false;
    const CVECTOR listener(ear.x, ear.y, ear.z);
    const auto u = a-listener, v = b-listener;
    const float uu = ~u, vv = ~v;
    if (uu < 1.f || vv < 1.f) return true; // No stable direction directly at the ear.
    const float dot = u | v;
    return dot > 0.f && dot*dot >= .64f*uu*vv;
}

static std::string Lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

static bool IsPauseableFxType(eVolumeType volumeType, eSoundType type, bool looped)
{
    const bool spatial = type == PCM_3D || type == MP3_3D;
    return volumeType == VOLUME_FX && (spatial || looped);
}

SoundService::SoundService() = default;

SoundService::~SoundService()
{
    for (auto &slot : slots_) Release(slot, false);
    for (auto &bus : environmentBuses_)
        if (bus.attached) ma_lpf_node_uninit(&bus.node, nullptr);
    acousticBus_.Uninit();
    seaCombatBus_.Uninit();
    fxBus_.Uninit();
    if (initialized_) {
        const auto channels = ma_engine_get_channels(&engine_);
        const auto rate = ma_engine_get_sample_rate(&engine_);
        ma_engine_uninit(&engine_);
        if (!tourMix_.empty()) {
            if (auto *stream = std::fopen("tour-mix.f32", "wb")) {
                const auto written = std::fwrite(tourMix_.data(), sizeof(float), tourSamples_, stream);
                std::fclose(stream);
                std::fprintf(stderr, "[TourMix] rate=%u channels=%u samples=%zu full=%d\n",
                             rate, channels, written, tourSamples_ == tourMix_.size());
            }
        }
    }
}

bool SoundService::Init()
{
    auto config = ma_engine_config_init();
    muteOutput_ = std::getenv("STORM_BENCH_OFFSCREEN") != nullptr;
    if (const auto *capture = std::getenv("STORM_BENCH_AUDIO"); muteOutput_ || (capture && !std::strcmp(capture, "1"))) {
        if (capture) tourMix_.resize(2 * 48000 * (std::getenv("STORM_BENCH_PASSAGE") ? 120 : 60));
        config.pProcessUserData = this;
        config.onProcess = [](void *user, float *pcm, ma_uint64 frames) {
            auto &service = *static_cast<SoundService *>(user);
            if (!pcm) return;
            const size_t count = std::min<size_t>(frames * ma_engine_get_channels(&service.engine_),
                                                  service.tourMix_.size() - service.tourSamples_);
            if (count) std::memcpy(service.tourMix_.data() + service.tourSamples_, pcm, count * sizeof(float));
            service.tourSamples_ += count;
            storm::perf::mixSamples.store(service.tourSamples_, std::memory_order_relaxed);
            if (service.muteOutput_) std::fill_n(pcm, frames * ma_engine_get_channels(&service.engine_), 0.f);
        };
    }
    initialized_ = ma_engine_init(&config, &engine_) == MA_SUCCESS;
    core.Trace(initialized_ ? "Native audio: miniaudio initialized" : "Native audio: device initialization failed");
    if (initialized_)
    {
        lastWallNow_ = AudioClock::now();
        gameNow_ = lastWallNow_;
        InitAliases();
    }
    return initialized_;
}

SoundService::AudioClock::time_point SoundService::AdvanceAudioClock()
{
    const auto wallNow = AudioClock::now();
    if (lastWallNow_ == AudioClock::time_point{})
    {
        lastWallNow_ = wallNow;
        gameNow_ = wallNow;
        return gameNow_;
    }
    const auto wallDelta = wallNow - lastWallNow_;
    lastWallNow_ = wallNow;
    if (wallDelta <= AudioClock::duration::zero() || !active_ || !enabled_ || soundsStopped_)
        return gameNow_;
    const float rawScale = core.GetTimeScale();
    if (!(rawScale > 0.f) || !std::isfinite(rawScale))
        return gameNow_;
    const double clampedScale = std::clamp(static_cast<double>(rawScale), 0.0, 16.0);
    const auto boundedWall = std::min(
        wallDelta, std::chrono::duration_cast<AudioClock::duration>(std::chrono::milliseconds(2000)));
    const auto scaledDelta = std::chrono::duration_cast<AudioClock::duration>(
        std::chrono::duration<double, AudioClock::duration::period>(
            static_cast<double>(boundedWall.count()) * clampedScale));
    gameNow_ += scaledDelta;
    return gameNow_;
}

bool SoundService::HasSchemeChannel(std::string_view aliasName) const
{
    for (const auto &channel : schemes_)
        if (Lower(channel.name) == aliasName) return true;
    return false;
}

void SoundService::SyncListener()
{
    CVECTOR pos{}, angles{};
    if (!storm::sea_observer_listener::read(pos, angles, core.GetScenePauseRevision())) {
        auto *rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
        if (!rs) return;
        float perspective{};
        rs->GetCamera(pos, angles, perspective);
    }
    if (!std::isfinite(~pos) || !std::isfinite(~angles)) return;
    SetCameraPosition(pos);
    CMatrix camera;
    camera.BuildMatrix(angles);
    SetCameraOrientation(camera.Vz(), camera.Vy());
}

void SoundService::RunStart()
{
    if (!initialized_) return;
    const float rawScale = core.GetTimeScale();
    const bool nowTimeScalePaused = !(rawScale > 0.f) || !std::isfinite(rawScale);
    if (nowTimeScalePaused != timeScalePaused_)
    {
        timeScalePaused_ = nowTimeScalePaused;
        if (timeScalePaused_)
        {
            for (auto &slot : slots_)
            {
                if (!slot.initialized || !IsPauseableFxType(slot.volumeType, slot.type, slot.looped)) continue;
                if (slot.terminalStopping)
                {
                    ma_sound_stop(&slot.sound);
                    Release(slot, false);
                    continue;
                }
                if (!slot.timeScalePaused)
                {
                    slot.timeScalePaused = true;
                    if (!slot.paused && !slot.focusSuspended && !slot.volumeSuspended &&
                        !slot.masterPaused && !slot.environmentArrival && ma_sound_is_playing(&slot.sound))
                        ma_sound_stop(&slot.sound);
                }
            }
        }
        else
        {
            for (auto &slot : slots_)
            {
                if (!slot.initialized || !slot.timeScalePaused) continue;
                slot.timeScalePaused = false;
                if (slot.terminalStopping || slot.paused || slot.focusSuspended ||
                    slot.volumeSuspended || slot.masterPaused || slot.environmentArrival || soundsStopped_)
                    continue;
                if (slot.looped || !ma_sound_at_end(&slot.sound))
                    ApplyVolumeLifecycle(slot, true);
            }
        }
    }
    const float depth = storm::sea_camera_medium::depth();
    // LoadLocation creates the entity directly from the authored location
    // record, so its type and environment.sea reflect the current scene.
    const auto acousticLocation = core.GetEntityId("location");
    const auto *sceneEntity = core.GetEntityPointer(acousticLocation);
    const auto *scene = sceneEntity ? sceneEntity->AttributesPointer : nullptr;
    const auto *type = scene ? scene->GetAttribute("type") : nullptr;
    const auto *environment = scene ? scene->GetAttributeClass("environment") : nullptr;
    const auto *sea = environment ? environment->GetAttribute("sea") : nullptr;
    acousticSpace_ = storm::metal::audio::ClassifyAcousticSpace(type ? type : "",
        sea && std::strcmp(sea, "true") == 0, depth);
    acousticBus_.SetScene(acousticSpace_, acousticLocation);
    const auto seaScene = core.GetEntityId("sea");
    seaCombatScene_ = seaScene != 0;
    const float reflection = std::isfinite(depth) ? .22f + .78f/(1.f + std::abs(depth)/110.f) : .65f;
    seaCombatBus_.SetScene(!seaCombatScene_ || timeScalePaused_ ?
        storm::metal::audio::AcousticSpace::unknown : depth > 0.f ?
        storm::metal::audio::AcousticSpace::submerged : storm::metal::audio::AcousticSpace::seaCombatWater,
        seaScene, reflection);

    const float target = std::isfinite(depth) ? std::clamp(depth / 1.5f, 0.0f, 1.0f) : 0.0f;
    const float oldBlend = underwaterBlend_;
    const float step = std::min(core.GetDeltaTime() * 0.002f, 0.2f);
    if (!std::isfinite(depth) && timeScalePaused_)
        underwaterBlend_ = 0.0f;
    else if (!timeScalePaused_)
        underwaterBlend_ += std::clamp(target - underwaterBlend_, -step, step);
    const bool mediumChanged = oldBlend != underwaterBlend_;
    SyncListener();
    const auto now = AdvanceAudioClock();
    AdvanceAirReports(now);
    AdvanceCinematicTails(now);
    const auto audioFrame = ma_engine_get_time_in_pcm_frames(&engine_);
    const auto pauseRevision = pendingEnvironmentCues_ ? core.GetScenePauseRevision() : 0;
    const bool sceneRunning = !pendingEnvironmentCues_ || (active_ && !soundsStopped_ && !timeScalePaused_);
    const auto listener = ma_engine_listener_get_position(&engine_, 0);
    const float bedStepSec = (timeScalePaused_ || soundsStopped_ || !active_ || !enabled_)
        ? 0.f
        : (core.GetDeltaTime() * .001f * std::clamp(rawScale, 0.f, 16.f));
    const bool combatBedChanged = AdvanceCombatBed(bedStepSec);
    bool cannonPerspectiveChanged = false;
    for (auto &slot : slots_)
    {
        if (!slot.initialized) continue;
        if (slot.motor && !slot.terminalStopping &&
            !AdvanceMotorVoice(slot, now, storm::metal::audio::ReflectAudioZ(listener))) continue;
        if (slot.movingFlyby && !slot.timeScalePaused && !slot.masterPaused && !soundsStopped_)
            UpdateFlyby(slot, audioFrame);
        const bool distanceChanged = RefreshAuthoredDistance(slot, listener);
        cannonPerspectiveChanged |= distanceChanged && slot.voiceClass == storm::metal::audio::VoiceClass::cannon;
        if (slot.environmentArrival)
        {
            if (distanceChanged) ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
            if (!AdvanceEnvironmentArrival(slot, now, pauseRevision, sceneRunning)) continue;
        }
        if (slot.terminalStopping && !ma_sound_is_playing(&slot.sound)) { Release(slot); continue; }
        if (!slot.looped && !slot.paused && !slot.focusSuspended && !slot.masterPaused && !slot.timeScalePaused &&
            ma_sound_at_end(&slot.sound)) { Release(slot); continue; }
        const bool bedChanged = combatBedChanged && slot.looped && slot.volumeType == VOLUME_FX &&
            !slot.underwaterAmbience && !slot.motor && !slot.fireLoop;
        if ((mediumChanged || distanceChanged || bedChanged) && !slot.underwaterAmbience)
        {
            if ((slot.volumeSuspended || (distanceChanged && slot.looped)) && !soundsStopped_ && !timeScalePaused_)
                ApplyVolumeLifecycle(slot);
            else ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
        }
    }
    if (cannonPerspectiveChanged) RebalanceCannonVoices();
    const bool schemeOwnsUnderwater = HasSchemeChannel("underwater_al");
    auto *ambience = Find(underwaterAmbience_);
    if (underwaterBlend_ <= 0.0f || schemeOwnsUnderwater)
    {
        if (ambience) Release(*ambience);
        underwaterAmbience_ = SOUND_INVALID_ID;
        if (underwaterBlend_ <= 0.0f)
        {
            underwaterRetryMs_ = 0;
            underwaterAmbienceStopped_ = false;
        }
    }
    else if (ambience)
    {
        if (mediumChanged)
        {
            ambience->volume = 0.35f * underwaterBlend_;
            if (ambience->volumeSuspended && !soundsStopped_ && !timeScalePaused_) ApplyVolumeLifecycle(*ambience);
            else ma_sound_set_volume(&ambience->sound, EffectiveVolume(*ambience));
        }
    }
    else if (!underwaterAmbienceStopped_ && !soundsStopped_ && !timeScalePaused_ && active_ && step > 0.0f)
    {
        const uint32_t elapsed = core.GetDeltaTime();
        underwaterRetryMs_ = elapsed >= underwaterRetryMs_ ? 0 : underwaterRetryMs_ - elapsed;
        if (underwaterRetryMs_ == 0)
        {
            // Cache first so the alias's authored gain cannot burst before the fade.
            underwaterAmbience_ = SoundPlay("underwater_al", PCM_STEREO, VOLUME_FX, true, true,
                                            false, 0, nullptr, -1, -1, 0, 0.0f, 128);
            if (auto *created = Find(underwaterAmbience_))
            {
                created->underwaterAmbience = true;
                created->volume = 0.35f * underwaterBlend_;
                SoundResume(underwaterAmbience_, 0);
            }
            else underwaterRetryMs_ = 1000;
        }
    }
    ProcessSchemes();
}

std::string SoundService::ResolvePath(const char *name) const
{
    if (!name || !*name) return {};
    std::string value(name);
    std::replace(value.begin(), value.end(), '\\', '/');
    std::filesystem::path path(value);
    const std::string lower = Lower(value);
    if (!path.is_absolute() && lower.rfind("resource/sounds/", 0) != 0) path = std::filesystem::path("resource/sounds") / path;
    return path.lexically_normal().string();
}

bool SoundService::RefreshAuthoredDistance(Slot &slot, const ma_vec3f &listener)
{
    if (!storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar)) return false;
    const auto p = ma_sound_get_position(&slot.sound);
    const float distance = std::sqrt(ListenerDistanceSquared(CVECTOR(p.x, p.y, p.z), listener));
    const float gain = storm::metal::audio::SpatialReportGain(distance, slot.fadeNear, slot.fadeFar, slot.reportSpread);
    if (gain == slot.distanceGain) return false;
    slot.distanceGain = gain;
    return true;
}

float SoundService::EffectiveVolume(const Slot &slot) const
{
    if (slot.motor && !slot.motor->arrived) return 0.f;
    float group = fxVolume_;
    if (slot.volumeType == VOLUME_MUSIC) group = musicVolume_;
    else if (slot.volumeType == VOLUME_SPEECH) group = speechVolume_;
    const float mediumGain = slot.underwaterAmbience ? 1.0f : 1.0f - 0.65f * underwaterBlend_;
    const float bedGain = (slot.looped && slot.volumeType == VOLUME_FX &&
                           !slot.underwaterAmbience && !slot.motor && !slot.fireLoop)
        ? combatBedGain_ : 1.f;
    return enabled_ ? slot.volume * slot.mixGain * slot.loopMixGain * group * mediumGain * slot.distanceGain * bedGain * slot.flybyGain : 0.0f;
}

void SoundService::NoteForegroundCombat(float audibleLevel)
{
    const float target = storm::metal::audio::CombatBedTarget(audibleLevel);
    if (target >= .95f) return;
    combatBedHoldSeconds_ = .28f;
    if (target >= combatBedGain_) return;
    combatBedGain_ = target;
    for (auto &slot : slots_)
        if (slot.initialized && slot.looped && slot.volumeType == VOLUME_FX &&
            !slot.underwaterAmbience && !slot.motor && !slot.fireLoop)
            ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
}

bool SoundService::AdvanceCombatBed(float seconds)
{
    if (combatBedGain_ >= 1.f) return false;
    seconds = std::clamp(seconds, 0.f, .10f);
    combatBedHoldSeconds_ -= seconds;
    if (combatBedHoldSeconds_ > 0.f || seconds <= 0.f) return false;
    combatBedGain_ += (1.f - combatBedGain_) * (1.f - std::exp(-3.8f * seconds));
    if (combatBedGain_ > .995f) combatBedGain_ = 1.f;
    return true;
}

void SoundService::RebalanceCannonVoices()
{
    const auto listener = ma_engine_listener_get_position(&engine_, 0);
    float audibleLoad = 0.f;
    for (auto &slot : slots_)
    {
        if (!slot.initialized || slot.terminalStopping || slot.paused || slot.focusSuspended ||
            slot.voiceClass != storm::metal::audio::VoiceClass::cannon || ma_sound_at_end(&slot.sound)) continue;
        if (slot.type != PCM_3D && slot.type != MP3_3D) {
            audibleLoad += storm::metal::audio::CannonAudibleLoad(slot.volume);
            continue;
        }
        const auto p = ma_sound_get_position(&slot.sound);
        const float distance = std::sqrt(ListenerDistanceSquared(CVECTOR(p.x,p.y,p.z), listener));
        const bool authored = storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar);
        const float gain = storm::metal::audio::CannonVoiceAudibility(distance,
            authored ? slot.fadeNear : ma_sound_get_min_distance(&slot.sound),
            slot.fadeFar, slot.volume, authored, slot.reportSpread);
        audibleLoad += storm::metal::audio::CannonAudibleLoad(gain);
    }
    const float gain = storm::metal::audio::CannonMixGain(audibleLoad);
    for (auto &slot : slots_)
    {
        if (!slot.initialized || slot.voiceClass != storm::metal::audio::VoiceClass::cannon)
            continue;
        slot.mixGain = gain;
        ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
    }
}

void SoundService::RetireCannonVoice(Slot &voice)
{
    size_t retiring = 0;
    Slot *oldest = nullptr;
    for (auto &slot : slots_)
    {
        if (!slot.initialized || !slot.terminalStopping ||
            slot.voiceClass != storm::metal::audio::VoiceClass::cannon) continue;
        ++retiring;
        if (!oldest || slot.cannonStarted < oldest->cannonStarted) oldest = &slot;
    }
    if (retiring >= storm::metal::audio::kMaxRetiringCannonVoices && oldest) Release(*oldest);
    ma_sound_stop_with_fade_in_milliseconds(&voice.sound, storm::metal::audio::kCannonReplacementFadeMs);
    voice.terminalStopping = true;
}

void SoundService::PrepareChargeReplacement()
{
    for (auto &slot : slots_)
    {
        if (!slot.initialized || slot.voiceClass != storm::metal::audio::VoiceClass::chargeSelection)
            continue;
        if (slot.terminalStopping)
        {
            Release(slot);
            continue;
        }
        ma_sound_stop_with_fade_in_milliseconds(&slot.sound,
                                                 storm::metal::audio::kChargeReplacementFadeMs);
        slot.terminalStopping = true;
    }
}

void SoundService::RebalanceImpactVoices(const Slot *excluded)
{
    std::array<Slot *, kSlots> active;
    const auto listener = storm::metal::audio::ReflectAudioZ(ma_engine_listener_get_position(&engine_, 0));
    size_t count = 0;
    for (auto &slot : slots_)
    {
        if (&slot != excluded && slot.initialized && !slot.terminalStopping && !slot.environmentArrival &&
            !slot.impactAlias.empty() &&
            !ma_sound_at_end(&slot.sound))
            active[count++] = &slot;
    }
    for (size_t i = 0; i < count; ++i)
    {
        auto &slot = *active[i];
        size_t localCopies = 0;
        for (size_t j = 0; j < count; ++j)
        {
            const auto &other = *active[j];
            if (slot.type != other.type || slot.impactAlias != other.impactAlias) continue;
            if (SameAcousticPatch(slot.impactPosition, other.impactPosition, listener,
                                  storm::metal::audio::kSpatialRepeatRadiusSquared))
                ++localCopies;
        }
        slot.mixGain = slot.impactAlias == "phonk_missile_flyby"
            ? 1.f/std::sqrt(1.f+.44f*float(localCopies ? localCopies-1 : 0))
            : storm::metal::audio::ImpactMixGain(localCopies);
        ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
    }
}

void SoundService::ApplyVolumeLifecycle(Slot &slot, bool allowOneShotStart)
{
    const float effective = EffectiveVolume(slot);
    ma_sound_set_volume(&slot.sound, effective);
    if (slot.terminalStopping || slot.environmentArrival || (!slot.looped && !allowOneShotStart))
        return;
    if (!active_)
    {
        // Remember a requested start without reviving a cached or stopped slot.
        if (!slot.paused) slot.focusSuspended = true;
        return;
    }
    if (slot.masterPaused || slot.timeScalePaused)
        return;
    constexpr float EPSILON = 0.001f;
    const ma_uint64 fadeMs = slot.motor && slot.motor->kalibr ? 125 : 200;
    const bool movingFade = slot.looped && storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar);
    const float threshold = (movingFade && slot.volumeSuspended) ? EPSILON * 2.f : EPSILON;
    if (slot.looped && effective <= threshold)
    {
        if (!slot.volumeSuspended)
        {
            ma_sound_stop_with_fade_in_milliseconds(&slot.sound, fadeMs);
            slot.volumeSuspended = true;
        }
        return;
    }
    if (slot.paused || slot.focusSuspended)
        return;
    if (slot.volumeSuspended)
    {
        ma_sound_reset_stop_time_and_fade(&slot.sound);
        // A ship or camera crossing the local water range continues the loop,
        // rather than retriggering its identical first splash at the boundary.
        if (!movingFade) ma_sound_seek_to_pcm_frame(&slot.sound, 0);
        FadeVoiceIn(slot.sound, fadeMs);
        slot.volumeSuspended = false;
    }
    if (!ma_sound_is_playing(&slot.sound))
        ma_sound_start(&slot.sound);
}

void SoundService::ClearEnvironmentArrival(Slot &slot)
{
    if (!slot.environmentArrival) return;
    slot.environmentArrival.reset();
    slot.environmentPauseRevision = 0;
    --pendingEnvironmentCues_;
}

bool SoundService::AdvanceEnvironmentArrival(Slot &slot, AudioClock::time_point now, uint64_t, bool sceneRunning)
{
    if (!active_ || !enabled_)
    {
        Release(slot);
        return false;
    }
    if (!sceneRunning || soundsStopped_ || slot.masterPaused || slot.timeScalePaused)
        return true;
    if (*slot.environmentArrival > now) return true;
    ClearEnvironmentArrival(slot);
    if (!slot.impactAlias.empty()) RebalanceImpactVoices();
    if (ma_sound_start(&slot.sound) == MA_SUCCESS) return true;
    Release(slot);
    return false;
}

bool SoundService::AttachEnvironmentFilter(ma_sound &sound, uint8_t band, bool seaCombat)
{
    constexpr auto bands = storm::metal::audio::kEnvironmentLowPassHz.size();
    if (band == 0 || band > bands) return false;
    auto &bus = environmentBuses_[band - 1 + (seaCombat ? bands : 0)];
    if (!bus.attempted)
    {
        bus.attempted = true;
        const auto channels = ma_engine_get_channels(&engine_);
        const auto rate = ma_engine_get_sample_rate(&engine_);
        if (!rate || !channels) return false;
        const auto cutoff = std::min(storm::metal::audio::kEnvironmentLowPassHz[band - 1], rate * .45f);
        const auto config = ma_lpf_node_config_init(channels, rate, cutoff, 2);
        if (ma_lpf_node_init(ma_engine_get_node_graph(&engine_), &config, nullptr, &bus.node) != MA_SUCCESS)
        {
            // In the pinned API the filter can be initialized even when
            // attaching its underlying graph node failed to allocate.
            ma_lpf_uninit(&bus.node.lpf, nullptr);
            return false;
        }
        if (!(seaCombat && seaCombatBus_.AttachOutput(engine_, fxBus_, &bus.node)) &&
            !fxBus_.AttachOutput(engine_, &bus.node) &&
            ma_node_attach_output_bus(&bus.node, 0, ma_engine_get_endpoint(&engine_), 0) != MA_SUCCESS)
        {
            ma_lpf_node_uninit(&bus.node, nullptr);
            return false;
        }
        bus.attached = true;
    }
    // A failed attach preserves the voice's original direct connection.
    return bus.attached && ma_node_attach_output_bus(&sound, 0, &bus.node, 0) == MA_SUCCESS;
}

void SoundService::ApplyEnvironmentCue(Slot &slot, storm::metal::audio::EnvironmentCueProcessing cue, bool seaCombat)
{
    const bool directFxRoute = IsPauseableFxType(slot.volumeType, slot.type, slot.looped);
    // Filtering may fail without invalidating the authored arrival time.
    if (cue.lowPassBand) {
        if (!AttachEnvironmentFilter(slot.sound, cue.lowPassBand, seaCombat)) {
            if (seaCombat && seaCombatBus_.Attach(engine_, fxBus_, slot.sound)) {}
            else if (directFxRoute) fxBus_.Attach(engine_, slot.sound);
        }
    } else if (seaCombat) {
        if (!seaCombatBus_.Attach(engine_, fxBus_, slot.sound) && directFxRoute)
            fxBus_.Attach(engine_, slot.sound);
    } else if (directFxRoute) {
        fxBus_.Attach(engine_, slot.sound);
    }
    if (!cue.delayMs) return;

    // A disconnected or silent miniaudio graph may not advance its clock.
    // Delayed one-shots must be able to start the graph themselves.
    slot.environmentArrival = gameNow_ + std::chrono::milliseconds(cue.delayMs);
    slot.environmentPauseRevision = core.GetScenePauseRevision();
    ++pendingEnvironmentCues_;
    // Do not arm a device callback before the gameplay pause gate sees it.
}

void SoundService::ClearAirReports()
{
    while (airReportCount_) airReports_[--airReportCount_] = {};
}

void SoundService::QueueAirReport(AirReport cue)
{
    const bool aggregate = cue.name.starts_with("phonk_missile_impact") || cue.name == "ball_splash" ||
        cue.name.starts_with("naval_pass_") || cue.name.starts_with("naval_water_") ||
        cue.name == "naval_ground_grape" || cue.name == "phonk_missile_separation" ||
        storm::metal::audio::IsWaterBlastCue(cue.name);
    const auto listener = storm::metal::audio::ReflectAudioZ(ma_engine_listener_get_position(&engine_, 0));
    const bool exactSinkRepeat = cue.name == "ship_sink";
    if (aggregate || exactSinkRepeat)
        for (size_t i=0; i<airReportCount_; ++i) {
            auto &other = airReports_[i];
            if (cue.name != other.name || cue.revision != other.revision ||
                std::chrono::abs(cue.emitted-other.emitted) >= std::chrono::milliseconds(100))
                continue;
            // The positional sound protocol has no ship ID. Suppress only an
            // exact repeated emission in this pending wave, not nearby wrecks.
            const bool sameEmission = exactSinkRepeat ?
                cue.position.x == other.position.x && cue.position.y == other.position.y && cue.position.z == other.position.z :
                SameAcousticPatch(cue.position, other.position, listener, 55.f * 55.f);
            if (sameEmission) {
                if (cue.rank > other.rank) other = std::move(cue);
                return;
            }
        }
    if (airReportCount_ < airReports_.size()) {
        airReports_[airReportCount_++] = std::move(cue);
        return;
    }
    auto weakest = std::min_element(airReports_.begin(), airReports_.end(),
        [](const AirReport &a, const AirReport &b) { return a.rank < b.rank; });
    if (cue.rank > weakest->rank) *weakest = std::move(cue);
}

void SoundService::AdvanceAirReports(AudioClock::time_point now)
{
    if (!airReportCount_) return;
    if (!active_ || !enabled_) {
        ClearAirReports();
        return;
    }
    if (soundsStopped_ || !(core.GetTimeScale() > 0.f)) return;
    const auto listener = storm::metal::audio::ReflectAudioZ(ma_engine_listener_get_position(&engine_, 0));
    // A pending wavefront is cheap metadata, not a voice or decoder. First
    // admit it to the mix once the listener can actually hear it.
    std::array<AirReport, 192> due;
    size_t count = 0;
    for (size_t i = 0; i < airReportCount_;) {
        auto &cue = airReports_[i];
        const auto ms = storm::metal::audio::GameSoundPropagationMs(
            std::sqrt(ListenerDistanceSquared(cue.position, listener)), cue.freeNear);
        cue.arrival = cue.emitted + std::chrono::milliseconds(ms);
        if (cue.arrival > now && now - cue.emitted < std::chrono::minutes(2)) { ++i; continue; }
        if (cue.arrival <= now && now - cue.emitted < std::chrono::minutes(2))
            due[count++] = std::move(cue);
        --airReportCount_;
        if (i != airReportCount_) cue = std::move(airReports_[airReportCount_]);
        airReports_[airReportCount_] = {};
    }
    std::sort(due.begin(), due.begin()+count, [](const AirReport &a, const AirReport &b) {
        return a.rank > b.rank;
    });
    // Coalescing is by kind and neighborhood, not a global arrival count.
    for (size_t i=0; i<count; ++i) {
        const auto &cue = due[i];
        Play(cue.name.c_str(), cue.type, VOLUME_FX, false, false, false, cue.fadeMs,
             &cue.position, cue.nearRange, cue.farRange, cue.volume, false, 1.f, true);
    }
}

void SoundService::ClearCinematicTails()
{
    while (cinematicTailCount_) cinematicTails_[--cinematicTailCount_] = {};
}

bool SoundService::QueueCinematicTail(PendingCinematicTail cue)
{
    const auto window = std::chrono::milliseconds(150);
    size_t weakest = 0;
    for (size_t i=0; i<cinematicTailCount_; ++i) {
        auto &old = cinematicTails_[i];
        const auto gap = old.arrival > cue.arrival ? old.arrival-cue.arrival : cue.arrival-old.arrival;
        if (old.alias == cue.alias && old.pauseRevision == cue.pauseRevision &&
            gap <= window && (~(old.position-cue.position)) < 75.f*75.f) {
            if (cue.gain > old.gain) old = std::move(cue);
            return true; // One audible event for essentially the same impact.
        }
        if (old.gain < cinematicTails_[weakest].gain) weakest = i;
    }
    if (cinematicTailCount_ < cinematicTails_.size()) {
        cinematicTails_[cinematicTailCount_++] = std::move(cue);
        return true;
    }
    if (cue.gain <= cinematicTails_[weakest].gain) return false;
    cinematicTails_[weakest] = std::move(cue);
    return true;
}

void SoundService::AdvanceCinematicTails(AudioClock::time_point now)
{
    if (!cinematicTailCount_) return;
    if (!active_ || !enabled_) {
        ClearCinematicTails();
        return;
    }
    if (soundsStopped_ || !(core.GetTimeScale() > 0.f)) return;
    // Output frames are not a clock when the graph has nothing to render.
    const auto grace = std::chrono::milliseconds(220);
    for (size_t i=0; i<cinematicTailCount_;) {
        const auto &cue = cinematicTails_[i];
        if (now>cue.arrival && now-cue.arrival>grace) {
            --cinematicTailCount_;
            if (i != cinematicTailCount_) cinematicTails_[i] = std::move(cinematicTails_[cinematicTailCount_]);
            cinematicTails_[cinematicTailCount_] = {};
        } else ++i;
    }
    // In a busy scene prioritize the strongest arrivals, never chronological
    // array order. Keep the residual queue short instead of replaying a backlog.
    const auto active = std::count_if(slots_.begin(), slots_.end(), [](const Slot &slot) {
        return slot.initialized && slot.cinematicTail && !ma_sound_at_end(&slot.sound);
    });
    for (auto voices = active; cinematicTailCount_; ++voices) {
        size_t best = cinematicTailCount_;
        for (size_t i = 0; i < cinematicTailCount_; ++i)
            if (cinematicTails_[i].arrival <= now &&
                (best == cinematicTailCount_ || cinematicTails_[i].gain > cinematicTails_[best].gain)) best = i;
        if (best == cinematicTailCount_) break;
        auto ready = std::move(cinematicTails_[best]);
        --cinematicTailCount_;
        if (best != cinematicTailCount_) cinematicTails_[best] = std::move(cinematicTails_[cinematicTailCount_]);
        cinematicTails_[cinematicTailCount_] = {};
        // The event keeps its world azimuth; use its authored gain once.
        const float crowd = 1.f/std::sqrt(1.f + .22f*float(voices));
        Play(ready.path.c_str(), PCM_3D, VOLUME_FX, false, false, false, 45,
             &ready.position, ready.range, ready.range*2.f, ready.gain*crowd, true, ready.pitchVariation);
    }
}

void SoundService::UpdateFlyby(Slot &slot, ma_uint64 frame)
{
    const auto rate = ma_engine_get_sample_rate(&engine_);
    if (!rate || frame < slot.flybyStartFrame) return;
    // Use mixed PCM time, not how far an asynchronous decoder read ahead.
    const float age = float(frame - slot.flybyStartFrame) / float(rate) * pitch_ * slot.pitchVariation;
    const float phase = std::clamp(age/slot.flybySeconds, 0.f, 1.f);
    SetWorldVoicePosition(slot.sound, slot.flybyCenter + slot.flybyDirection * (230.f*(phase-.19f)));
    slot.flybyGain = storm::metal::audio::FlybyTailGain(phase);
    RefreshAuthoredDistance(slot, ma_engine_listener_get_position(&engine_, 0));
    ma_sound_set_volume(&slot.sound, EffectiveVolume(slot));
}

TSD_ID SoundService::SoundPlay(const char *name, eSoundType type, eVolumeType volumeType, bool simpleCache,
                               bool looped, bool cached, int32_t fadeMs, const CVECTOR *position, float minDistance,
                               float maxDistance, int32_t, float volume, int32_t)
{
    return Play(name, type, volumeType, simpleCache, looped, cached, fadeMs, position, minDistance, maxDistance, volume, false);
}

TSD_ID SoundService::Play(const char *name, eSoundType type, eVolumeType volumeType, bool simpleCache,
                         bool looped, bool cached, int32_t fadeMs, const CVECTOR *position, float minDistance,
                         float maxDistance, float volume, bool cinematicTail, float pitchVariation, bool arrived)
{
    if (!initialized_) return SOUND_INVALID_ID;
    const auto now = AdvanceAudioClock();
    const float inputVolume = volume, inputNear = minDistance, inputFar = maxDistance;
    std::string selected = name ? name : "";
    std::string aliasKey = Lower(selected);
    const bool ownShipCannon = storm::metal::audio::IsPlayerCannonCue(aliasKey);
    const bool ownLaunch = aliasKey.starts_with("player_phonk_missile_launch_");
    const bool ownAmmoLayer = aliasKey.starts_with("player_naval_muzzle_");
    const bool ownMotor = aliasKey.starts_with("player_phonk_motor_");
    if (ownShipCannon || ownLaunch || ownAmmoLayer || ownMotor) {
        // Same authored recording as the matching calibre; only the mix
        // budget and the close camera-to-ship range belong to the player.
        aliasKey.erase(0, 7);
        selected = aliasKey;
    }
    const bool missileWater = aliasKey.starts_with("water_phonk_missile_impact");
    const bool waterBlast = storm::metal::audio::IsWaterBlastCue(aliasKey);
    if (missileWater) {
        // Reuse the authored caliber's files and distant tail rather than
        // falling back to a generic full-strength explosion on water.
        aliasKey.erase(0, 6);
        selected = aliasKey;
    }
    const auto voiceClass = storm::metal::audio::ClassifyAlias(aliasKey);
    const bool spatial = type == PCM_3D || type == MP3_3D;
    const bool motor = spatial && looped && position && aliasKey.starts_with("phonk_motor_");
    const bool interceptorMotor = aliasKey == "phonk_motor_interceptor";
    if (motor && (!active_ || !enabled_ || soundsStopped_ ||
                  core.GetTimeScale() <= 0.f || !std::isfinite(~(*position)))) return SOUND_INVALID_ID;
    const bool seaReflection = seaCombatScene_ && spatial && position && !looped && !simpleCache &&
        !cached && !cinematicTail && volumeType == VOLUME_FX && storm::metal::audio::IsSeaCombatReport(aliasKey);

    storm::metal::audio::EnvironmentCueProfile environmentProfile{};
    Alias *authoredAlias = nullptr;
    if (selected.find('\\') == std::string::npos && selected.find('/') == std::string::npos)
    {
        const auto found = aliases_.find(aliasKey);
        if (found != aliases_.end())
        {
            authoredAlias = &found->second;
            if (found->second.minDistance >= 0) minDistance = found->second.minDistance;
            if (found->second.maxDistance >= 0) maxDistance = found->second.maxDistance;
            if (found->second.volume >= 0) volume = found->second.volume;
            environmentProfile = found->second.environmentProfile;
        }
    }
    if (ownShipCannon) {
        if (!authoredAlias) {
            // The generic report remains available even when an older save
            // names a calibre alias not carried by this package.
            const auto fallback = aliases_.find("cannon_fire");
            if (fallback != aliases_.end()) {
                authoredAlias = &fallback->second;
                minDistance = authoredAlias->minDistance;
                maxDistance = authoredAlias->maxDistance;
                if (authoredAlias->volume >= 0.f) volume = authoredAlias->volume;
            }
        }
        minDistance = storm::metal::audio::CannonReferenceDistance(minDistance, true);
    }
    const float authoredBaseVolume = (authoredAlias && authoredAlias->volume > 0.f) ? authoredAlias->volume : 1.f;
    const auto perspective = storm::metal::audio::WorldReportPerspective(aliasKey, ownShipCannon, ownLaunch, maxDistance);
    if (perspective.nearCap > 0.f && minDistance >= 0.f) minDistance = std::min(minDistance, perspective.nearCap);
    float reportSpread = perspective.spread;
    if (missileWater) {
        const bool heavyWater = aliasKey == "phonk_missile_impact_oreshnik";
        const bool retainedShtorm = aliasKey == "phonk_missile_impact_shtorm";
        minDistance = heavyWater ? 80.f : 45.f;
        reportSpread = retainedShtorm ? 380.f : heavyWater ? 1000.f : 650.f;
        volume *= retainedShtorm ? .72f : .75f;
    } else if (waterBlast && reportSpread <= 0.f) reportSpread = 150.f;
    const bool variation = authoredAlias && authoredAlias->variation && active_ && enabled_ && fxVolume_ > 0.f &&
        spatial && position && (!looped || motor) && !simpleCache && volumeType == VOLUME_FX;
    const auto spatialPolicy = storm::metal::audio::SpatialPolicyForAlias(aliasKey);
    // Only local linear effects are silent beyond their authored range.
    const bool localLinear = spatial && spatialPolicy.linearFalloff && position && !looped && !simpleCache &&
        minDistance >= 0 && maxDistance > minDistance && maxDistance < std::numeric_limits<float>::max();
    const bool environmentCue = active_ && enabled_ && storm::metal::audio::AllowsEnvironmentCue(
        environmentProfile, spatial && position && volumeType == VOLUME_FX, looped, simpleCache || cached);
    const bool cinematic = authoredAlias && !authoredAlias->cinematicTails.empty() &&
        storm::metal::audio::AllowsEnvironmentCue(storm::metal::audio::EnvironmentCueProfile::transient,
            spatial && position && volumeType == VOLUME_FX, looped, simpleCache || cached);
    const bool authoredFade = authoredAlias && authoredAlias->authoredDistanceFade &&
        storm::metal::audio::ValidAuthoredFade(minDistance, maxDistance) &&
        spatial && position && volumeType == VOLUME_FX && !cinematicTail;
    const bool airPropagation = authoredAlias && authoredAlias->airPropagation && spatial && position &&
        !looped && !simpleCache && !cached && volumeType == VOLUME_FX && !cinematicTail;
    const bool needsListener = localLinear || environmentCue || cinematic || authoredFade || airPropagation || motor;
    const auto listener = needsListener ? storm::metal::audio::ReflectAudioZ(ma_engine_listener_get_position(&engine_, 0)) :
                                       ma_vec3f{};
    const float distanceSquared = needsListener ? ListenerDistanceSquared(*position, listener) : 0.0f;
    const float listenerRange = std::sqrt(distanceSquared);
    const float freeNear = ownShipCannon || ownLaunch || ownAmmoLayer ? 35.f : 0.f;
    const auto travelDelay = airPropagation && !arrived
        ? storm::metal::audio::GameSoundPropagationMs(listenerRange, freeNear) : 0u;
    if (travelDelay) {
        const float audibleRange = cinematic ? authoredAlias->cinematicEnd : maxDistance;
        if (active_ && enabled_ && !soundsStopped_ && fxVolume_ > 0.f && core.GetTimeScale() > 0.f &&
            listenerRange < audibleRange) {
            const float rank = volume * (0.12f + storm::metal::audio::SpatialReportGain(
                listenerRange, minDistance, audibleRange, reportSpread));
            const auto emitted = now;
            QueueAirReport({name, *position, type, fadeMs, inputNear, inputFar, inputVolume, rank,
                emitted, emitted + std::chrono::milliseconds(travelDelay), core.GetScenePauseRevision(), freeNear});
        }
        // None of the propagating aliases is a tracked/looped voice. A
        // further-away shot should never occupy a nearby attack's slot.
        return SOUND_INVALID_ID;
    }
    if (cinematic && distanceSquared >= authoredAlias->cinematicStart * authoredAlias->cinematicStart)
    {
        const auto cue = storm::metal::audio::ImpactAcoustics(std::sqrt(distanceSquared), authoredAlias->cinematicStart,
            maxDistance, authoredAlias->cinematicEnd, authoredAlias->cinematicGain);
        if (cue.rumble > 0.f && active_ && enabled_ && fxVolume_ > 0.f && core.GetTimeScale() > 0.f)
        {
            const auto take = storm::metal::audio::PlanEnvironmentVariation(
                authoredAlias->cinematicTails, authoredAlias->tailVariationState, aliasKey, 0x1a51u);
            if (take.next.previous != storm::metal::audio::VariationState::noChoice) {
                auto path = authoredAlias->cinematicTails[take.next.previous].name;
                if (path.find_first_of("/\\") != std::string::npos &&
                    QueueCinematicTail({missileWater ? "water_" + aliasKey : aliasKey, std::move(path), *position,
                        volume*cue.rumble*take.gain * (reportSpread > 0.f ?
                            std::max(missileWater ? 0.f : .55f, reportSpread/
                                (reportSpread+std::max(0.f,authoredAlias->cinematicStart-minDistance))) : 1.f),
                        authoredAlias->cinematicEnd, take.pitch,
                        now + std::chrono::milliseconds(airPropagation ? travelDelay : cue.delayMs),
                        core.GetScenePauseRevision()})) {
                    authoredAlias->tailVariationState = take.next;
                    volume *= cue.direct;
                    if (volume <= 0.f) return SOUND_INVALID_ID;
                }
            }
        }
    }
    const float distanceGain = authoredFade
        ? storm::metal::audio::SpatialReportGain(listenerRange, minDistance, maxDistance, reportSpread) : 1.f;
    // A moving loop or a prepared cue needs its handle outside audible range.
    if ((!looped && !simpleCache && distanceGain <= 0.f) || (localLinear && distanceSquared >= maxDistance * maxDistance))
        return SOUND_INVALID_ID;
    const bool clusteredImpact = spatial && position && !looped && !simpleCache && volumeType == VOLUME_FX &&
        storm::metal::audio::IsClusteredImpactAlias(aliasKey);
    const auto impactStarted = clusteredImpact ? now : AudioClock::time_point{};
    const auto hullContact = clusteredImpact ? storm::metal::audio::HullContactKindForAlias(aliasKey) :
        storm::metal::audio::HullContactKind::none;
    if (hullContact != storm::metal::audio::HullContactKind::none &&
        (!enabled_ || !active_ || soundsStopped_ || fxVolume_ <= 0.f ||
         hullContactEpisodes_.Extend(hullContact, *position, impactStarted)))
        return SOUND_INVALID_ID;
    storm::metal::audio::VariationChoice take;
    if (variation) {
        take = storm::metal::audio::PlanEnvironmentVariation(authoredAlias->choices, authoredAlias->variationState, aliasKey);
        if (take.next.previous == storm::metal::audio::VariationState::noChoice) return SOUND_INVALID_ID;
        selected = authoredAlias->choices[take.next.previous].name;
        pitchVariation = take.pitch;
        volume *= take.gain;
    } else if (authoredAlias) selected = Select(authoredAlias->choices);
    auto environmentProcessing = environmentCue ? storm::metal::audio::EnvironmentCueAtDistance(
        environmentProfile, std::sqrt(distanceSquared), minDistance, maxDistance) :
        storm::metal::audio::EnvironmentCueProcessing{};
    // A water detonation can retain body without sounding like the dry high
    // crack; the separate recorded splash provides the close texture.
    if (environmentCue && missileWater && aliasKey != "phonk_missile_impact_shtorm")
        environmentProcessing.lowPassBand = std::max<uint8_t>(environmentProcessing.lowPassBand, 3);
    if (airPropagation) environmentProcessing.delayMs = 0;
    // Saturation must not turn a distant queued cue into an immediate near
    // cue; reject it before taking a decoder slot or a collision voice.
    if (environmentProcessing.delayMs &&
        !storm::metal::audio::CanQueueEnvironmentCue(environmentProcessing, pendingEnvironmentCues_,
                                                     core.GetTimeScale() > 0.0f))
        return SOUND_INVALID_ID;
    const auto impactKey = storm::metal::audio::ClusteredCombatVoiceKey(aliasKey, ownLaunch, missileWater);
    Slot *quietCollision = nullptr;
    if (clusteredImpact)
    {
        const bool rankByAudibility = aliasKey != "phonk_missile_flyby" &&
                                      (localLinear || authoredFade) && spatialPolicy.preferNearby &&
                                      !environmentProcessing.delayMs &&
                                      enabled_ && active_ && !soundsStopped_ && fxVolume_ > 0.0f;
        float quietest = 0.0f;
        size_t activeImpacts = 0, localImpacts = 0;
        for (auto &slot : slots_)
        {
            if (!slot.initialized || slot.terminalStopping || slot.paused || slot.focusSuspended ||
                slot.type != type || slot.impactAlias != impactKey || ma_sound_at_end(&slot.sound)) continue;
            ++activeImpacts;
            if (rankByAudibility)
            {
                const float distance = std::sqrt(ListenerDistanceSquared(slot.impactPosition, listener));
                const float gain = slot.volume * slot.mixGain;
                const float score = storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar) ?
                    gain * storm::metal::audio::SpatialReportGain(distance, slot.fadeNear, slot.fadeFar, slot.reportSpread) :
                    storm::metal::audio::LinearVoiceAudibility(distance, ma_sound_get_min_distance(&slot.sound),
                        ma_sound_get_max_distance(&slot.sound), gain);
                if (std::isfinite(score) && (!quietCollision || score < quietest ||
                    (score == quietest && slot.impactStarted < quietCollision->impactStarted)))
                {
                    quietest = score;
                    quietCollision = &slot;
                }
            }
            if (!SameAcousticPatch(slot.impactPosition, *position, listener,
                                   storm::metal::audio::kSpatialRepeatRadiusSquared)) continue;
            ++localImpacts;
            if (aliasKey != "phonk_missile_flyby" && impactStarted - slot.impactStarted <
                std::chrono::milliseconds(storm::metal::audio::kSpatialRepeatIntervalMs))
                return SOUND_INVALID_ID;
        }
        const auto localLimit = aliasKey == "phonk_missile_flyby" ? 6u :
            (aliasKey == "fort_aa_autocannon" ? 3u : storm::metal::audio::kMaxLocalImpactVoices);
        if (localImpacts >= localLimit) return SOUND_INVALID_ID;
        const auto limit = storm::metal::audio::MaxClusteredVoices(impactKey);
        if (activeImpacts < limit) quietCollision = nullptr;
        else
        {
            const float gain = volume * spatialPolicy.volumeGain *
                storm::metal::audio::ImpactMixGain(localImpacts + 1);
            const float incoming = authoredFade ? gain * distanceGain :
                storm::metal::audio::LinearVoiceAudibility(std::sqrt(distanceSquared), minDistance, maxDistance, gain);
            if (!quietCollision || environmentProcessing.delayMs ||
                !storm::metal::audio::PreferNearbyImpact(activeImpacts, limit, incoming, quietest))
                return SOUND_INVALID_ID;
        }
    }
    Slot *cannonToReplace = nullptr;
    const auto cannonStarted = now;
    size_t activeCannons = 0, worldCannons = 0;
    if (voiceClass == storm::metal::audio::VoiceClass::cannon)
        for (const auto &slot : slots_)
            if (slot.initialized && !slot.terminalStopping && slot.voiceClass == voiceClass &&
                !ma_sound_at_end(&slot.sound)) {
                ++activeCannons;
                if (!slot.ownShipCannon) ++worldCannons;
            }
    if (voiceClass == storm::metal::audio::VoiceClass::cannon &&
        !storm::metal::audio::AdmitCannonVoice(activeCannons, worldCannons, ownShipCannon))
    {
        if (!spatial || !position || simpleCache || looped) return SOUND_INVALID_ID;
        // A broadside on the other side of the island must not retire the
        // nearby report simply because the player's voice started first.
        const auto ear = ma_engine_listener_get_position(&engine_, 0);
        const float incoming = storm::metal::audio::CannonVoiceAudibility(
            std::sqrt(ListenerDistanceSquared(*position, storm::metal::audio::ReflectAudioZ(ear))),
            minDistance, maxDistance, volume, authoredFade, reportSpread);
        float weakest = std::numeric_limits<float>::max();
        for (auto &slot : slots_)
        {
            if (!slot.initialized || slot.terminalStopping || slot.paused || slot.focusSuspended || slot.looped ||
                slot.voiceClass != storm::metal::audio::VoiceClass::cannon ||
                !storm::metal::audio::CanReplaceCannonVoice(ownShipCannon, slot.ownShipCannon) ||
                (slot.type != PCM_3D && slot.type != MP3_3D)) continue;
            if (slot.ownShipCannon == ownShipCannon && slot.type == type && slot.cannonAlias == aliasKey && cannonStarted - slot.cannonStarted <
                std::chrono::milliseconds(storm::metal::audio::kSpatialRepeatIntervalMs))
            {
                const auto p = storm::metal::audio::ReflectAudioZ(ma_sound_get_position(&slot.sound));
                const float dx = p.x - position->x, dy = p.y - position->y, dz = p.z - position->z;
                if (dx * dx + dy * dy + dz * dz <= storm::metal::audio::kSpatialRepeatRadiusSquared)
                    return SOUND_INVALID_ID;
            }
            const auto p = ma_sound_get_position(&slot.sound);
            const bool fades = storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar);
            const float score = ma_sound_at_end(&slot.sound) ? 0.f : storm::metal::audio::CannonVoiceAudibility(
                std::sqrt(ListenerDistanceSquared(CVECTOR(p.x, p.y, p.z), ear)),
                fades ? slot.fadeNear : ma_sound_get_min_distance(&slot.sound),
                slot.fadeFar, slot.volume, fades, slot.reportSpread);
            if (!cannonToReplace || (cannonToReplace->ownShipCannon && !slot.ownShipCannon) ||
                (slot.ownShipCannon == cannonToReplace->ownShipCannon &&
                 (score < weakest || (score == weakest && slot.cannonStarted < cannonToReplace->cannonStarted)))) {
                cannonToReplace = &slot;
                weakest = score;
            }
        }
        // At similar levels a new attack may replace a tail; a cue over
        // 3 dB below every audible voice is dropped when the bus is full.
        if (!cannonToReplace ||
            (!(ownShipCannon && !cannonToReplace->ownShipCannon) && incoming * 1.414214f < weakest))
            return SOUND_INVALID_ID;
    }
    if (voiceClass == storm::metal::audio::VoiceClass::chargeSelection)
        PrepareChargeReplacement();
    Slot *motorToReplace = nullptr;
    if (motor && !storm::metal::audio::AdmitRecordedMotor(motorVoices_, interceptorMotorVoices_, interceptorMotor))
    {
        const bool needInterceptorSlot = interceptorMotor &&
            interceptorMotorVoices_ >= storm::metal::audio::kMaxInterceptorMotorVoices;
        const float incomingDistanceGain = authoredFade
            ? storm::metal::audio::SpatialReportGain(listenerRange, minDistance, maxDistance, reportSpread) : 1.f;
        const float incomingLoopMix = authoredAlias ? authoredAlias->loopMixGain : 1.f;
        const float incomingAudibility = std::max(0.f, volume) * incomingLoopMix * incomingDistanceGain;
        const float incomingPriority = storm::metal::audio::MotorReplacementPriority(incomingAudibility, ownMotor);
        Slot *terminalVictim = nullptr;
        Slot *activeVictim = nullptr;
        float activeVictimPriority = std::numeric_limits<float>::max();
        float activeVictimDistance = 0.f;
        for (auto &slot : slots_)
        {
            if (!slot.initialized || !slot.motor) continue;
            if (needInterceptorSlot && !slot.motor->interceptor) continue;
            if (slot.terminalStopping)
            {
                if (!terminalVictim || slot.motor->refreshed < terminalVictim->motor->refreshed)
                    terminalVictim = &slot;
                continue;
            }
            float activeDist = storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar) ? slot.fadeFar : 2000.f;
            if (slot.motor->arrived)
            {
                const auto p = storm::metal::audio::ReflectAudioZ(ma_sound_get_position(&slot.sound));
                activeDist = std::sqrt(ListenerDistanceSquared(CVECTOR(p.x, p.y, p.z), listener));
            }
            else if (slot.motor->count)
            {
                const auto size = slot.motor->samples.size();
                const auto &latest = slot.motor->samples[(slot.motor->head + size - 1) % size];
                activeDist = std::sqrt(ListenerDistanceSquared(latest.world, listener));
            }
            const float activeGain = storm::metal::audio::ValidAuthoredFade(slot.fadeNear, slot.fadeFar)
                ? storm::metal::audio::SpatialReportGain(activeDist, slot.fadeNear, slot.fadeFar, slot.reportSpread)
                : slot.distanceGain;
            const float activeAudibility = std::max(0.f, slot.volume) * slot.loopMixGain * activeGain;
            const float activePriority = storm::metal::audio::MotorReplacementPriority(activeAudibility, slot.motor->ownShip);
            if (!activeVictim || activePriority < activeVictimPriority ||
                (activePriority == activeVictimPriority && activeDist > activeVictimDistance))
            {
                activeVictim = &slot;
                activeVictimPriority = activePriority;
                activeVictimDistance = activeDist;
            }
        }
        if (terminalVictim)
            motorToReplace = terminalVictim;
        else if (activeVictim && storm::metal::audio::PreferCloserMotor(
                     incomingPriority, activeVictimPriority, listenerRange, activeVictimDistance))
            motorToReplace = activeVictim;
        else
            return SOUND_INVALID_ID;
    }
    const std::string path = ResolvePath(selected.c_str());
    if (path.empty()) return SOUND_INVALID_ID;
    if (spatial) volume *= spatialPolicy.volumeGain;
    if (clusteredImpact && aliasKey.starts_with("phonk_missile_"))
    {
        static std::atomic<std::uint32_t> missileAudioSequence{0};
        volume *= storm::metal::audio::MissileEventGain(
            missileAudioSequence.fetch_add(1, std::memory_order_relaxed));
    }
    auto it = std::find_if(slots_.begin(), slots_.end(), [](const Slot &slot) { return !slot.initialized; });
    if (it == slots_.end()) return SOUND_INVALID_ID;

    // Short PCM effects must be decoded before start. Streaming every sound
    // adds decoder/file latency between the animation event and the first sample.
    ma_uint32 flags = (type == MP3_STEREO || type == MP3_3D || looped || volumeType == VOLUME_MUSIC)
                          ? MA_SOUND_FLAG_STREAM
                          : 0;
    if (!spatial) flags |= MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file(&engine_, path.c_str(), flags, nullptr, nullptr, &it->sound) != MA_SUCCESS)
        return SOUND_INVALID_ID;
    if (authoredAlias && authoredAlias->startOffset > 0.f && !looped && !simpleCache) {
        // Skip weak lead-in on launch recordings; keep the original asset and
        // start the first strong attack on the in-game launch event.
        if (ma_sound_seek_to_second(&it->sound, authoredAlias->startOffset) == MA_SUCCESS)
            fadeMs = std::max(fadeMs, 18);
    }
    if (authoredAlias) pitchVariation *= authoredAlias->playbackPitch;

    // Retire a tail only after the incoming shot has decoded successfully.
    if (cannonToReplace) RetireCannonVoice(*cannonToReplace);
    if (motorToReplace)
    {
        ma_sound_stop(&motorToReplace->sound);
        Release(*motorToReplace, false);
    }

    const size_t index = static_cast<size_t>(it - slots_.begin());
    const TSD_ID id = TSD_ID::createId(static_cast<uint16_t>(index));
    it->path = path;
    if (clusteredImpact)
    {
        it->impactAlias = impactKey;
        it->impactPosition = *position;
        it->impactStarted = impactStarted;
    }
    it->type = type;
    it->volumeType = volumeType;
    it->volume = volume;
    it->aliasVolume = authoredBaseVolume;
    it->fireLoop = looped && volumeType == VOLUME_FX && aliasKey == "ship_onfire";
    if (looped && volumeType == VOLUME_FX && authoredAlias) it->loopMixGain = authoredAlias->loopMixGain;
    if (authoredFade) {
        it->fadeNear = minDistance;
        it->fadeFar = maxDistance;
        it->reportSpread = reportSpread;
        it->distanceGain = distanceGain;
    }
    it->voiceClass = voiceClass;
    if (voiceClass == storm::metal::audio::VoiceClass::cannon)
    {
        it->cannonAlias = aliasKey;
        it->cannonStarted = cannonStarted;
        it->ownShipCannon = ownShipCannon;
    }
    it->stamp = id.stamp();
    it->initialized = true;
    if (motor) {
        it->motor = std::make_unique<MotorTrace>();
        it->motor->revision = core.GetScenePauseRevision();
        it->motor->interceptor = interceptorMotor;
        it->motor->kalibr = aliasKey == "phonk_motor_kalibr";
        it->motor->ownShip = ownMotor;
        it->motor->nearRange = minDistance;
        it->motor->farRange = maxDistance;
        it->motor->reportSpread = reportSpread;
        ++motorVoices_;
        if (interceptorMotor) ++interceptorMotorVoices_;
        SoundTrackMotor(id, *position);
    }
    it->looped = looped;
    it->cinematicTail = cinematicTail;
    it->paused = simpleCache;
    it->timeScalePaused = timeScalePaused_ && IsPauseableFxType(volumeType, type, looped);
    it->masterPaused = soundsStopped_ && IsPauseableFxType(volumeType, type, looped);
    ma_sound_set_looping(&it->sound, looped ? MA_TRUE : MA_FALSE);
    it->pitchVariation = pitchVariation;
    ma_sound_set_pitch(&it->sound, pitch_ * it->pitchVariation);
    ma_sound_set_volume(&it->sound, EffectiveVolume(*it));
    if (spatial && position) SetWorldVoicePosition(it->sound, *position);
    if (spatial && minDistance >= 0) ma_sound_set_min_distance(&it->sound, minDistance);
    if (spatial && maxDistance >= 0) ma_sound_set_max_distance(&it->sound, maxDistance);
    if (spatial)
    {
        // miniaudio NONE also bypasses spatial direction. An exponential
        // curve with zero rolloff is unity gain while preserving panning.
        ma_sound_set_attenuation_model(&it->sound, !authoredFade && spatialPolicy.linearFalloff ?
            ma_attenuation_model_linear : ma_attenuation_model_exponential);
        ma_sound_set_rolloff(&it->sound, authoredFade ? 0.f : spatialPolicy.rolloff);
        ma_sound_set_directional_attenuation_factor(&it->sound, storm::metal::audio::ReportDirectionalFocus(aliasKey));
        ApplySpatialRange(it->sound);
    }
    FadeVoiceIn(it->sound, fadeMs);
    const bool directFxRoute = IsPauseableFxType(volumeType, type, looped);
    if (cinematicTail && !AttachEnvironmentFilter(it->sound, 4) && directFxRoute)
        fxBus_.Attach(engine_, it->sound);
    if (environmentCue) ApplyEnvironmentCue(*it, environmentProcessing, seaReflection);
    else if (seaReflection) {
        if (!seaCombatBus_.Attach(engine_, fxBus_, it->sound) && directFxRoute)
            fxBus_.Attach(engine_, it->sound);
    }
    else if (!cinematicTail && !simpleCache && !looped && authoredAlias && spatial && position && volumeType == VOLUME_FX &&
             (acousticSpace_ == storm::metal::audio::AcousticSpace::interior ||
              acousticSpace_ == storm::metal::audio::AcousticSpace::shoreline) &&
             storm::metal::audio::IsAcousticFootfall(aliasKey))
        acousticBus_.Attach(engine_, it->sound); // On failure retain the normal dry route.
    else if (!cinematicTail && directFxRoute)
        fxBus_.Attach(engine_, it->sound);
    // Looped sounds created at effective volume zero are kept stopped until SoundSetVolume raises them.
    // This avoids silent streaming of ambient ship loops at game start.
    it->volumeSuspended = looped && EffectiveVolume(*it) <= 0.001f;
    if (voiceClass == storm::metal::audio::VoiceClass::cannon)
        RebalanceCannonVoices();
    // Decode/configure before interrupting any existing voice. Never play
    // both collision voices at once or take a slot from an unrelated loop.
    const bool stoppedVictim = quietCollision && !quietCollision->environmentArrival;
    if (stoppedVictim) ma_sound_stop(&quietCollision->sound);
    if (clusteredImpact && !it->environmentArrival) RebalanceImpactVoices(quietCollision);
    if (!simpleCache && !it->volumeSuspended && !it->environmentArrival && !it->timeScalePaused && !it->masterPaused &&
        ma_sound_start(&it->sound) != MA_SUCCESS)
    {
        Release(*it);
        if (stoppedVictim) ma_sound_start(&quietCollision->sound);
        return SOUND_INVALID_ID;
    }
    if (!cinematicTail && spatial && position && enabled_ && active_ && fxVolume_ > 0.f &&
        !looped && !simpleCache && !it->environmentArrival && volumeType == VOLUME_FX &&
        storm::metal::audio::IsForegroundCombatCue(aliasKey, ownShipCannon)) {
        const auto ear = storm::metal::audio::ReflectAudioZ(ma_engine_listener_get_position(&engine_, 0));
        const float distance = std::sqrt(ListenerDistanceSquared(*position, ear));
        // Briefly carve space in the continuous beds for an audible report.
        // Local shots get the original headroom; mid-distance impacts only
        // clear their attack, never extend the sound range or duck a far tail.
        const float close = storm::metal::audio::AuthoredFadeGain(distance, 45.f, 210.f);
        const float mid = aliasKey.starts_with("phonk_missile_impact") || aliasKey == "bomb2bort"
            ? .32f * distanceGain * storm::metal::audio::AuthoredFadeGain(distance, 800.f, 2900.f) : 0.f;
        NoteForegroundCombat(std::max(close, mid) * std::min(volume, 1.f));
    }
    if (quietCollision) Release(*quietCollision, false);
    if (hullContact != storm::metal::audio::HullContactKind::none)
        hullContactEpisodes_.Admit(hullContact, *position, impactStarted);
    if (variation && (motor || EffectiveVolume(*it) > 0.f)) authoredAlias->variationState = take.next;
    return id;
}

SoundService::Slot *SoundService::Find(TSD_ID id)
{
    if (static_cast<int32_t>(id) == SOUND_INVALID_ID) return nullptr;
    const auto index = id.index();
    if (index >= slots_.size()) return nullptr;
    auto &slot = slots_[index];
    return slot.initialized && slot.stamp == id.stamp() ? &slot : nullptr;
}

void SoundService::Release(Slot &slot, bool rebalance)
{
    const bool rebalanceImpacts = slot.initialized && !slot.environmentArrival && !slot.impactAlias.empty();
    const bool rebalanceCannons = slot.initialized &&
        slot.voiceClass == storm::metal::audio::VoiceClass::cannon;
    if (slot.initialized) ma_sound_uninit(&slot.sound);
    if (slot.motor) {
        if (slot.motor->interceptor) --interceptorMotorVoices_;
        --motorVoices_;
    }
    ClearEnvironmentArrival(slot);
    slot = {};
    if (rebalanceCannons) RebalanceCannonVoices();
    if (rebalance && rebalanceImpacts) RebalanceImpactVoices();
}

TSD_ID SoundService::SoundDuplicate(TSD_ID source)
{
    auto *slot = Find(source);
    if (!slot) return SOUND_INVALID_ID;
    return SoundPlay(slot->path.c_str(), slot->type, slot->volumeType, false, slot->looped, false, 0, nullptr, -1, -1,
                     0, slot->volume, 128);
}

bool SoundService::SoundTrackMotor(TSD_ID id, const CVECTOR &position)
{
    auto *slot = Find(id);
    if (!slot || !slot->motor || slot->terminalStopping || !std::isfinite(~position)) return false;
    auto &path = *slot->motor;
    const auto now = AdvanceAudioClock();
    if (slot->timeScalePaused || slot->masterPaused || soundsStopped_ || !(core.GetTimeScale() > 0.f))
        return true;
    path.refreshed = now;
    if (!path.count || now - path.samples[(path.head + path.samples.size() - 1) % path.samples.size()].time >=
                      std::chrono::milliseconds(storm::metal::audio::kMotorEmissionIntervalMs)) {
        path.samples[path.head] = {position, now};
        path.head = (path.head + 1) % path.samples.size();
        path.count = std::min(path.count + 1, path.samples.size());
    }
    return true;
}

bool SoundService::AdvanceMotorVoice(Slot &slot, AudioClock::time_point now, const ma_vec3f &worldListener)
{
    const auto &trace = *slot.motor;
    if (!trace.count) {
        Release(slot);
        return false;
    }
    if (!active_ || !enabled_ || soundsStopped_ || !(core.GetTimeScale() > 0.f) ||
        slot.masterPaused || slot.timeScalePaused)
        return false;
    const auto arrival = [&](const MotorTrace::Emission &sample) {
        return sample.time + std::chrono::milliseconds(storm::metal::audio::GameSoundPropagationMs(
            std::sqrt(ListenerDistanceSquared(sample.world, worldListener)), 0.f));
    };
    const auto size = trace.samples.size();
    if (now - trace.refreshed > std::chrono::milliseconds(200)) {
        // A fast approaching source can deliver a recent sample before an
        // earlier, farther one. Retire only after the last audible arrival.
        auto lastArrival = AudioClock::time_point{};
        for (size_t i = 0; i < trace.count; ++i) {
            const auto &sample = trace.samples[(trace.head + size - 1 - i) % size];
            if (ListenerDistanceSquared(sample.world, worldListener) < slot.fadeFar*slot.fadeFar)
                lastArrival = std::max(lastArrival, arrival(sample));
        }
        if (now > lastArrival + std::chrono::milliseconds(70) ||
            now - trace.refreshed > std::chrono::seconds(4)) {
            if (slot.motor->arrived) StopVoice(slot, 40);
            else Release(slot);
            return false;
        }
    }
    for (size_t i = 0; i < trace.count; ++i) {
        const auto index = (trace.head + size - 1 - i) % size;
        const auto &sample = trace.samples[index];
        const auto arrived = arrival(sample);
        if (now < arrived) continue;
        auto position = sample.world;
        if (i > 0) {
            const auto &next = trace.samples[(index + 1) % size];
            const auto denominator = std::chrono::duration<float>(arrival(next) - arrived).count();
            const auto fraction = denominator > .001f ?
                std::clamp(std::chrono::duration<float>(now - arrived).count()/denominator, 0.f, 1.f) : 0.f;
            position += (next.world - sample.world)*fraction;
        }
        SetWorldVoicePosition(slot.sound, position);
        if (!slot.motor->arrived) {
            slot.motor->arrived = true;
            RefreshAuthoredDistance(slot, storm::metal::audio::ReflectAudioZ(worldListener));
            ApplyVolumeLifecycle(slot);
        }
        return true;
    }
    // A cut to another camera can make every available emission pending.
    // Unlatch the old bearing instead of holding it in one ear until arrival.
    if (slot.motor->arrived) {
        slot.motor->arrived = false;
        ApplyVolumeLifecycle(slot);
    }
    return false;
}

void SoundService::SoundSet3DParam(TSD_ID id, eSoundMessage message, const void *value)
{
    auto *slot = Find(id); if (!slot || !value) return;
    if (message == SM_POSITION)
    {
        const auto &p = *static_cast<const CVECTOR *>(value);
        SetWorldVoicePosition(slot->sound, p);
        if (storm::metal::audio::SpatialPolicyForAlias(slot->impactAlias).preferNearby)
            slot->impactPosition = p;
    }
    else if (message == SM_FLYBY_DIRECTION && slot->impactAlias == "phonk_missile_flyby")
    {
        const auto &direction = *static_cast<const CVECTOR *>(value);
        const float squared = ~direction;
        if (!(std::isfinite(squared) && squared > .0001f)) return;
        slot->movingFlyby = true;
        slot->flybyCenter = slot->impactPosition;
        slot->flybyDirection = direction / std::sqrt(squared);
        slot->flybyStartFrame = ma_engine_get_time_in_pcm_frames(&engine_);
        float duration{};
        if (ma_sound_get_length_in_seconds(&slot->sound, &duration) == MA_SUCCESS &&
            std::isfinite(duration) && duration > .25f) slot->flybySeconds = duration;
        UpdateFlyby(*slot, slot->flybyStartFrame);
    }
    else if (message == SM_MIN_DISTANCE || message == SM_MAX_DISTANCE)
    {
        const float distance = *static_cast<const float *>(value);
        if (!std::isfinite(distance) || distance < 0.f) return;
        if (message == SM_MIN_DISTANCE) ma_sound_set_min_distance(&slot->sound, distance);
        else ma_sound_set_max_distance(&slot->sound, distance);
        if (storm::metal::audio::ValidAuthoredFade(slot->fadeNear, slot->fadeFar)) {
            const float nearRange = message == SM_MIN_DISTANCE ? distance : slot->fadeNear;
            const float farRange = message == SM_MAX_DISTANCE ? distance : slot->fadeFar;
            if (storm::metal::audio::ValidAuthoredFade(nearRange, farRange)) {
                slot->fadeNear = nearRange;
                slot->fadeFar = farRange;
                if (RefreshAuthoredDistance(*slot, ma_engine_listener_get_position(&engine_, 0)))
                    ApplyVolumeLifecycle(*slot);
            }
        }
        ApplySpatialRange(slot->sound);
    }
}

void SoundService::SoundStop(TSD_ID id, int32_t fadeMs)
{
    if (id.master() || static_cast<int32_t>(id) == SOUND_INVALID_ID)
    {
        hullContactEpisodes_.Clear();
        stoppingAll_ = true;
        if (fadeMs <= 0)
        {
            soundsStopped_ = false;
            ClearCinematicTails();
            ClearAirReports();
            for (auto &s : slots_) if (s.initialized) Release(s, false);
        }
        else
        {
            soundsStopped_ = true;
            for (auto &s : slots_)
            {
                if (!s.initialized) continue;
                if (s.terminalStopping)
                {
                    ma_sound_stop(&s.sound);
                    Release(s, false);
                    continue;
                }
                if (!IsPauseableFxType(s.volumeType, s.type, s.looped)) continue;
                s.masterPaused = true;
                if (!s.environmentArrival && ma_sound_is_playing(&s.sound))
                    ma_sound_stop_with_fade_in_milliseconds(&s.sound, fadeMs);
            }
        }
        stoppingAll_ = false;
        return;
    }
    auto *slot = Find(id); if (!slot) return;
    StopVoice(*slot, fadeMs);
}

void SoundService::StopVoice(Slot &slot, int32_t fadeMs)
{
    if (slot.underwaterAmbience && !stoppingAll_) underwaterAmbienceStopped_ = true;
    if (slot.environmentArrival) { Release(slot); return; }
    if (slot.motor)
    {
        if (fadeMs > 0)
        {
            ma_sound_stop_with_fade_in_milliseconds(&slot.sound, std::clamp(fadeMs, 30, 45));
            slot.terminalStopping = true;
            return;
        }
        if (ma_sound_is_playing(&slot.sound))
        {
            ma_sound_stop_with_fade_in_milliseconds(&slot.sound, 35);
            slot.terminalStopping = true;
            return;
        }
        ma_sound_stop(&slot.sound);
        Release(slot);
        return;
    }
    if (fadeMs > 0) { ma_sound_stop_with_fade_in_milliseconds(&slot.sound, fadeMs); slot.terminalStopping = true; }
    else { ma_sound_stop(&slot.sound); Release(slot); }
}

void SoundService::SoundRelease(TSD_ID id) { if (auto *slot = Find(id)) { if (slot->underwaterAmbience) underwaterAmbienceStopped_ = true; Release(*slot); } }
void SoundService::SoundSetVolume(TSD_ID id, float volume)
{
    auto *s = Find(id);
    if (!s || s->terminalStopping || !std::isfinite(volume)) return;
    s->volume = std::clamp(volume, 0.f, 1.f) * s->aliasVolume;
    ApplyVolumeLifecycle(*s);
    if (s->voiceClass == storm::metal::audio::VoiceClass::cannon)
        RebalanceCannonVoices();
}
bool SoundService::SoundIsPlaying(TSD_ID id) { auto *s = Find(id); return s && ma_sound_is_playing(&s->sound); }
int32_t SoundService::SoundGetPosition(TSD_ID id) { float seconds{}; auto *s = Find(id); return s && ma_sound_get_cursor_in_seconds(&s->sound, &seconds) == MA_SUCCESS ? static_cast<int32_t>(seconds * 1000) : 0; }
void SoundService::SoundRestart(TSD_ID id)
{
    if (auto *s = Find(id))
    {
        s->paused = false;
        s->masterPaused = false;
        s->timeScalePaused = timeScalePaused_ && IsPauseableFxType(s->volumeType, s->type, s->looped);
        s->terminalStopping = false;
        if (s->environmentArrival)
        {
            if (soundsStopped_ || !(core.GetTimeScale() > 0.0f))
                return;
            ClearEnvironmentArrival(*s);
            if (!s->impactAlias.empty()) RebalanceImpactVoices();
        }
        ma_sound_reset_stop_time_and_fade(&s->sound);
        ma_sound_seek_to_pcm_frame(&s->sound, 0);
        ApplyVolumeLifecycle(*s, true);
    }
}
void SoundService::SoundResume(TSD_ID id, int32_t fadeMs)
{
    if (id.master())
    {
        soundsStopped_ = false;
        for (auto &s : slots_) if (s.initialized && !s.terminalStopping && (s.masterPaused || s.paused))
            SoundResume(TSD_ID(static_cast<uint32_t>((static_cast<uint32_t>(s.stamp) << 16) | static_cast<uint32_t>(&s - slots_.data() + 1))), fadeMs);
        return;
    }
    if (auto *s = Find(id))
    {
        if (s->terminalStopping) return;
        if (!s->looped && !s->masterPaused && !s->paused && ma_sound_at_end(&s->sound)) return;
        if (s->underwaterAmbience) underwaterAmbienceStopped_ = false;
        s->paused = false;
        s->masterPaused = false;
        if (s->environmentArrival) return;
        ma_sound_reset_stop_time_and_fade(&s->sound);
        FadeVoiceIn(s->sound, fadeMs);
        ApplyVolumeLifecycle(*s, true);
    }
}

void SoundService::SetMasterVolume(float fx, float music, float speech)
{
    fxVolume_ = fx; musicVolume_ = music; speechVolume_ = speech;
    RebalanceCannonVoices();
    for (auto &slot : slots_) if (slot.initialized) ApplyVolumeLifecycle(slot);
}
void SoundService::GetMasterVolume(float *fx, float *music, float *speech) { if (fx) *fx = fxVolume_; if (music) *music = musicVolume_; if (speech) *speech = speechVolume_; }
void SoundService::SetPitch(float pitch) { pitch_ = pitch; for (auto &s : slots_) if (s.initialized) ma_sound_set_pitch(&s.sound, pitch * s.pitchVariation); }
void SoundService::SetCameraPosition(const CVECTOR &position)
{
    if (!initialized_) return;
    const auto p = storm::metal::audio::ReflectAudioZ(position);
    ma_engine_listener_set_position(&engine_, 0, p.x, p.y, p.z);
}

void SoundService::SetCameraOrientation(const CVECTOR &nose, const CVECTOR &head)
{
    if (!initialized_) return;
    const auto forward = storm::metal::audio::ReflectAudioZ(nose);
    const auto up = storm::metal::audio::ReflectAudioZ(head);
    ma_engine_listener_set_direction(&engine_, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&engine_, 0, up.x, up.y, up.z);
}
void SoundService::SetEnabled(bool enabled) { enabled_ = enabled; if (!enabled) { ClearCinematicTails(); ClearAirReports(); } RebalanceCannonVoices(); for (auto &s : slots_) if (s.initialized) ApplyVolumeLifecycle(s); }
void SoundService::SetActiveWithFade(bool active)
{
    if (!initialized_) return;
    active_ = active;
    if (!active) { ClearCinematicTails(); ClearAirReports(); }
    for (auto &s : slots_)
    {
        if (!s.initialized || s.terminalStopping) continue;
        if (!active && s.environmentArrival) { Release(s); continue; }
        if (active && (s.focusSuspended || (s.volumeSuspended && !soundsStopped_))) { s.focusSuspended = false; if (s.looped || !ma_sound_at_end(&s.sound)) ApplyVolumeLifecycle(s, true); }
        else if (!active && ma_sound_is_playing(&s.sound) && (s.looped || !ma_sound_at_end(&s.sound))) { ma_sound_stop(&s.sound); s.focusSuspended = true; }
    }
}

std::string SoundService::Select(const std::vector<Choice> &choices) const
{
    float total = 0; for (const auto &choice : choices) total += std::max(0.0f, choice.weight);
    if (total <= 0 || choices.empty()) return {};
    float pick = total * (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX));
    for (const auto &choice : choices) { pick -= std::max(0.0f, choice.weight); if (pick <= 0) return choice.name; }
    return choices.back().name;
}

void SoundService::AddAlias(INIFILE &ini, const char *section)
{
    if (!section) return;
    Alias alias;
    alias.maxDistance = ini.GetFloat(section, "maxDistance", -1.0f);
    alias.minDistance = ini.GetFloat(section, "minDistance", -1.0f);
    alias.volume = ini.GetFloat(section, "volume", -1.0f);
    // A controller may animate a loop from zero to one on every frame.
    // Its recording's mix trim is independent from that performance envelope.
    const float loopMixGain = ini.GetFloat(section, "loop_mix_gain", 1.f);
    if (std::isfinite(loopMixGain)) alias.loopMixGain = std::clamp(loopMixGain, 0.f, 1.f);
    const float onset = ini.GetFloat(section, "start_offset", 0.f);
    const float pitch = ini.GetFloat(section, "playback_pitch", 1.f);
    if (std::isfinite(onset)) alias.startOffset = std::clamp(onset, 0.f, 3.f);
    if (std::isfinite(pitch)) alias.playbackPitch = std::clamp(pitch, .55f, 1.45f);
    alias.priority = ini.GetInt(section, "prior", 128);
    alias.variation = ini.GetInt(section, "variation", 0) == 1;
    char value[COMMON_STRING_LENGTH]{};
    if (ini.ReadString(section, "perception_profile", value, sizeof(value), ""))
        alias.environmentProfile = storm::metal::audio::ParseEnvironmentCueProfile(Lower(value));
    if (ini.ReadString(section, "distance_fade", value, sizeof(value), ""))
        alias.authoredDistanceFade = Lower(value) == "smooth";
    alias.airPropagation = ini.GetInt(section, "air_propagation", 0) == 1;
    alias.cinematicStart = ini.GetFloat(section, "cinematic_tail_start", -1.0f);
    alias.cinematicEnd = ini.GetFloat(section, "cinematic_tail_end", -1.0f);
    alias.cinematicGain = ini.GetFloat(section, "cinematic_tail_gain", .27f);
    const auto readChoices = [&](const char *key, std::vector<Choice> &destination) {
        if (!ini.ReadString(section, key, value, sizeof(value), "")) return;
        do {
            std::string recording(value);
            float weight = 1.f;
            if (const auto comma = recording.find(','); comma != std::string::npos)
            {
                weight = std::strtof(recording.c_str() + comma + 1, nullptr);
                recording.resize(comma);
            }
            if (!recording.empty() && std::isfinite(weight) && weight > 0.f)
                destination.push_back({std::move(recording), weight});
        } while (ini.ReadStringNext(section, key, value, sizeof(value)));
    };
    readChoices("name", alias.choices);
    readChoices("cinematic_tail", alias.cinematicTails);
    if (!alias.choices.empty()) aliases_[Lower(section)] = std::move(alias);
}

void SoundService::LoadAliasFile(const char *filename)
{
    std::string path = "resource\\ini\\aliases\\"; path += filename ? filename : "";
    auto ini = fio->OpenIniFile(path.c_str()); if (!ini) return;
    char section[128]{};
    if (ini->GetSectionName(section, sizeof(section))) { AddAlias(*ini, section); while (ini->GetSectionNameNext(section, sizeof(section))) AddAlias(*ini, section); }
}

void SoundService::InitAliases()
{
    for (const auto &name : fio->_GetPathsOrFilenamesByMask("resource\\ini\\aliases\\", "*.ini", false)) LoadAliasFile(name.c_str());
    core.Trace("Native audio: loaded %zu aliases", aliases_.size());
}

void SoundService::ResetScheme() { for (auto &channel : schemes_) if (static_cast<int32_t>(channel.id) != SOUND_INVALID_ID) SoundRelease(channel.id); schemes_.clear(); }
bool SoundService::SetScheme(const char *name) { ResetScheme(); return AddScheme(name); }

bool SoundService::AddSchemeChannel(const char *text, bool looped)
{
    if (!text) return false; SchemeChannel channel; std::string value(text); const auto comma = value.find(',');
    channel.name = comma == std::string::npos ? value : value.substr(0, comma); channel.looped = looped;
    channel.minDelay = 0; channel.maxDelay = 0x7fffffff; channel.volume = 1;
    if (comma != std::string::npos) { int lo{}, hi{}; float volume{}; const int n = std::sscanf(value.c_str() + comma + 1, "%d, %d, %f", &lo, &hi, &volume); if (n == 1) { channel.maxDelay = lo * 1000; } else if (n >= 2) { channel.minDelay = lo * 1000; channel.maxDelay = hi * 1000; } if (n == 3) channel.volume = volume; }
    channel.remaining = looped ? 0 : channel.minDelay; schemes_.push_back(std::move(channel)); return true;
}

bool SoundService::AddScheme(const char *name)
{
    auto ini = fio->OpenIniFile("resource\\ini\\sound_scheme.ini"); if (!ini || !name) return false;
    char value[COMMON_STRING_LENGTH]{};
    if (ini->ReadString(name, "ch", value, sizeof(value), "")) { AddSchemeChannel(value, false); while (ini->ReadStringNext(name, "ch", value, sizeof(value))) AddSchemeChannel(value, false); }
    if (ini->ReadString(name, "ch_loop", value, sizeof(value), "")) { AddSchemeChannel(value, true); while (ini->ReadStringNext(name, "ch_loop", value, sizeof(value))) AddSchemeChannel(value, true); }
    return true;
}

void SoundService::ProcessSchemes()
{
    if (!active_ || !enabled_ || soundsStopped_ || timeScalePaused_) return;
    const float rawScale = core.GetTimeScale();
    if (!(rawScale > 0.f) || !std::isfinite(rawScale)) return;
    const int elapsed = std::max(0, static_cast<int>(std::lround(
        static_cast<double>(core.GetDeltaTime()) * std::clamp(static_cast<double>(rawScale), 0.0, 16.0))));
    for (auto &channel : schemes_) { if (channel.looped && (Find(channel.id) || SoundIsPlaying(channel.id))) continue; channel.remaining -= elapsed; if (channel.remaining > 0) continue; channel.id = SoundPlay(channel.name.c_str(), PCM_STEREO, VOLUME_FX, false, channel.looped, false, 0, nullptr, -1, -1, 0, channel.volume, 128); if (!channel.looped) { const int64_t span = std::max<int64_t>(0, static_cast<int64_t>(channel.maxDelay) - channel.minDelay); const int64_t offset = span ? static_cast<int64_t>((static_cast<double>(std::rand()) / RAND_MAX) * span) : 0; channel.remaining = static_cast<int32_t>(static_cast<int64_t>(channel.minDelay) + offset); } else channel.remaining = static_cast<int32_t>(channel.id) == SOUND_INVALID_ID ? 1000 : 0; }
}

