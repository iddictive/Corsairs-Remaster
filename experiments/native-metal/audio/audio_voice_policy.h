#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <string_view>

namespace storm::metal::audio
{
enum class VoiceClass
{
    ordinary,
    cannon,
    chargeSelection,
};

constexpr std::size_t kMaxCannonVoices = 12;
constexpr std::size_t kMaxRetiringCannonVoices = 2;
constexpr unsigned long long kCannonReplacementFadeMs = 30;
constexpr unsigned long long kChargeReplacementFadeMs = 90;
constexpr std::size_t kMaxImpactVoicesPerAlias = 8;
constexpr std::size_t kMaxLocalImpactVoices = 2;
constexpr unsigned long long kSpatialRepeatIntervalMs = 50;
constexpr float kSpatialRepeatRadiusSquared = 20.0f * 20.0f;

enum class HullContactKind { none, shore, hull };

constexpr HullContactKind HullContactKindForAlias(std::string_view alias)
{
    if (alias == "coll_ship2rock") return HullContactKind::shore;
    if (alias == "coll_ship2ship") return HullContactKind::hull;
    return HullContactKind::none;
}

template <class Point> class HullContactEpisodes
{
    using Time = std::chrono::steady_clock::time_point;
    struct Seen
    {
        Point point{};
        Time time{};
        HullContactKind kind{};
    };
    std::array<Seen, 16> recent_{};

  public:
    bool Extend(HullContactKind kind, const Point &point, Time now)
    {
        Seen *closest = nullptr;
        float range = 18.f * 18.f;
        for (auto &entry : recent_)
        {
            if (entry.kind != kind || now - entry.time >= std::chrono::milliseconds(240)) continue;
            const float dx = entry.point.x - point.x, dy = entry.point.y - point.y, dz = entry.point.z - point.z;
            const float distance = dx * dx + dy * dy + dz * dz;
            if (distance <= range)
            {
                closest = &entry;
                range = distance;
            }
        }
        if (!closest) return false;
        // While the solver reports continuous pressure, keep following that
        // point without sounding another impact when the first recording ends.
        *closest = {point, now, kind};
        return true;
    }

    void Admit(HullContactKind kind, const Point &point, Time now)
    {
        auto slot = std::find_if(recent_.begin(), recent_.end(),
                                 [](const Seen &entry) { return entry.kind == HullContactKind::none; });
        if (slot == recent_.end())
            slot = std::min_element(recent_.begin(), recent_.end(),
                                    [](const Seen &a, const Seen &b) { return a.time < b.time; });
        *slot = {point, now, kind};
    }

    void Clear() { recent_ = {}; }
};

struct SpatialVoicePolicy
{
    bool linearFalloff;
    float rolloff;
    float volumeGain;
    bool preferNearby = false;
};

constexpr bool IsWaterBlastCue(std::string_view alias)
{
    return alias == "bomb_water_impact" || alias == "phonk_water_payload_impact" ||
           alias.starts_with("water_phonk_missile_impact");
}

constexpr SpatialVoicePolicy SpatialPolicyForAlias(std::string_view lowerAlias)
{
    // Local bow water is already backed by a continuous ocean bed. Avoid
    // adding low-level splash voices from every neighboring ship on top.
    if (lowerAlias == "ship_bow")
        return {true, 1.0f, 1.0f};
    // Each burning fireplace owns a loop; keep their sum quiet and local.
    if (lowerAlias == "ship_onfire")
        return {true, 1.0f, 0.5f};
    // Local contact/impact buses order overlapping events by the listener's level.
    if (lowerAlias == "coll_ship2rock" || lowerAlias == "coll_ship2ship" || lowerAlias == "bomb2bort" || IsWaterBlastCue(lowerAlias))
        return {true, 1.0f, 1.0f, true};
    // Water fragments may use either alias; missile impacts also layer bomb2bort.
    // The authored maximum is a silence boundary for these positional effects.
    if (lowerAlias == "debris_splash" || lowerAlias == "mast_fall" ||
        lowerAlias == "ball_land_hit" || lowerAlias == "fort_aa_autocannon" ||
        lowerAlias.starts_with("phonk_missile_impact") ||
        lowerAlias == "phonk_missile_flyby" ||
        lowerAlias == "phonk_missile_heavy" || lowerAlias.starts_with("phonk_missile_launch_") ||
        lowerAlias == "phonk_missile_interceptor" || lowerAlias == "phonk_missile_interceptor_patriot")
        return {true, 1.0f, 1.0f, true};
    if (lowerAlias == "ball_splash" ||
        lowerAlias.starts_with("phonk_missile_"))
        return {true, 1.0f, 1.0f};
    if (lowerAlias == "ship_explosion" || lowerAlias == "ship_wreck_aftershock" ||
        lowerAlias == "blastfort" || lowerAlias == "fort_cann_explode" ||
        lowerAlias == "cannon_explosion")
        return {false, 0.45f, 1.0f, true};
    // Ordinary effects decay smoothly instead of cutting off at the authored range.
    return {false, 0.45f, 1.0f};
}

// Stage buses share a budget across missile variants and ships. Keep arrivals
// independent from launches, so a broadside cannot consume the impact budget.
constexpr std::string_view ClusteredVoiceKey(std::string_view alias)
{
    if (alias == "ship_wreck_aftershock") return "ship_explosion";
    if (HullContactKindForAlias(alias) != HullContactKind::none) return "hull_contact";
    if (alias.starts_with("phonk_missile_impact")) return "phonk_missile_impact";
    if (alias == "phonk_missile_heavy" || alias.starts_with("phonk_missile_launch_") ||
        alias == "phonk_missile_interceptor" || alias == "phonk_missile_interceptor_patriot")
        return "phonk_missile_launch";
    return alias;
}

constexpr std::string_view ClusteredCombatVoiceKey(std::string_view alias, bool ownLaunch, bool waterBlast)
{
    if (ownLaunch) return "phonk_player_launch";
    // Water aliases are resolved through a dry recording; they still belong
    // to a different acoustic event and must not suppress a dry hit.
    if (waterBlast) return "phonk_missile_water_blast";
    return ClusteredVoiceKey(alias);
}

inline constexpr std::size_t kMaxMotorVoices = 16;
inline constexpr std::size_t kMaxInterceptorMotorVoices = 4;

constexpr bool AdmitRecordedMotor(std::size_t active, std::size_t defensive, bool interceptor)
{
    // The four new defensive loops never consume all of the existing motor
    // budget during a salvo. One-shots have their original independent paths.
    return active < kMaxMotorVoices && (!interceptor || defensive < kMaxInterceptorMotorVoices);
}

constexpr float MotorReplacementPriority(float audibility, bool ownShip)
{
    // Give player-owned missiles a modest preference while still letting
    // imminent close-range threats displace far-horizon motors.
    return audibility * (ownShip ? 1.5f : 1.0f);
}

constexpr bool PreferCloserMotor(float incomingPriority, float activePriority,
                                 float incomingDistance, float activeDistance)
{
    if (incomingPriority > 0.f || activePriority > 0.f)
        return incomingPriority > activePriority * 1.15f;
    return incomingDistance + 20.f < activeDistance;
}

constexpr float KalibrContinuousBedGain(float bedGain)
{
    // The one-shot foreground duck is for waves and scenery. Keep a modest
    // dip on the moving engine, not the abrupt change of apparent source.
    return .82f + .18f * std::clamp(bedGain, 0.f, 1.f);
}

constexpr std::size_t MaxClusteredVoices(std::string_view key)
{
    if (key == "hull_contact" || key == "debris_splash") return 3;
    if (key == "mast_fall" || key == "blastfort") return 2;
    if (key == "fort_aa_autocannon") return 4;
    if (key == "phonk_missile_launch") return 6;
    if (key == "phonk_player_launch") return 4;
    if (key == "phonk_missile_cruise" || key == "phonk_missile_sonic") return 4;
    if (key == "phonk_missile_flyby") return 8;
    return kMaxImpactVoicesPerAlias;
}

// Audio-only sequence: never consume the gameplay RNG. Attenuation only,
// so variation cannot exceed the authored level or defeat the mix limiter.
constexpr float MissileEventGain(std::uint32_t sequence)
{
    sequence ^= sequence >> 16;
    sequence *= 0x7feb352du;
    sequence ^= sequence >> 15;
    sequence *= 0x846ca68bu;
    sequence ^= sequence >> 16;
    return 0.90f + static_cast<float>(sequence & 0xffffu) * (0.10f / 65535.0f);
}

constexpr bool IsClusteredImpactAlias(std::string_view lowerAlias)
{
    return lowerAlias.starts_with("phonk_missile_") || lowerAlias.starts_with("naval_") || IsWaterBlastCue(lowerAlias) || lowerAlias == "ball_splash" || lowerAlias == "ball_land_hit" || lowerAlias == "debris_splash" || lowerAlias == "fly_ball" || lowerAlias == "fly_ball_misc" ||
           lowerAlias == "ball2bort" || lowerAlias == "bomb2bort" || lowerAlias == "grapes2bort" ||
           lowerAlias == "ball2sail" || lowerAlias == "knippel2sail" || lowerAlias == "grapes2sail" ||
           lowerAlias == "mast_fall" || lowerAlias == "coll_ship2rock" || lowerAlias == "coll_ship2ship" ||
           lowerAlias == "fort_cann_explode" || lowerAlias == "cannon_explosion" ||
           lowerAlias == "fort_aa_autocannon" || lowerAlias == "blastfort" ||
           (lowerAlias == "ship_explosion" || lowerAlias == "ship_wreck_aftershock") ||
           lowerAlias == "episode_boom";
}

inline float ImpactMixGain(std::size_t activeVoices)
{
    // Power-preserving attenuation across nearby overlapping copies;
    // the FX postmix limiter protects aggregate headroom.
    return activeVoices > 1 ? 1.0f / std::sqrt(static_cast<float>(activeVoices)) : 1.0f;
}

constexpr bool ValidAuthoredFade(float nearDistance, float farDistance)
{
    return nearDistance >= 0.f && farDistance > nearDistance && farDistance <= 1000000.f;
}

constexpr float AuthoredFadeGain(float distance, float nearDistance, float farDistance)
{
    if (!ValidAuthoredFade(nearDistance, farDistance)) return 1.f;
    if (!(distance >= 0.f) || distance >= farDistance) return 0.f;
    if (distance <= nearDistance) return 1.f;
    const float t = (distance - nearDistance) / (farDistance - nearDistance);
    // Flat derivatives at both endpoints; no sudden edge when the listener moves.
    return (1.f - t) * (1.f - t) * (1.f + 2.f * t);
}

// Spread shapes the direct report independently of its smooth outer silence
// boundary. Use one gain; miniaudio still handles the direction.
constexpr float SpatialReportGain(float distance, float nearDistance, float farDistance, float spread = 0.f)
{
    const float fade = AuthoredFadeGain(distance, nearDistance, farDistance);
    if (spread <= 0.f || distance <= nearDistance || fade <= 0.f) return fade;
    const float x = (distance-nearDistance)/spread;
    return fade/(1.f+x);
}

// Audibility before the shared cannon headroom. The ordinary branch mirrors the
// native exponential rolloff (the mixer intentionally keeps its distant tail).
inline float CannonVoiceAudibility(float distance, float nearDistance, float farDistance, float volume, bool authoredFade,
                                  float spread = 0.f)
{
    if (!std::isfinite(distance) || !(distance >= 0.f) || !(volume > 0.f)) return 0.f;
    if (authoredFade) return volume * SpatialReportGain(distance, nearDistance, farDistance, spread);
    const float reference = nearDistance > 0.f ? nearDistance : 1.f;
    return volume * std::pow(std::max(1.f, distance / reference), -SpatialPolicyForAlias("cannon_fire").rolloff);
}

constexpr float LinearVoiceAudibility(float distance, float nearDistance, float farDistance, float gain)
{
    if (!(gain > 0.0f)) return 0.0f;
    if (!(nearDistance < farDistance)) return gain;
    // Matches the local, unit-rolloff miniaudio curve.
    return gain * (1.0f - (std::clamp(distance, nearDistance, farDistance) - nearDistance) /
                            (farDistance - nearDistance));
}

constexpr bool PreferNearbyImpact(std::size_t active, std::size_t limit, float incoming, float weakest)
{
    // Require +3 dB before interrupting an active voice. Equal levels keep
    // their arrival order and a pre-existing overfull pool cannot grow.
    return active == limit && incoming > weakest * 1.414214f;
}

template <typename Point>
constexpr Point ReflectAudioZ(Point point)
{
    // Storm is left-handed, miniaudio is right-handed; this transform is
    // its own inverse and preserves distance for world-space policy.
    point.z = -point.z;
    return point;
}

constexpr bool IsSeaCombatReport(std::string_view key)
{
    return key.starts_with("naval_") || key.starts_with("phonk_missile_") ||
           key.starts_with("cannon_fire") || key == "fort_cannon_fire" ||
           key == "fort_aa_autocannon" || key == "bomb2bort" || key == "ball2bort" ||
           key == "grapes2bort" || key == "ball_land_hit" || key == "ball_splash" ||
           key == "bomb_water_impact" || key == "phonk_water_payload_impact" ||
           key == "phonk_laser_fire" || key == "thunder" || key == "ship_explosion" ||
           key == "ship_wreck_aftershock" || key == "blastfort" ||
           key == "fort_cann_explode" || key == "cannon_explosion";
}

constexpr VoiceClass ClassifyAlias(std::string_view lowerAlias)
{
    if (lowerAlias == "cannon_fire" || lowerAlias == "fort_cannon_fire" ||
        lowerAlias.starts_with("cannon_fire_"))
        return VoiceClass::cannon;
    if (lowerAlias == "chargeballs" || lowerAlias == "chargegrapes" ||
        lowerAlias == "chargeknippels" || lowerAlias == "chargebombs")
        return VoiceClass::chargeSelection;
    return VoiceClass::ordinary;
}

// The authored far bound decides where a report disappears; these event
// profiles shape perspective earlier without turning it into a master trim.
struct ReportPerspective { float nearCap{}, spread{}; };
constexpr ReportPerspective WorldReportPerspective(std::string_view key, bool ownCannon,
                                                    bool ownLaunch, float far)
{
    if (ClassifyAlias(key) == VoiceClass::cannon) {
        const bool fort = key == "fort_cannon_fire";
        return {ownCannon ? 60.f : 92.f,
                std::clamp(far * (fort ? .37f : .34f), 250.f, fort ? 2450.f : 2080.f)};
    }
    if (key.starts_with("phonk_missile_impact"))
        return key.ends_with("_oreshnik") ? ReportPerspective{240.f, 5400.f} :
               key.ends_with("_shtorm") ? ReportPerspective{125.f, 1530.f} :
               ReportPerspective{90.f, 1120.f};
    if (key.starts_with("phonk_missile_launch_"))
        return key.ends_with("_oreshnik") ? ReportPerspective{ownLaunch ? 60.f : 115.f, 4800.f} :
               ReportPerspective{ownLaunch ? 46.f : 70.f, key.ends_with("_kalibr") ? 1050.f : 1880.f};
    if (key == "phonk_missile_cruise") return {20.f, 440.f};
    if (key == "phonk_motor_light") return {24.f, 290.f};
    if (key == "phonk_motor_heavy") return {55.f, 1250.f};
    if (key == "phonk_motor_interceptor") return {24.f, 270.f};
    if (key == "phonk_motor_kalibr") return {28.f, 625.f};
    if (key == "phonk_missile_sonic" || key == "phonk_missile_separation") return {55.f, 650.f};
    if (key == "phonk_missile_intercept_hit") return {60.f, 1160.f};
    if (key == "phonk_missile_self_destruct") return {55.f, 760.f};
    if (key == "phonk_missile_water_splash") return {25.f, 185.f};
    if (key == "fort_aa_autocannon") return {45.f, 760.f};
    if (key.starts_with("naval_muzzle_")) return {26.f, std::clamp(far * .42f, 185.f, 790.f)};
    if (key.starts_with("naval_pass_")) return {8.f, std::clamp(far * .45f, 22.f, 35.f)};
    if (key == "naval_water_grape") return {10.f, 65.f};
    if (key == "naval_water_chain") return {14.f, 120.f};
    if (key == "naval_ground_grape") return {16.f, 140.f};
    if (key == "naval_ground_chain") return {24.f, 260.f};
    if (key == "naval_hull_chain") return {22.f, 200.f};
    if (key == "thunder") return {265.f, 1650.f};
    if (key == "ship_explosion") return {120.f, 1500.f};
    if (key == "ship_wreck_aftershock") return {65.f, 560.f};
    if (key == "blastfort") return {135.f, 1550.f};
    if (key == "fort_cann_explode") return {90.f, 1100.f};
    if (key == "cannon_explosion") return {75.f, 920.f};
    if (key == "ball2bort") return {28.f, 260.f};
    if (key == "bomb2bort") return {90.f, 980.f};
    if (key == "grapes2bort") return {24.f, 140.f};
    if (key == "ball_land_hit") return {35.f, 680.f};
    if (key == "ball_splash") return {18.f, 160.f};
    if (key == "bomb_water_impact") return {24.f, 520.f};
    if (key == "phonk_water_payload_impact") return {22.f, 180.f};
    if (key == "debris_splash") return {8.f, 45.f};
    if (key == "ship_sink") return {35.f, 260.f};
    if (key == "phonk_laser_fire") return {85.f, 1450.f};
    return {};
}

// Use the engine's world spatializer with subtle directional emphasis so
// turning away keeps coherent 3D world presence (< 3 dB front/rear delta)
// instead of miniaudio's -14 dB rear-hemisphere swallow.
constexpr float ReportDirectionalFocus(std::string_view key)
{
    if (key == "phonk_missile_flyby" || key.starts_with("phonk_motor_")) return .36f;
    if (ClassifyAlias(key) == VoiceClass::cannon || key.starts_with("naval_")) return .35f;
    if (key.starts_with("phonk_missile_") || key == "bomb_water_impact" ||
        key == "ship_explosion" || key == "ship_wreck_aftershock" ||
        key == "blastfort" || key == "ball2bort" || key == "bomb2bort" ||
        key == "ball_land_hit" || key == "ball_splash" || key == "fort_aa_autocannon")
        return .32f;
    return .34f;
}

constexpr bool IsPlayerCannonCue(std::string_view alias)
{
    return alias == "player_cannon_fire" || alias.starts_with("player_cannon_fire_");
}

constexpr bool AdmitCannonVoice(std::size_t activeVoices, std::size_t worldVoices, bool ownShip)
{
    constexpr std::size_t playerReserve = 2;
    return activeVoices < kMaxCannonVoices &&
           (ownShip || worldVoices < kMaxCannonVoices - playerReserve);
}

// Only local combat transients make room in the beds; distant tails and
// flybys never turn the whole scene down. FX=0 remains silent.
constexpr bool IsForegroundCombatCue(std::string_view key, bool ownShip)
{
    return ownShip || key == "ball_land_hit" || key == "ball2bort" ||
           key == "bomb2bort" || key.starts_with("phonk_missile_impact") ||
           key.starts_with("phonk_missile_launch_");
}

constexpr float CombatBedTarget(float audibleLevel)
{
    return 1.f - .52f * std::clamp(audibleLevel, 0.f, 1.f);
}

constexpr float CannonReferenceDistance(float authored, bool ownShip)
{
    return ownShip ? std::max(authored, 60.f) : authored;
}

constexpr bool CanReplaceCannonVoice(bool incomingOwnShip, bool activeOwnShip)
{
    return incomingOwnShip || !activeOwnShip;
}

inline float CannonAudibleLoad(float listenerGain)
{
    // Quiet tails in the distance should not duck a nearby broadside.
    // Several equally audible attacks still keep the existing headroom.
    if (!std::isfinite(listenerGain)) return 0.f;
    const float level = std::clamp(listenerGain / .55f, 0.f, 1.f);
    return level * level;
}

inline float CannonMixGain(float activeLoad)
{
    return activeLoad > 1.f ? std::pow(activeLoad, -.4f) : 1.f;
}
} // namespace storm::metal::audio

