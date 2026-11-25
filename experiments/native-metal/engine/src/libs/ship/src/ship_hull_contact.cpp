#include "ship.h"
#include "math_inlines.h"
#include "../../touch/src/ship_contact.hpp"
#include "ship_damage_trace.hpp"

#include <bit>
#include <cmath>
#include <unordered_set>

namespace
{
struct HullContactProjection
{
    CMatrix local;
    std::vector<storm::ship::contact::Vec2> points;
    std::unordered_set<uint64_t> projectedVertices;
    CVECTOR lower = CVECTOR(0.f), upper = CVECTOR(0.f);
    bool any = false;
};
thread_local HullContactProjection *activeHullContactProjection = nullptr;
bool collectHullContact(const GEOS::VERTEX *vertices, int32_t count)
{
    auto &projection = *activeHullContactProjection;
    for (int32_t n = 0; n < count; ++n)
    {
        const CVECTOR vertex(vertices[n].x, vertices[n].y, vertices[n].z);
        if (!projection.any) projection.lower = projection.upper = vertex;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            projection.lower.v[axis] = std::min(projection.lower.v[axis], vertex.v[axis]);
            projection.upper.v[axis] = std::max(projection.upper.v[axis], vertex.v[axis]);
        }
        projection.any = true;
        const auto local = projection.local * vertex;
        // Clip repeats each shared vertex for its incident triangles. Keep
        // exact projected positions once before the unchanged convex-hull sort.
        const auto x = std::bit_cast<uint32_t>(local.x == 0.f ? 0.f : local.x);
        const auto z = std::bit_cast<uint32_t>(local.z == 0.f ? 0.f : local.z);
        if (projection.projectedVertices.insert((uint64_t(x) << 32) | z).second)
            projection.points.push_back({local.x, local.z});
    }
    return true;
}
}

bool SHIP::GetHullContactContour(std::vector<CVECTOR> &contour, float &lower, float &upper)
{
    contour.clear();
    auto *model = bMounted ? GetModel() : nullptr;
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    uint64_t generation = 0, collisionRevision = 0;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    generation = root->geo->GeometryGeneration();
    collisionRevision = root->geo->CollisionRevision();
#endif
    if (contactGeometry != root->geo || contactGeneration != generation ||
        contactCollisionRevision != collisionRevision || contactRevision != phonkLaser.contourRevision)
    {
        storm_ship_damage_trace::Phase timing("contact-contour-build", uint64_t(GetId()));
        // Native Clip enumerates the current collision surface after cuts;
        // original GM bounds only enclose that query, never become its shape.
        GEOS::INFO info{};
        root->geo->GetInfo(info);
        HullContactProjection projection;
        projection.local = root->loc_mtx;
        projection.projectedVertices.reserve(std::max(0, info.ntriangles));
        auto *previous = activeHullContactProjection;
        activeHullContactProjection = &projection;
        root->geo->Clip(nullptr, 0, info.boxcenter, info.radius + .01f, collectHullContact);
        activeHullContactProjection = previous;
        contactContour.clear();
        const auto hull = storm::ship::contact::detail::convexHull(std::move(projection.points));
        if (projection.any && hull.size() <= storm::ship::contact::detail::maxHullPoints)
            for (auto point : hull) contactContour.emplace_back(float(point.x), 0.f, float(point.z));
        contactLower = projection.lower;
        contactUpper = projection.upper;
        contactGeometry = root->geo;
        contactGeneration = generation;
        contactCollisionRevision = collisionRevision;
        contactRevision = phonkLaser.contourRevision;
    }
    if (contactContour.size() < 3) return false;
    // Retain the established yaw-only contact projection. The vertical band
    // and exposure use the current pitched/rolled retained bounds, not the
    // uncut ship height or the damaged waterplane's existence.
    CMatrix world;
    world.EqMultiply(root->loc_mtx, mRoot);
    lower = std::numeric_limits<float>::infinity();
    upper = -lower;
    bool exposed = !pSea;
    for (unsigned corner = 0; corner < 8; ++corner)
    {
        const auto point = world * CVECTOR(corner & 1 ? contactUpper.x : contactLower.x,
                                           corner & 2 ? contactUpper.y : contactLower.y,
                                           corner & 4 ? contactUpper.z : contactLower.z);
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return false;
        lower = std::min(lower, point.y);
        upper = std::max(upper, point.y);
        if (pSea && point.y >= pSea->WaveXZ(point.x, point.z)) exposed = true;
    }
    if (isDead() && !exposed) return false;
    contour = contactContour;
    return true;
}

HULL_CONTACT_HANDLING SHIP::GetHullContactHandling()
{
    // Mount captures the authored ordinary sailing speed in knots. The mode's
    // 500/1000-knot motor and script arcade multiplier do not own contact work.
    HULL_CONTACT_HANDLING result;
    result.arcade = PhonkMotionAllowed();
    result.cruiseSpeed = std::isfinite(State.fShipSpeedZ) && State.fShipSpeedZ > 0.f ?
        KNOTS2METERS(State.fShipSpeedZ) : 0.;
    const double limit = result.arcade ?
        std::abs(storm::ship::phonk::yawSpeed(GetMaxSpeedY(), 1.f)) :
        2.f * std::max(std::abs(GetMaxSpeedY()), std::abs(State.fShipSpeedY));
    result.turnLimit = std::isfinite(limit) && limit > 0 ? limit : 0.;
    return result;
}

