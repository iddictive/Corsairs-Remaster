#pragma once

#include "c_vector.h"
#include "phonk_missile_profiles.hpp"
#include "phonk_evasion_threats.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

#include <ballistic_missiles/warheads.hpp>

namespace storm::ship::phonk
{
struct KinzhalTiming
{
    static constexpr int samples = 400;
    std::array<float, samples + 1> time{}, rate{};
    float referenceDuration = 0.f;
};
struct EvasionSample { float age = 0.f; CVECTOR position = CVECTOR(0.f), velocity = CVECTOR(0.f); };
struct NuclearMissile
{
    CVECTOR launch = CVECTOR(0.f), target = CVECTOR(0.f);
    float age = 0.f, duration = 1.f, arc = 0.f;
    int32_t owner = -1;
    bool active = false;
    NuclearYield yield;
    bool split = false;
    uint32_t warheadCount = 1;
    CVECTOR initialVelocity = CVECTOR(0.f);
    CVECTOR launchVelocity = CVECTOR(0.f);
    bool continueVelocity = false;
    bool coasting = false;
    missile::Type type = missile::Type::Kinzhal;
    bool conventional = false;
    bool cluster = false;
    bool tandemChild = false;
    uint32_t warhead = 0;
    uint32_t audioMotorToken = 0; // Transient leased emitter, never persisted.
    bool flybyPlayed = false;
    bool sonicBoomPlayed = false;
    bool ignitionPlayed = false;
    bool intercepted = false;
    bool interceptionFragment = false;
    CVECTOR interceptedVelocity = CVECTOR(0.f);
    uint32_t shotId = 0;
    float damageScale = 1.f;
    float blastScale = 1.f;
    float customAirDrag = 0.f;
    float terrainLift = 0.f;
    float nominalMeanSpeed = 0.f;
    missile::FlightVariation flightVariation{};
    uint32_t surrenderEpoch = 0;
    entid_t guidedShip = 0;
    uint32_t guidedAirShotId = 0;
    int32_t guidedAirOwner = -1;
    CVECTOR guidedOffset = CVECTOR(0.f);
    CVECTOR lastGuidedPosition = CVECTOR(0.f);
    bool hasLastGuidedPosition = false;
    CVECTOR aimError = CVECTOR(0.f);
    CVECTOR guidanceVelocity = CVECTOR(0.f);
    CVECTOR guidanceAim = CVECTOR(0.f);
    float divertStart = -1.f;
    unsigned guidanceUpdates = 0;
    bool hasGuidanceClock = false;
    float guidanceCurveAge = 0.f;
    float flightElapsed = 0.f;
    float guidanceCurveDuration = 0.f;
    float guidanceCurveRate = 1.f;
    bool seeker = false;
    bool reacquireLostTarget = false;
    float nextSeekerScan = 0.f;
    float nextApexCheck = 0.f;
    std::array<entid_t, 8> consideredTargets{};
    std::shared_ptr<const KinzhalTiming> kinzhalTiming;
    std::shared_ptr<evasion::State> evasionThreats;
    float evasionStart = -1.f;
    float evasionDuration = 1.f;
    bool evasionReturning = false;
    bool kinzhalReplanned = false;
    float kinzhalReplanAge = 0.f;
    CVECTOR kinzhalTerminalVelocity = CVECTOR(0.f);
    unsigned evasionAttempts = 0;
    CVECTOR evasionOffset = CVECTOR(0.f);
    CVECTOR evasionPosition = CVECTOR(0.f), evasionVelocity = CVECTOR(0.f);
    float evasionStateAge = 0.f;
    std::array<EvasionSample, 16> evasionHistory{};
    unsigned evasionHistoryNext = 0, evasionHistoryCount = 0;
    bool manualFlight = false;
    bool manualCluster = false;
    CVECTOR manualVelocity = CVECTOR(0.f);
    uint8_t submunitionVariant = 0;
    float visualHeat = 0.f;
    bool suppressReentryHeat = false;
    CVECTOR visualExhaustAxis = CVECTOR(0.f);
    float visualExhaustAge = -1.f;
    float kalibrManualAge = -1.f, kalibrManualAccelerationScale = 1.f;
    uint8_t durability = 1;
    uint8_t damageHits = 0;
    uint8_t aaBulletHits = 0;
    CVECTOR smoothDeflect = CVECTOR(0.f);
    float smoothDeflectStart = -1.f;
};
inline bool isClusterSubmunition(const NuclearMissile &missile)
{
    return missile.cluster && missile.continueVelocity && !missile.coasting;
}
inline bool isBallisticSubmunition(const NuclearMissile &missile)
{
    return missile.cluster && missile.continueVelocity && !missile.coasting;
}
// Spawn placement only: reuse the cluster drag/gravity trajectory with a
// bounded time offset. Do not pass negative age to the clamped evaluator.
inline void offsetTrailingTandemChild(NuclearMissile &child, float delay)
{
    delay = std::clamp(delay, 0.f, .18f);
    const float growth = std::exp(clusterAirDrag * delay);
    const float backwardTravel = (1.f - growth) / clusterAirDrag;
    child.launch += child.initialVelocity * backwardTravel +
        CVECTOR(0.f, -9.81f * (-delay - backwardTravel) / clusterAirDrag, 0.f);
    child.initialVelocity = child.initialVelocity * growth +
        CVECTOR(0.f, -9.81f * backwardTravel, 0.f);
}
enum class BlastSmokeSurface : uint8_t { Unconfirmed, Water, Solid };
struct NuclearBlast
{
    CVECTOR center = CVECTOR(0.f);
    float age = 0.f;
    bool active = false;
    bool intercepted = false;
    bool allowOwner = false;
    // Renderer metadata from the existing event, never read by gameplay.
    BlastSmokeSurface smokeSurface = BlastSmokeSurface::Unconfirmed;
    float seed = 0.f;
    int32_t owner = -1;
    uint32_t surrenderEpoch = 0;
    std::vector<NuclearPressureContact> contacts;
    NuclearYield yield;
};
struct HarpoonCable
{
    CVECTOR playerLocalAnchor = CVECTOR(0.f);
    entid_t targetShip = 0;
    CVECTOR targetLocalAnchor = CVECTOR(0.f);
    float restingLength = 50.f;
    float age = 0.f;
    bool active = true;
};
struct HarpoonProjectile
{
    CVECTOR position = CVECTOR(0.f);
    CVECTOR velocity = CVECTOR(0.f);
    CVECTOR playerLocalAnchor = CVECTOR(0.f);
    float age = 0.f;
    bool active = false;
};
struct FortAaShell
{
    CVECTOR launch = CVECTOR(0.f), velocity = CVECTOR(0.f);
    float age = 0.f, contactTime = 0.f, hitRadius = 0.f;
    entid_t missileShip = 0;
    uint32_t missileShot = 0;
    uint8_t missileVariant = 0;
    bool active = false, expectedHit = false;
};
struct OrdnanceState
{
    unsigned weapon = 6;
    bool triggerHeld = false, fireBlockedUntilRelease = false, targetValid = false, targetOutside = false, targetLand = false, charging = false;
    float reload = 0.f, targetClock = 0.f, charge = 0.f, rangefinderClock = 0.f;
    float manualAssistClock = 0.f;
    CVECTOR manualAssistTarget = CVECTOR(0.f);
    entid_t manualAssistShip = 0;
    double burstSeconds = 0.0, burstDebt = 0.0;
    bool burstArmed = false;
    bool menuOpen = false;
    uint32_t warheadCount = 1, intervalTenths = 10;
    uint32_t powerLimit = 1;
    missile::Type missileType = missile::Type::Kinzhal;
    bool homing = true;
    uint32_t warhead = 0, clusterCount = 6;
    entid_t targetShip = 0;
    CVECTOR targetOffset = CVECTOR(0.f);
    uint32_t blastSerial = 0;
    uint32_t cameraShot = 0;
    float cameraAfterImpact = 0.f;
    float cameraImpactRadius = 0.f;
    CVECTOR cameraPosition = CVECTOR(0.f), cameraTarget = CVECTOR(0.f);
    CVECTOR target = CVECTOR(0.f);
    // A six-kilometre flight takes over six seconds at the one-second cadence.
    std::vector<NuclearMissile> missiles;
    struct MissileFrameSegment {
        float start = 0.f, end = 0.f;
        CVECTOR before{}, after{};
    };
    struct MissileFramePlan {
        std::size_t index = 0;
        uint64_t generation = 0;
        uint32_t shotId = 0;
        float expires = 0.f;
        std::vector<MissileFrameSegment> segments;
        double scheduledTime = -1.;
        entid_t interceptorOwner = 0;
        uint64_t interceptorGeneration = 0;
        uint32_t interceptorSerial = 0;
        bool testInterceptor = false;
        bool prevalidated = false;
        CVECTOR interceptionPoint{};
        float interceptionRadius = 0.f;
        uint8_t variant = 0;
        int32_t missileOwner = -1;
        bool interceptorFort = false;
    };
    std::vector<MissileFramePlan> missileFramePlans;
    std::vector<std::size_t> missileFramePlanByIndex;
    std::vector<NuclearBlast> blasts;
    std::vector<HarpoonCable> harpoonCables;
    std::vector<HarpoonProjectile> harpoonProjectiles;
    float harpoonReload = 0.f;
    float conventionalFxCooldown = 0.f;
    float airDefenseCooldown = 0.f;
    float airDefenseScanCooldown = 0.f;
    float launchSoundCooldown = 0.f, ignitionSoundCooldown = 0.f;
    float flybySoundCooldown = 0.f;
    float sonicSoundCooldown = 0.f;
    uint32_t airDefenseScanCursor = 0, airDefenseHitCursor = 0, airDefenseSerial = 0;
    uint32_t fortPatriotLaunches = 0;
    float fortAaCooldown = 0.f;
    uint32_t fortAaSerial = 0;
    std::array<FortAaShell, 32> fortAaShells{};
    uint32_t fortAaShellCursor = 0;
    float testEnemyCooldown = 0.f;
    uint32_t testEnemySerial = 0;
    uint32_t testVolleyRemaining = 0, testVolleyIndex = 0, testVolleyWarhead = 1;
    bool testVolleyRareCooldownApplied = false;
    missile::Type testVolleyType = missile::Type::Kinzhal;
    entid_t testVolleyTarget = 0;
    uint64_t testVolleyFortGeneration = 0;
    float testVolleyDelay = 0.f;
    double testControllerClock = 0.0, testLastUpdate = -1.0;
    uint32_t testShipCursor = 0, testTargetCursor = 0, testSourceCursor = 0, testMissileCursor = 0;
    uint32_t playerSourceCursor = 0, playerMissileCursor = 0;
    entid_t testDefenseShip = 0;
    float testDefenseCooldown = 0.f;
    float testDefenseScanCooldown = 0.f;
    struct DefenseReaction {
        entid_t missileShip = 0;
        uint32_t shot = 0, variant = 0;
        float remaining = 0.f, lifetime = 0.f;
        bool active = false;
    };
    std::array<DefenseReaction, 64> airDefenseReaction{}, testDefenseReaction{};
    struct Interceptor { CVECTOR launch{}, target{}; float age = 0.f, duration = 1.f, arc = 140.f, lateral = 0.f; uint32_t serial = 0; entid_t missileShip = 0; uint32_t missileShot = 0, missileVariant = 0; bool finished = false, evasionTriggered = false; size_t missileHint = 0;
        bool patriot = false, diverting = false, patriotContact = false, sonicBoomPlayed = false;
        CVECTOR position{}, previousPosition{}, visualPreviousPosition{}, velocity{}, launchVelocity{}, seekerPosition{}, seekerVelocity{}, seekerAcceleration{}, divertExhaust{};
        float simulationDebt = 0.f, speedScale = 1.f, accelerationScale = 1.f;
        float seekerInterval = .05f, seekerTimer = 0.f, seekerElapsed = 0.f;
        bool seekerHasObservation = false;
        float lostTargetTime = 0.f, nextTargetSearch = 0.f;
        float minTargetRange = std::numeric_limits<float>::infinity(), missCoastTime = 0.f;
        float evasionDetectionAge = -1.f, evasionReactionDelay = 0.f;
        float fuseAtAge = -1.f, fuseDelay = 0.f;
        float sensorEnableAge = std::numeric_limits<float>::infinity();
        float blastRadius = 15.f;
        float frameStartAge = 0.f, frameSeconds = 0.f;
        float frameWaterTime = -1.f;
        bool frameContact = false, frameWaterChecked = false;
        uint32_t frameConfirmedHits = 0;
        CVECTOR frameContactPosition{};
        CVECTOR frameWaterPosition{};
        CVECTOR visualExhaustAxis{};
        float visualExhaustAge = -1.f;
        float visualHeat = 0.f;
        bool missileFort = false;
        uint64_t missileGeneration = 0;
        uint32_t audioMotorToken = 0; // Leased by the 3D mixer, not gameplay state.
    };
    std::vector<Interceptor> interceptors;
    std::vector<Interceptor> testInterceptors;
    bool retireTestInterceptors = false;
};
// Gameplay tuning, not real-world missile performance. Each launch varies by
// +/-4%; the nominal motor reaches 1050 m/s at .5 s, then 1450 m/s at 2.5 s.
inline float pantsirMotorScale(uint32_t serial)
{
    uint32_t bits = serial * 0x9e3779b9u;
    bits ^= bits >> 16; bits *= 0x7feb352du; bits ^= bits >> 15;
    return .96f + .08f * float(bits & 65535u) / 65535.f;
}
inline float pantsirDistance(float age, uint32_t serial)
{
    const float t = std::max(0.f, age), scale = pantsirMotorScale(serial);
    const float boost = std::min(t, .5f);
    const float sustain = std::min(std::max(0.f, t - .5f), 2.f);
    return scale * (1050.f*boost*boost + 1050.f*sustain + 100.f*sustain*sustain +
                    1450.f*std::max(0.f, t - 2.5f));
}
inline float pantsirFlightTime(float distance, uint32_t serial)
{
    const float d = std::max(0.f, distance) / pantsirMotorScale(serial);
    if (d <= 262.5f) return std::sqrt(d / 1050.f);
    if (d <= 2762.5f) return .5f + 2.f*(d-262.5f)/(1050.f + std::sqrt(1102500.f + 400.f*(d-262.5f)));
    return 2.5f + (d-2762.5f)/1450.f;
}
inline constexpr float interceptorMissCoastSeconds = 0.55f;
inline float arcInterceptorArrivalAge(const OrdnanceState::Interceptor &interceptor)
{
    return pantsirFlightTime(std::sqrt(~(interceptor.target - interceptor.launch)), interceptor.serial);
}
inline void initializeArcInterceptor(OrdnanceState::Interceptor &interceptor)
{
    uint32_t bits = interceptor.serial * 0x9e3779b9u ^ 0x517cc1b7u;
    bits ^= bits >> 16; bits *= 0x7feb352du; bits ^= bits >> 15;
    const float missCoast = .22f + 1.05f * (float(bits & 65535u) / 65535.f);
    interceptor.duration = arcInterceptorArrivalAge(interceptor) + missCoast;
}
inline float interceptorFinishAge(const OrdnanceState::Interceptor &interceptor, float seconds)
{
    return std::min(interceptor.duration, interceptor.age + seconds);
}
inline bool interceptorVisualTimeout(const OrdnanceState::Interceptor &interceptor, bool contact, bool water)
{
    return !interceptor.patriot && !contact && !water;
}
inline CVECTOR interceptorPosition(const OrdnanceState::Interceptor &interceptor, float t)
{
    if (interceptor.patriot)
        return t + .000001f < interceptor.age / interceptor.duration ? interceptor.previousPosition : interceptor.position;
    const CVECTOR delta = interceptor.target - interceptor.launch;
    const float distance = std::sqrt(~delta);
    if (distance <= .001f) return interceptor.target;
    const float age = std::max(0.f, t) * interceptor.duration;
    t = pantsirDistance(age, interceptor.serial) / distance;
    CVECTOR lateral(-delta.z, 0.f, delta.x);
    if ((~lateral) > .001f) lateral = !lateral;
    else lateral = CVECTOR(0.f);
    uint32_t seed = interceptor.serial * 0x9e3779b9u;
    seed ^= seed >> 16; seed *= 0x7feb352du; seed ^= seed >> 15;
    const float early = float(seed & 65535u) / 32767.5f - 1.f;
    const float late = float(seed >> 16) / 32767.5f - 1.f;
    const auto bend = CVECTOR(0.f, interceptor.arc, 0.f) + lateral*interceptor.lateral;
    const float amplitude = std::min(3.f, distance * .004f);
    CVECTOR pos;
    if (t >= 1.f) {
        // The authored curve ends before this object's lifetime. Carry its last
        // motion through the remaining frames, instead of parking at the last key.
        const float arrival = pantsirFlightTime(distance, interceptor.serial);
        const float sample = std::min(.001f, arrival * .5f);
        const float rate = (distance - pantsirDistance(arrival - sample, interceptor.serial)) / (distance * sample);
        const auto endTangent = delta - bend - lateral*(amplitude * late);
        pos = interceptor.target + endTangent * (rate * std::max(0.f, age - arrival));
    } else {
        const float correction = amplitude * t * (1.f-t) *
                                 (early * (1.f-t) + late * t);
        pos = interceptor.launch + delta*t + bend*(t*(1.f-t)) + lateral*correction;
    }
    if ((~interceptor.launchVelocity) > 1e-4f && age < interceptor.duration) {
        const float u = std::clamp(age / std::max(.001f, interceptor.duration), 0.f, 1.f);
        const float fade = 1.f - u * u;
        const float carryTau = std::max(2.5f, interceptor.duration * .5f);
        pos += interceptor.launchVelocity * (age * std::exp(-age / carryTau) * fade * fade);
    }
    return pos;
}
inline float kinzhalReferenceAge(const KinzhalTiming &timing, float age)
{
    constexpr int count = KinzhalTiming::samples;
    if (age <= 0.f) return 0.f;
    if (age >= timing.time[count]) return timing.referenceDuration;
    const auto it = std::lower_bound(timing.time.begin(), timing.time.end(), age);
    const int b = int(it - timing.time.begin()), a = b - 1;
    const float length = timing.time[b] - timing.time[a];
    if (length < 1.e-7f) return timing.referenceDuration * float(b) / count;
    const float s = (age - timing.time[a]) / length, s2 = s*s, s3 = s2*s;
    const float y0 = timing.referenceDuration * float(a) / count;
    const float y1 = timing.referenceDuration * float(b) / count;
    const float result = (2*s3-3*s2+1)*y0 + (s3-2*s2+s)*length*timing.rate[a] +
                         (-2*s3+3*s2)*y1 + (s3-s2)*length*timing.rate[b];
    return std::clamp(result, y0, y1);
}
inline bool kinzhalTimingActive(const NuclearMissile &missile)
{
    return missile.kinzhalTiming && !missile.manualFlight && !missile.coasting && !missile.continueVelocity;
}
inline bool guidanceClockActive(const NuclearMissile &missile)
{
    return missile.hasGuidanceClock && !missile.manualFlight &&
           !missile.coasting && !missile.continueVelocity && !missile.kinzhalReplanned;
}
inline float effectiveCurveAge(const NuclearMissile &missile, float age)
{
    if (!guidanceClockActive(missile)) return age;
    return std::clamp(missile.guidanceCurveAge + missile.guidanceCurveRate * (age - missile.age),
                      0.f, missile.guidanceCurveDuration);
}
inline float missileFlightProgress(const NuclearMissile &missile, float age)
{
    const bool guided = guidanceClockActive(missile);
    const float baseAge = effectiveCurveAge(missile, age);
    const float baseDuration = guided ? missile.guidanceCurveDuration : missile.duration;
    const bool mapped = kinzhalTimingActive(missile);
    const float duration = mapped ? missile.kinzhalTiming->referenceDuration : baseDuration;
    const float referenceAge = mapped ? kinzhalReferenceAge(*missile.kinzhalTiming, baseAge) : baseAge;
    return missile::trajectoryProgress(missile.type, std::clamp(referenceAge / duration, 0.f, 1.f),
                                       duration, missile.flightVariation);
}
inline CVECTOR evasionDisplacement(const NuclearMissile &missile, float age)
{
    if (age >= missile.evasionStateAge || !missile.evasionHistoryCount)
        return missile.evasionPosition + missile.evasionVelocity * (age - missile.evasionStateAge);
    const unsigned capacity = unsigned(missile.evasionHistory.size());
    const unsigned oldest = (missile.evasionHistoryNext + capacity - missile.evasionHistoryCount) % capacity;
    const auto &first = missile.evasionHistory[oldest];
    if (age < first.age) return missile.evasionHistoryCount < capacity ? CVECTOR(0.f) : first.position + first.velocity * (age - first.age);
    const auto interpolate = [age](const EvasionSample &a, const EvasionSample &b) {
        const float span = b.age - a.age;
        if (span <= .000001f) return b.position;
        const float u = std::clamp((age - a.age) / span, 0.f, 1.f), u2 = u*u, u3 = u2*u;
        return a.position * (2.f*u3 - 3.f*u2 + 1.f) + a.velocity * (span * (u3 - 2.f*u2 + u)) +
               b.position * (-2.f*u3 + 3.f*u2) + b.velocity * (span * (u3 - u2));
    };
    for (unsigned i = 1; i < missile.evasionHistoryCount; ++i) {
        const auto &a = missile.evasionHistory[(oldest + i - 1) % capacity];
        const auto &b = missile.evasionHistory[(oldest + i) % capacity];
        if (age > b.age) continue;
        return interpolate(a, b);
    }
    const auto &last = missile.evasionHistory[(missile.evasionHistoryNext + capacity - 1) % capacity];
    return interpolate(last, {missile.evasionStateAge, missile.evasionPosition, missile.evasionVelocity});
}
// Share the renderer's sub-millisecond sample with the missile-follow camera.
// This is presentation only: simulation ages, guidance and collisions stay unchanged.
inline float missileRenderAge(const NuclearMissile &missile, float remainderMs)
{
    return std::min(missile.duration, missile.age + remainderMs * .001f);
}

inline CVECTOR nuclearPosition(const NuclearMissile &missile, float age)
{
    if (missile.kinzhalReplanned && age >= missile.kinzhalReplanAge &&
        !missile.manualFlight && !missile.coasting && !missile.continueVelocity)
        return evasionDisplacement(missile, age);
    const bool guided = guidanceClockActive(missile);
    const float baseAge = effectiveCurveAge(missile, age);
    const float baseDuration = guided ? missile.guidanceCurveDuration : missile.duration;
    const bool mapped = kinzhalTimingActive(missile);
    const float curveDuration = mapped ? missile.kinzhalTiming->referenceDuration : baseDuration;
    const float curveAge = mapped ? kinzhalReferenceAge(*missile.kinzhalTiming, baseAge) : baseAge;
    const float t = std::clamp(curveAge / curveDuration, 0.f, 1.f);
    const CVECTOR delta = missile.target - missile.launch;
    if (missile.manualFlight) return missile.launch + missile.manualVelocity * (t * missile.duration);
    if (missile.coasting || isBallisticSubmunition(missile)) {
        const float elapsed = t * missile.duration;
        if (missile.interceptionFragment || isBallisticSubmunition(missile)) {
            // Linear air resistance with gravity, evaluated from the initial
            // state so its result does not depend on frame rate.
            const float drag = missile.interceptionFragment
                ? interceptionFragmentAirDrag
                : (missile.customAirDrag > 0.f ? missile.customAirDrag : clusterAirDrag);
            const float travel = dragTravelTime(drag, elapsed);
            return missile.launch + missile.initialVelocity * travel +
                CVECTOR(0.f, -9.81f * (elapsed - travel) / drag, 0.f);
        }
        return missile.launch + missile.initialVelocity * elapsed + CVECTOR(0.f, -4.905f * elapsed * elapsed, 0.f);
    }
    if (missile.continueVelocity)
        return missile.launch + delta * t +
            (missile.initialVelocity * missile.duration - delta) * (t * (1.f - t) * (1.f - t));
    const auto p = storm::ship::phonk::missile::position(missile.type,
        {missile.launch.x, missile.launch.y, missile.launch.z},
        {missile.target.x, missile.target.y, missile.target.z}, t, curveDuration, missile.flightVariation);
    CVECTOR result(p.x, p.y, p.z);
    if (missile.terrainLift > 0.f) {
        const float progress = missile::trajectoryProgress(missile.type, t, curveDuration, missile.flightVariation);
        const float envelope = 4.f * progress * (1.f - progress);
        result.y += missile.terrainLift * envelope * envelope;
    }
    if (missile.cluster && missile.split && !missile.intercepted &&
        missile.type != missile::Type::Oreshnik && missile.type != missile::Type::Zircon) {
        // Blend into a straight descending approach before release. Keep Kalibr
        // high enough to open its bomblets cleanly above deck/waves.
        const float horizontal2 = delta.x * delta.x + delta.z * delta.z;
        if (horizontal2 > 1.f) {
            const float progress = std::clamp(((result.x - missile.launch.x) * delta.x +
                                               (result.z - missile.launch.z) * delta.z) / horizontal2, 0.f, 1.f);
            if (progress > .55f) {
                const float horizontal = std::sqrt(horizontal2);
                const float altitude = missile::arcAltitude(missile.type, horizontal, missile.flightVariation);
                const float arc = missile::arcProgress(missile.type, .6f, missile.flightVariation, horizontal);
                float anchor = missile.launch.y + delta.y * .6f + 4.f * altitude * arc * (1.f - arc);
                if (missile.type == missile::Type::Kalibr && horizontal2 > 200.f * 200.f)
                    anchor = std::max(anchor, missile.target.y + 42.f);
                const float line = missile.target.y + (anchor - missile.target.y) * (1.f - progress) / .4f;
                const float u = std::clamp((progress - .55f) / .2f, 0.f, 1.f);
                result.y += (line - result.y) * u * u * (3.f - 2.f * u);
            }
        }
    }
    if (missile.shotId && (missile.type == missile::Type::Oreshnik || missile.type == missile::Type::Shtorm)) {
        const float horizontal = std::hypot(delta.x, delta.z);
        if (horizontal > .001f) {
            uint32_t seed = missile.shotId * 0x9e3779b9u ^ uint32_t(missile.owner);
            seed ^= seed >> 16; seed *= 0x7feb352du; seed ^= seed >> 15;
            const float progress = missile::trajectoryProgress(missile.type, t, curveDuration, missile.flightVariation);
            const float envelope = 16.f * progress * progress * (1.f-progress) * (1.f-progress);
            const float phase = 6.2831853f * float((seed >> 8) & 65535u) / 65535.f;
            const float rate = 1.2f + .55f * float((seed >> 24) & 255u) / 255.f;
            const float amplitude = missile.type == missile::Type::Oreshnik ? 5.f : 3.f;
            const float drift = amplitude * envelope * (std::sin(age * rate + phase) + .35f * std::sin(age * rate * 1.71f - phase));
            result += CVECTOR(-delta.z / horizontal, 0.f, delta.x / horizontal) * drift;
        }
    }
    if (missile.smoothDeflectStart >= 0.f && age > missile.smoothDeflectStart) {
        const float span = std::max(.15f, missile.duration - missile.smoothDeflectStart);
        const float u = std::clamp((age - missile.smoothDeflectStart) / span, 0.f, 1.f);
        result += missile.smoothDeflect * (u * u);
    }
    if (missile.evasionStart >= 0.f && !missile.kinzhalReplanned) {
        if (missile.type == missile::Type::Kinzhal || missile.type == missile::Type::Kalibr) {
            result += evasionDisplacement(missile, age);
        } else {
        const float elapsed = std::max(0.f, age - missile.evasionStart);
        const bool cruise = missile.type == missile::Type::Kalibr;
        const float enter = std::clamp(elapsed / (cruise ? kalibrEvasionRamp : .35f), 0.f, 1.f);
        const float exit = std::clamp(((cruise ? kalibrEvasionDuration : 2.f) - elapsed) /
                                      (cruise ? kalibrEvasionRamp : .65f), 0.f, 1.f);
        // Finish the manoeuvre before the planned endpoint, so a late
        // interception attempt does not permanently displace the impact.
        const float remaining = missile.seeker && (missile.type == missile::Type::Kinzhal || cruise) ?
            std::clamp((missile.duration - age) / .6f, 0.f, 1.f) : 1.f;
        const float terminal = remaining * remaining * (3.f - 2.f * remaining);
        if (missile.type == missile::Type::Kinzhal && mapped) {
            const float u = std::clamp(elapsed / std::max(.05f, missile.evasionDuration), 0.f, 1.f);
            const float wave = std::sin(3.14159265f * u);
            result += missile.evasionOffset * (wave * wave);
        } else
            result += missile.evasionOffset * (enter * enter * (3.f - 2.f * enter)) * (exit * exit * (3.f - 2.f * exit)) * terminal;
        }
    }
    // Carry the launch platform's world velocity during separation.  The
    // displacement and its derivative both vanish at the planned endpoint,
    // so guidance and impact prediction use the same continuous path.
    const float elapsed = std::clamp(age, 0.f, missile.duration);
    if ((~missile.launchVelocity) > 1e-4f) {
        const float fade = 1.f - t * t;
        const float carryTau = std::max(3.0f, missile.duration * .6f);
        result += missile.launchVelocity * (elapsed * std::exp(-elapsed / carryTau) * fade * fade);
    }
    return result;
}
inline CVECTOR nuclearVelocity(const NuclearMissile &missile, float age)
{
    const float t = std::clamp(age / missile.duration, 0.f, 1.f);
    const CVECTOR delta = missile.target - missile.launch;
    if (missile.manualFlight) return missile.manualVelocity;
    if (missile.kinzhalReplanned && !missile.coasting && !missile.continueVelocity && age >= missile.evasionStateAge)
        return missile.evasionVelocity;
    if (missile.interceptionFragment || isBallisticSubmunition(missile)) {
        const float elapsed = t * missile.duration;
        const float drag = missile.interceptionFragment
            ? interceptionFragmentAirDrag
            : (missile.customAirDrag > 0.f ? missile.customAirDrag : clusterAirDrag);
        const float decay = std::exp(-drag * elapsed);
        return missile.initialVelocity * decay + CVECTOR(0.f, -9.81f * (1.f - decay) / drag, 0.f);
    }
    if (missile.coasting)
        return missile.initialVelocity + CVECTOR(0.f, -9.81f * t * missile.duration, 0.f);
    if (missile.continueVelocity)
        return (delta + (missile.initialVelocity * missile.duration - delta) *
            ((1.f - t) * (1.f - 3.f * t))) * (1.f / missile.duration);
    const float step = std::min(.01f, missile.duration * .01f);
    const float before = std::max(0.f, age - step), after = std::min(missile.duration, age + step);
    if (after <= before) return CVECTOR(0.f);
    // Target motion also changes arc height and lateral offsets. Differentiate
    // the same complete path used by collision and interception prediction.
    auto sample = missile;
    // The first displacement can be much smaller than the precision of a
    // world-space float. Keep height absolute (air density depends on it).
    sample.target.x -= sample.launch.x;
    sample.target.z -= sample.launch.z;
    sample.launch.x = sample.launch.z = 0.f;
    const auto target = sample.target;
    sample.target = target + missile.guidanceVelocity * (after - age);
    const auto future = nuclearPosition(sample, after);
    sample.target = target + missile.guidanceVelocity * (before - age);
    return (future - nuclearPosition(sample, before)) * (1.f / (after - before));
}

struct BlastSplashParams
{
    CVECTOR impact{};
    float radius = 14.f;
    float bombMultiplier = 24.f;
    uint32_t damageWarhead = 1u;
    int32_t owner = -1;
    uint32_t surrenderEpoch = 0;
    bool allowOwner = true;
    bool interceptedEvent = true;
    bool cumulative = false;
    bool thermobaric = false;
    bool oreshnikShove = false;
    bool allowIgnite = false;
    bool unsplitClusterHE = false;
    bool isCluster = false;
    CVECTOR incomingStepAxis{};
};

void StopPhonkOrdnanceAudio(OrdnanceState &state);
}

