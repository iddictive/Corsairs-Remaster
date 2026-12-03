#pragma once

#include <algorithm>
#include <cmath>

// Blast-generated surface wave train (initial cavity + dispersive radial wave packet);
// both the sea mesh and ship buoyancy sample this clock.
struct SeaNuclearWave
{
    static constexpr float speed = 28.f, width = 76.f, radius = 680.f;
    static constexpr float maxHeight = 14.f;
    static constexpr unsigned maxActiveWaves = 128;
    static constexpr float retirementTime = 2.5f;
    float x = 0.f, z = 0.f, age = 0.f, amplitude = 0.f;
    bool active = false;
    float lengthScale = 1.f;
    float normalizedAmplitude = 0.f;
    float retirementRemaining = 0.f;
    bool retiring = false;
    float front = 0.f, sampleWidth = width, innerSquared = 0.f, outerSquared = width * width;
    float phaseSin = 0.f, phaseCos = 1.f;
    float craterAmplitude = 0.f, craterRadius = width;

    float Front() const { return front; }
    float Lifetime() const { return radius * std::sqrt(lengthScale) / speed; }
    void Advance(float seconds)
    {
        if (!active || !(seconds > 0.f) || !std::isfinite(seconds)) return;
        age += seconds;
        const float lifetime = Lifetime();
        if (age >= lifetime) { active = false; amplitude = craterAmplitude = normalizedAmplitude = 0.f; return; }
        const float scaleRoot = std::sqrt(lengthScale);
        sampleWidth = width * lengthScale;
        front = age * speed * scaleRoot;
        craterRadius = sampleWidth * .85f;

        const auto smooth = [](float t) {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        };

        // Initial cavity forms immediately on impact and rebounds within ~1.6s.
        const float craterRise = smooth(age / .12f);
        const float craterDecay = std::exp(-age / (.55f * scaleRoot));
        craterAmplitude = maxHeight * std::sqrt(scaleRoot) * .85f * craterRise * craterDecay;

        // Wave train envelope: rises immediately at the crater rim (no 10s delay),
        // then attenuates radially with dispersion and smoothly retires at lifetime end.
        const float effectiveRadius = radius * scaleRoot;
        const float progress = std::clamp(front / std::max(1.f, effectiveRadius), 0.f, 1.f);
        const float radialDecay = 1.f / (1.f + .65f * progress + 1.4f * progress * progress);
        const float tailFade = smooth((lifetime - age) / (lifetime * .35f));
        normalizedAmplitude = smooth(age / .18f) * radialDecay * tailFade;
        if (retiring) {
            retirementRemaining = std::max(0.f, retirementRemaining - seconds);
            if (retirementRemaining <= 0.f) { active = false; amplitude = craterAmplitude = normalizedAmplitude = 0.f; return; }
            const float retireFade = smooth(retirementRemaining / retirementTime);
            normalizedAmplitude *= retireFade;
            craterAmplitude *= retireFade;
        }
        amplitude = maxHeight * std::sqrt(scaleRoot) * normalizedAmplitude;

        // Bound the active radial annulus; keep inner = 0 while the central cavity is active.
        const float trainLength = sampleWidth * 2.55f;
        const float leadMargin = sampleWidth * .76f;
        const float inner = craterAmplitude > .05f ? 0.f : std::max(0.f, front - trainLength);
        const float outer = std::max(craterRadius, front + leadMargin);
        innerSquared = inner * inner;
        outerSquared = outer * outer;

        const float phase = age * .14f + x * .037f + z * .053f;
        phaseSin = std::sin(phase);
        phaseCos = std::cos(phase);
    }
};

struct SeaNuclearWaveSample
{
    float height = 0.f, slopeX = 0.f, slopeZ = 0.f, foam = 0.f, load = 0.f;
};

