#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// Three non-commensurate directional deep-water JONSWAP FFT wave bands.
// CPU buoyancy, vertex mesh displacement, and GPU pixel normals/foam all
// share the exact same Lagrangian displacement & Jacobian breaking grids.
class SeaSpectrum
{
  public:
    static constexpr uint32_t N = 128;
    static constexpr uint32_t MASK = N - 1;
    static constexpr uint32_t CELLS = N * N;
    static constexpr uint32_t BAND_COUNT = 3;
    static constexpr float TAU = 6.28318530718f;
    static constexpr float GRAVITY = 9.81f;

    struct BandConfig
    {
        float span;        // world tile span in metres (non-commensurate ratios)
        float minLength;   // shortest included wavelength (m)
        float maxLength;   // longest included wavelength (m)
        float peakLength;  // JONSWAP peak wavelength (m)
        float chop;        // horizontal Lagrangian chop gain
        float breaking;    // -div(D) threshold for crest breaking
        float life;        // persistent foam exponential decay time (s)
        float dirPower;    // directional alignment exponent along wind
        float crossWeight; // oblique crossing swell weight (breaks corduroy lines)
        uint32_t seed;
    };

    struct Mode
    {
        uint32_t p, n;
        float omega;
        float cx, cz, ck;
        float apr, api, anr, ani;
    };

    struct BandState
    {
        BandConfig cfg{};
        std::vector<Mode> modes;
        std::vector<float> field;     // CELLS * 4: [H, Dx, Dz, white]
        std::vector<float> slopes;    // CELLS * 2: [slopeAlong, slopeAcross]
        std::vector<float> white;     // CELLS: persistent breaking foam 0..1
        std::vector<uint16_t> gpuTex; // CELLS * 4: RGBA16F [slopeU, slopeV, H, foam]
        float rmsScale = 0.f;
        float invSpan = 0.f;
        float sigmaC = 1.f; // unit-RMS convergence std dev for dimensionless Z-score breaking
    };

    struct SampleResult
    {
        float height = 0.f;
        float dxWorld = 0.f;
        float dzWorld = 0.f;
        float nxWorld = 0.f;
        float nyWorld = 1.f;
        float nzWorld = 0.f;
        float foam = 0.f;
    };

    SeaSpectrum()
    {
        initTables();
        // Prime/irrational world spans eliminate visible tiling from 1m to horizon.
        // Steepness-bounded directional JONSWAP bands produce broad rolling ocean
        // walls with crisp wind chop instead of spiky isotropic cones.
        constexpr BandConfig configs[BAND_COUNT] = {
            // Band 0: Long coherent ocean swell (retains post-storm dead swell energy)
            {317.0f, 52.0f, 317.0f, 152.0f, 0.50f, 0.34f, 7.5f, 10.5f, 0.08f, 0x51a7c311u},
            // Band 1: Primary wind-driven sea waves
            {97.3f, 14.0f, 64.0f, 38.0f, 0.58f, 0.30f, 4.6f, 5.5f, 0.14f, 0x8b4e92a7u},
            // Band 2: Short wind chop and crisp breaking whitecap crests
            {19.7f, 1.45f, 15.5f, 6.2f, 0.52f, 0.24f, 2.8f, 3.2f, 0.18f, 0xc9d35f0bu},
        };
        for (uint32_t b = 0; b < BAND_COUNT; ++b)
            initBand(bands[b], configs[b]);
    }

    void resetFoam()
    {
        for (auto &band : bands)
            std::fill(band.white.begin(), band.white.end(), 0.f);
    }

