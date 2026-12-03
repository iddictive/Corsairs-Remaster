#pragma once

#include "c_vector.h"
#include "matrix.h"
#include <algorithm>
#include <cmath>

namespace storm::ship::physics
{

constexpr float KNOTS_TO_MS = 1852.0f / 3600.0f;
constexpr float MS_TO_KNOTS = 3600.0f / 1852.0f;
constexpr float PI_CONST    = 3.14159265358979323846f;

struct HullProperties
{
    float mass = 100000.f;                          // Ship displacement / mass (kg)
    CVECTOR dimensions = CVECTOR(10.f, 6.f, 30.f);  // Beam (x), Hull height (y), Length (z)
    float draft = 2.5f;                             // Equilibrium immersion depth (m)
    float metacentricHeight = 2.2f;                 // Metacentric height GM (m)
};

struct HydrodynamicsSample
{
    float surfaceY = 0.f;                           // Sea surface height at center of ship
    CVECTOR surfaceAngle = CVECTOR(0.f, 0.f, 0.f); // x = pitch, y = yaw, z = roll
    float waveHeight = 0.f;                         // Local wave amplitude
    bool terrainValid = false;                      // Solid terrain/reef detected under keel
    float terrainHeight = -1000.f;                  // Height of solid ground
};

// The ordinary sailing hull is supported by its sampled waterplane, not a
// bobbing clock. Integrate the critically damped response to this sample in
// closed form: subdividing a frame with a held target produces the same pose.
inline void FollowWaterplane(float &position, float &rate, float target, float frequency, float dt)
{
    const float displacement = position - target;
    const float correction = rate + frequency * displacement;
    const float decay = std::exp(-frequency * dt);
    position = target + (displacement + correction * dt) * decay;
    rate = (rate - frequency * correction * dt) * decay;
}

struct PlaningAttitude
{
    float load = 0.f;
    float heel = 0.f;
    float fast = 0.f;
};

inline PlaningAttitude SailingPlaningAttitude(float lateralMS, float forwardMS)
{
    // Water can support a sideways lean only while the hull is planing.
    // Use hull-local motion, not the rudder or wave slope. Positive local X
    // is starboard and positive Euler Z raises it, hence the opposite sign.
    const float speed = std::hypot(lateralMS, forwardMS);
    const float t = std::clamp((speed - 12.f) / 20.f, 0.f, 1.f);
    const float load = t * t * (3.f - 2.f * t);
    const float slip = std::max(0.f, std::abs(lateralMS) - 1.f);
    return {load, -std::copysign(.105f * load * std::min(slip / 9.f, 1.f), lateralMS)};
}

inline float FastWaterBlend(float speedMS)
{
    const float t = std::clamp((speedMS - 32.f) / 46.f, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline PlaningAttitude FastSailingPlaningAttitude(PlaningAttitude normal, float lateralMS,
                                                float speedMS, float yawRate, float fast)
{
    if (!(fast > 0.f)) return normal;
    // The same small slip angle shouldn't peg the bank simply because the
    // arcade speed went up. A real broadside load still leans into the slide.
    const float slip = std::clamp((std::abs(lateralMS) / std::max(1.f, speedMS) - .045f) / .55f, 0.f, 1.f);
    const float slideHeel = -std::copysign(.044f * slip * slip * (3.f - 2.f * slip), lateralMS);
    // Use the hull's actual signed turn rate, not steering input (which can
    // flip before the hull swings) or the slowly changing drift vector.
    const float turn = std::clamp(yawRate / .85f, -1.f, 1.f);
    const float fastHeel = .077f * turn + (1.f - .65f * std::abs(turn)) * slideHeel;
    return {normal.load, std::lerp(normal.heel, fastHeel, fast), fast};
}

inline bool KeepFastWaterSupport(bool wasWet, float clearance, float afloatRange,
                                 float heave, float fast)
{
    // Small averaged troughs aren't takeoff. A known dry hull or a real
    // upward departure must still go through ballistics and water entry.
    return wasWet && fast > 0.f && clearance <= std::lerp(.35f, afloatRange, fast) && heave <= 3.5f;
}

inline void FollowFastSailingWater(float &height, float &heave, float surface, float draft, float dt)
{
    // Integrate pose and heave together. The old post-step rocking lerp
    // moved the position without transferring the resulting rate.
    const float frequency = std::clamp(7.4f / std::sqrt(std::max(.9f, draft)), 2.9f, 5.1f);
    FollowWaterplane(height, heave, surface - .06f, frequency, dt);
}

constexpr float waveEntryRecovery = .55f;

inline void FollowWaterEntry(CVECTOR &angles, CVECTOR &rates, const CVECTOR &surface,
                             const HullProperties &hull, PlaningAttitude planing, float dt)
{
    const float pitchFrequency = std::clamp(4.8f * std::sqrt(9.81f / std::max(4.f, hull.dimensions.z)), 1.3f, 3.6f);
    const float baseRollFrequency = std::clamp(4.8f * std::sqrt(9.81f / std::max(2.f, hull.dimensions.x)), 1.8f, 4.8f);
    const float rollFrequency = std::lerp(baseRollFrequency, 6.f, planing.fast);
    FollowWaterplane(angles.x, rates.x, std::clamp(surface.x, -.95f, .95f) * (1.f - .25f * planing.load), pitchFrequency, dt);
    const float waveRoll = surface.z * (1.f - .20f * planing.fast);
    FollowWaterplane(angles.z, rates.z, std::clamp(waveRoll + planing.heel, -1.15f, 1.15f), rollFrequency, dt);
}

inline void StepSailingSwell(float &height, float &heaveRate, CVECTOR &angle, CVECTOR &waveRate,
                             const HullProperties &hull, const HydrodynamicsSample &sea,
                             float rockingY, float rockingAngle, float forwardMS, float yawRate, PlaningAttitude planing, float dt)
{
    if (!(dt > 0.f)) return;
    const float beam = std::max(2.f, hull.dimensions.x);
    const float length = std::max(4.f, hull.dimensions.z);
    const float draft = std::max(1.f, hull.draft);
    const float heave = std::clamp(4.9f / std::sqrt(draft) * std::sqrt(std::max(0.f, rockingY) / .5f), 2.6f, 6.f);
    FollowWaterplane(height, heaveRate, sea.surfaceY, heave, dt);

    if (!(rockingAngle > 0.f)) { waveRate.x = waveRate.z = 0.f; return; }
    const float tuning = std::clamp(std::sqrt(rockingAngle / .035f), .60f, 1.55f);
    const float pitch = tuning * std::clamp(3.5f * std::sqrt(9.81f / length), 1.1f, 2.8f);
    const float roll = tuning * std::clamp(std::sqrt(9.81f * hull.metacentricHeight) / (.30f * beam), 1.0f, 2.6f);
    // A turn underway loads the outside of the hull. No artificial yaw,
    // sideways drift or perpetual rocking on still water at rest.
    const float turnHeel = std::clamp(.5f * forwardMS * yawRate / 9.81f, -.10f, .10f);
    FollowWaterplane(angle.x, waveRate.x, std::clamp(sea.surfaceAngle.x, -.23f, .23f) * (1.f - .9f * planing.load), pitch, dt);
    FollowWaterplane(angle.z, waveRate.z, std::clamp(sea.surfaceAngle.z + turnHeel + planing.heel, -.32f, .32f), roll, dt);
}

// 6DOF Wave Jumps, True Ballistics, Aerial Banking & High-Speed Inertia
inline void StepVerticalAndAttitude6DOF(
    CVECTOR &pos,          // Position (m)
    CVECTOR &angles,       // Attitude: x = pitch, y = yaw, z = roll (rad)
    float &linVelY,        // Vertical linear velocity in m/s
    CVECTOR &angVel,       // Angular velocity in rad/s: x = pitchRate, y = yawRate, z = rollRate
    const HullProperties &hull,
    const HydrodynamicsSample &sea,
    float extraPitchSquat, // Dynamic pitch trim from engine thrust ("приседание на жопу")
    float turnInput,       // Rudder / steering input (-1.0 to +1.0)
    float forwardSpeedKts, // Forward speed in knots
    bool isPhonkMode,      // High-speed phonk mode
    bool isJetFlight,      // Holding Ctrl to rocket into the air
    float dt, float gravity)
{
    if (dt <= 0.0f) return;
    dt = std::min(dt, 0.1f);

    // High-speed gyroscopic & hydrodynamic stability:
    // Prevents violent tilting or snapping when grazing water at high speed
    const float speedMag = std::abs(forwardSpeedKts);
    const float speedStabilization = 1.0f / (1.0f + speedMag * 0.025f);

    // Immersion: height of water above bottom of keel
    const float immersion = sea.surfaceY - pos.y;

    if (immersion > 0.0f && !isJetFlight)
    {
        // -------------------------------------------------------------
        // In Water: Hydrodynamic Lift & Wave Surface Tracking
        // -------------------------------------------------------------
        // Water pushes UP. Buoyancy accelerates the vessel upwards as it hits a wave
        const float springK = std::max(12.0f, (gravity * 3.5f) / std::max(1.0f, hull.draft));
        const float damping = 2.0f * std::sqrt(springK) * 0.75f;
        const float upwardForce = immersion * springK;
        const float accelY = upwardForce - linVelY * damping;

        linVelY += accelY * dt;
        pos.y += linVelY * dt;

        // Smooth wave pitch & roll tracking:
        // Attenuated by speed so high-speed boats don't twitch or snap on wave contact
        const float targetPitch = std::clamp(sea.surfaceAngle.x * speedStabilization + extraPitchSquat, -0.55f, 0.55f);
        const float targetRoll  = std::clamp(sea.surfaceAngle.z * speedStabilization, -0.65f, 0.65f);

        const float rotSpring = 5.5f * speedStabilization;
        const float rotDamp   = 3.8f;

        const float pitchAccel = (targetPitch - angles.x) * rotSpring - angVel.x * rotDamp;
        const float rollAccel  = (targetRoll  - angles.z) * rotSpring - angVel.z * rotDamp;

        angVel.x += pitchAccel * dt;
        angVel.z += rollAccel  * dt;
        angles.x += angVel.x * dt;
        angles.z += angVel.z * dt;
    }
    else
    {
        // -------------------------------------------------------------
        // Airborne: Ballistic Wave Jumps or Active Jet Flight
        // -------------------------------------------------------------
        // When the ship launches off a wave crest (linVelY > 0), water cannot pull it down.
        // It flies through the air in a realistic parabolic arc by its own vertical inertia!
        if (isJetFlight)
        {
            // Responsive vertical jet thrust (smoothly lifts to 15-25m)
            linVelY = std::min(linVelY + 22.0f * dt, 15.0f);
        }
        else
        {
            // Prompt descent under gravity; if upward velocity was high when released, damp it quickly
            if (linVelY > 0.f) linVelY *= std::exp(-1.8f * dt);
            linVelY -= gravity * 1.35f * dt;
        }

        pos.y += linVelY * dt;

        // Realistic aerial banking: rolls smoothly into turns while airborne
        const float bankTargetRoll = std::clamp(turnInput * 0.40f, -0.45f, 0.45f);
        angles.z += (bankTargetRoll - angles.z) * std::min(1.0f, dt * 3.5f);

        // Aerodynamic pitch trim in flight
        const float airTargetPitch = std::clamp(extraPitchSquat * 0.70f, -0.30f, 0.30f);
        angles.x += (airTargetPitch - angles.x) * std::min(1.0f, dt * 2.5f);

        angVel.x *= (1.0f - dt * 0.45f);
        angVel.z *= (1.0f - dt * 0.45f);
    }

    angles.x = std::clamp(angles.x, -1.35f, 1.35f);
    angles.z = std::clamp(angles.z, -1.35f, 1.35f);

    // Solid terrain contact stops keel from sinking into land
    if (sea.terrainValid && pos.y <= sea.terrainHeight)
    {
        pos.y = sea.terrainHeight;
        if (linVelY < 0.0f) linVelY = 0.0f;
    }
}

} // namespace storm::ship::physics