// Absolute-world center; age advances only with the game's simulation clock.
extern "C" void StormMetalDrawPhonkNuclearBlast(void *device, const float *center,
                                               float radius, float age, float seed, float pressureFront,
                                               float pressureLife, bool light, unsigned smokeSurface);
#ifdef STORM_METAL_SCENE_HUD_BOUNDARY
extern "C" void StormMetalMissileVfxTick(void *device, uint64_t sea, float dt);
extern "C" void StormMetalMissileVfxBurst(void *device, const float *position, unsigned type);
extern "C" void StormMetalMissileVfxContactFlash(void *device, const float *position, unsigned type);
extern "C" void StormMetalMissileVfxObservedSegment(void *device, const float *from, const float *to, float dt, float endLag, unsigned type);
extern "C" void StormMetalMissileVfxSegment(void *device, const float *from, const float *to, float dt, unsigned type);
extern "C" bool StormMetalMissileVfxCapture(void *device);
extern "C" void StormMetalMissileVfxMotor(void *device, const float *tail, const float *direction, unsigned type, float phase);
extern "C" void StormMetalMissileVfxShock(void *device, const float *head, const float *direction, float speed, float heat);
extern "C" void StormMetalMissileVfxMotorThrottle(void *device, const float *tail, const float *direction, float throttle, float phase);
extern "C" void StormMetalMissileVfxMotorBend(void *device, const float *tail, const float *direction, const float *bend, unsigned type, float phase, float speed, float motorAge);
extern "C" void StormMetalMissileVfxReentry(void *device, const float *head, const float *direction, float speed, float heat, unsigned style, unsigned seed, float bodyLength, float bodyRadius);
extern "C" void StormMetalMissileVfxDivert(void *device, const float *position, const float *direction, float intensity, float phase);
extern "C" bool StormMetalClusterImpact(void *device, const float *position, const float *direction, unsigned surface, float radius, unsigned warhead);
extern "C" void StormMetalClusterImpactCapture(void *device);
extern "C" bool StormMetalClusterImpactTakeFallback(void *device, float *position, unsigned *surface, unsigned *warhead);
#endif
