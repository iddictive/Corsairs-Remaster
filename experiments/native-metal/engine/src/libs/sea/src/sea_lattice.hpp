#pragma once
#include <algorithm>
#include <simd/simd.h>

// Bend the advected 128-texel lattice before wrapping. Two oblique phases
// dephase neighbouring tiles on both axes. Their parabolas join C1 and
// move each axis at most one short wavelength (8 texels) without folding the map.
// Use exactly the same coordinates for the Metal crest-height lookup.
#define SEA_LATTICE_BODY \
    const float2 ku = {.241f / 128.f, -.305f / 128.f}; \
    const float2 kv = {.350f / 128.f,  .237f / 128.f}; \
    const float2 phase = ku * uv.x + kv * uv.y; \
    const float2 t = 2.f * (phase - floor(phase)) - 1.f; \
    const float2 a = abs(t); \
    const float strength = 18.f + 16.f * clamp((scale - .4f) * 5.f, 0.f, 1.f); \
    const float2 position = uv + strength * t * (1.f - a);

struct SeaLattice
{
    simd_float2 position, du, dv;
};

inline SeaLattice seaLattice(simd_float2 uv, float scale)
{
    using float2 = simd_float2;
    using simd::abs; using simd::floor; using std::clamp;
    if (scale <= .05f) return {uv, {}, {}};
    SEA_LATTICE_BODY
    const float2 slope = 2.f * strength * (1.f - 2.f * a);
    return {position, ku * slope, kv * slope};
}

#define SEA_LATTICE_STRING_INNER(...) #__VA_ARGS__
#define SEA_LATTICE_STRING(value) SEA_LATTICE_STRING_INNER(value)
inline constexpr char seaLatticeMSL[] =
    "float2 seaLattice(float2 uv, float scale) { if (scale <= .05f) return uv; "
    SEA_LATTICE_STRING(SEA_LATTICE_BODY)
    " return position; }\n";
#undef SEA_LATTICE_STRING
#undef SEA_LATTICE_STRING_INNER
#undef SEA_LATTICE_BODY
