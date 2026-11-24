#include "audio_voice_policy.h"
#include "environment_cue_policy.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using storm::metal::audio::AdmitCannonVoice;
using storm::metal::audio::IsPlayerCannonCue;
using storm::metal::audio::CanReplaceCannonVoice;
using storm::metal::audio::CannonReferenceDistance;
using storm::metal::audio::CannonMixGain;
using storm::metal::audio::ClassifyAlias;
using storm::metal::audio::VoiceClass;

static void require(bool condition, const char *message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

int main()
{
    require(ClassifyAlias("cannon_fire_cannon_48") == VoiceClass::cannon,
            "calibre aliases share the cannon bus");
    require(ClassifyAlias("fort_cannon_fire") == VoiceClass::cannon,
            "fort fire shares the cannon bus");
    require(ClassifyAlias("chargebombs") == VoiceClass::chargeSelection,
            "charge announcements use replacement semantics");
    require(ClassifyAlias("ball_splash") == VoiceClass::ordinary,
            "impacts remain independent ordinary effects");
    require(AdmitCannonVoice(0, 0, false) && AdmitCannonVoice(9, 9, false) &&
            !AdmitCannonVoice(10, 10, false) && AdmitCannonVoice(10, 10, true) &&
            AdmitCannonVoice(11, 10, true) && !AdmitCannonVoice(12, 10, true),
            "world reports leave two slots for the player within the same hard cap");
    require(!CanReplaceCannonVoice(false, true) && CanReplaceCannonVoice(true, false),
            "an incoming world report cannot retire a player attack");
    require(IsPlayerCannonCue("player_cannon_fire_cannon_24") &&
            IsPlayerCannonCue("player_cannon_fire") && !IsPlayerCannonCue("fort_cannon_fire"),
            "personal calibre routes do not reinterpret the fort");
    require(CannonReferenceDistance(15.f, true) == 60.f &&
            CannonReferenceDistance(15.f, false) == 15.f,
            "near-camera placement is specific to the player's ship");
    require(std::fabs(CannonMixGain(1) - 1.0f) < 0.0001f,
            "one quiet cannon retains its authored level");
    require(std::fabs(CannonMixGain(10) - std::pow(10.0f, -0.4f)) < 0.0001f,
            "a broadside keeps controlled energy growth across spatial voices");
    using storm::metal::audio::SpatialPolicyForAlias;
    using storm::metal::audio::IsClusteredImpactAlias;
    require(IsClusteredImpactAlias("ball_land_hit") &&
            SpatialPolicyForAlias("ball_land_hit").preferNearby,
            "shore hit is a bounded positional transient, not a contact loop");
    require(SpatialPolicyForAlias("phonk_missile_launch_kinzhal").preferNearby &&
            SpatialPolicyForAlias("phonk_missile_impact").preferNearby &&
            !SpatialPolicyForAlias("phonk_missile_flyby").preferNearby &&
            !SpatialPolicyForAlias("ball_splash").preferNearby,
            "nearby launches and impacts can displace quiet ones without changing splash or flyby");
    using storm::metal::audio::IsForegroundCombatCue;
    using storm::metal::audio::CombatBedTarget;
    require(IsForegroundCombatCue("cannon_fire_cannon_24", true) &&
            IsForegroundCombatCue("phonk_missile_impact", false) &&
            !IsForegroundCombatCue("fly_ball", false) &&
            CombatBedTarget(0.f) == 1.f && CombatBedTarget(1.f) < .5f,
            "only audible foreground combat ducks sustained local beds");
    const auto tail = [](float distance, float pick) {
        return storm::metal::audio::CinematicTailAt(distance, 900.f, 38000.f, .14f, pick, 1400.f);
    };
    require(!tail(899.f, 0.f).selected && !tail(900.f, 0.f).selected,
            "near source retains only the original recording");
    require(tail(1400.f, 1.f).selected && tail(1400.f, 1.f).gain > 0.f,
            "long range tail is guaranteed at the original cutoff regardless of the take roll");
    require(tail(20000.f, 1.f).gain > 0.f && tail(20000.f, 1.f).gain < tail(1400.f, 1.f).gain &&
            tail(20000.f, 1.f).delayMs > tail(1400.f, 1.f).delayMs && tail(38000.f, 1.f).gain == 0.f,
            "far source is quieter and later, with zero gain at the outer edge");
    std::puts("PASS: bounded voice policies and continuous distant cue admission at the near cutoff");
}