    // Compute physically continuous Beaufort-calibrated RMS scales for all 3 bands.
    void configureState(float liveWind, float seaWind, float storm, float swellEnergy, float maxSeaHeight)
    {
        const float wLive = std::clamp(liveWind, 0.f, 36.f);
        const float wSea = std::clamp(seaWind, 0.f, 36.f);
        const float st = std::clamp(storm, 0.f, 1.f);
        const float sw = std::clamp(swellEnergy, 0.f, 1.f);

        const float wSwell = std::max(wSea, sw * 21.0f) + st * 8.0f;
        const float wMid = wSea + st * 6.0f;
        const float wShort = std::max(wLive, wSea * 0.85f) + st * 4.5f;

        // Michel steepness-safe caps: long rolling swell carries storm height while
        // Band 1 & 2 stay below H/L breaking fold limit so crests never turn spiky.
        float r0 = std::min(2.05f, 0.020f + 0.0040f * std::pow(wSwell, 1.80f));
        float r1 = std::min(0.76f, 0.016f + 0.0028f * std::pow(wMid, 1.66f));
        float r2 = std::min(0.19f, 0.010f + 0.0020f * std::pow(wShort, 1.38f));

        // Respect shallow-water/harbor/location max wave height cap smoothly.
        const float totalRms = std::sqrt(r0 * r0 + r1 * r1 + r2 * r2);
        const float estSpan = totalRms * 4.6f; // ~peak-to-trough significant span
        const float allowedSpan = (maxSeaHeight < 100.f) ? std::max(0.05f, maxSeaHeight * 0.30f) : 100.f;
        float capRatio = 1.f;
        if (estSpan > allowedSpan && estSpan > 1e-4f) {
            capRatio = allowedSpan / estSpan;
            r0 *= capRatio;
            r1 *= capRatio;
            r2 *= capRatio;
        }

        bands[0].rmsScale = r0;
        bands[1].rmsScale = r1;
        bands[2].rmsScale = r2;
        activeTotalRms = std::sqrt(r0 * r0 + r1 * r1 + r2 * r2);
        activeWaveRange = std::max(0.05f, activeTotalRms * 4.6f);

        // Whitecaps begin naturally around Beaufort 4 (~7 m/s) and scale smoothly
        // via dimensionless breaking Z-score: crisp scattered caps in trade winds,
        // roaring whitecap ridges + wispy trails in storms without blanketing troughs.
        const float foamDriver = std::max(wLive, wSea * 0.9f) + st * 7.5f;
        const float t = std::clamp((foamDriver - 6.8f) / 19.5f, 0.f, 1.f);
        activeWhitecapGain = t * t * (3.f - 2.f * t) * std::clamp(capRatio * 1.4f, 0.15f, 1.f);
        activeStorm = st;
        activeChopScale = std::clamp(0.46f + 0.54f * std::clamp(activeWaveRange / 2.2f, 0.f, 1.f), 0.40f, 1.0f);
    }

