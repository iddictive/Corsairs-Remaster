#pragma once
#include <cmath>

// Both the mesh and foam ribbons must attenuate the same short wavelengths.
// The ribbon samples continuous positions, not the mesh's collapsed vertices.
inline double SeaMorphWeight(double fraction)
{
    if (fraction <= .50) return 0.;
    if (fraction >= .98) return 1.;
    const double t = (fraction - .50) / .48;
    return t*t*(3. - 2.*t);
}

inline float SeaSurfaceStep(float distanceSquared, float gridStep, float lodScale)
{
    if (!(gridStep > 0.f && lodScale > 0.f && distanceSquared >= 0.f)) return 0.f;
    const double scaled = std::sqrt(double(distanceSquared) * lodScale);
    if (scaled <= 16.) return 16.f * gridStep; // minimum mesh LOD 4
    int exponent;
    const double fraction = std::frexp(scaled, &exponent);
    return float(std::ldexp(double(gridStep), exponent-1) * (1. + SeaMorphWeight(fraction)));
}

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
        const double dx = px - camX, dz = pz - camZ;
        const double distanceSquared = dx * dx + dy2 + dz * dz;
        // Widen morph band across half the octave with C^1 smoothstep and finish
        // strictly inside the quadtree boundary so slope creases never ring the water.
        const double transitionStart = end * 0.50;
        if (distanceSquared <= transitionStart * transitionStart) break;
        const double weight = SeaMorphWeight(std::sqrt(distanceSquared) / end);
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
