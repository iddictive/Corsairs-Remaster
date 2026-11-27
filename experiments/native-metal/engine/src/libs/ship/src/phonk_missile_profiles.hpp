#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

// Arcade-scale flight and geometry for the Phonk ship. These profiles are
// deliberately independent of warhead and impact handling.
namespace storm::ship::phonk::missile
{
enum class Type : uint32_t { Kinzhal = 0, Kalibr = 1, Shtorm = 2, Oreshnik = 4 };

struct Vec3 { float x, y, z; };
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
inline float magnitude(Vec3 v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }

inline void guide(Vec3 desiredPoint, float dt, float speed, Vec3 &target, Vec3 &velocity, float acceleration = 1800.f)
{
    if (!std::isfinite(dt) || dt <= 0.f || !std::isfinite(speed) || speed <= 0.f) return;
    const auto correction = desiredPoint - target;
    const float length = magnitude(correction);
    if (!std::isfinite(length)) return;
    if (!std::isfinite(acceleration) || acceleration <= 0.f) return;
    // Brake before reaching the aim point; snapping the retained velocity to
    // zero at arrival produces an instantaneous turn in the flight path.
    const float desiredSpeed = std::min({speed, std::sqrt(2.f * acceleration * length) * .8f, length / .2f});
    const auto desired = length > .00001f ? correction * (desiredSpeed / length) : Vec3{0.f,0.f,0.f};
    const auto change = desired - velocity;
    const float changeLength = magnitude(change);
    if (std::isfinite(changeLength) && changeLength > .001f)
        velocity = velocity + change * (std::min(changeLength, acceleration * dt) / changeLength);
    target = target + velocity * dt;
}

struct Profile { float speed, minDuration, maxAltitude, altitudeFraction; };
inline float blastPower(float distance, float radius)
{
    if (!std::isfinite(distance) || !std::isfinite(radius) || radius <= 0.f || distance >= radius) return 0.f;
    const float remaining = 1.f - std::max(0.f, distance) / radius;
    return remaining * remaining;
}
inline Profile profile(Type type)
{
    // Gameplay values, not real-world performance specifications.
    return type == Type::Oreshnik ? Profile{5000.f, 3.f, 9000.f, 1.2f}
         : type == Type::Shtorm ? Profile{640.f, 2.f, 1000.f, .25f}
         : type == Type::Kalibr ? Profile{1300.f, 2.f, 42.f, .035f}
                                : Profile{1800.f, 1.2f, 650.f, .16f};
}
// Integral of a smooth velocity ramp, in seconds at cruise speed. The ramp
// reaches cruise without easing back down at the target.
inline float travelTime(float seconds, float ramp, float initial)
{
    if (seconds >= ramp) return seconds - (1.f-initial)*ramp*.5f;
    const float u = std::max(0.f, seconds) / ramp;
    return ramp * (initial*u + (1.f-initial)*(u*u*u - .5f*u*u*u*u));
}
inline float rampTime(Type type) { return type == Type::Oreshnik ? 10.f : type == Type::Shtorm ? 3.5f : type == Type::Kalibr ? 27.1f : 2.f; }
inline float initialSpeed(Type type) { return type == Type::Oreshnik ? .012f : type == Type::Shtorm ? .05f : type == Type::Kalibr ? 0.f : .1f; }
// A heavy carrier clears the deck before entering its normal acceleration ramp.
// The time warp joins the powered phase with matching position and speed.
inline float oreshnikPoweredTime(float seconds)
{
    seconds = std::max(0.f, seconds);
    // Start with a small forward velocity and join the normal clock with the
    // same speed at two seconds, avoiding a stationary first frame.
    return seconds < 2.f ? seconds * (.2f + .2f * seconds) : seconds - .8f;
}
// One stable value per shot; callers choose the random values and retain them.
// startScale applies to absolute start speed, not its fraction of cruise speed.
struct FlightVariation { float speedScale = 1.f, rampScale = 1.f, startScale = 1.f, configuredSpeed = 1.f, configuredAcceleration = 1.f, arcScale = 1.f; unsigned arcPattern = 0; };
inline float flightScale(float scale) { return std::isfinite(scale) ? std::clamp(scale, .92f, 1.08f) : 1.f; }
inline float settingScale(float scale) { return std::isfinite(scale) ? std::clamp(scale, .25f, 4.f) : 1.f; }
inline float trajectorySpeedLimit(Type type) { return type == Type::Shtorm ? 1120.f : type == Type::Kinzhal ? 5000.f : profile(type).speed; }
inline float variedCruise(Type type, FlightVariation v) { return profile(type).speed * flightScale(v.speedScale) * settingScale(v.configuredSpeed); }
inline float variedRamp(Type type, FlightVariation v) { return rampTime(type) * flightScale(v.rampScale) * settingScale(v.configuredSpeed) / settingScale(v.configuredAcceleration); }
inline float variedInitial(Type type, FlightVariation v)
{
    return initialSpeed(type) * flightScale(v.startScale) / (flightScale(v.speedScale) * settingScale(v.configuredSpeed));
}
inline constexpr float kalibrEjectTime = .36f;
inline constexpr float kalibrTurnTime = .52f;
inline constexpr float kalibrCoastTime = .24f;
inline constexpr float kalibrEjectHeight = 36.f;
inline constexpr float kalibrPivotTime = kalibrTurnTime - kalibrCoastTime;
inline constexpr float kalibrStarterLead = 0.f;
inline constexpr float kalibrGravity = 9.81f;
inline constexpr float kalibrStarterAcceleration = 90.f;
inline float kalibrSample(float value, float low, float high)
{
    return std::isfinite(value) ? std::clamp((value-low)/(high-low), 0.f, 1.f) : .5f;
}
// The three existing per-shot samples also own the launch timing; every
// consumer derives its phase boundaries from the same retained variation.
inline float kalibrEjectionDuration(FlightVariation v) { return kalibrEjectTime * (.90f + .20f * kalibrSample(v.startScale, .96f, 1.04f)); }
inline float kalibrCoastDuration(FlightVariation v) { return kalibrCoastTime * (.88f + .24f * kalibrSample(v.speedScale, .97f, 1.03f)); }
inline float kalibrPivotDuration(FlightVariation v) { return kalibrPivotTime * (.80f + .40f * kalibrSample(v.rampScale, .98f, 1.02f)); }
inline float kalibrPivotStart(FlightVariation v) { return kalibrEjectionDuration(v) + kalibrCoastDuration(v); }
inline float kalibrLaunchDuration(FlightVariation v) { return kalibrPivotStart(v) + kalibrPivotDuration(v); }
// Fictional game units: near-original acceleration with a finite speed cap.
inline constexpr float kalibrAcceleration = 48.f;
inline float variedKalibrAcceleration(FlightVariation v)
{
    return kalibrAcceleration * flightScale(v.speedScale) / flightScale(v.rampScale) * settingScale(v.configuredSpeed) * settingScale(v.configuredAcceleration);
}
// A short, smoothly decaying boost gets the missile moving promptly after
// ignition. Its finite extra distance is normalized by trajectoryProgress,
// preserving the existing flight duration and speed limit at long range.
inline float kalibrBaseDistance(float seconds, FlightVariation v)
{
    const float time = std::max(0.f, seconds);
    const float acceleration = variedKalibrAcceleration(v), cap = variedCruise(Type::Kalibr, v);
    const float ramp = cap / acceleration;
    return time < ramp ? .5f * acceleration * time * time : cap * (time - .5f * ramp);
}
inline float kalibrPoweredDistance(float seconds, FlightVariation v)
{
    const float time = std::max(0.f, seconds);
    const float acceleration = variedKalibrAcceleration(v);
    const float boostTime = 1.6f * settingScale(v.configuredSpeed) / settingScale(v.configuredAcceleration);
    const float fraction = time / (boostTime + time);
    return kalibrBaseDistance(time, v) + 6.f * acceleration * boostTime * boostTime * fraction * fraction;
}
inline float kalibrPoweredAcceleration(float seconds, FlightVariation v)
{
    const float time = std::max(0.f, seconds);
    const float acceleration = variedKalibrAcceleration(v), cap = variedCruise(Type::Kalibr, v);
    const float boostTime = 1.6f * settingScale(v.configuredSpeed) / settingScale(v.configuredAcceleration);
    const float u = time / boostTime, denominator = 1.f + u;
    const float denominator2 = denominator * denominator;
    const float boost = 12.f * acceleration * (1.f - 2.f*u) / (denominator2 * denominator2);
    return std::max(0.f, (time < cap / acceleration ? acceleration : 0.f) + boost);
}
inline float arcAltitude(Type type, float distance, FlightVariation variation)
{
    const auto p = profile(type);
    const float scale = std::isfinite(variation.arcScale) ? std::clamp(variation.arcScale, .3f, 1.65f) : 1.f;
    const float base = type == Type::Oreshnik ? std::max(1200.f, distance * p.altitudeFraction) : distance * p.altitudeFraction;
    return std::min(p.maxAltitude, base) *
        (type == Type::Kinzhal ? scale : type == Type::Kalibr ?
            .35f + 1.05f * (scale - .3f) / 1.35f : .9f + .2f * (scale - .3f) / 1.35f);
}
struct OreshnikCurve { float horizontal, vertical, altitude, retreat; };
inline OreshnikCurve oreshnikCurve(float horizontal, float vertical, float altitude)
{
    // Give a high arc enough horizontal room for a broad turn.  Close shots
    // may initially travel away; the offset and its end slope vanish at impact.
    const float desiredRadius = .35f * altitude;
    const float spanAtApex = std::sqrt(std::max(0.f, 8.f * altitude * desiredRadius));
    const float retreat = 4.f * std::max(0.f, spanAtApex - horizontal);
    return {horizontal, vertical, altitude, retreat};
}
inline float arcProgress(Type type, float travel, FlightVariation variation)
{
    if (type == Type::Kinzhal && variation.arcPattern == 1) return travel * travel * travel;
    if (type == Type::Kinzhal && variation.arcPattern == 2) return 1.f - (1.f-travel)*(1.f-travel);
    return travel;
}
inline double oreshnikCurveSpeed(const OreshnikCurve &c, double u)
{
    const double dx = c.horizontal - c.retreat * (1. - u) * (1. - 3. * u);
    const double dy = c.vertical + 4. * c.altitude * (1. - 2. * u);
    return std::hypot(dx, dy);
}
// Two bounded Gauss-Legendre panels integrate the actual curve rather than
// charging extra distance for turning.  The same mapping owns all consumers.
inline double oreshnikLength(const OreshnikCurve &c, double u)
{
    constexpr double x[] = {.1834346424956498, .5255324099163290, .7966664774136267, .9602898564975363};
    constexpr double w[] = {.3626837833783620, .3137066458778873, .2223810344533745, .1012285362903763};
    double length = 0.;
    for (unsigned panel = 0; panel < 2; ++panel) {
        const double midpoint = u * (double(panel) + .5) * .5, half = u * .25;
        for (unsigned i = 0; i < 4; ++i)
            length += half * w[i] * (oreshnikCurveSpeed(c, midpoint - half*x[i]) + oreshnikCurveSpeed(c, midpoint + half*x[i]));
    }
    return length;
}
inline double oreshnikMinimumRadius(const OreshnikCurve &c)
{
    double radius = std::numeric_limits<double>::infinity();
    for (unsigned i = 0; i <= 48; ++i) {
        const double u = double(i) / 48.;
        const double dx = c.horizontal - c.retreat*(1.-u)*(1.-3.*u);
        const double dy = c.vertical + 4.*c.altitude*(1.-2.*u);
        const double ddx = c.retreat*(4.-6.*u), ddy = -8.*c.altitude;
        const double speed = std::hypot(dx, dy), cross = std::abs(dx*ddy - dy*ddx);
        if (cross > 1.e-9) radius = std::min(radius, speed*speed*speed/cross);
    }
    return radius;
}
inline float oreshnikParameter(const OreshnikCurve &c, float fraction)
{
    if (fraction <= 0.f || fraction >= 1.f) return fraction;
    const double length = oreshnikLength(c, 1.);
    if (length <= .001) return fraction;
    const double desired = length * fraction;
    double lo = 0., hi = 1., u = fraction;
    for (unsigned i = 0; i < 8; ++i) {
        const double error = oreshnikLength(c, u) - desired;
        if (std::abs(error) <= length * 1.e-7) break;
        if (error < 0.) lo = u; else hi = u;
        const double derivative = oreshnikCurveSpeed(c, u);
        const double next = derivative > .001 ? u - error / derivative : (lo + hi)*.5;
        u = next > lo && next < hi ? next : (lo + hi)*.5;
    }
    return float(u);
}
// Arcade drag: approximate density along arc length with a bounded quadratic
// fitted to endpoint heights and an estimated midpoint. This is a time warp, not a
// force integration; in particular it does not model v^2 drag or gravity.
struct OreshnikAir { float a, b, c; };
inline constexpr float oreshnikDrag = .08f;
// Bounded arcade approximation of gravity adding speed on the descending leg.
inline constexpr float oreshnikDescentBias = .08f;
inline OreshnikAir oreshnikAir(float startHeight, float targetHeight, float altitude)
{
    const auto density = [](float h) { return 1.f / (1.f + std::max(0.f, h) / 8000.f); };
    const float first = density(startHeight), last = density(targetHeight);
    const float middle = density((startHeight + targetHeight) * .5f + altitude);
    const float control = std::clamp(2.f*middle - .5f*(first + last), 0.f, 1.f);
    return {first, 2.f*(control-first), first-2.f*control+last};
}
inline float oreshnikAirDistance(OreshnikAir air, float fraction)
{
    return fraction * (1.f + oreshnikDrag * (air.a + fraction * (.5f*air.b + fraction*air.c/3.f)));
}
inline float oreshnikAirProgress(OreshnikAir air, float fraction)
{
    if (fraction <= 0.f || fraction >= 1.f) return fraction;
    const float desired = fraction * oreshnikAirDistance(air, 1.f);
    float u = fraction;
    for (unsigned i = 0; i < 4; ++i) {
        const float density = air.a + u*(air.b + u*air.c);
        u = std::clamp(u - (oreshnikAirDistance(air, u) - desired) / (1.f + oreshnikDrag*density), 0.f, 1.f);
    }
    return u - oreshnikDescentBias * u * u * (1.f - u);
}
inline float duration(Type type, Vec3 start, Vec3 target, FlightVariation variation = {})
{
    const auto d = target - start;
    if (type == Type::Kalibr) {
        const float horizontalDistance = std::sqrt(d.x*d.x + d.z*d.z);
        // A vertical-only target still gets a finite powered phase.
        const float distance = horizontalDistance > 0.f ? horizontalDistance : std::abs(d.y);
        const float acceleration = variedKalibrAcceleration(variation), cap = variedCruise(type, variation);
        const float capDistance = cap * cap / (2.f * acceleration);
        const float powered = distance <= capDistance ? std::sqrt(2.f * distance / acceleration)
                                                     : cap / acceleration + (distance - capDistance) / cap;
        return kalibrLaunchDuration(variation) + std::max(.1f, powered);
    }
    const auto p = profile(type);
    const float horizontal = std::sqrt(d.x*d.x + d.z*d.z);
    const float altitude = arcAltitude(type, horizontal, variation);
    // Approximate the actual 3D curve at launch, including its chosen arc.
    // A separate derivative bound limits instantaneous 3D speed without
    // treating the steepest part of the trajectory as the entire path.
    float distance = 0.f;
    Vec3 previous{0.f, 0.f, 0.f};
    for (unsigned i = 1; type != Type::Oreshnik && i <= 24; ++i) {
        const float u = float(i) / 24.f;
        const float arc = arcProgress(type, u, variation);
        const Vec3 point = d*u + Vec3{0.f, 4.f*altitude*arc*(1.f-arc), 0.f};
        distance += magnitude(point - previous);
        previous = point;
    }
    float cruiseSpeed = variedCruise(type, variation);
    if (type == Type::Oreshnik) {
        const auto curve = oreshnikCurve(horizontal, d.y, altitude);
        distance = float(oreshnikLength(curve, 1.));
        distance *= oreshnikAirDistance(oreshnikAir(start.y, target.y, altitude), 1.f);
        // The final time-warp slope grows by at most this factor; reserve it
        // in the cruise cap instead of allowing descent to exceed that cap.
        cruiseSpeed /= 1.f + oreshnikDescentBias;
        // Bound turning acceleration along the whole arc by choosing the
        // flight speed up front, instead of braking abruptly at its apex.
        const double radius = oreshnikMinimumRadius(curve);
        const float turnAcceleration = 3500.f * settingScale(variation.configuredAcceleration);
        if (std::isfinite(radius)) cruiseSpeed = std::min(cruiseSpeed, float(std::sqrt(std::max(0., radius * turnAcceleration))));
    } else {
        const float arcSlope = 4.f * altitude * (type == Type::Kinzhal && variation.arcPattern == 1 ? 3.f :
                                                 type == Type::Kinzhal && variation.arcPattern == 2 ? 2.f : 1.f);
        const float slopeBound = std::sqrt(horizontal*horizontal + (std::abs(d.y) + arcSlope)*(std::abs(d.y) + arcSlope));
        const float speedLimit = trajectorySpeedLimit(type) *
                                 flightScale(variation.speedScale) * settingScale(variation.configuredSpeed);
        distance = std::max(distance, slopeBound * variedCruise(type, variation) / speedLimit);
    }
    const float ramp = variedRamp(type, variation), initial = variedInitial(type, variation);
    const float needed = distance / std::max(.001f, cruiseSpeed);
    float flight = needed + (1.f-initial)*ramp*.5f;
    if (flight < ramp) {
        float lo = 0.f, hi = ramp;
        for (unsigned n = 0; n < 20; ++n) {
            const float mid = (lo+hi)*.5f;
            if (travelTime(mid, ramp, initial) < needed) lo = mid; else hi = mid;
        }
        flight = hi;
    }
    if (type == Type::Oreshnik)
        flight = flight < 1.2f ? (std::sqrt(1.f + 20.f * flight) - 1.f) * .5f : flight + .8f;
    return std::max(p.minDuration, flight);
}
inline float ignitionFraction(float flightDuration, FlightVariation variation = {})
{
    return std::min(kalibrLaunchDuration(variation) / std::max(.1f, flightDuration), .999999f);
}
// Weight of the linear target interpolation. During vertical ejection the
// missile does not follow target movement. Arc altitude also depends on the
// target's horizontal distance and has its own contribution to velocity.
inline float trajectoryProgress(Type type, float t, float flightDuration, FlightVariation variation = {})
{
    t = std::clamp(t, 0.f, 1.f);
    if (flightDuration <= 0.f) return 0.f;
    const float ejectEnd = type == Type::Kalibr ? ignitionFraction(flightDuration, variation) : 0.f;
    if (t <= ejectEnd) return 0.f;
    const float poweredTime = flightDuration * (1.f-ejectEnd);
    const float elapsed = flightDuration * (t-ejectEnd);
    if (type == Type::Kalibr) {
        return kalibrPoweredDistance(elapsed, variation) / kalibrPoweredDistance(poweredTime, variation);
    }
    const float flightTime = type == Type::Oreshnik ? oreshnikPoweredTime(elapsed) : elapsed;
    const float totalTime = type == Type::Oreshnik ? oreshnikPoweredTime(poweredTime) : poweredTime;
    return travelTime(flightTime, variedRamp(type, variation), variedInitial(type, variation)) /
           travelTime(totalTime, variedRamp(type, variation), variedInitial(type, variation));
}
inline float kalibrLaunchHeight(FlightVariation variation)
{
    const float scale = std::isfinite(variation.arcScale) ? std::clamp(variation.arcScale, .3f, 1.65f) : 1.f;
    return kalibrEjectHeight * (.68f + .64f * (scale - .3f) / 1.35f);
}
inline Vec3 kalibrEjectionVelocity(float fx, float fz, FlightVariation variation)
{
    const float side = (kalibrSample(variation.rampScale, .98f, 1.02f) - .5f) * 32.f;
    const float forward = (kalibrSample(variation.speedScale, .97f, 1.03f) - .5f) * 18.f;
    return {fx*forward - fz*side, .8f * kalibrLaunchHeight(variation) / kalibrEjectionDuration(variation),
            fz*forward + fx*side};
}
inline float kalibrStarterThrottle(float age, FlightVariation variation = {})
{
    const float start = kalibrPivotStart(variation) - kalibrStarterLead;
    const float u = std::clamp((age - start) / (kalibrStarterLead + kalibrPivotDuration(variation)), 0.f, 1.f);
    return u*u*(3.f-2.f*u);
}
inline bool kalibrLaunchJetActive(float age, FlightVariation variation)
{
    const float u = (age - kalibrPivotStart(variation)) / kalibrPivotDuration(variation);
    if (variation.arcPattern % 2u != 0u)
        return (u > .02f && u < .24f) || (u > .38f && u < .62f) || (u > .76f && u < .98f);
    return u > .02f && u < .98f && (u < .40f || u > .60f);
}
inline bool kalibrLaunchJetBraking(float age, FlightVariation variation)
{
    const float u = (age - kalibrPivotStart(variation)) / kalibrPivotDuration(variation);
    return u > (variation.arcPattern % 2u != 0u ? .70f : .50f);
}
inline Vec3 position(Type type, Vec3 start, Vec3 target, float t, float flightDuration = 0.f, FlightVariation variation = {})
{
    t = std::clamp(t, 0.f, 1.f);
    const auto d = target - start;
    const float distance = std::sqrt(d.x*d.x+d.z*d.z);
    const float altitude = arcAltitude(type, distance, variation);
    const float total = flightDuration > 0.f ? flightDuration : duration(type, start, target, variation);
    float travel = trajectoryProgress(type, t, total, variation);
    float retreat = 0.f;
    if (type == Type::Oreshnik) {
        travel = oreshnikAirProgress(oreshnikAir(start.y, target.y, altitude), travel);
        const auto curve = oreshnikCurve(distance, d.y, altitude);
        retreat = curve.retreat;
        travel = oreshnikParameter(curve, travel);
    }
    if (type != Type::Kalibr) {
        const float arc = arcProgress(type, travel, variation);
        Vec3 result = start + d*travel + Vec3{0.f, 4.f*altitude*arc*(1.f-arc), 0.f};
        if (retreat > 0.f) {
            const float back = retreat * travel * (1.f-travel) * (1.f-travel);
            const float fx = distance > .001f ? d.x / distance : 1.f;
            const float fz = distance > .001f ? d.z / distance : 0.f;
            result = result - Vec3{fx * back, 0.f, fz * back};
        }
        return result;
    }
    // Deck ejection loses upward speed, then carries that velocity into the turn.
    const float elapsedFlight = t * total;
    const float horizontal = std::sqrt(d.x*d.x + d.z*d.z);
    const float fx = horizontal > .001f ? d.x / horizontal : 0.f;
    const float fz = horizontal > .001f ? d.z / horizontal : 1.f;
    const float ejectHeight = kalibrLaunchHeight(variation);
    const Vec3 ejectVelocity = kalibrEjectionVelocity(fx, fz, variation);
    const float ejectTime = kalibrEjectionDuration(variation);
    const float coastTime = kalibrCoastDuration(variation);
    const float pivotTime = kalibrPivotDuration(variation);
    const float pivotStart = kalibrPivotStart(variation);
    const float launchEnd = kalibrLaunchDuration(variation);
    if (elapsedFlight < ejectTime) {
        const float u = elapsedFlight / ejectTime;
        const float elapsed = u * ejectTime;
        return start + Vec3{ejectVelocity.x * elapsed, ejectHeight * (1.2f*u - .2f*u*u),
                            ejectVelocity.z * elapsed};
    }
    const float lift = std::clamp(travel / (.11f + .035f * float(variation.arcPattern % 3u)), 0.f, 1.f);
    const float dive = std::clamp((1.f-travel) / (.15f + .035f * float(variation.arcPattern % 3u)), 0.f, 1.f);
    const float smoothLift = lift*lift*(3.f-2.f*lift);
    const float smoothDive = dive*dive*(3.f-2.f*dive);
    const Vec3 ejected = start + Vec3{ejectVelocity.x * ejectTime, ejectHeight,
                                     ejectVelocity.z * ejectTime};
    // The ejection velocity carries the body through the turn; gravity acts
    // throughout, rather than forcing it to stop at the start of rotation.
    const float coast = std::clamp(elapsedFlight - ejectTime, 0.f, coastTime + pivotTime);
    const float pivot = std::clamp(elapsedFlight - pivotStart, 0.f, pivotTime);
    const float forward = kalibrStarterAcceleration * pivot*pivot*pivot / (6.f * pivotTime);
    const Vec3 drift{fx*forward, -.5f*kalibrGravity*coast*coast, fz*forward};
    const Vec3 raised = ejected + ejectVelocity * coast + drift;
    if (elapsedFlight < launchEnd) {
        return raised;
    }
    // Preserve the body's velocity through main ignition.
    const Vec3 exitVelocity{ejectVelocity.x + fx*kalibrStarterAcceleration*pivotTime*.5f,
                            ejectVelocity.y - kalibrGravity*(coastTime + pivotTime),
                            ejectVelocity.z + fz*kalibrStarterAcceleration*pivotTime*.5f};
    const float poweredAge = elapsedFlight - launchEnd;
    const float remaining = 1.f - travel;
    const float carry = poweredAge / (1.f + poweredAge / .8f) * remaining * remaining;
    return raised + (target-raised)*travel + exitVelocity*carry + Vec3{0.f, altitude*smoothLift*smoothDive, 0.f};
}

// The body rotates independently while ejection momentum carries its centre.
// Flight and collision continue to use position().
inline Vec3 kalibrLaunchAxis(Vec3 start, Vec3 target, float elapsed, FlightVariation variation = {})
{
    const Vec3 d = target - start;
    const float horizontal = std::sqrt(d.x*d.x + d.z*d.z);
    const float fx = horizontal > .001f ? d.x / horizontal : 0.f;
    const float fz = horizontal > .001f ? d.z / horizontal : 1.f;
    const float u = std::clamp((elapsed - kalibrPivotStart(variation)) /
                               kalibrPivotDuration(variation), 0.f, 1.f);
    const float smooth = u*u*(3.f-2.f*u);
    const float angle = smooth * 1.57079632679f;
    const Vec3 launch = kalibrEjectionVelocity(fx, fz, variation);
    const Vec3 initial = launch * (1.f / magnitude(launch));
    const Vec3 axis = initial * std::cos(angle) + Vec3{fx,0.f,fz} * std::sin(angle);
    return axis * (1.f / magnitude(axis));
}

// Length is along +z. Ring radius and fin positions are model-relative;
// renderer transforms these triangles into the missile's live orientation.
struct Vertex { Vec3 position; uint32_t color; };
constexpr std::array<uint32_t, 12> materialShades(uint32_t color)
{
    constexpr std::array<unsigned, 12> light{230, 248, 255, 247, 224, 195, 170, 155, 162, 181, 202, 220};
    std::array<uint32_t, 12> shades{};
    for (unsigned i = 0; i < shades.size(); ++i) {
        const auto channel = [&](unsigned shift) { return (((color >> shift) & 255u) * light[i] / 255u) << shift; };
        shades[i] = 0xff000000u | channel(16) | channel(8) | channel(0);
    }
    return shades;
}
inline float noseTip(Type type)
{
    return type == Type::Oreshnik ? 15.f : type == Type::Shtorm ? 6.f : type == Type::Kalibr ? 4.5f : 5.3f;
}
inline float tailTip(Type type)
{
    return type == Type::Shtorm ? -6.f : type == Type::Kalibr ? -4.f : -5.f;
}
inline float bodyRadius(Type type)
{
    return type == Type::Oreshnik ? 1.55f : type == Type::Shtorm ? 1.05f : type == Type::Kalibr ? .6f : .72f;
}
inline float outerRadius(Type type)
{
    return type == Type::Oreshnik ? bodyRadius(type) : type == Type::Shtorm ? 1.85f : type == Type::Kalibr ? 1.65f : 1.25f;
}
template<class Emit> inline void geometry(Type type, Emit emit)
{
    constexpr unsigned sides = 12;
    constexpr float tau = 6.283185307179586f;
    const bool cruise = type == Type::Kalibr;
    const bool heavy = type == Type::Shtorm;
    const bool ballistic = type == Type::Oreshnik;
    // Stylized ballistic carrier, not a scale reconstruction. Keep the tail
    // at -5 so the existing motor emitter remains attached to the model.
    const std::array<float, 6> z = ballistic ? std::array<float,6>{tailTip(type),-4.5f,5.f,9.f,12.5f,noseTip(type)}
                                  : heavy ? std::array<float,6>{tailTip(type),-5.2f,-.5f,3.f,5.2f,noseTip(type)}
                                  : cruise ? std::array<float,6>{tailTip(type),-3.4f,-.4f,2.2f,4.f,noseTip(type)}
                                          : std::array<float,6>{tailTip(type),-4.3f,-.4f,2.4f,4.5f,noseTip(type)};
    const float body = bodyRadius(type);
    const std::array<float, 6> radius = ballistic ? std::array<float,6>{1.2f,body,body,1.48f,.9f,0.f}
                                       : heavy ? std::array<float,6>{.7f,body,body,body,.62f,0.f}
                                       : cruise ? std::array<float,6>{.42f,body,body,body,.28f,0.f}
                                               : std::array<float,6>{.46f,body,body,body,.38f,0.f};
    static constexpr auto tail = materialShades(0xff667072u);
    static constexpr auto kinzhalBody = materialShades(0xff737c78u);
    static constexpr auto kinzhalAft = materialShades(0xff59645fu);
    static constexpr auto kinzhalNose = materialShades(0xff4b5651u);
    static constexpr auto kalibrBody = materialShades(0xff747e6cu);
    static constexpr auto kalibrAft = materialShades(0xff626c5cu);
    static constexpr auto kalibrNose = materialShades(0xff515d4du);
    static constexpr auto shtormBody = materialShades(0xff485765u);
    static constexpr auto shtormAft = materialShades(0xff354351u);
    static constexpr auto shtormNose = materialShades(0xff253543u);
    static constexpr auto ballisticBody = materialShades(0xff777d6bu);
    static constexpr auto ballisticAft = materialShades(0xff5c6455u);
    static constexpr auto ballisticNose = materialShades(0xff60695du);
    const auto point = [&](unsigned ring, unsigned side) {
        const float a = tau * float(side % sides) / float(sides);
        return Vec3{radius[ring]*std::cos(a), radius[ring]*std::sin(a), z[ring]};
    };
    for (unsigned ring=0; ring+1<z.size(); ++ring)
        for (unsigned side=0; side<sides; ++side) {
            const auto &shades = ring == 0 ? tail : ring >= 3 ?
                (ballistic ? ballisticNose : heavy ? shtormNose : cruise ? kalibrNose : kinzhalNose) : ring == 1 ?
                (ballistic ? ballisticAft : heavy ? shtormAft : cruise ? kalibrAft : kinzhalAft) : (ballistic ? ballisticBody : heavy ? shtormBody : cruise ? kalibrBody : kinzhalBody);
            const uint32_t nearColor = shades[side], nextColor = shades[(side+1)%sides];
            const Vertex a{point(ring,side),nearColor}, b{point(ring,side+1),nextColor};
            const Vertex c{point(ring+1,side+1),nextColor}, d{point(ring+1,side),nearColor};
            emit(a,b,c);
            if (ring+2 < z.size()) {
                emit(a,c,d);
            } else {
                // Spend the redundant tip triangle on a shaded, recessed
                // game-art cavity instead of a flat disk. Keep its outer rim,
                // tail attachment point and the exact triangle budget.
                constexpr uint32_t inside = 0xff091016u;
                constexpr uint32_t rim = 0xff465052u;
                emit(Vertex{{0.f,0.f,z.front()+radius.front()*.48f},inside},
                     Vertex{point(0,side+1),rim}, Vertex{point(0,side),rim});
            }
        }
    for (unsigned fin=0; fin<(ballistic ? 0u : 4u); ++fin) {
        const float a = tau * float(fin) / 4.f;
        const Vec3 radial{std::cos(a),std::sin(a),0.f};
        const float root = heavy ? .96f : cruise ? .54f : .65f;
        const float span = outerRadius(type);
        const float forward = heavy ? -3.1f : cruise ? -.2f : -2.7f;
        const Vertex a0{radial*root+Vec3{0.f,0.f,forward},heavy ? 0xff697c89u : 0xff8e9996u};
        const Vertex b0{radial*root+Vec3{0.f,0.f,heavy ? -5.2f : -3.9f},heavy ? 0xff465967u : 0xff6c7674u};
        const Vertex c0{radial*span+Vec3{0.f,0.f,heavy ? -4.9f : -3.5f},heavy ? 0xff91a6b1u : 0xffbec6bfu};
        emit(a0,b0,c0); emit(c0,b0,a0);
    }
}

}