    // Update a single band (safe to invoke in parallel for b = 0, 1, 2).
    void updateBand(uint32_t bandIndex, double timeSec, float dt)
    {
        auto &band = bands[bandIndex];
        float *__restrict a = band.field.data();
        std::memset(a, 0, CELLS * 4 * sizeof(float));

        const float scale = band.rmsScale;
        const float chopMul = activeChopScale;
        const auto &modes = band.modes;
        const size_t modeCount = modes.size();
        for (size_t q = 0; q < modeCount; ++q) {
            const Mode &m = modes[q];
            const float angle = static_cast<float>(std::fmod(timeSec * double(m.omega), double(TAU)));
            const float c = std::cos(angle) * scale;
            const float s = std::sin(angle) * scale;
            const float hr = (m.apr + m.anr) * c + (m.api + m.ani) * s;
            const float hi = (m.api - m.ani) * c + (m.anr - m.apr) * s;
            const float cx = m.cx * chopMul;
            const float cz = m.cz * chopMul;
            const float ck = m.ck * chopMul;
            const uint32_t p = m.p;
            const uint32_t n = m.n;
            // Pack H + i*Dx and Dz + i*C where C = -div(D). Each is Hermitian.
            a[p]     = hr * (1.f - cx);
            a[p + 1] = hi * (1.f - cx);
            a[n]     = hr * (1.f + cx);
            a[n + 1] = -hi * (1.f + cx);
            a[p + 2] = -hi * (cz + ck);
            a[p + 3] = hr * (cz + ck);
            a[n + 2] = -hi * (cz - ck);
            a[n + 3] = -hr * (cz - ck);
        }

        inverseFFT(a, 4, N * 4);
        inverseFFT(a, N * 4, 4);

        const float safeDt = std::clamp(dt, 0.f, 0.25f);
        const float decay = safeDt > 0.f ? std::exp(-safeDt / band.cfg.life) : 1.f;
        // Dimensionless Z-score breaking threshold: C / (scale * chopMul * sigmaC) ~ N(0, 1).
        // Band 0 breaks primarily on steep big swells/storms; Band 1 & 2 drive trade-wind whitecaps.
        const float bandBias = (bandIndex == 0) ? (0.46f - 0.34f * activeStorm)
                             : ((bandIndex == 1) ? 0.08f : -0.06f);
        const float zThresh = 2.48f - 1.05f * activeWhitecapGain + bandBias;
        const float invSigma = 1.f / std::max(scale * chopMul * band.sigmaC, 1e-4f);
        const float gain = 0.92f * std::clamp(activeWhitecapGain * 2.6f, 0.f, 1.f);
        float *__restrict white = band.white.data();
        for (uint32_t i = 0; i < CELLS; ++i) {
            const uint32_t k = i * 4 + 3;
            const float z = a[k] * invSigma;
            const float live = (activeWhitecapGain > 0.005f) ? std::clamp((z - zThresh) * gain, 0.f, 1.f) : 0.f;
            const float w = std::max(white[i] * decay, live);
            white[i] = w;
            a[k] = w;
        }

        // Compute exact Lagrangian-corrected surface slopes and pack RGBA16F GPU texture.
        const float inv2Step = 0.5f * float(N) * band.invSpan;
        float *__restrict slopes = band.slopes.data();
        uint16_t *__restrict tex = band.gpuTex.data();
        for (uint32_t iz = 0; iz < N; ++iz) {
            const uint32_t zm = ((iz + N - 1) & MASK) * N;
            const uint32_t z0 = iz * N;
            const uint32_t zp = ((iz + 1) & MASK) * N;
            for (uint32_t ix = 0; ix < N; ++ix) {
                const uint32_t xm = (ix + N - 1) & MASK;
                const uint32_t xp = (ix + 1) & MASK;
                const uint32_t idx = z0 + ix;
                const uint32_t ixm = (z0 + xm) * 4;
                const uint32_t ixp = (z0 + xp) * 4;
                const uint32_t izm = (zm + ix) * 4;
                const uint32_t izp = (zp + ix) * 4;

                const float dH_du = (a[ixp] - a[ixm]) * inv2Step;
                const float dH_dv = (a[izp] - a[izm]) * inv2Step;
                const float dDx_du = (a[ixp + 1] - a[ixm + 1]) * inv2Step;
                const float dDz_dv = (a[izp + 2] - a[izm + 2]) * inv2Step;
                const float su = dH_du / std::max(0.28f, 1.f + dDx_du);
                const float sv = dH_dv / std::max(0.28f, 1.f + dDz_dv);

                slopes[idx * 2] = su;
                slopes[idx * 2 + 1] = sv;

                const uint32_t tIdx = idx * 4;
                tex[tIdx + 0] = floatToHalf(su);
                tex[tIdx + 1] = floatToHalf(sv);
                tex[tIdx + 2] = floatToHalf(a[idx * 4]);
                tex[tIdx + 3] = floatToHalf(a[idx * 4 + 3]);
            }
        }
    }

    // Pack all 3 slices contiguously for upload to MTLTextureType2DArray.
    void packGpuArray(std::vector<uint16_t> &out) const
    {
        out.resize(BAND_COUNT * CELLS * 4);
        for (uint32_t b = 0; b < BAND_COUNT; ++b)
            std::memcpy(out.data() + b * CELLS * 4, bands[b].gpuTex.data(), CELLS * 4 * sizeof(uint16_t));
    }

