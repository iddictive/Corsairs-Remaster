#pragma once
#include <cmath>
// Render-only CDLOD vertex collapse. Evaluate the existing wave sampler AFTER
// this operation: height, horizontal displacement, normal and UV then converge
// together. Scalar WaveXZ used by ship buoyancy/collision is never modified.
inline void SeaMorphGrid(float& x, float& z, float cameraX, float cameraRelY, float cameraZ,
                         int level, float gridStep, float lodScale, float* effectiveStep = nullptr)
{
    if (!(gridStep > 0.f) || !(lodScale > 0.f)) {
        if (effectiveStep) *effectiveStep = 0.f;
        return;
    }
    const double gStep = double(gridStep);
    const double lScale = double(lodScale);
    const double invSqrtLod = 1.0 / std::sqrt(lScale);
    const double camX = double(cameraX);
    const double camZ = double(cameraZ);
    const double dy2 = double(cameraRelY) * double(cameraRelY);
    double px = double(x);
    double pz = double(z);
    double effStep = gStep * std::ldexp(1.0, level);
    for (int l = level; l < 20; ++l) {
        const double next = std::ldexp(1.0, l + 1);
        const double end = next * invSqrtLod;
        const double morphEnd = end * 0.98;
        const double dx = px - camX, dz = pz - camZ;
        const double distanceSquared = dx * dx + dy2 + dz * dz;
        // Widen morph band across half the octave with C^1 smoothstep and finish
        // strictly inside the quadtree boundary so slope creases never ring the water.
        const double transitionStart = end * 0.50;
        double weight;
        if (distanceSquared <= transitionStart * transitionStart) break;
        if (distanceSquared >= morphEnd * morphEnd) weight = 1.0;
        else {
            const double t = (std::sqrt(distanceSquared) - transitionStart) /
                             (morphEnd - transitionStart);
            weight = t * t * (3.0 - 2.0 * t);
        }
        const double step = gStep * next;
        effStep = step * (0.5 + 0.5 * weight);
        // Round to the fine lattice first to avoid floating-point noise causing
        // an exactly even coarse vertex to collapse into the preceding cell.
        const double fineStep = step * 0.5;
        const double targetX = std::floor(std::round(px / fineStep) * 0.5) * step;
        const double targetZ = std::floor(std::round(pz / fineStep) * 0.5) * step;
        px += (targetX - px) * weight;
        pz += (targetZ - pz) * weight;
        if (weight < 1.0) break;
    }
    x = float(px);
    z = float(pz);
    if (effectiveStep) *effectiveStep = float(effStep);
}
