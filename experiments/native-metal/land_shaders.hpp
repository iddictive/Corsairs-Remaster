#pragma once
#include "sea_shaders.hpp"
enum class LandShaderKind : uint32_t { None=0, Grass=1, Worldmap=2 };
inline LandShaderKind identifyLandVertexShader(const uint32_t* words) {
    switch(seaShaderFingerprint(words)) {
        case 0x71499a9ba205e4e3ull:return LandShaderKind::Grass;
        case 0x79ea8890829cf907ull:return LandShaderKind::Worldmap;
        default:return LandShaderKind::None;
    }
}
inline const char* landVertexFunction(LandShaderKind k) {
    switch(k){case LandShaderKind::Grass:return "grass_vs";case LandShaderKind::Worldmap:return "worldmap_vs";default:return nullptr;}
}
// Append after the backend's O/U declarations. Both shaders deliberately use the
// original fixed-function fragment combiner (grass modulate2x, cloud specular).
// Register layout comes from Grass::Realize and WdmCloud::LRender. The shipped
// grass bytecode differs from grass.fx: its wind dot product is NEGATED.
inline const char* landShaderSource=R"MSL(
struct LandU {float4 vc[256];uint stride;};
float4 landColor(uint c){return float4((c>>16)&255,(c>>8)&255,c&255,c>>24)/255.f;}
O landBase(){O o={};o.fog=1;o.specular=float4(0);o.cameraNormal=float3(0);o.cameraPosition=float3(0);o.cameraReflection=float3(0);return o;}
vertex O grass_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant U& u [[buffer(1)]],constant LandU& l [[buffer(2)]]) {
    const device uchar* raw=bytes+id*l.stride;
    const device float* f=(const device float*)raw;
    float3 pos=float3(f[0],f[1],f[2]);
    float4 params=landColor(*(const device uint*)(raw+12));
    float4 offset=landColor(*(const device uint*)(raw+16));
    float3 wa=float3(f[5],f[6],f[7]);
    uint angle=min(uint(params.z*l.vc[40].x),15u),tile=min(uint(params.w*l.vc[40].x),15u);
    float3 ang=l.vc[angle].xyz;
    float light=clamp(-dot(wa.xy,l.vc[36].xy),l.vc[40].y,l.vc[40].z);
    light=(light*l.vc[39].x+ang.z*l.vc[40].w)*offset.y*l.vc[39].y;
    float2 size=params.xy*l.vc[41].xy+l.vc[41].zw;
    float2 xz=pos.xz*l.vc[38].w-ang.xy*size.x*(offset.x+l.vc[40].y)+wa.xy*offset.y;
    // rsq in vs_1_1 takes absolute input, then rcp restores square root.
    float y=pos.y*l.vc[38].w+sqrt(abs(size.y-dot(wa.xy,wa.xy)))*offset.y;
    O o=landBase();o.p=xz.x*l.vc[32]+y*l.vc[33]+xz.y*l.vc[34]+l.vc[35];
    o.c=saturate(float4(l.vc[37].xyz+l.vc[38].xyz*light,wa.z));
    o.uv01=float4(l.vc[16+tile].xy+offset.xy*l.vc[39].zw,0,0);
    // The shared material combiner applies optical depth after cutout.
    o.fog=abs(o.p.w);
    return o;
}
vertex O worldmap_vs(uint id [[vertex_id]],const device uchar* bytes [[buffer(0)]],constant U& u [[buffer(1)]],constant LandU& l [[buffer(2)]]) {
    const device uchar* raw=bytes+id*l.stride;const device float* f=(const device float*)raw;
    float4 p=float4(f[0],f[1],f[2],1),c=landColor(*(const device uint*)(raw+12));
    O o=landBase();o.p=p.x*l.vc[0]+p.y*l.vc[1]+p.z*l.vc[2]+l.vc[3];
    o.c=saturate(c.xxxw);o.specular=saturate(c.yyyw*l.vc[6]);
    float shade=dot(p,l.vc[4])/(c.z*l.vc[5].z+l.vc[5].x)+l.vc[5].w;
    o.uv01=float4(f[4],f[5],shade,shade);return o;
}
fragment float4 worldmap_rain_veil_fs(O o [[stage_in]]) {
    // Soft volumetric shower veil below cloud lobes: smooth elliptical falloff
    // on both axes plus fine animated precipitation streaks, preventing harsh
    // bright-white diagonal bars under oblique or top-down WorldMap cameras.
    float2 uv=o.uv01.xy;
    float2 q=float2(fract(uv.x)*2.f-1.f, clamp((uv.y-floor(uv.y))*2.f-1.f,-1.f,1.f));
    float2 cq=o.localPosition.xy;
    (void)cq;
    float radial=smoothstep(0.f,1.f,1.f-dot(q,q));
    float s1=0.78f+0.22f*sin(uv.x*26.f+uv.y*9.f);
    float s2=0.84f+0.16f*sin(uv.x*43.f-uv.y*13.f);
    float veil=radial*radial*s1*s2;
    return float4(o.c.rgb,saturate(o.c.a*veil));
}