    void fillShaderBandParams(float out[BAND_COUNT][4]) const
    {
        for (uint32_t b = 0; b < BAND_COUNT; ++b) {
            out[b][0] = bands[b].invSpan;
            out[b][1] = bands[b].cfg.span;
            out[b][2] = bands[b].rmsScale;
            out[b][3] = (b == 0) ? 1.f : activeWaveRange;
        }
    }

    float waveRange() const { return activeWaveRange; }
    float totalRms() const { return activeTotalRms; }

    // Evaluate ocean mesh vertex at material world coordinates (x, z).
    // All 3 bands evaluate at the exact same material (u0, v0) as the GPU fragment
    // shader so vertex peaks, pixel slopes, and breaking whitecaps stay 100% locked.
    SampleResult sampleMesh(float x, float z, float windDirX, float windDirZ,
                            double rippleAlong, double rippleAcross, float effectiveStep) const
    {
        const float u0 = float(double(x) * double(windDirX) + double(z) * double(windDirZ) + rippleAlong);
        const float v0 = float(-double(x) * double(windDirZ) + double(z) * double(windDirX) + rippleAcross);

        float h = 0.f, dAlong = 0.f, dAcross = 0.f;
        float sAlong = 0.f, sAcross = 0.f, foam = 0.f;

        for (uint32_t b = 0; b < BAND_COUNT; ++b) {
            const auto &band = bands[b];
            const float fade = bandLodFade(band.cfg.peakLength, effectiveStep);
            if (fade <= 0.f) continue;
            float bh, bdx, bdz, bsu, bsv, bf;
            sampleBandBilinear(band, u0, v0, bh, bdx, bdz, bsu, bsv, bf);
            h += bh * fade;
            dAlong += bdx * fade;
            dAcross += bdz * fade;
            sAlong += bsu * fade;
            sAcross += bsv * fade;
            foam = std::max(foam, bf * fade);
        }

        SampleResult out;
        out.height = h;
        out.dxWorld = dAlong * windDirX - dAcross * windDirZ;
        out.dzWorld = dAlong * windDirZ + dAcross * windDirX;
        const float gx = sAlong * windDirX - sAcross * windDirZ;
        const float gz = sAlong * windDirZ + sAcross * windDirX;
        const float invLen = 1.f / std::sqrt(gx * gx + 1.f + gz * gz);
        out.nxWorld = -gx * invLen;
        out.nyWorld = invLen;
        out.nzWorld = -gz * invLen;
        out.foam = foam;
        return out;
    }

    // Exact buoyancy/gameplay query at fixed world (x, z) using 2-step Lagrangian inversion.
    void sampleWorld(float x, float z, float windDirX, float windDirZ,
                     double rippleAlong, double rippleAcross, float &outHeight,
                     float *outNx, float *outNy, float *outNz) const
    {
        const float u0 = float(double(x) * double(windDirX) + double(z) * double(windDirZ) + rippleAlong);
        const float v0 = float(-double(x) * double(windDirZ) + double(z) * double(windDirX) + rippleAcross);
        float u = u0, v = v0;

        for (int iter = 0; iter < 2; ++iter) {
            float dxSum = 0.f, dzSum = 0.f;
            for (uint32_t b = 0; b < BAND_COUNT; ++b) {
                float bh, bdx, bdz;
                sampleBandDisplacement(bands[b], u, v, bh, bdx, bdz);
                dxSum += bdx;
                dzSum += bdz;
            }
            u = u0 - dxSum;
            v = v0 - dzSum;
        }

        float h = 0.f, sAlong = 0.f, sAcross = 0.f;
        for (uint32_t b = 0; b < BAND_COUNT; ++b) {
            float bh, bdx, bdz, bsu, bsv, bf;
            sampleBandBilinear(bands[b], u, v, bh, bdx, bdz, bsu, bsv, bf);
            h += bh;
            sAlong += bsu;
            sAcross += bsv;
        }

        outHeight = h;
        if (outNx && outNy && outNz) {
            const float gx = sAlong * windDirX - sAcross * windDirZ;
            const float gz = sAlong * windDirZ + sAcross * windDirX;
            const float invLen = 1.f / std::sqrt(gx * gx + 1.f + gz * gz);
            *outNx = -gx * invLen;
            *outNy = invLen;
            *outNz = -gz * invLen;
        }
    }