void SHIP::LimitShoreSpeed(float knots)
{
    if (!phonkDrift.initialized) { SHIP_BASE::LimitShoreSpeed(knots); return; }
    // In arcade sailing State.z is the *magnitude*, not the forward
    // component. A scalar-only brake is interpreted next frame as an aft
    // impulse along the bow and can throw a broadside slide away from shore.
    const float c = std::cos(State.vAng.y), s = std::sin(State.vAng.y);
    const float dz = State.vSpeed.z - phonkDrift.lastForward;
    const float x = phonkDrift.worldX + State.vSpeed.x * c + dz * s;
    const float z = phonkDrift.worldZ + dz * c - State.vSpeed.x * s;
    const float speed = std::hypot(x, z);
    if (!(speed > knots)) return;
    phonkDrift.worldX = x * (knots / speed);
    phonkDrift.worldZ = z * (knots / speed);
    phonkDrift.lastForward = State.vSpeed.z = phonkDrift.magnitude();
    State.vSpeed.x = 0.f;
}

void SHIP::ApplyHullContactMotion(const CVECTOR &deltaWorldVelocity, float deltaYawVelocity,
                                  const CVECTOR &endWorldPosition, float endYaw, uint32_t milliseconds)
{
    if (!std::isfinite(deltaWorldVelocity.x) || !std::isfinite(deltaWorldVelocity.z) ||
        !std::isfinite(deltaYawVelocity) || !std::isfinite(endWorldPosition.x) ||
        !std::isfinite(endWorldPosition.z) || !std::isfinite(endYaw))
        return;
    if (isDead())
    {
        const float c = std::cos(State.vAng.y), s = std::sin(State.vAng.y);
        State.vSpeed.x += METERS2KNOTS(deltaWorldVelocity.x * c - deltaWorldVelocity.z * s);
        State.vSpeed.z += METERS2KNOTS(deltaWorldVelocity.x * s + deltaWorldVelocity.z * c);
        State.vRotate.y += deltaYawVelocity;
        if (!milliseconds) return;
        TOUCH_PARAMS predicted{};
        TouchMove(milliseconds, nullptr, &predicted);
        const float turn = endYaw - predicted.vAng.y;
        RotateAroundY(State.vSpeed.x, State.vSpeed.z, std::cos(-turn), std::sin(-turn));
        State.vAng.y += turn;
        vOldAng.y = State.vAng.y;
        vAng.y = State.vAng.y;
        TouchMove(milliseconds, nullptr, &predicted);
        ApplyWreckContact(CVECTOR(endWorldPosition.x - predicted.vPos.x, 0.f,
                                 endWorldPosition.z - predicted.vPos.z));
        return;
    }

    const bool phonk = PhonkMotionAllowed();
    const float c = std::cos(State.vAng.y), s = std::sin(State.vAng.y);
    if (phonk)
    {
        if (!phonkDrift.initialized)
        {
            phonkDrift.worldX = State.vSpeed.x * c + State.vSpeed.z * s;
            phonkDrift.worldZ = State.vSpeed.z * c - State.vSpeed.x * s;
            phonkDrift.initialized = true;
        }
        // The contact solver's final pose and velocity describe the same
        // impulse. Retain that velocity instead of restoring the pre-hit
        // speed and driving back into the other hull on the next frame.
        phonkDrift.worldX += METERS2KNOTS(deltaWorldVelocity.x);
        phonkDrift.worldZ += METERS2KNOTS(deltaWorldVelocity.z);
        phonkDrift.lastForward = phonkDrift.magnitude();
        State.vSpeed.x = 0.f;
        State.vSpeed.z = phonkDrift.lastForward;
    }
    else
    {
        State.vSpeed.x += METERS2KNOTS(deltaWorldVelocity.x * c - deltaWorldVelocity.z * s);
        State.vSpeed.z += METERS2KNOTS(deltaWorldVelocity.x * s + deltaWorldVelocity.z * c);
        State.vSpeed.x = std::clamp(State.vSpeed.x, -60.0f, 60.0f);
        State.vSpeed.z = std::clamp(State.vSpeed.z, -60.0f, 60.0f);
    }
    if (std::isfinite(deltaWorldVelocity.y))
    {
        State.vSpeed.y = std::clamp(State.vSpeed.y + deltaWorldVelocity.y, -40.0f, 40.0f);
    }
    // Physical torque comes from r x J / I. Legacy shore impulses keep their
    // separate admission rule; this path never competes for Strength slots.
    State.vRotate.y += deltaYawVelocity;

    // Detached bodies execute after the ship's native step. Their reaction
    // changes momentum only; predicting another step here would rewind pose.
    if (!milliseconds) return;

    TOUCH_PARAMS predicted{};
    if (!TouchMove(milliseconds, nullptr, &predicted)) return;
    const float turn = endYaw - predicted.vAng.y;
    // TouchMove already ran with the post-impulse velocity. A centred
    // contact often needs no yaw correction: its endpoint is that exact
    // prediction. Replaying the native buoyancy/ground step adds no evidence.
    // Use exact equality only; glancing contact must still repredict.
    if (turn != 0.f)
    {
        if (!phonk)
            RotateAroundY(State.vSpeed.x, State.vSpeed.z, std::cos(-turn), std::sin(-turn));
        State.vAng.y += turn;
        if (!TouchMove(milliseconds, nullptr, &predicted)) return;
    }
    // Keep native controls, currents and damping. Offset the starting pose so
    // the next native step ends at the solved continuous-contact trajectory.
    const float dx = std::clamp(endWorldPosition.x - predicted.vPos.x, -15.0f, 15.0f);
    const float dz = std::clamp(endWorldPosition.z - predicted.vPos.z, -15.0f, 15.0f);
    State.vPos.x += dx;
    State.vPos.z += dz;
}