inline SeaNuclearWaveSample EvaluateSeaNuclearWave(const SeaNuclearWave &wave, float x, float z)
{
    if (!wave.active || (wave.amplitude <= 0.f && wave.craterAmplitude <= 0.f)) return {};
    const float dx = x - wave.x, dz = z - wave.z;
    const float squared = dx * dx + dz * dz;
    if (squared >= wave.outerSquared || (wave.innerSquared > 0.f && squared <= wave.innerSquared)) return {};

    const float width = wave.sampleWidth;
    const float front = wave.Front();
    const float distance = std::sqrt(squared);
    const float nx = distance > .001f ? dx / distance : 1.f;
    const float nz = distance > .001f ? dz / distance : 0.f;

    // Subtle per-blast azimuthal irregularity instead of a fixed 3-petal pattern.
    const float cos2 = nx * nx - nz * nz, sin2 = 2.f * nx * nz;
    const float cos3 = nx * (nx * nx - 3.f * nz * nz);
    const float sin3 = nz * (3.f * nx * nx - nz * nz);
    const float lobe = .45f * (cos2 * wave.phaseCos - sin2 * wave.phaseSin) +
                       .55f * (cos3 * wave.phaseSin + sin3 * wave.phaseCos);
    const float lobeDerivative = -.9f * (sin2 * wave.phaseCos + cos2 * wave.phaseSin) +
                                 1.65f * (-sin3 * wave.phaseSin + cos3 * wave.phaseCos);

    float height = 0.f;
    float radialSlope = 0.f;
    float angularSlope = 0.f;
    float foam = 0.f;
    float load = 0.f;

    // 1. Central blast cavity (immediate depression + boiling foam at ground zero)
    if (wave.craterAmplitude > .01f && distance < wave.craterRadius) {
        const float q = distance / std::max(1.f, wave.craterRadius);
        const float rim = 1.f - q * q;
        const float cavity = rim * rim;
        height -= wave.craterAmplitude * cavity;
        if (distance > .001f) {
            const float dCavity = -4.f * q * rim / std::max(1.f, wave.craterRadius);
            radialSlope -= wave.craterAmplitude * dCavity;
        }
        foam = std::max(foam, (wave.craterAmplitude / SeaNuclearWave::maxHeight) * cavity * .9f);
    }

    // 2. Dispersive radial wave packet: leading crest + trailing shorter crests & troughs
    if (wave.amplitude > .01f) {
        const float warp = .06f * lobe;
        const float warpedDist = distance - width * warp;
        const float u = (front - warpedDist) / width; // u=0 at front, u>0 behind front
        if (u > -.68f && u < 2.45f) {
            // Smooth compact packet window over [-0.68, 2.45]
            const float center = .885f, halfSpan = 1.565f;
            const float q = (u - center) / halfSpan;
            const float p = std::max(0.f, 1.f - q * q);
            const float env = p * p;
            const float dEnvDu = -4.f * q * p / halfSpan;

            // Dispersive chirp: leading crest is longest, trailing crests compress and decay
            const float w = std::max(0.f, u);
            const float smoothW = w > 0.f ? (w * w) / (w + .2f) : 0.f;
            const float dSmoothW = w > 0.f ? (w * (w + .4f)) / ((w + .2f) * (w + .2f)) : 0.f;
            const float phi = 4.9f * (u + .26f * smoothW * smoothW) - .35f;
            const float dPhiDu = 4.9f * (1.f + .52f * smoothW * dSmoothW);
            const float decay = std::exp(-.65f * smoothW);
            const float dDecayDu = -.65f * dSmoothW * decay;

            const float c = std::cos(phi), s = std::sin(phi);
            const float shape = env * decay * c;
            const float dShapeDu = (dEnvDu * decay + env * dDecayDu) * c - env * decay * s * dPhiDu;

            const float sector = .86f + .14f * lobe;
            height += wave.amplitude * sector * shape;

            // du/dr = -1/width, du/dtheta = warp_theta
            const float dShapeDr = -dShapeDu / width;
            radialSlope += wave.amplitude * sector * dShapeDr;
            if (distance > .001f) {
                const float dSectorDTheta = .14f * lobeDerivative;
                const float dUDTheta = -.06f * lobeDerivative;
                angularSlope += wave.amplitude * (dSectorDTheta * shape + sector * dShapeDu * dUDTheta) / distance;
            }

            load = wave.normalizedAmplitude * sector * std::max(0.f, shape);
            const float crest = std::clamp((shape - .38f) / .52f, 0.f, 1.f);
            if (crest > 0.f) {
                const float broken = std::clamp(.65f + .35f * (sin3 * wave.phaseCos - cos3 * wave.phaseSin), 0.f, 1.f);
                foam = std::max(foam, wave.normalizedAmplitude * sector * crest * crest * (3.f - 2.f * crest) * broken);
            }
        }
    }

    return {height, radialSlope * nx - angularSlope * nz,
            radialSlope * nz + angularSlope * nx, foam, load};
}