  private:
    std::array<uint32_t, N> rev{};
    std::array<float, N * 2> twiddle{};
    std::array<BandState, BAND_COUNT> bands{};
    float activeTotalRms = 0.25f;
    float activeWaveRange = 1.2f;
    float activeWhitecapGain = 0.f;
    float activeStorm = 0.f;
    float activeChopScale = 1.f;

    static float smoothstep(float e0, float e1, float v)
    {
        const float t = std::clamp((v - e0) / std::max(e1 - e0, 1e-5f), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    static float bandLodFade(float peakLength, float effectiveStep)
    {
        if (effectiveStep <= 0.f) return 1.f;
        return 1.f - smoothstep(peakLength * 0.24f, peakLength * 0.72f, effectiveStep);
    }

    static uint16_t floatToHalf(float v)
    {
#if defined(__aarch64__) || defined(__ARM_FP16_FORMAT_IEEE)
        const __fp16 h = static_cast<__fp16>(std::clamp(v, -65000.f, 65000.f));
        uint16_t bits;
        std::memcpy(&bits, &h, sizeof(bits));
        return bits;
#else
        uint32_t f;
        std::memcpy(&f, &v, sizeof(f));
        const uint32_t sign = (f >> 16) & 0x8000u;
        const int32_t exp = int32_t((f >> 23) & 0xffu) - 127 + 15;
        const uint32_t mant = (f >> 13) & 0x03ffu;
        if (exp <= 0) return uint16_t(sign);
        if (exp >= 31) return uint16_t(sign | 0x7bffu);
        return uint16_t(sign | (uint32_t(exp) << 10) | mant);
#endif
    }

    void initTables()
    {
        for (uint32_t i = 0; i < N; ++i) {
            uint32_t r = 0;
            for (uint32_t k = 1; k < N; k <<= 1)
                r = (r << 1) | ((i & k) ? 1u : 0u);
            rev[i] = r;
            twiddle[i * 2] = std::cos(TAU * float(i) / float(N));
            twiddle[i * 2 + 1] = std::sin(TAU * float(i) / float(N));
        }
    }

    void initBand(BandState &band, const BandConfig &cfg)
    {
        band.cfg = cfg;
        band.invSpan = 1.f / cfg.span;
        band.field.assign(CELLS * 4, 0.f);
        band.slopes.assign(CELLS * 2, 0.f);
        band.white.assign(CELLS, 0.f);
        band.gpuTex.assign(CELLS * 4, 0);

        uint32_t rng = cfg.seed ? cfg.seed : 1u;
        auto nextRand = [&rng]() {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return std::clamp(float(rng >> 8) / 16777216.f, 1e-6f, 1.f - 1e-6f);
        };

        const float dk = TAU / cfg.span;
        const float wp = std::sqrt(GRAVITY * TAU / cfg.peakLength);
        auto directional = [&](float ux, float uz) {
            // Primary energy travels along +u (downwind), plus a subtle oblique
            // crossing lobe so crests break organically instead of lining up.
            const float along = std::max(0.f, ux * 0.965f - uz * 0.262f);
            const float cross = std::max(0.f, ux * 0.56f + uz * 0.828f);
            return std::pow(along, cfg.dirPower) + cfg.crossWeight * std::pow(cross, 4.0f) + 0.015f;
        };

        double variance = 0.0;
        band.modes.clear();
        band.modes.reserve(CELLS / 2);
        const int halfN = int(N / 2);
        for (int j = 0; j < halfN; ++j) {
            const int iStart = j ? (-halfN + 1) : 1;
            for (int i = iStart; i < halfN; ++i) {
                const float k = std::hypot(float(i), float(j)) * dk;
                const float wavelength = TAU / k;
                if (wavelength < cfg.minLength || wavelength > cfg.maxLength) continue;
                const float omega = std::sqrt(GRAVITY * k);
                const float sigma = (omega <= wp) ? 0.07f : 0.09f;
                const float r = std::exp(-0.5f * std::pow((omega - wp) / (sigma * wp), 2.f));
                const float jonswap = std::pow(omega, -5.f) * std::exp(-1.25f * std::pow(wp / omega, 4.f)) * std::pow(3.3f, r);
                const float taper = smoothstep(cfg.minLength, cfg.minLength * 1.38f, wavelength) *
                                    (1.f - smoothstep(cfg.maxLength * 0.76f, cfg.maxLength, wavelength));
                const float weight = (jonswap * 0.5f * omega) / (k * k) * taper;
                const float ux = (float(i) * dk) / k;
                const float uz = (float(j) * dk) / k;
                const float ap = std::sqrt(-std::log(1.f - nextRand()) * weight * directional(ux, uz));
                const float an = std::sqrt(-std::log(1.f - nextRand()) * weight * directional(-ux, -uz));
                const float pp = nextRand() * TAU;
                const float pn = nextRand() * TAU;
                variance += 2.0 * (double(ap) * ap + double(an) * an);

                Mode m{};
                m.p = (rev[uint32_t(i) & MASK] + rev[uint32_t(j)] * N) * 4;
                m.n = (rev[uint32_t(-i) & MASK] + rev[uint32_t(-j) & MASK] * N) * 4;
                m.omega = omega;
                m.cx = ux * cfg.chop;
                m.cz = uz * cfg.chop;
                m.ck = k * cfg.chop;
                m.apr = ap * std::cos(pp);
                m.api = ap * std::sin(pp);
                m.anr = an * std::cos(pn);
                m.ani = an * std::sin(pn);
                band.modes.push_back(m);
            }
        }
        // Normalize modes to unit RMS = 1.0 m so rmsScale directly controls physical wave height,
        // and precompute exact unit-RMS convergence standard deviation sigmaC for breaking Z-scores.
        const float norm = (variance > 1e-12) ? float(1.0 / std::sqrt(variance)) : 0.f;
        double convVar = 0.0;
        for (auto &m : band.modes) {
            m.apr *= norm;
            m.api *= norm;
            m.anr *= norm;
            m.ani *= norm;
            const double amp2 = double(m.apr) * m.apr + double(m.api) * m.api +
                                double(m.anr) * m.anr + double(m.ani) * m.ani;
            convVar += 2.0 * amp2 * double(m.ck) * double(m.ck);
        }
        band.sigmaC = (convVar > 1e-12) ? float(std::sqrt(convVar)) : 1.f;
    }

    void inverseFFT(float *__restrict a, uint32_t stride, uint32_t step) const
    {
        for (uint32_t half = 1; half < N; half <<= 1) {
            const uint32_t width = half * stride;
            const uint32_t twStep = N / half;
            for (uint32_t j = 0; j < half; ++j) {
                const float c = twiddle[j * twStep];
                const float s = twiddle[j * twStep + 1];
                for (uint32_t block = j * stride; block < N * stride; block += width * 2) {
                    const uint32_t end = block + step * N;
                    for (uint32_t i = block; i < end; i += step) {
                        const uint32_t k = i + width;
                        const float a0 = a[k], a1 = a[k + 1], a2 = a[k + 2], a3 = a[k + 3];
                        const float r = a0 * c - a1 * s;
                        const float q = a0 * s + a1 * c;
                        const float u = a2 * c - a3 * s;
                        const float v = a2 * s + a3 * c;
                        a[k]     = a[i] - r;
                        a[k + 1] = a[i + 1] - q;
                        a[k + 2] = a[i + 2] - u;
                        a[k + 3] = a[i + 3] - v;
                        a[i]     += r;
                        a[i + 1] += q;
                        a[i + 2] += u;
                        a[i + 3] += v;
                    }
                }
            }
        }
    }

    static void sampleBandDisplacement(const BandState &band, float uWorld, float vWorld,
                                       float &h, float &dx, float &dz)
    {
        const float gx = uWorld * band.invSpan * float(N);
        const float gz = vWorld * band.invSpan * float(N);
        const int ix = int(std::floor(gx));
        const int iz = int(std::floor(gz));
        const float fx = gx - float(ix);
        const float fz = gz - float(iz);
        const uint32_t x0 = uint32_t(ix) & MASK;
        const uint32_t x1 = uint32_t(ix + 1) & MASK;
        const uint32_t z0 = (uint32_t(iz) & MASK) * N;
        const uint32_t z1 = (uint32_t(iz + 1) & MASK) * N;
        const float w00 = (1.f - fx) * (1.f - fz);
        const float w10 = fx * (1.f - fz);
        const float w01 = (1.f - fx) * fz;
        const float w11 = fx * fz;
        const float *__restrict f = band.field.data();
        const uint32_t p00 = (z0 + x0) * 4, p10 = (z0 + x1) * 4;
        const uint32_t p01 = (z1 + x0) * 4, p11 = (z1 + x1) * 4;
        h  = f[p00]     * w00 + f[p10]     * w10 + f[p01]     * w01 + f[p11]     * w11;
        dx = f[p00 + 1] * w00 + f[p10 + 1] * w10 + f[p01 + 1] * w01 + f[p11 + 1] * w11;
        dz = f[p00 + 2] * w00 + f[p10 + 2] * w10 + f[p01 + 2] * w01 + f[p11 + 2] * w11;
    }

    static void sampleBandBilinear(const BandState &band, float uWorld, float vWorld,
                                   float &h, float &dx, float &dz,
                                   float &su, float &sv, float &foam)
    {
        const float gx = uWorld * band.invSpan * float(N);
        const float gz = vWorld * band.invSpan * float(N);
        const int ix = int(std::floor(gx));
        const int iz = int(std::floor(gz));
        const float fx = gx - float(ix);
        const float fz = gz - float(iz);
        const uint32_t x0 = uint32_t(ix) & MASK;
        const uint32_t x1 = uint32_t(ix + 1) & MASK;
        const uint32_t z0 = (uint32_t(iz) & MASK) * N;
        const uint32_t z1 = (uint32_t(iz + 1) & MASK) * N;
        const float w00 = (1.f - fx) * (1.f - fz);
        const float w10 = fx * (1.f - fz);
        const float w01 = (1.f - fx) * fz;
        const float w11 = fx * fz;
        const float *__restrict f = band.field.data();
        const float *__restrict s = band.slopes.data();
        const uint32_t i00 = z0 + x0, i10 = z0 + x1, i01 = z1 + x0, i11 = z1 + x1;
        const uint32_t p00 = i00 * 4, p10 = i10 * 4, p01 = i01 * 4, p11 = i11 * 4;
        h    = f[p00]     * w00 + f[p10]     * w10 + f[p01]     * w01 + f[p11]     * w11;
        dx   = f[p00 + 1] * w00 + f[p10 + 1] * w10 + f[p01 + 1] * w01 + f[p11 + 1] * w11;
        dz   = f[p00 + 2] * w00 + f[p10 + 2] * w10 + f[p01 + 2] * w01 + f[p11 + 2] * w11;
        foam = f[p00 + 3] * w00 + f[p10 + 3] * w10 + f[p01 + 3] * w01 + f[p11 + 3] * w11;
        su   = s[i00 * 2]     * w00 + s[i10 * 2]     * w10 + s[i01 * 2]     * w01 + s[i11 * 2]     * w11;
        sv   = s[i00 * 2 + 1] * w00 + s[i10 * 2 + 1] * w10 + s[i01 * 2 + 1] * w01 + s[i11 * 2 + 1] * w11;
    }
};
