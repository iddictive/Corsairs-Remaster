#pragma once

#include "ship_contact_material.hpp"
#include <functional>
#include <memory>
#include <set>
#include <tuple>

namespace storm::ship::contact
{
// This world exists for one prediction only. Native ship state remains the
// velocity/pose owner; apply each touched Motion once after this function.
struct FrameBody
{
    Body body;
    bool wreck{};
    double yStart{}, yEnd{}, height{}; // centre and full height; <=0 disables the band
    // Complete published physical snapshot, including an authoritative empty
    // set. Missing/unprepared snapshots keep the conservative hull envelope.
    std::shared_ptr<const MaterialSnapshot> material;
    double materialY{}; // model origin relative to the vertical-band centre
    // A boosted arcade vessel brakes excess approach at contact instead of
    // transferring its travel-speed energy into another complete hull.
    // Zero keeps the ordinary rigid response exactly.
    double contactSpeedLimit{}; // ordinary authored metres/second; zero disables
    double contactTurnLimit{}; // native turn admission, used by arcade pairs only
    double contactCruiseSpeed{}; // native ordinary speed, receiver shove budget
};
struct Motion
{
    Pose finalPose{};
    Vec2 deltaV{};
    double deltaW{};
    bool touched{};
};
struct Impact
{
    std::size_t a{}, b{};
    Vec2 point{}, normal{}; // A toward B, at the event with greatest dissipated work
    Vec2 localPointA{}, localPointB{}, localNormalA{}, localNormalB{};
    double height{}; // centre of the overlapping vertical bands at this impact
    double normalClosing{}, normalImpulse{}; // accumulated compressive impulse, mass * m/s
    double energyLostA{}, energyLostB{}, specificEnergyA{}, specificEnergyB{};
    double physicalPaidSpecificA{}, physicalPaidSpecificB{};
};
struct FrameLimits
{
    // Callers may lower these for admission/probes. Absolute caps below keep
    // an accidental oversized budget from turning a frame into an unbounded job.
    std::size_t maxEvents{256}, maxPairAdvances{64}, positionIterations{32};
    std::size_t materialCandidates{4096}, fracturePasses{3};
};
struct FractureEvent
{
    std::size_t a{}, b{};
    Pose poseA{}, poseB{};
    Contact contact{};
    double height{}, elapsed{}, remaining{};
    Response proposed{};
    Vec2 velocityA{},velocityB{};
    double angularA{},angularB{};
};
struct FractureCommit
{
    // This is an already committed CPU physical edit, never queued work. Its
    // exact work cannot exceed proposed loss; rendering may follow later.
    bool complete{};
    double workA{}, workB{};
    bool replaceA{}, replaceB{};
    std::shared_ptr<const MaterialSnapshot> materialA, materialB;
    double massA{-1},massB{-1};
    std::function<void(const Response&)> applyTransferredImpulse;
};
using FractureCallback = std::function<FractureCommit(const FractureEvent &)>;
struct FrameResult
{
    std::vector<Motion> motions;
    std::vector<Impact> impacts; // at most one row per unordered pair
    bool exhausted{};
};

namespace frame_detail
{
struct Proxy
{
    Body sweep;
    detail::Hull hull;
    Pose pose{};
    Vec2 velocity{}, initialVelocity{};
    double angular{}, initialAngular{};
    bool touched{}, blocked{};
    std::shared_ptr<const MaterialSnapshot> material;
};
inline double tolerance(const Proxy &a, const Proxy &b)
{
    return 1e-7 * std::max(1.0, a.hull.radius + b.hull.radius);
}
inline void predict(Proxy &p, double seconds)
{
    p.sweep.start = p.pose;
    p.sweep.end = p.blocked ? p.pose :
        Pose{p.pose.position + p.velocity * seconds, p.pose.yaw + p.angular * seconds};
}
inline void advance(std::vector<Proxy> &proxies, double seconds)
{
    for (auto &p : proxies)
    {
        if (p.hull.points.empty() || p.blocked) continue;
        p.pose.position += p.velocity * seconds;
        p.pose.yaw += p.angular * seconds;
    }
}
// Intersect the time interval in which linear vertical bands overlap. This
// admits a later landing while rejecting an airborne planar crossing.
inline bool verticalInterval(const FrameBody &a, const FrameBody &b,
                             double elapsed, double remaining, double seconds,
                             double &lo, double &hi)
{
    lo = 0; hi = 1;
    if (!(a.height > 0 && b.height > 0) || !std::isfinite(a.height) || !std::isfinite(b.height) ||
        !std::isfinite(a.yStart) || !std::isfinite(a.yEnd) ||
        !std::isfinite(b.yStart) || !std::isfinite(b.yEnd)) return true;
    const double start = (b.yStart - a.yStart) +
                         ((b.yEnd - b.yStart) - (a.yEnd - a.yStart)) * elapsed / seconds;
    const double travel = ((b.yEnd - b.yStart) - (a.yEnd - a.yStart)) * remaining / seconds;
    const double extent = 0.5 * (a.height + b.height);
    if (travel == 0) return std::abs(start) <= extent;
    double enter = (-extent - start) / travel, leave = (extent - start) / travel;
    if (enter > leave) std::swap(enter, leave);
    lo = std::max(0.0, enter); hi = std::min(1.0, leave);
    return lo <= hi;
}
inline Body slice(const Body &b, double lo, double hi)
{
    Body out = b;
    out.start = detail::poseAt(b, lo); out.end = detail::poseAt(b, hi);
    return out;
}
// A face can start touching while one end rotates inward. Resolve at the most
// closing end of its common support span, rather than its stationary midpoint.
inline Contact closingPoint(const Proxy &a, const Proxy &b, Pose pa, Pose pb, Contact c)
{
    const double angularA = a.blocked ? 0 : a.angular, angularB = b.blocked ? 0 : b.angular;
    if (angularA == angularB) return c;
    const auto wa = detail::world(a.hull, pa), wb = detail::world(b.hull, pb);
    const Vec2 t{-c.normal.z, c.normal.x};
    const auto an = detail::project(wa, c.normal), bn = detail::project(wb, c.normal);
    const double tol = tolerance(a, b) * 4;
    double alo = std::numeric_limits<double>::infinity(), ahi = -alo, blo = alo, bhi = -alo;
    for (std::size_t i = 0; i < wa.count; ++i)
        if (an.hi - dot(wa.points[i], c.normal) <= tol)
        { const double x = dot(wa.points[i], t); alo = std::min(alo, x); ahi = std::max(ahi, x); }
    for (std::size_t i = 0; i < wb.count; ++i)
        if (dot(wb.points[i], c.normal) - bn.lo <= tol)
        { const double x = dot(wb.points[i], t); blo = std::min(blo, x); bhi = std::max(bhi, x); }
    const double lo = std::max(alo, blo), hi = std::min(ahi, bhi);
    if (lo <= hi)
        c.point = c.normal * (0.5 * (an.hi + bn.lo)) + t * (angularA > angularB ? hi : lo);
    return c;
}
// A separating plane is safe while EVERY B/A vertex difference remains
// nonnegative. It may rotate with either hull: a fixed world plane otherwise
// mistakes opposite ends of a sliding face for a rapidly closing contact.
// Each plane's quadratic lower bound is independently safe; choose the longest
// proved interval. There is no time nudge or relaxed penetration tolerance.
inline double releaseInterval(const Proxy &a, const Proxy &b, Pose pa, Pose pb, Vec2 normal,
                              double horizon)
{
    if (!(horizon > 0)) return 0;
    double longest = 0;
    const double slack = tolerance(a, b) * 2;
    const double angularA = a.blocked ? 0 : a.angular, angularB = b.blocked ? 0 : b.angular;
    const Vec2 velocityA = a.blocked ? Vec2{} : a.velocity, velocityB = b.blocked ? Vec2{} : b.velocity;
    const Vec2 relativePosition = pb.position - pa.position, relativeVelocity = velocityB - velocityA;
    const Vec2 normalDerivative{normal.z, -normal.x};
    // Scalar scratch has no default member initializers; only the live hull
    // slots are written, including when this path is used by material leaves.
    struct Pair
    {
        double x, z;
        Vec2 vector() const { return {x, z}; }
    };
    struct Arm { Pair position; double radius; };
    std::array<Arm, detail::maxHullPoints> armsA, armsB;
    const auto prepareArms = [](const Proxy &p, Pose pose, auto &arms)
    {
        for (std::size_t i = 0; i < p.hull.points.size(); ++i)
        {
            const auto arm = detail::rotate(p.hull.points[i], pose.yaw);
            arms[i] = {{arm.x, arm.z}, length(arm)};
        }
    };
    prepareArms(a, pa, armsA);
    prepareArms(b, pb, armsB);
    const std::array<double, 3> planes{0., angularA, angularB};
    for (std::size_t plane = 0; plane < planes.size(); ++plane)
    {
        const double planeAngular = planes[plane];
        if ((plane > 0 && planeAngular == 0) || (plane == 2 && angularA == angularB)) continue;
        double safe = std::numeric_limits<double>::infinity();
        const double positionalRate = dot(relativeVelocity, normal) +
                                      planeAngular * dot(relativePosition, normalDerivative);
        const double positionalCurvature = planeAngular == 0 ? 0 :
            planeAngular * planeAngular * (length(relativePosition) + length(relativeVelocity) * horizon) +
            2 * std::abs(planeAngular) * length(relativeVelocity);
        const double relativeAngularA = angularA - planeAngular, relativeAngularB = angularB - planeAngular;
        const double curvatureA = std::pow(relativeAngularA, 2), curvatureB = std::pow(relativeAngularB, 2);
        // Most grazing contacts need only a yes/no certificate through the
        // end of this frame. The same quadratic gap used below is concave
        // (nonnegative curvature is subtracted), so positive endpoints prove
        // the entire interval. At each endpoint the minimum over all vertex
        // pairs separates into a B minimum and an A maximum: O(A+B), no
        // vertex-pair roots. Ambiguous roundoff or a partial interval still
        // takes the exact original path; no penetration tolerance is relaxed.
        if (a.hull.points.size() * b.hull.points.size() >= 64)
        {
            const double h = horizon, h2 = .5 * h * h;
            const auto support = [&](const auto &arms, std::size_t count, double w,
                                     double curvature, double sign) {
                double at0 = -INFINITY, atH = -INFINITY;
                for (std::size_t i = 0; i < count; ++i)
                {
                    const auto &arm = arms[i];
                    const auto p = arm.position.vector();
                    const double s = sign * dot(p, normal);
                    const double v = sign * dot(detail::pointVelocity({}, w, p), normal);
                    at0 = std::max(at0, s);
                    atH = std::max(atH, s + h * v + h2 * curvature * arm.radius);
                }
                return std::pair{at0, atH};
            };
            const auto sa = support(armsA, a.hull.points.size(), relativeAngularA, curvatureA, 1.);
            const auto sb = support(armsB, b.hull.points.size(), relativeAngularB, curvatureB, -1.);
            const double offset = dot(relativePosition, normal) + slack;
            const double startGap = offset - sa.first - sb.first;
            const double endGap = offset + h * positionalRate - h2 * positionalCurvature - sa.second - sb.second;
            const double separation = length(relativePosition), speed = length(relativeVelocity);
            const double scale = 1. + slack + separation + a.hull.radius + b.hull.radius +
                h * (speed + std::abs(planeAngular) * separation +
                     std::abs(relativeAngularA) * a.hull.radius + std::abs(relativeAngularB) * b.hull.radius) +
                h2 * (positionalCurvature + curvatureA * a.hull.radius + curvatureB * b.hull.radius);
            const double roundoff = 128. * std::numeric_limits<double>::epsilon() * scale;
            if (std::isfinite(roundoff) && startGap > roundoff && endGap > roundoff) return horizon;
        }
        std::array<Pair, detail::maxHullPoints> velocityArmsB;
        for (std::size_t j = 0; j < b.hull.points.size(); ++j)
        {
            const auto velocity = detail::pointVelocity({}, relativeAngularB, armsB[j].position.vector());
            velocityArmsB[j] = {velocity.x, velocity.z};
        }
        for (std::size_t i = 0; i < a.hull.points.size(); ++i)
        {
            const auto &ra = armsA[i];
            const auto velocityArmA = detail::pointVelocity({}, relativeAngularA, ra.position.vector());
            const double partialCurvature = positionalCurvature + curvatureA * ra.radius;
            for (std::size_t j = 0; j < b.hull.points.size(); ++j)
            {
                const double gap = dot(relativePosition + armsB[j].position.vector() - ra.position.vector(), normal) + slack;
                const double rate = positionalRate + dot(velocityArmsB[j].vector() - velocityArmA, normal);
                const double curvature = partialCurvature + curvatureB * armsB[j].radius;
                if (!(gap > 0)) return 0;
                double root = std::numeric_limits<double>::infinity();
                if (curvature > 0)
                {
                    const double disc = std::sqrt(rate * rate + 2 * curvature * gap);
                    // Rationalized branch avoids cancellation for closing gaps.
                    root = rate >= 0 ? (rate + disc) / curvature : 2 * gap / (disc - rate);
                }
                else if (rate < 0) root = gap / -rate;
                safe = std::min(safe, root);
            }
        }
        longest = std::max(longest, safe);
    }
    return longest;
}
struct Event
{
    bool hit{}, barrier{};
    double time{1};
    std::size_t a{}, b{};
    Contact contact{};
    Response response{};
};
inline Event nextConvexPair(const FrameBody &fa, const FrameBody &fb, const Proxy &a, const Proxy &b,
                      double elapsed, double remaining, double seconds, const FrameLimits &limits)
{
    double lo, hi;
    if ((a.blocked && b.blocked) || a.hull.points.empty() || b.hull.points.empty() ||
        !(a.sweep.mass>0)||!(b.sweep.mass>0)||
        !verticalInterval(fa, fb, elapsed, remaining, seconds, lo, hi)) return {};
    if (!detail::sweptRadiusOverlap(b.sweep.start.position - a.sweep.start.position,
            (b.sweep.end.position - b.sweep.start.position) - (a.sweep.end.position - a.sweep.start.position),
            a.hull.radius, b.hull.radius)) return {};
    const double tol = tolerance(a, b);
    for (std::size_t iteration = 0; ; ++iteration)
    {
        Body sa{{},a.sweep.mass,detail::poseAt(a.sweep,lo),detail::poseAt(a.sweep,hi)};
        Body sb{{},b.sweep.mass,detail::poseAt(b.sweep,lo),detail::poseAt(b.sweep,hi)};
        // Slicing changes poses, never the hull. Proxy already owns the exact
        // prepared convex hull; do not sort/allocate it at every CCD advance.
        auto c = collidePrepared(sa, sb, a.hull, b.hull);
        if (!c.hit) return {};
        const double at = lo + (hi - lo) * c.time;
        const Pose pa = detail::poseAt(sa, c.time), pb = detail::poseAt(sb, c.time);
        c = closingPoint(a, b, pa, pb, c);
        // resolve needs a positive duration even for a zero-width vertical
        // overlap. Use an equivalent unit-time sweep at that instant.
        Body ra = sa, rb = sb;
        double duration = remaining * (hi - lo);
        if (!(duration > 0))
        {
            ra.start = pa; ra.end = a.blocked ? pa : Pose{pa.position + a.velocity, pa.yaw + a.angular};
            rb.start = pb; rb.end = b.blocked ? pb : Pose{pb.position + b.velocity, pb.yaw + b.angular};
            duration = 1; c.time = 0;
        }
        const auto response = c.separation <= tol ? resolvePrepared(ra, rb, a.hull, b.hull, c, duration) : Response{};
        c.time = at;
        if (c.separation <= tol && (c.penetration > tol || response.normalClosing > 0))
            return {true, a.blocked || b.blocked, at, 0, 0, c, response};
        const double left = remaining * (hi - at);
        if (!(left > 0)) return {};
        const double release = releaseInterval(a, b, pa, pb, c.normal, left);
        if (release >= left) return {};
        if (!(release > 0) || !std::isfinite(release))
            return {true, true, at, 0, 0, c, {}};
        // The interval is already certified even when there is no budget to
        // query what follows. Schedule the barrier at its end, not at its
        // start: the frame still compares all other pairs against that time.
        const double next = at + release / remaining;
        if (next <= at) return {true, true, at, 0, 0, c, {}};
        if (iteration >= limits.maxPairAdvances)
        {
            const double releasedUntil = std::nextafter(std::min(hi, next), at);
            return {true, true, releasedUntil, 0, 0, c, {}};
        }
        lo = next;
    }
}
inline Event nextPair(const FrameBody &fa, const FrameBody &fb, const Proxy &a, const Proxy &b,
                      double elapsed, double remaining, double seconds, const FrameLimits &limits)
{
    const auto envelope = [&] { return nextConvexPair(fa, fb, a, b, elapsed, remaining, seconds, limits); };
    // The ordinary envelope already runs these same broadphase checks.
    // Repeat them here only when deciding whether to visit material pieces.
    if (!a.material && !b.material) return envelope();
    double verticalLo, verticalHi;
    if ((a.blocked && b.blocked) || a.hull.points.empty() || b.hull.points.empty() ||
        !(a.sweep.mass>0)||!(b.sweep.mass>0)||
        !verticalInterval(fa, fb, elapsed, remaining, seconds, verticalLo, verticalHi) ||
        !detail::sweptRadiusOverlap(b.sweep.start.position - a.sweep.start.position,
            (b.sweep.end.position - b.sweep.start.position) - (a.sweep.end.position - a.sweep.start.position),
            a.hull.radius, b.hull.radius)) return {};
    const auto *rootA = a.material ? &materialRoot(*a.material) : nullptr;
    const auto *rootB = b.material ? &materialRoot(*b.material) : nullptr;
    if ((rootA && rootA->pieces.empty()) || (rootB && rootB->pieces.empty())) return {};
    if ((rootA && rootA->index.empty()) || (rootB && rootB->index.empty())) return envelope();
    constexpr auto leaf = std::numeric_limits<std::size_t>::max();
    const auto node = [&](const Proxy &p, const FrameBody &f, std::size_t index)
    {
        if (p.material) return materialRoot(*p.material).index[index];
        MaterialNode result; result.piece = 0;
        result.bounds = {INFINITY, -INFINITY, INFINITY, -INFINITY, -.5 * f.height, .5 * f.height, p.hull.radius};
        for (auto point : p.hull.points)
        {
            result.bounds.loX = std::min(result.bounds.loX, point.x); result.bounds.hiX = std::max(result.bounds.hiX, point.x);
            result.bounds.loZ = std::min(result.bounds.loZ, point.z); result.bounds.hiZ = std::max(result.bounds.hiZ, point.z);
        }
        return result;
    };
    const auto swept = [&](const MaterialBounds &local, const Proxy &p, const FrameBody &f)
    {
        MaterialBounds result{INFINITY, -INFINITY, INFINITY, -INFINITY, INFINITY, -INFINITY, local.radius};
        for (const auto pose : {p.sweep.start, p.sweep.end})
            for (const double x : {local.loX, local.hiX}) for (const double z : {local.loZ, local.hiZ})
            {
                const auto v = detail::rotate({x, z}, pose.yaw) + pose.position;
                result.loX = std::min(result.loX, v.x); result.hiX = std::max(result.hiX, v.x);
                result.loZ = std::min(result.loZ, v.z); result.hiZ = std::max(result.hiZ, v.z);
            }
        const double arc = local.radius * std::abs(detail::yawTravel(p.sweep));
        result.loX -= arc; result.hiX += arc; result.loZ -= arc; result.hiZ += arc;
        const double modelY = p.material ? f.materialY : 0;
        for (double at : {elapsed, elapsed + remaining})
        {
            const double center = f.yStart + (f.yEnd - f.yStart) * (at / seconds) + modelY;
            result.lowerY = std::min(result.lowerY, center + local.lowerY);
            result.upperY = std::max(result.upperY, center + local.upperY);
        }
        return result;
    };
    Event first; std::size_t visited = 0, leafPairs = 0;
    const auto part = [](const Proxy &p, const detail::Hull &h)
    {
        Proxy q; q.sweep = {{},p.sweep.mass,p.sweep.start,p.sweep.end}; q.hull = h;
        // Material leaves cache unit-mass inertia; envelopes cache body mass.
        if(p.material)q.hull.inertia*=p.sweep.mass;
        q.pose = p.pose; q.velocity = p.velocity; q.angular = p.angular; q.blocked = p.blocked;
        return q;
    };
    std::vector<std::pair<std::size_t, std::size_t>> pending{{0, 0}};
    std::set<std::tuple<bool, std::size_t, bool, std::size_t>> replacedPairs;
    while (!pending.empty())
    {
        if (++visited > limits.materialCandidates * 8) return envelope();
        const auto pair = pending.back(); pending.pop_back();
        const auto ca = node(a, fa, pair.first), cb = node(b, fb, pair.second);
        if ((a.material && !materialSupportRetained(*a.material, ca.supportCell)) ||
            (b.material && !materialSupportRetained(*b.material, cb.supportCell))) continue;
        const auto wa = swept(ca.bounds, a, fa), wb = swept(cb.bounds, b, fb);
        if (wa.hiX < wb.loX || wb.hiX < wa.loX || wa.hiZ < wb.loZ || wb.hiZ < wa.loZ ||
            wa.upperY < wb.lowerY || wb.upperY < wa.lowerY) continue;
        if (ca.piece == leaf || cb.piece == leaf)
        {
            const double extentA = wa.hiX - wa.loX + wa.hiZ - wa.loZ + wa.upperY - wa.lowerY;
            const double extentB = wb.hiX - wb.loX + wb.hiZ - wb.loZ + wb.upperY - wb.lowerY;
            if (ca.piece == leaf && (cb.piece != leaf || extentA >= extentB))
            { pending.push_back({ca.left, pair.second}); pending.push_back({ca.right, pair.second}); }
            else
            { pending.push_back({pair.first, cb.left}); pending.push_back({pair.first, cb.right}); }
            continue;
        }
        const MaterialPiece *originalA = rootA ? &rootA->pieces[ca.piece] : nullptr;
        const MaterialPiece *originalB = rootB ? &rootB->pieces[cb.piece] : nullptr;
        const auto *replacementA = originalA ? materialReplacement(*a.material, originalA->source) : nullptr;
        const auto *replacementB = originalB ? materialReplacement(*b.material, originalB->source) : nullptr;
        if ((replacementA && replacementA->empty()) || (replacementB && replacementB->empty())) continue;
        if (replacementA || replacementB)
        {
            const auto key = std::make_tuple(bool(replacementA), replacementA ? std::size_t(originalA->source) : ca.piece,
                                             bool(replacementB), replacementB ? std::size_t(originalB->source) : cb.piece);
            if (!replacedPairs.insert(key).second) continue;
        }
        const auto countA = replacementA ? replacementA->size() : 1, countB = replacementB ? replacementB->size() : 1;
        for (std::size_t ia = 0; ia < countA; ++ia) for (std::size_t ib = 0; ib < countB; ++ib)
        {
            const auto *pieceA = replacementA ? &(*replacementA)[ia] : originalA;
            const auto *pieceB = replacementB ? &(*replacementB)[ib] : originalB;
            if ((pieceA && !materialSupportRetained(*a.material, pieceA->supportCell)) ||
                (pieceB && !materialSupportRetained(*b.material, pieceB->supportCell))) continue;
            if (++leafPairs > limits.materialCandidates) return envelope();
            const double lowerA = pieceA ? pieceA->lowerY : ca.bounds.lowerY;
            const double upperA = pieceA ? pieceA->upperY : ca.bounds.upperY;
            const double lowerB = pieceB ? pieceB->lowerY : cb.bounds.lowerY;
            const double upperB = pieceB ? pieceB->upperY : cb.bounds.upperY;
            FrameBody pa, pb;
            pa.wreck = fa.wreck; pb.wreck = fb.wreck;
            const double offsetA = a.material ? fa.materialY : 0, offsetB = b.material ? fb.materialY : 0;
            pa.yStart = fa.yStart + offsetA + .5 * (lowerA + upperA); pa.yEnd = fa.yEnd + offsetA + .5 * (lowerA + upperA);
            pb.yStart = fb.yStart + offsetB + .5 * (lowerB + upperB); pb.yEnd = fb.yEnd + offsetB + .5 * (lowerB + upperB);
            pa.height = upperA - lowerA; pb.height = upperB - lowerB;
            const auto &ha = pieceA ? pieceA->hull : a.hull;
            const auto &hb = pieceB ? pieceB->hull : b.hull;
            auto candidate = nextConvexPair(pa, pb, part(a, ha), part(b, hb), elapsed, remaining, seconds, limits);
            if (candidate.hit && (!first.hit || candidate.time < first.time)) first = candidate;
            // A persistent contact has already supplied the earliest possible
            // witness. Later leaves cannot beat t=0 (ties keep this first leaf),
            // so do not repeat exact CCD for the rest of the overlapping timber.
            if (first.hit && first.time == 0)
            {
                if (!first.barrier)
                    first.response = resolve(a.sweep, b.sweep, first.contact, remaining > 0 ? remaining : 1.0);
                return first;
            }
        }
    }
    if (first.hit && !first.barrier)
    {
        // Contact pieces locate the witness; the complete body's existing
        // inertia and mass still own the resulting impulse and torque.
        first.response = resolve(a.sweep, b.sweep, first.contact, remaining > 0 ? remaining : 1.0);
    }
    return first;
}
inline Response arcadeResponse(const FrameBody &fa, const FrameBody &fb,
                               const Proxy &a, const Proxy &b, const Contact &contact,
                               const Response &ordinary)
{
    const bool arcadeA = std::isfinite(fa.contactSpeedLimit) && fa.contactSpeedLimit > 0;
    const bool arcadeB = std::isfinite(fb.contactSpeedLimit) && fb.contactSpeedLimit > 0;
    if ((!arcadeA && !arcadeB) || !(ordinary.normalClosing > 0)) return ordinary;
    const Vec2 n = contact.normal / length(contact.normal);
    const auto va = detail::pointVelocity(a.velocity, a.angular, contact.point - a.pose.position);
    const auto vb = detail::pointVelocity(b.velocity, b.angular, contact.point - b.pose.position);
    const double approachA = dot(va, n), approachB = -dot(vb, n);
    const double admitted = admittedClosingSpeed(approachA, approachB,
                                                 fa.contactSpeedLimit, fb.contactSpeedLimit);
    const double excess = std::max(0.0, ordinary.normalClosing - admitted);
    const double weightA = arcadeA ? std::max(0.0, approachA - fa.contactSpeedLimit) : 0;
    const double weightB = arcadeB ? std::max(0.0, approachB - fb.contactSpeedLimit) : 0;
    const double weights = weightA + weightB;
    if (!(weights > 0)) return ordinary;
    Vec2 brakeA = weights > 0 ? n * (excess * weightA / weights) : Vec2{};
    Vec2 brakeB = weights > 0 ? n * (excess * weightB / weights) : Vec2{};
    // Preserve the actual TOI and its lever arms. Only the impulse's virtual
    // velocity is reduced; CCD still consumed the full boosted trajectory.
    auto response = ordinary;
    if (excess > 0)
    {
        Body sa{{},a.sweep.mass,a.pose,{a.pose.position+a.velocity-brakeA,a.pose.yaw+a.angular}};
        Body sb{{},b.sweep.mass,b.pose,{b.pose.position+b.velocity+brakeB,b.pose.yaw+b.angular}};
        Contact at = contact; at.time = 0;
        response = resolvePrepared(sa, sb, a.hull, b.hull, at, 1.0);
    }
    // Momentum uses the real closing velocity and native mass/inertia. Only
    // damage work uses the ordinary-speed envelope; braking the boosted source
    // here used to discard the momentum instead of transferring it to the hit ship.
    response.deltaVA = ordinary.deltaVA;
    response.deltaVB = ordinary.deltaVB;
    response.deltaWA = ordinary.deltaWA;
    response.deltaWB = ordinary.deltaWB;
    response.normalClosing = ordinary.normalClosing;
    return response;
}
inline void project(Proxy &a, Proxy &b, const Contact &c, double extra)
{
    const double scale = std::max(a.sweep.mass, b.sweep.mass);
    const double ma = a.sweep.mass / scale, mb = b.sweep.mass / scale;
    const Vec2 shift = c.normal * (c.penetration + extra);
    a.pose.position += -shift * (mb / (ma + mb));
    b.pose.position += shift * (ma / (ma + mb));
    a.touched = b.touched = true;
}
} // namespace frame_detail

inline FrameResult integrateFrame(const std::vector<FrameBody> &bodies, double seconds,
                                  FrameLimits limits = {}, const FractureCallback &fracture = {})
{
    FrameResult out;
    out.motions.resize(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) out.motions[i].finalPose = bodies[i].body.end;
    if (!(seconds > 0) || !std::isfinite(seconds)) return out;
    limits.maxEvents = std::min<std::size_t>(limits.maxEvents, 4096);
    limits.maxPairAdvances = std::min<std::size_t>(limits.maxPairAdvances, 256);
    limits.positionIterations = std::min<std::size_t>(limits.positionIterations, 128);
    limits.materialCandidates = std::min<std::size_t>(limits.materialCandidates, 16384);
    limits.fracturePasses = std::min(limits.fracturePasses, limits.maxEvents);
    std::vector<frame_detail::Proxy> proxies;
    proxies.reserve(bodies.size());
    for (const auto &b : bodies)
    {
        frame_detail::Proxy p;
        p.sweep = b.body; p.pose = b.body.start; p.hull = detail::prepare(b.body);
        p.material = b.material;
        if (!p.hull.points.empty())
        {
            p.velocity = p.initialVelocity = (b.body.end.position - b.body.start.position) / seconds;
            p.angular = p.initialAngular = detail::yawTravel(b.body) / seconds;
            if (!detail::finite(p.velocity) || !std::isfinite(p.angular)) p.hull = {};
        }
        proxies.push_back(std::move(p));
    }
    std::vector<double> greatestWork;
    std::vector<std::size_t> fracturePasses(bodies.size() * bodies.size());
    double elapsed = 0, remaining = seconds;
    std::size_t events = 0;
    std::size_t subStepIterations = 0;
    // A resolved event spends one event slot. Each barrier blocks at least
    // one new body; blocked pairs are excluded by nextPair.
    const std::size_t maxSubStepIterations = limits.maxEvents + proxies.size() + 1;
    while (remaining > 0 && subStepIterations++ < maxSubStepIterations)
    {
        for (auto &p : proxies) frame_detail::predict(p, remaining);
        frame_detail::Event event;
        // Candidate times are nonnegative and equal times retain the first pair.
        // Later queries cannot beat an immediate contact and their sweeps may
        // change when this event is applied. Query them on the next substep.
        for (std::size_t a = 0; a < proxies.size() && !(event.hit && event.time == 0); ++a)
            for (std::size_t b = a + 1; b < proxies.size(); ++b)
            {
                auto candidate = frame_detail::nextPair(bodies[a], bodies[b], proxies[a], proxies[b],
                                                        elapsed, remaining, seconds, limits);
                if (candidate.hit && (!event.hit || candidate.time < event.time))
                {
                    event = candidate; event.a = a; event.b = b;
                    if (event.time == 0) break;
                }
            }
        if (!event.hit)
        { frame_detail::advance(proxies, remaining); elapsed = seconds; remaining = 0; break; }
        const double travel = remaining * event.time;
        frame_detail::advance(proxies, travel); elapsed += travel; remaining -= travel;
        // Stop only the unresolved component at its last proven safe time.
        // Other bodies retain their full frame; a later arrival at a blocked
        // component is conservatively stopped too, without invented work.
        if (event.barrier)
        {
            out.exhausted = true;
            proxies[event.a].blocked = proxies[event.b].blocked = true;
            bool allBlocked = true;
            for (const auto &p : proxies)
            {
                if (!p.hull.points.empty() && !p.blocked) { allBlocked = false; break; }
            }
            if (allBlocked)
            {
                remaining = 0;
                elapsed = seconds;
                break;
            }
            continue;
        }
        if (events >= limits.maxEvents)
        {
            // Preserve momentum: advance proxies with their resolved velocities without blocking
            frame_detail::advance(proxies, remaining);
            elapsed = seconds;
            remaining = 0;
            break;
        }
        ++events;
        auto &a = proxies[event.a]; auto &b = proxies[event.b];
        auto r = frame_detail::arcadeResponse(bodies[event.a], bodies[event.b], a, b,
                                               event.contact, event.response);
        const bool arcadeContact = bodies[event.a].contactSpeedLimit > 0 ||
                                   bodies[event.b].contactSpeedLimit > 0;
        const double massBeforeA=a.sweep.mass,massBeforeB=b.sweep.mass;
        double massAfterA=-1,massAfterB=-1;
        std::function<void(const Response&)> applyTransferredImpulse;
        double paidA = 0, paidB = 0;
        const auto &bodyA = bodies[event.a], &bodyB = bodies[event.b];
        const double ya = bodyA.yStart + (bodyA.yEnd - bodyA.yStart) * (elapsed / seconds);
        const double yb = bodyB.yStart + (bodyB.yEnd - bodyB.yStart) * (elapsed / seconds);
        const double height = (std::max(ya - bodyA.height * .5, yb - bodyB.height * .5) +
                               std::min(ya + bodyA.height * .5, yb + bodyB.height * .5)) * .5;
        auto &passes = fracturePasses[event.a * bodies.size() + event.b];
        // An arcade ram owns a local indentation, not a full-section fracture.
        // Its admitted residual work is published through ApplyHullImpact.
        if (!arcadeContact && fracture && r.energyLost > 0 && passes < limits.fracturePasses)
        {
            ++passes;
            const auto commit = fracture({event.a, event.b, a.pose, b.pose, event.contact,
                                           height, elapsed, remaining, r,a.velocity,b.velocity,a.angular,b.angular});
            if (commit.complete && std::isfinite(commit.workA) && std::isfinite(commit.workB) &&
                commit.workA >= 0 && commit.workB >= 0 &&
                commit.workA + commit.workB <= r.energyLost && (commit.replaceA || commit.replaceB) &&
                (!commit.replaceA || commit.materialA) && (!commit.replaceB || commit.materialB))
            {
                if (commit.replaceA) a.material = commit.materialA;
                if (commit.replaceB) b.material = commit.materialB;
                paidA = commit.workA; paidB = commit.workB;
                massAfterA=commit.massA;massAfterB=commit.massB;applyTransferredImpulse=commit.applyTransferredImpulse;
                r = limitWork(r, paidA + paidB);
                r.energyLostA = paidA; r.energyLostB = paidB;
                r.specificEnergyA = paidA / a.sweep.mass; r.specificEnergyB = paidB / b.sweep.mass;
                // The old witness no longer owns penetration correction. Its
                // replacement pieces are queried again at this same TOI.
                event.contact.penetration = 0;
            }
        }
        if (r.normalClosing > 0)
        {
            a.velocity += r.deltaVA; b.velocity += r.deltaVB;
            a.angular += r.deltaWA; b.angular += r.deltaWB;
            a.touched = b.touched = true;
            if (r.energyLost > 0)
            {
                std::size_t row = 0;
                while (row < out.impacts.size() &&
                       (out.impacts[row].a != event.a || out.impacts[row].b != event.b)) ++row;
                if (row == out.impacts.size())
                { out.impacts.push_back({}); greatestWork.push_back(-1); }
                auto &impact = out.impacts[row];
                if (r.energyLost > greatestWork[row])
                {
                    greatestWork[row] = r.energyLost;
                    impact.a = event.a; impact.b = event.b;
                    impact.point = event.contact.point; impact.normal = event.contact.normal;
                    impact.localPointA = detail::rotate(impact.point - a.pose.position, -a.pose.yaw);
                    impact.localPointB = detail::rotate(impact.point - b.pose.position, -b.pose.yaw);
                    impact.localNormalA = detail::rotate(impact.normal, -a.pose.yaw);
                    impact.localNormalB = detail::rotate(-impact.normal, -b.pose.yaw);
                    impact.height = height;
                }
                impact.normalClosing = std::max(impact.normalClosing, r.normalClosing);
                impact.normalImpulse += std::max(0.0, -dot(r.deltaVA, event.contact.normal) * a.sweep.mass);
                impact.energyLostA += r.energyLostA; impact.energyLostB += r.energyLostB;
                impact.physicalPaidSpecificA += paidA/massBeforeA; impact.physicalPaidSpecificB += paidB/massBeforeB;
                impact.specificEnergyA += r.specificEnergyA;
                impact.specificEnergyB += r.specificEnergyB;
            }
        }
        if(applyTransferredImpulse)applyTransferredImpulse(r);
        const auto refreshMass=[](frame_detail::Proxy&p,double mass){
            if(mass<0||!std::isfinite(mass))return;
            p.hull.inertia*=mass/p.sweep.mass;p.sweep.mass=mass;
        };
        refreshMass(a,massAfterA);refreshMass(b,massAfterB);
        if (event.contact.penetration > frame_detail::tolerance(a, b))
            frame_detail::project(a, b, event.contact, frame_detail::tolerance(a, b) * 4);
    }
    if (remaining > 0)
    {
        out.exhausted = true;
        // A defensive iteration stop has not queried the remaining sweep.
        // Keep its last safe poses rather than tunnel through later contacts.
        for (auto &p : proxies) p.blocked = true;
        elapsed = seconds;
        remaining = 0;
    }
    // Projection changes positions only. It cannot produce impact work. The
    // extra margin stops initial/crowded overlaps from consuming endless TOIs.
    bool overlap = false;
    for (std::size_t pass = 0; pass <= limits.positionIterations; ++pass)
    {
        overlap = false;
        for (std::size_t i = 0; i < proxies.size(); ++i)
            for (std::size_t j = i + 1; j < proxies.size(); ++j)
            {
                auto &a = proxies[i]; auto &b = proxies[j]; double lo, hi;
                if (a.hull.points.empty() || b.hull.points.empty() ||
                    !frame_detail::verticalInterval(bodies[i], bodies[j], elapsed, 0, seconds, lo, hi)) continue;
                if (!detail::sweptRadiusOverlap(b.pose.position - a.pose.position, {},
                                                a.hull.radius, b.hull.radius)) continue;
                frame_detail::predict(a, 0); frame_detail::predict(b, 0);
                const auto q = frame_detail::nextPair(bodies[i], bodies[j], a, b, seconds, 0, seconds, limits).contact;
                const double tol = frame_detail::tolerance(a, b);
                if (!q.hit || !(q.separation < -tol)) continue;
                overlap = true;
                if (pass < limits.positionIterations)
                    frame_detail::project(a, b, {true, 0, {}, q.normal, -q.separation, false, q.separation}, tol * 4);
            }
        if (!overlap) break;
    }
    out.exhausted = out.exhausted || overlap;
    for (std::size_t i = 0; i < proxies.size(); ++i)
    {
        const auto &p = proxies[i];
        if (p.hull.points.empty()) continue;
        auto &motion = out.motions[i];
        motion.touched = p.touched || (p.blocked &&
            (p.pose.position.x != bodies[i].body.end.position.x ||
             p.pose.position.z != bodies[i].body.end.position.z || p.pose.yaw != bodies[i].body.end.yaw));
        if (motion.touched)
        {
            motion.finalPose = p.pose;
            motion.deltaV = p.velocity - p.initialVelocity;
            motion.deltaW = p.angular - p.initialAngular;
        }
    }
    return out;
}
} // namespace storm::ship::contact
