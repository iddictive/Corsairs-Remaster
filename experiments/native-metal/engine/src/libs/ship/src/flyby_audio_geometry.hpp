#pragma once

#include <algorithm>
#include <cmath>

namespace storm::ship::audio
{
// Audio only: a render/update step can carry an emitter completely across the
// listening area while both sampled endpoints are outside it. Return the nearest
// point on the actual swept segment, never on the unbounded line.
template<class Vec>
bool sweptFlyby(const Vec &from, const Vec &to, const Vec &listener, float radius,
                Vec &nearest, Vec &direction)
{
    if (!(radius > 0.f) || !std::isfinite(radius))
        return false;
    const double dx = double(to.x)-from.x, dy = double(to.y)-from.y, dz = double(to.z)-from.z;
    const double squared = dx*dx + dy*dy + dz*dz;
    if (!(squared > 1e-10) || !std::isfinite(squared))
        return false;
    const double lx = double(listener.x)-from.x, ly = double(listener.y)-from.y, lz = double(listener.z)-from.z;
    const double u = std::clamp((lx*dx + ly*dy + lz*dz) / squared, 0., 1.);
    const double ex = u*dx-lx, ey = u*dy-ly, ez = u*dz-lz;
    if (!(ex*ex + ey*ey + ez*ez <= double(radius)*radius))
        return false;
    const double invLength = 1. / std::sqrt(squared);
    nearest.x = float(from.x + u*dx); nearest.y = float(from.y + u*dy); nearest.z = float(from.z + u*dz);
    direction.x = float(dx*invLength); direction.y = float(dy*invLength); direction.z = float(dz*invLength);
    return true;
}
}
