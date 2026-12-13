#pragma once

#include "../../sea/include/sea_foam_mesh.hpp"
#include <cmath>

namespace ship_track_surface
{
struct Edge
{
    struct Point { float x,z; };
    Point left, right;
};

struct Contact
{
    float u, v; // across the ribbon, then along the station interval
    float x, y, z, turbulence;
};

inline float contactLift(float range)
{
    // Only a depth precision allowance, not a wave-height approximation.
    return std::clamp(range*2.e-5f, .002f, .02f);
}

// Intersect each water triangle with the two triangles of a ribbon interval.
// The clipped polygon never spans a water edge, so even its interior is on
// the rendered surface. The atlas phase still belongs to the emitted rows.
template<class Emit>
void projectStrip(const SeaFoamMesh &mesh, Edge near, Edge far, Emit emit)
{
    const auto project = [&](Edge::Point a, Edge::Point b, Edge::Point c, bool reverse) {
        const float ux = b.x-a.x, uz = b.z-a.z, vx = c.x-a.x, vz = c.z-a.z;
        const float det = ux*vz-uz*vx;
        if (std::abs(det) < 1.e-7f) return;
        const float inv = 1.f/det;
        const auto toLocal = [&](const SeaFoamMesh::Vertex &p) {
            const float x = p.x-a.x, z = p.z-a.z;
            return Contact{(x*vz-z*vx)*inv, (z*ux-x*uz)*inv, p.px, p.y, p.pz, p.turbulence};
        };
        const SeaFoamMesh::Bounds bounds{std::min({a.x,b.x,c.x}),std::min({a.z,b.z,c.z}),
                                         std::max({a.x,b.x,c.x}),std::max({a.z,b.z,c.z})};
        mesh.query(bounds, [&](const auto &p, const auto &q, const auto &r) {
            // A diagonal ribbon can have a large axis-aligned bounding box.
            // Reject triangles outside its barycentric triangle before clipping.
            const auto vCoord = [&](const auto &v) { return ((v.z-a.z)*ux-(v.x-a.x)*uz)*inv; };
            const float vp = vCoord(p), vq = vCoord(q), vr = vCoord(r);
            if (std::max({vp,vq,vr}) < 0.f || std::min({vp,vq,vr}) > 1.f) return;
            const auto uCoord = [&](const auto &v) { return ((v.x-a.x)*vz-(v.z-a.z)*vx)*inv; };
            const float up = uCoord(p), uq = uCoord(q), ur = uCoord(r);
            if (std::max({up,uq,ur}) < 0.f || std::min({up,uq,ur}) > 1.f) return;
            if (std::min({up+vp,uq+vq,ur+vr}) > 1.f) return;
            Contact polygon[2][6];
            auto *in = polygon[0], *out = polygon[1];
            in[0] = toLocal(p); in[1] = toLocal(q); in[2] = toLocal(r);
            unsigned count = 3;
            const auto clip = [&](auto distance) {
                unsigned n = 0;
                auto prev = in[count-1];
                float d = distance(prev);
                for (unsigned i = 0; i < count; ++i)
                {
                    const auto &cur = in[i];
                    const float e = distance(cur);
                    if ((d < 0.f && e > 0.f) || (d > 0.f && e < 0.f))
                    {
                        const float t = d/(d-e);
                        auto mix = [=](float x, float y) { return x + (y-x)*t; };
                        out[n++] = {mix(prev.u,cur.u), mix(prev.v,cur.v), mix(prev.x,cur.x),
                                    mix(prev.y,cur.y), mix(prev.z,cur.z), mix(prev.turbulence,cur.turbulence)};
                    }
                    if (e >= 0.f) out[n++] = cur;
                    prev = cur;
                    d = e;
                }
                std::swap(in,out);
                count = n;
                return count >= 3;
            };
            if (!clip([](Contact p){return p.v;}) || !clip([](Contact p){return p.u;}) ||
                !clip([](Contact p){return 1.f-p.u-p.v;})) return;
            if (reverse)
                for (unsigned i = 0; i < count; ++i)
                {
                    in[i].u = 1.f-in[i].u;
                    in[i].v = 1.f-in[i].v;
                }
            emit(in,count);
        });
    };
    project(near.left,near.right,far.left,false);
    project(far.right,far.left,near.right,true);
}
} // namespace ship_track_surface