struct WdmOceanVertex {
    float x, z;
    float windX, windZ;
    float shoal, rain, storm, overcast;
};
struct WdmOceanParams {
    float4 timeCamera;   // x=time, yzw=cameraPos
    float4 sunDay;       // xyz=sunDir, w=dayFactor (0=night, 1=day)
    float4 domain;       // x=baseAlpha, y=seaSizeX, z=seaSizeZ, w=worldSpan
    uint4 gridMode;      // x=cellsX, y=cellsZ, z=passMode (0=opaque pre-refl, 1=blend over refl), w=flags
};

float wdmOceanHash(float2 p) {
    float3 p3 = fract(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
    p3 += dot(p3, p3.yzx + 33.33f);
    return fract((p3.x + p3.y) * p3.z);
}

// Analytic C2 quintic 2D Perlin flow-noise: returns float3(value, d/dx, d/dy).
// Zero value at integer lattice corners (eliminating dotted value-noise grids)
// and strictly 2*pi-periodic temporal gradient rotation (zero phase jitter).
float3 wdmOceanFlowNoise(float2 p, float phase) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float2 du = 30.0f * f * f * (f * (f - 2.0f) + 1.0f);

    float a00 = wdmOceanHash(i) * 6.2831853f + phase;
    float a10 = wdmOceanHash(i + float2(1.0f, 0.0f)) * 6.2831853f + phase;
    float a01 = wdmOceanHash(i + float2(0.0f, 1.0f)) * 6.2831853f + phase;
    float a11 = wdmOceanHash(i + float2(1.0f, 1.0f)) * 6.2831853f + phase;

    float2 g00 = float2(cos(a00), sin(a00));
    float2 g10 = float2(cos(a10), sin(a10));
    float2 g01 = float2(cos(a01), sin(a01));
    float2 g11 = float2(cos(a11), sin(a11));

    float v00 = dot(g00, f);
    float v10 = dot(g10, f - float2(1.0f, 0.0f));
    float v01 = dot(g01, f - float2(0.0f, 1.0f));
    float v11 = dot(g11, f - float2(1.0f, 1.0f));

    float k0 = v00;
    float k1 = v10 - v00;
    float k2 = v01 - v00;
    float k3 = v00 - v10 - v01 + v11;

    float val = k0 + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    float2 grad = g00 + u.x * (g10 - g00) + u.y * (g01 - g00) + u.x * u.y * (g00 - g10 - g01 + g11)
                + du * float2(k1 + k3 * u.y, k2 + k3 * u.x);
    return float3(val, grad.x, grad.y);
}

vertex O worldmap_ocean_vs(
    uint id [[vertex_id]],
    const device WdmOceanVertex* grid [[buffer(0)]],
    constant U& u [[buffer(1)]],
    constant WdmOceanParams& ocean [[buffer(2)]])
{
    uint cellsX = max(ocean.gridMode.x, 1u);
    uint stride = cellsX + 1u;
    uint cell = id / 6u;
    uint corner = id % 6u;
    uint gx = cell % cellsX;
    uint gz = cell / cellsX;
    constexpr uint2 offsets[6] = {
        uint2(0u, 0u), uint2(1u, 1u), uint2(0u, 1u),
        uint2(0u, 0u), uint2(1u, 0u), uint2(1u, 1u)
    };
    uint2 off = offsets[corner];
    WdmOceanVertex v = grid[(gz + off.y) * stride + (gx + off.x)];
    O o = landBase();
    o.p = u.m * float4(v.x, 0.f, v.z, 1.f);
    o.localPosition = float3(v.x, 0.f, v.z);
    o.uv01 = float4(v.windX, v.windZ, v.shoal, v.overcast);
    float2 baseUV = float2(
        v.x / max(ocean.domain.y, 1.f) + 0.5f,
        0.5f - v.z / max(ocean.domain.z, 1.f));
    o.uv23 = float4(v.rain, v.storm, baseUV.x, baseUV.y);
    o.c = float4(1.f);
    o.fog = abs(o.p.w);
    return o;
}

