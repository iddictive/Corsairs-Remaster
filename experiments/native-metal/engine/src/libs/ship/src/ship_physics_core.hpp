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

// First compression at the lowest part of the hull's footprint. Wetting a
// bow/stern produces opposite pitch rates; wetting a side acts mostly on roll.
// This is the bounded sailing-body approximation; a rigid hull uses its real
// submerged-volume center and torque, not this additional impulse.
inline CVECTOR WaveEntryRates(const CVECTOR &angles, const CVECTOR &surface,
                              const HullProperties &hull, float closingMS)
{
    if (!(closingMS > .75f) || !std::isfinite(closingMS)) return CVECTOR(0.f);
    const CMatrix body(angles), water(surface);
    const auto up = water.Vy();
    const float bowLow = -(body.Vz() | up) * .5f * hull.dimensions.z;
    const float sideLow = -(body.Vx() | up) * .5f * hull.dimensions.x;
    const float offset = std::max(std::max(.5f, hull.draft), std::hypot(bowLow, sideLow));
    const float impulse = std::min(1.3f, .09f * (closingMS - .75f));
    return CVECTOR(-bowLow * impulse / offset, 0.f, sideLow * impulse / offset);
}

constexpr float waveEntryRecovery = .55f;

inline void FollowWaterEntry(CVECTOR &angles, CVECTOR &rates, const CVECTOR &surface,
                             const HullProperties &hull, float dt)
{
    const float pitchFrequency = std::clamp(4.8f * std::sqrt(9.81f / std::max(4.f, hull.dimensions.z)), 1.3f, 3.6f);
    const float rollFrequency = std::clamp(4.8f * std::sqrt(9.81f / std::max(2.f, hull.dimensions.x)), 1.8f, 4.8f);
    FollowWaterplane(angles.x, rates.x, std::clamp(surface.x, -.55f, .55f), pitchFrequency, dt);
    FollowWaterplane(angles.z, rates.z, std::clamp(surface.z, -.65f, .65f), rollFrequency, dt);
}

inline void StepSailingSwell(float &height, float &heaveRate, CVECTOR &angle, CVECTOR &waveRate,
                             const HullProperties &hull, const HydrodynamicsSample &sea,
                             float rockingY, float rockingAngle, float forwardMS, float yawRate, float dt)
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
    FollowWaterplane(angle.x, waveRate.x, std::clamp(sea.surfaceAngle.x, -.23f, .23f), pitch, dt);
    FollowWaterplane(angle.z, waveRate.z, std::clamp(sea.surfaceAngle.z + turnHeel, -.32f, .32f), roll, dt);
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