fragment float4 worldmap_ocean_fs(
    O o [[stage_in]],
    constant U& u [[buffer(1)]],
    constant WdmOceanParams& ocean [[buffer(2)]],
    array<texture2d<float>, 8> t [[texture(0)]],
    array<sampler, 8> sam [[sampler(0)]])
{
    (void)u;
    float2 xz = o.localPosition.xz;
    float time = ocean.timeCamera.x;
    float3 camPos = ocean.timeCamera.yzw;

    // Anisotropic screen-space footprint in world XZ units for Nyquist band-limiting
    float2 dpdx = dfdx(xz);
    float2 dpdy = dfdy(xz);
    float pixelSpan = max(length(dpdx), length(dpdy));

    float2 windVec = o.uv01.xy;
    float windSpeed = length(windVec);
    float2 windDir = (windSpeed > 1.e-3f) ? (windVec / windSpeed) : float2(-0.85f, 0.52f);

    float shoal = saturate(o.uv01.z);
    float overcast = saturate(o.uv01.w);
    float rain = saturate(o.uv23.x);
    float storm = saturate(o.uv23.y);

    float3 toCam = camPos - o.localPosition;
    float dist = max(length(toCam), 1.f);
    float3 V = toCam / dist;

    // Macro basin variation from base sea texture + broad band-limited organic flow modulation
    float3 macroTex = t[0].sample(sam[0], clamp(o.uv23.zw, 0.002f, 0.998f)).rgb;
    float macroLuma = clamp(dot(macroTex, float3(0.299f, 0.587f, 0.114f)), 0.25f, 0.85f);
    float basinMod = mix(0.92f, 1.08f, smoothstep(0.28f, 0.72f, macroLuma));

    float3 sunDir = normalize(ocean.sunDay.xyz);
    float dayFactor = saturate(ocean.sunDay.w);
    float clearSky = saturate((1.f - 0.72f * overcast) * (1.f - 0.80f * rain) * (1.f - 0.85f * storm));
    float twilight = saturate(1.f - abs(dayFactor * 2.f - 1.f) * 1.45f) * clearSky;

    float3 daySky    = mix(float3(0.30f, 0.52f, 0.74f), float3(0.76f, 0.49f, 0.32f), twilight * 0.58f);
    float3 nightSky  = float3(0.045f, 0.078f, 0.140f);
    float3 stormSky  = float3(0.18f, 0.23f, 0.29f);
    float3 skyColor  = mix(nightSky, daySky, dayFactor);
    float weatherGrey = saturate(0.45f * overcast + 0.55f * rain + 0.65f * storm);
    skyColor = mix(skyColor, stormSky * (0.35f + 0.65f * dayFactor), weatherGrey);

    // Authentic Caribbean bathymetry without 1D periodic stripes
    float3 abyssalColor = float3(0.025f, 0.104f, 0.214f) * basinMod;
    float3 pelagicColor = float3(0.044f, 0.182f, 0.328f) * basinMod;
    float3 shelfColor   = float3(0.068f, 0.412f, 0.502f);
    float3 lagoonColor  = float3(0.146f, 0.580f, 0.572f);

    float macroNyq = 1.0f - smoothstep(0.35f, 1.10f, pixelSpan * 0.032f);
    float macroPhase = fract(time * (79.0f / 3600.0f)) * 6.2831853f;
    float3 macroFlow = wdmOceanFlowNoise(xz * 0.032f, macroPhase);
    float depthBlend = clamp(0.48f + 0.22f * macroFlow.x * macroNyq, 0.18f, 0.82f);

    float shelfT = smoothstep(0.04f, 0.62f, shoal);
    float lagoonT = smoothstep(0.58f, 0.98f, shoal);
    float3 waterBody = mix(mix(abyssalColor, pelagicColor, depthBlend), shelfColor, shelfT);
    waterBody = mix(waterBody, lagoonColor, lagoonT * 0.72f);

    float ambientLight = mix(0.30f, 1.02f, dayFactor) * (1.f - 0.32f * rain - 0.34f * storm - 0.14f * overcast);
    waterBody *= max(ambientLight, 0.16f);
    waterBody = mix(waterBody, float3(dot(waterBody, float3(0.25f, 0.48f, 0.27f))) * float3(0.76f, 0.90f, 1.06f), weatherGrey * 0.42f);

    // Pass 0 (PRender opaque pre-reflection pass): calm bathymetric base water so ship
    // reflections in MRender are not double-composited with wave facet contrast.
    if (ocean.gridMode.z == 0u) {
        float baseFresnel = 0.04f + 0.96f * pow(1.f - saturate(V.y), 4.0f);
        float baseSkyMix = clamp(baseFresnel * (0.48f + 0.22f * clearSky), 0.04f, 0.52f);
        return float4(saturate(mix(waterBody, skyColor, baseSkyMix)), 1.0f);
    }

    float windNorm = saturate((windSpeed - 3.0f) / 20.0f);
    float seaEnergy = clamp(0.34f + 0.44f * windNorm + 0.48f * storm + 0.14f * rain, 0.26f, 1.35f);
    float shoalDamp = mix(1.0f, 0.52f, shoal * shoal);

    // 8-component stationary golden-angle directional wave spectrum.
    // Compile-time constant wavevectors and 3600s-harmonic frequencies guarantee
    // zero frame-to-frame phase jitter and zero spatial interference fringe wind-up;
    // dynamic wind/storm fields modulate smooth amplitudes only.
    constexpr float2 kDirs[8] = {
        float2( 0.93233f,  0.36162f),
        float2(-0.93172f,  0.36318f),
        float2( 0.44158f, -0.89722f),
        float2( 0.28037f,  0.95989f),
        float2(-0.84905f, -0.52831f),
        float2( 0.98074f, -0.19532f),
        float2(-0.59202f,  0.80592f),
        float2(-0.08837f, -0.99609f)
    };
    constexpr float kNums[8]   = { 0.113f, 0.149f, 0.197f, 0.263f, 0.349f, 0.467f, 0.619f, 0.823f };
    constexpr float kCycles[8] = { 173.f,  211.f,  257.f,  307.f,  367.f,  433.f,  509.f,  599.f };
    constexpr float kSlopes[8] = { 0.022f, 0.020f, 0.018f, 0.016f, 0.014f, 0.012f, 0.010f, 0.008f };

    float2 grad = float2(0.0f);
    float swellElevation = 0.0f;
    float filteredSlopeVar = 0.0f;
    constexpr float invWrap = 1.0f / 3600.0f;

    for (uint i = 0u; i < 8u; ++i) {
        float align = 0.5f + 0.5f * dot(kDirs[i], windDir);
        float dirWeight = 0.32f + 0.68f * (align * align);
        float amp = kSlopes[i] * dirWeight * seaEnergy * shoalDamp;

        float pxPhase = max(abs(dot(kDirs[i], dpdx)), abs(dot(kDirs[i], dpdy))) * kNums[i];
        float nyq = 1.0f - smoothstep(0.42f, 1.22f, pxPhase);

        float temporal = fract(time * (kCycles[i] * invWrap)) * 6.2831853f;
        float phi = dot(xz, kDirs[i]) * kNums[i] - temporal;

        float c = cos(phi);
        float s = sin(phi);
        grad += kDirs[i] * (c * (amp * nyq));
        swellElevation += s * (amp * nyq);
        filteredSlopeVar += 0.5f * (amp * amp) * (1.0f - nyq * nyq);
    }

    // Two rotated octaves of C2 quintic flow-noise micro-normal facets (band-limited)
    constexpr float s1 = 0.092f;
    float nyqN1 = 1.0f - smoothstep(0.22f, 0.68f, pixelSpan * s1);
    if (nyqN1 > 1.e-3f) {
        float3 fn1 = wdmOceanFlowNoise(xz * s1, fract(time * (233.0f * invWrap)) * 6.2831853f);
        float a1 = 0.024f * seaEnergy;
        grad += fn1.yz * (a1 * nyqN1);
        swellElevation += fn1.x * (a1 * 0.45f * nyqN1);
        filteredSlopeVar += (a1 * a1) * (1.0f - nyqN1 * nyqN1);
    } else {
        filteredSlopeVar += (0.024f * seaEnergy) * (0.024f * seaEnergy);
    }

    constexpr float s2 = 0.215f;
    float nyqN2 = 1.0f - smoothstep(0.20f, 0.62f, pixelSpan * s2);
    float2 xzRot = float2(xz.x * 0.80f - xz.y * 0.60f, xz.x * 0.60f + xz.y * 0.80f) + float2(19.7f, -11.3f);
    if (nyqN2 > 1.e-3f) {
        float3 fn2 = wdmOceanFlowNoise(xzRot * s2, -fract(time * (349.0f * invWrap)) * 6.2831853f);
        float2 g2 = float2(fn2.y * 0.80f + fn2.z * 0.60f, -fn2.y * 0.60f + fn2.z * 0.80f);
        float a2 = 0.015f * seaEnergy;
        grad += g2 * (a2 * nyqN2);
        filteredSlopeVar += (a2 * a2) * (1.0f - nyqN2 * nyqN2);
    } else {
        filteredSlopeVar += (0.015f * seaEnergy) * (0.015f * seaEnergy);
    }

    float3 N = normalize(float3(-grad.x, 1.0f, -grad.y));

    // Gentle non-striped subsurface jade scatter on intersecting 2D wave peaks
    float crest01 = saturate(swellElevation * 9.5f);
    float sss = (crest01 * crest01) * (0.24f + 0.46f * dayFactor) * (0.40f + 0.60f * clearSky);
    waterBody += float3(0.026f, 0.130f, 0.150f) * sss * (0.55f + 0.70f * shoal);

    // Schlick Fresnel reflection
    float ndotv = saturate(dot(N, V));
    float fresnel = 0.04f + 0.96f * pow(1.f - ndotv, 4.0f);
    float skyMix = clamp(fresnel * (0.58f + 0.26f * clearSky), 0.04f, 0.64f);
    float3 color = mix(waterBody, skyColor, skyMix);

    // Energy-conserving LEAN / Toksvig filtered solar & lunar sheen (anti-shimmer in distance)
    float3 H = normalize(sunDir + V);
    float ndoth = saturate(dot(N, H));
    float sunVis = (0.14f + 0.86f * dayFactor) * (0.10f + 0.90f * clearSky);
    float3 sunTint = mix(float3(0.62f, 0.74f, 0.95f), mix(float3(1.0f, 0.95f, 0.84f), float3(1.0f, 0.66f, 0.38f), twilight), dayFactor);
    float baseRoughSq = mix(0.012f, 0.048f, saturate(0.45f * windNorm + 0.55f * storm));
    float effRoughSq = clamp(baseRoughSq + filteredSlopeVar * 3.5f, 0.012f, 0.18f);
    float specExp = clamp(2.0f / effRoughSq - 2.0f, 12.0f, 145.0f);
    float specNorm = (specExp + 2.0f) * 0.0042f;
    float broadSheen = pow(ndoth, 28.0f) * 0.18f;
    float facetGlint = pow(ndoth, specExp) * specNorm;
    color += sunTint * (broadSheen + facetGlint) * sunVis;

    // Organic storm whitecaps & shallow island reef surf ONLY (zero open-ocean dotted beads in calm/trade winds)
    float galeDrive = saturate((windSpeed - 15.0f) / 14.0f) * 0.45f + smoothstep(0.18f, 0.85f, storm) * 0.75f;
    float surfDrive = smoothstep(0.84f, 0.995f, shoal) * (0.30f + 0.28f * windNorm);
    float totalFoamDrive = saturate(galeDrive + surfDrive);
    if (totalFoamDrive > 1.e-3f) {
        float foamNyq = 1.0f - smoothstep(0.24f, 0.75f, pixelSpan * 0.16f);
        float foamSignal = 0.5f;
        if (foamNyq > 1.e-3f) {
            float3 ff = wdmOceanFlowNoise(xzRot * 0.16f, fract(time * (283.0f * invWrap)) * 6.2831853f);
            foamSignal = clamp(0.5f + 0.65f * ff.x * foamNyq + 0.45f * crest01, 0.0f, 1.0f);
        } else {
            foamSignal = 0.42f + 0.25f * crest01;
        }
        float foamMask = smoothstep(0.62f - 0.18f * totalFoamDrive, 0.92f, foamSignal);
        float foamAmount = saturate(foamMask * totalFoamDrive * (0.30f + 0.35f * foamNyq));
        float3 foamColor = mix(float3(0.56f, 0.67f, 0.75f), float3(0.88f, 0.95f, 0.98f), 0.35f + 0.65f * dayFactor) * (1.f - 0.24f * storm);
        color = mix(color, foamColor, foamAmount);
    }

    float outAlpha = clamp(ocean.domain.x + 0.05f * shoal - 0.06f * skyMix, 0.80f, 0.94f);
    return float4(saturate(color), outAlpha);
}
)MSL";
