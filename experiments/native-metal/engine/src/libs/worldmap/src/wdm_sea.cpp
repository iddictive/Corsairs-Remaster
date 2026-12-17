//============================================================================================
//    Spirenkov Maxim, 2001
//--------------------------------------------------------------------------------------------
//    Sea Dogs II
//--------------------------------------------------------------------------------------------
//    WdmSea
//--------------------------------------------------------------------------------------------
//
//============================================================================================

#include "wdm_sea.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core.h"
#include "math_inlines.h"
#include "matrix.h"
#include "metal_world_map_bridge.h"
#include "platform/platform.hpp"
#include "storm_assert.h"
#include "wdm_camera.h"
#include "wdm_islands.h"
#include "wdm_ship.h"
#include "weather_base.h"

//============================================================================================

#define WDM_SEA_SECTIONS_X 96
#define WDM_SEA_SECTIONS_Z 96

#define WDM_SEA_NT (WDM_SEA_SECTIONS_X * WDM_SEA_SECTIONS_Z * 2)
#define WDM_SEA_NV ((WDM_SEA_SECTIONS_X + 1) * (WDM_SEA_SECTIONS_Z + 1))

//============================================================================================

#define WDM_SEA_MBR 0x20 // Brightness of reflections in the sea

#define WDM_SEA_ANIALPHA 0x96   // Animated texture peak mixing coefficient (modulated by vertex agitation)
#define WDM_SEA_ANIFPS 8        // Animated texture frame rate
#define WDM_SEA_ANITILING 90.0f // Number of tiled textures per side with a world size of 2000

//============================================================================================

#define WDM_SEA_CLR(a, c) (((uint32_t(a)) << 24) | ((uint32_t(c)) << 16) | ((uint32_t(c)) << 8) | ((uint32_t(c)) << 0))

namespace
{
WEATHER_BASE *FindWorldMapWeather()
{
    const auto id = core.GetEntityId("weather");
    return id ? static_cast<WEATHER_BASE *>(core.GetEntityPointer(id)) : nullptr;
}

void ComputeDiurnalSunState(const WdmObjects *objects, CVECTOR &sunDir, float &dayFactor)
{
    float hour = 13.5f;
    if (objects && objects->attrHour[0] >= '0' && objects->attrHour[0] <= '9')
    {
        hour = static_cast<float>(std::clamp(std::atoi(objects->attrHour), 0, 23));
        if (objects->attrMin[0] >= '0' && objects->attrMin[0] <= '9')
            hour += static_cast<float>(std::clamp(std::atoi(objects->attrMin), 0, 59)) / 60.0f;
    }
    // Smooth Caribbean solar arc: sunrise ~06:00, zenith ~12:30, sunset ~19:00
    const float solarPhase = (hour - 6.0f) / 13.0f;
    const float elevAngle = solarPhase * 3.14159265f;
    const float rawSin = std::sin(elevAngle);
    const float rawDay = std::clamp((rawSin + 0.16f) / 0.56f, 0.0f, 1.0f);
    dayFactor = rawDay * rawDay * (3.0f - 2.0f * rawDay);

    if (rawSin >= -0.12f)
    {
        const float azim = (solarPhase - 0.5f) * 2.35f;
        const float sy = std::max(0.16f, 0.22f + 0.76f * std::max(0.0f, rawSin));
        const float horiz = std::sqrt(std::max(0.02f, 1.0f - sy * sy));
        sunDir = CVECTOR(-std::sin(azim) * horiz, sy, -0.35f * horiz);
    }
    else
    {
        // High tropical moonlight angle at night
        sunDir = CVECTOR(0.32f, 0.74f, -0.58f);
    }
    const float len = std::sqrt(sunDir.x * sunDir.x + sunDir.y * sunDir.y + sunDir.z * sunDir.z);
    if (len > 1e-5f)
        sunDir *= (1.0f / len);
}
} // namespace

// ============================================================================================
// Construction, destruction
// ============================================================================================

WdmSea::WdmSea(bool incremental)
{
    seaSizeX = wdmObjects->worldSizeX * 3.0f;
    seaSizeZ = wdmObjects->worldSizeZ * 3.0f;
    aniTiling =
        sqrtf(wdmObjects->worldSizeX * wdmObjects->worldSizeX + wdmObjects->worldSizeZ * wdmObjects->worldSizeZ);
    aniTiling *= WDM_SEA_ANITILING / (2000.0f * 1.414f);
    ib = -1;
    vb = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(wh) / sizeof(WhiteHorses)); i++)
    {
        wh[i].textureIndex = -1;
        wh[i].peakAlpha = 0.0f;
        wh[i].stormTint = 0.0f;
    }
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(aniTextures) / sizeof(int32_t)); i++)
        aniTextures[i] = -1;
    aniFrame = 0.0f;
    baseTexture = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(whiteHorses) / sizeof(int32_t)); i++)
        whiteHorses[i] = -1;
    whiteHorses[0] = wdmObjects->rs->TextureCreate("\\WorldMap\\geometry\\Wave001.tga");

    // Create a buffer for indexes
    ib = wdmObjects->rs->CreateIndexBuffer(WDM_SEA_NT * 3 * 2);
    // Create a vertex buffer
    vb = wdmObjects->rs->CreateVertexBuffer(
        storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
        (WDM_SEA_NV + 4) * sizeof(Vertex), storm_render::usage::writeOnly);
    Assert(ib >= 0 && vb >= 0);

    // Indexes
    auto *triangle = static_cast<Triangle *>(wdmObjects->rs->LockIndexBuffer(ib));
    Assert(triangle);
    for (int32_t j = 0; j < WDM_SEA_SECTIONS_Z; j++)
    {
        auto *const trg = triangle + j * WDM_SEA_SECTIONS_X * 2;
        const auto base = j * (WDM_SEA_SECTIONS_X + 1);
        for (int32_t i = 0; i < WDM_SEA_SECTIONS_X; i++)
        {
            trg[i * 2 + 0].index[0] = static_cast<uint16_t>(base + i);
            trg[i * 2 + 0].index[1] = static_cast<uint16_t>(base + WDM_SEA_SECTIONS_X + 1 + i + 1);
            trg[i * 2 + 0].index[2] = static_cast<uint16_t>(base + WDM_SEA_SECTIONS_X + 1 + i);
            trg[i * 2 + 1].index[0] = static_cast<uint16_t>(base + i);
            trg[i * 2 + 1].index[1] = static_cast<uint16_t>(base + i + 1);
            trg[i * 2 + 1].index[2] = static_cast<uint16_t>(base + WDM_SEA_SECTIONS_X + 1 + i + 1);
        }
    }
    wdmObjects->rs->UnLockIndexBuffer(ib);

    oceanGrid.resize(WDM_SEA_NV);

    // Vertices
    auto *vertex = static_cast<Vertex *>(wdmObjects->rs->LockVertexBuffer(vb));
    Assert(vertex);
    for (int32_t z = 0, p = 0; z <= WDM_SEA_SECTIONS_Z; z++)
    {
        for (int32_t x = 0; x <= WDM_SEA_SECTIONS_X; x++, p++)
        {
            const float wx = (x / static_cast<float>(WDM_SEA_SECTIONS_X) - 0.5f) * seaSizeX;
            const float wz = (0.5f - z / static_cast<float>(WDM_SEA_SECTIONS_Z)) * seaSizeZ;
            auto &v = vertex[p];
            v.x = wx;
            v.y = 0.0f;
            v.z = wz;
            v.color = 0x88ffffffu;
            v.tu = x / static_cast<float>(WDM_SEA_SECTIONS_X);
            v.tv = z / static_cast<float>(WDM_SEA_SECTIONS_Z);

            oceanGrid[p] = {wx, wz, -7.5f, 4.6f, 0.0f, 0.0f, 0.0f, 0.0f};
        }
    }
    // Auxiliary unit quad
    vertex[WDM_SEA_NV + 0] = {-0.5f, 0.0f, 0.5f, 0xffffffffu, 0.0f, 0.0f};
    vertex[WDM_SEA_NV + 1] = {0.5f, 0.0f, 0.5f, 0xffffffffu, 1.0f, 0.0f};
    vertex[WDM_SEA_NV + 3] = {0.5f, 0.0f, -0.5f, 0xffffffffu, 0.0f, 1.0f};
    vertex[WDM_SEA_NV + 2] = {-0.5f, 0.0f, -0.5f, 0xffffffffu, 1.0f, 1.0f};
    wdmObjects->rs->UnLockVertexBuffer(vb);

    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(flare) / sizeof(flare[0])); i++)
    {
        flare[i].index = -1;
        flare[i].sunScale = 1.0f;
    }
    flareTexture = -1;
    flareCount = 0;
    flareCerateCounter = 0.0f;
    wdmObjects->sea = this;
    if (!incremental)
        while (!LoadNext()) {}
}

bool WdmSea::LoadNext()
{
    if (loadTexture >= static_cast<int32_t>(storm_map_resources::SeaTextureCount))
        return true;
    const auto path = storm_map_resources::SeaTexturePath(loadTexture);
    const auto texture = wdmObjects->rs->TextureCreate(path.c_str());
    if (loadTexture == 0)
        baseTexture = texture;
    else if (loadTexture <= static_cast<int32_t>(sizeof(aniTextures) / sizeof(aniTextures[0])))
        aniTextures[loadTexture - 1] = texture;
    else if (loadTexture == static_cast<int32_t>(sizeof(aniTextures) / sizeof(aniTextures[0])) + 1)
        flareTexture = texture;
    else
        return true;
    return ++loadTexture == static_cast<int32_t>(sizeof(aniTextures) / sizeof(aniTextures[0])) + 2;
}

WdmSea::~WdmSea()
{
    if (wdmObjects->sea == this)
        wdmObjects->sea = nullptr;
    if (ib >= 0)
        wdmObjects->rs->ReleaseIndexBuffer(ib);
    if (vb >= 0)
        wdmObjects->rs->ReleaseVertexBuffer(vb);
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(aniTextures) / sizeof(int32_t)); i++)
        if (aniTextures[i] >= 0)
            wdmObjects->rs->TextureRelease(aniTextures[i]);
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(whiteHorses) / sizeof(int32_t)); i++)
        if (whiteHorses[i] >= 0)
            wdmObjects->rs->TextureRelease(whiteHorses[i]);
    if (baseTexture >= 0)
        wdmObjects->rs->TextureRelease(baseTexture);
    if (flareTexture >= 0)
        wdmObjects->rs->TextureRelease(flareTexture);
    ib = -1;
    vb = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(wh) / sizeof(WhiteHorses)); i++)
        wh[i].textureIndex = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(aniTextures) / sizeof(int32_t)); i++)
        aniTextures[i] = -1;
    aniFrame = 0.0f;
    baseTexture = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(whiteHorses) / sizeof(int32_t)); i++)
        whiteHorses[i] = -1;
}

void WdmSea::EnsureShoalBathymetry()
{
    if (!wdmObjects || !wdmObjects->islands || oceanGrid.size() != WDM_SEA_NV)
        return;
    const uint32_t gen = wdmObjects->islands->TsunamiLandGeneration();
    if (shoalBathymetryPrimed && gen == cachedShoalLandGen)
        return;

    const float boundX = wdmObjects->worldSizeX * 0.62f;
    const float boundZ = wdmObjects->worldSizeZ * 0.62f;
    std::vector<float> rawShoal(WDM_SEA_NV, 0.0f);
    bool anyCoastHit = false;

    for (int32_t p = 0; p < WDM_SEA_NV; ++p)
    {
        const float wx = oceanGrid[p].x;
        const float wz = oceanGrid[p].z;
        if (std::fabs(wx) > boundX || std::fabs(wz) > boundZ)
            continue;
        // Hierarchical outer-to-inner shelf probe: open-ocean vertices exit on the
        // first BVH query (~0.3 ms total once on map load).
        if (!wdmObjects->islands->ObstacleTest(wx, wz, 64.0f))
            continue;
        anyCoastHit = true;
        float depth01 = 0.22f;
        if (wdmObjects->islands->ObstacleTest(wx, wz, 42.0f))
        {
            depth01 = 0.45f;
            if (wdmObjects->islands->ObstacleTest(wx, wz, 26.0f))
            {
                depth01 = 0.68f;
                if (wdmObjects->islands->ObstacleTest(wx, wz, 14.0f))
                {
                    depth01 = 0.86f;
                    if (wdmObjects->islands->ObstacleTest(wx, wz, 6.0f))
                        depth01 = 1.0f;
                }
            }
        }
        rawShoal[p] = depth01;
    }

    if (!anyCoastHit)
        return;

    // 2-pass separable 3x3 Gaussian-like smoothing so turquoise shelves grade organically
    constexpr int32_t stride = WDM_SEA_SECTIONS_X + 1;
    std::vector<float> tempShoal(WDM_SEA_NV, 0.0f);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int32_t z = 0; z <= WDM_SEA_SECTIONS_Z; ++z)
        {
            for (int32_t x = 0; x <= WDM_SEA_SECTIONS_X; ++x)
            {
                const int32_t xm = std::max(0, x - 1);
                const int32_t xp = std::min(WDM_SEA_SECTIONS_X, x + 1);
                tempShoal[z * stride + x] =
                    0.25f * rawShoal[z * stride + xm] +
                    0.50f * rawShoal[z * stride + x] +
                    0.25f * rawShoal[z * stride + xp];
            }
        }
        for (int32_t z = 0; z <= WDM_SEA_SECTIONS_Z; ++z)
        {
            const int32_t zm = std::max(0, z - 1);
            const int32_t zp = std::min(WDM_SEA_SECTIONS_Z, z + 1);
            for (int32_t x = 0; x <= WDM_SEA_SECTIONS_X; ++x)
            {
                rawShoal[z * stride + x] =
                    0.25f * tempShoal[zm * stride + x] +
                    0.50f * tempShoal[z * stride + x] +
                    0.25f * tempShoal[zp * stride + x];
            }
        }
    }

    for (int32_t p = 0; p < WDM_SEA_NV; ++p)
        oceanGrid[p].shoal = std::clamp(rawShoal[p], 0.0f, 1.0f);

    cachedShoalLandGen = gen;
    shoalBathymetryPrimed = true;
}

void WdmSea::UpdateWeatherSurface(float blendAlpha)
{
    if (!wdmObjects || !wdmObjects->rs || oceanGrid.size() != WDM_SEA_NV)
        return;
    EnsureShoalBathymetry();

    auto *weather = FindWorldMapWeather();
    const float k = weatherSurfacePrimed ? std::clamp(blendAlpha, 0.02f, 1.0f) : 1.0f;
    const bool syncLegacyVB = (vb >= 0) && (!weatherSurfacePrimed || weatherRefreshAccum >= 0.25f);
    Vertex *vertex = syncLegacyVB ? static_cast<Vertex *>(wdmObjects->rs->LockVertexBuffer(vb)) : nullptr;

    for (int32_t p = 0; p < WDM_SEA_NV; ++p)
    {
        auto &ov = oceanGrid[p];
        float rain = 0.0f, storm = 0.0f, coverage = 0.25f;
        float windSpeed = 9.0f;
        CVECTOR windDir(0.0f, 0.0f, 1.0f);
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
        if (weather)
        {
            weather->GetWeatherAt(ov.x, ov.z, rain, storm, coverage);
            windSpeed = weather->GetWindAt(ov.x, ov.z, windDir);
        }
        else
#endif
        {
            windSpeed = wdmObjects->GetWind(ov.x, ov.z, windDir) * 18.0f;
        }

        const float wLen = std::sqrt(windDir.x * windDir.x + windDir.z * windDir.z);
        const float dirX = (wLen > 1e-4f) ? (windDir.x / wLen) : -0.85f;
        const float dirZ = (wLen > 1e-4f) ? (windDir.z / wLen) : 0.52f;
        const float clampedSpeed = std::clamp(windSpeed, 1.5f, 36.0f);
        const float targetWX = dirX * clampedSpeed;
        const float targetWZ = dirZ * clampedSpeed;

        rain = std::clamp(rain, 0.0f, 1.0f);
        storm = std::clamp(storm, 0.0f, 1.0f);
        coverage = std::clamp(coverage, 0.0f, 1.0f);
        const float overcast = std::clamp((coverage - 0.24f) / 0.76f, 0.0f, 1.0f);

        ov.windX += (targetWX - ov.windX) * k;
        ov.windZ += (targetWZ - ov.windZ) * k;
        ov.rain += (rain - ov.rain) * k;
        ov.storm += (storm - ov.storm) * k;
        ov.overcast += (overcast - ov.overcast) * k;

        if (vertex)
        {
            const float windNorm = std::clamp((clampedSpeed - 3.5f) / 20.0f, 0.0f, 1.0f);
            float r = std::clamp(1.0f - 0.14f * ov.overcast - 0.24f * ov.rain - 0.20f * ov.storm, 0.42f, 1.0f);
            float g = std::clamp(1.0f - 0.10f * ov.overcast - 0.19f * ov.rain - 0.17f * ov.storm, 0.50f, 1.0f);
            float b = std::clamp(1.0f - 0.05f * ov.overcast - 0.12f * ov.rain - 0.12f * ov.storm, 0.62f, 1.0f);
            const float agitation = std::clamp(0.40f + 0.36f * windNorm + 0.16f * ov.rain + 0.28f * ov.storm, 0.34f, 1.0f);
            const uint32_t ca = static_cast<uint32_t>(agitation * 255.0f + 0.5f);
            const uint32_t cr = static_cast<uint32_t>(r * 255.0f + 0.5f);
            const uint32_t cg = static_cast<uint32_t>(g * 255.0f + 0.5f);
            const uint32_t cb = static_cast<uint32_t>(b * 255.0f + 0.5f);
            vertex[p].color = (ca << 24) | (cr << 16) | (cg << 8) | cb;
        }
    }

    if (vertex)
    {
        wdmObjects->rs->UnLockVertexBuffer(vb);
        weatherRefreshAccum = 0.0f;
    }
    weatherSurfacePrimed = true;
}

void WdmSea::Update(float dltTime)
{
    if (!std::isfinite(dltTime) || dltTime < 0.0f)
        return;

    oceanTime = std::fmod(oceanTime + static_cast<double>(std::min(dltTime, 0.1f)), 3600.0);
    if (oceanTime < 0.0)
        oceanTime += 3600.0;

    auto *weather = FindWorldMapWeather();
    float focusX = 0.0f, focusZ = 0.0f, playerAng = 0.0f;
    if (wdmObjects->playerShip)
        wdmObjects->playerShip->GetPosition(focusX, focusZ, playerAng);
    if (wdmObjects->camera)
    {
        focusX = 0.5f * (focusX + wdmObjects->camera->pos.x);
        focusZ = 0.5f * (focusZ + wdmObjects->camera->pos.z);
    }

    CVECTOR focusWind(0.0f, 0.0f, 1.0f);
    float focusWindSpeed = 9.0f;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    if (weather)
        focusWindSpeed = weather->GetWindAt(focusX, focusZ, focusWind);
    else
#endif
        focusWindSpeed = wdmObjects->GetWind(focusX, focusZ, focusWind) * 18.0f;

    const float windLen = sqrtf(focusWind.x * focusWind.x + focusWind.z * focusWind.z);
    if (windLen > 1e-4f)
    {
        focusWind.x /= windLen;
        focusWind.z /= windLen;
    }
    const float driftRate = (0.045f + 0.0042f * std::clamp(focusWindSpeed, 0.0f, 35.0f)) * dltTime;
    waveDriftU = std::fmod(waveDriftU - focusWind.x * driftRate, 1.0f);
    waveDriftV = std::fmod(waveDriftV + focusWind.z * driftRate, 1.0f);

    const float fpsScale = 0.85f + 0.032f * std::clamp(focusWindSpeed, 0.0f, 30.0f);
    aniFrame += dltTime * WDM_SEA_ANIFPS * fpsScale;
    const float maxAni = static_cast<float>(sizeof(aniTextures) / sizeof(int32_t));
    aniFrame /= maxAni;
    aniFrame = (aniFrame - static_cast<int32_t>(aniFrame)) * maxAni;
    if (aniFrame < 0.0f)
        aniFrame = 0.0f;
    Assert(aniFrame < maxAni);

    // Continuous temporal smoothing (eliminates discrete 8-Hz surface jumps)
    weatherRefreshAccum += dltTime;
    const float smoothAlpha = 1.0f - std::exp(-std::min(dltTime, 0.1f) * 2.2f);
    UpdateWeatherSurface(smoothAlpha);
}

bool WdmSea::RenderProceduralOcean(VDX9RENDER *rs, uint32_t passMode) const
{
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (!rs || oceanGrid.size() != WDM_SEA_NV)
        return false;

    static CMatrix identity;
    rs->SetTransform(storm_render::TransformWorld, identity);
    rs->SetTransform(storm_render::TransformTexture0, identity);
    rs->TextureSet(0, baseTexture);
    rs->TextureSet(1, -1);

    CMatrix view;
    rs->GetTransform(storm_render::TransformView, view);
    CVECTOR camPos(0.0f, 120.0f, 0.0f);
    view.MulToInv(CVECTOR(0.0f), camPos);

    CVECTOR sunDir(0.25f, 0.82f, -0.51f);
    float dayFactor = 0.85f;
    ComputeDiurnalSunState(wdmObjects, sunDir, dayFactor);

    const float worldSpan = (wdmObjects && wdmObjects->worldSizeX > 0.0f)
        ? std::min(wdmObjects->worldSizeX, wdmObjects->worldSizeZ)
        : 2300.0f;
    const float baseAlpha = (passMode == 0u) ? 1.0f : 0.885f;

    const WdmMetalOceanParams params{
        static_cast<float>(oceanTime), camPos.x, camPos.y, camPos.z,
        sunDir.x, sunDir.y, sunDir.z, dayFactor,
        baseAlpha, seaSizeX, seaSizeZ, worldSpan,
        WDM_SEA_SECTIONS_X, WDM_SEA_SECTIONS_Z, passMode, 0u};

    const char *technique = (passMode == 0u) ? "WdmSeaDraw1" : "WdmSeaDraw2";
    return WdmMetalDrawOcean(rs, oceanGrid.data(), static_cast<uint32_t>(oceanGrid.size()), params, technique);
#else
    (void)rs;
    (void)passMode;
    return false;
#endif
}

void WdmSea::PRender(VDX9RENDER *rs)
{
    if (!weatherSurfacePrimed || !shoalBathymetryPrimed)
        UpdateWeatherSurface(1.0f);
    if (RenderProceduralOcean(rs, 0u))
        return;
    rs->TextureSet(0, baseTexture);
    PresetMain(rs);
    Render(rs, "WdmSeaDraw1");
}

void WdmSea::RenderWhitecaps(VDX9RENDER *rs) const
{
    (void)rs;
}

void WdmSea::LRender(VDX9RENDER *rs)
{
    if (!weatherSurfacePrimed || !shoalBathymetryPrimed)
        UpdateWeatherSurface(1.0f);

    if (RenderProceduralOcean(rs, 1u))
        return;

    // Fallback fixed-function path if native Metal bridge is inactive
    rs->TextureSet(0, baseTexture);
    PresetMain(rs);
    rs->SetRenderState(storm_render::RenderTextureFactor, WDM_SEA_CLR(0xff - WDM_SEA_MBR, 0xff));
    Render(rs, "WdmSeaDraw2");

    PresetAnimated(rs);
    Render(rs, "WdmSeaDraw3");
}

void WdmSea::DrawTsunamiSurface(VDX9RENDER *rs, const void *vertices, uint32_t triangles, uint32_t stride) const
{
    if (!vertices || !triangles)
        return;
    rs->TextureSet(0, baseTexture);
    PresetMain(rs);
    rs->DrawPrimitiveUP(
        storm_render::PrimitiveTriangleList,
        storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
        triangles, vertices, stride, "WdmTsunamiWaterBase");
    PresetAnimated(rs);
    rs->DrawPrimitiveUP(
        storm_render::PrimitiveTriangleList,
        storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
        triangles, vertices, stride, "WdmTsunamiWaterAnimated");
}

void WdmSea::PresetAnimated(VDX9RENDER *rs) const
{
    const auto curFrame = std::clamp(static_cast<int32_t>(aniFrame), 0,
                                     static_cast<int32_t>(sizeof(aniTextures) / sizeof(int32_t)) - 1);
    auto nextFrame = curFrame + 1;
    if (nextFrame >= static_cast<int32_t>(sizeof(aniTextures) / sizeof(int32_t)))
        nextFrame = 0;
    auto k = 255.0f * (aniFrame - static_cast<int32_t>(aniFrame));
    if (k < 0.0f)
        k = 0.0f;
    if (k > 255.0f)
        k = 255.0f;
    rs->TextureSet(0, aniTextures[curFrame]);
    rs->TextureSet(1, aniTextures[nextFrame]);
    CMatrix mtx;
    mtx.m[0][0] = aniTiling;
    mtx.m[1][1] = aniTiling;
    mtx.m[2][2] = aniTiling;
    mtx.Pos() = 0.0f;
    mtx.m[2][0] = waveDriftU;
    mtx.m[2][1] = waveDriftV;
    rs->SetTransform(storm_render::TransformTexture0, mtx);
    rs->SetTransform(storm_render::TransformTexture1, mtx);
    rs->SetRenderState(storm_render::RenderTextureFactor, WDM_SEA_CLR(WDM_SEA_ANIALPHA, k));
}

void WdmSea::Render(VDX9RENDER *rs, const char *tech) const
{
    static CMatrix identity;
    if (vb < 0 || ib < 0)
        return;
    rs->SetTransform(storm_render::TransformWorld, identity);
    rs->DrawBuffer(vb, sizeof(Vertex), ib, 0, WDM_SEA_NV, 0, WDM_SEA_NT, (char *)tech);
}

void WdmSea::PresetMain(VDX9RENDER *rs) const
{
    CMatrix mtx;
    mtx.m[0][0] = seaSizeX / wdmObjects->worldSizeX;
    mtx.m[1][1] = mtx.m[0][0];
    mtx.m[2][0] = (1.0f - mtx.m[0][0]) * 0.5f;
    mtx.m[2][1] = (1.0f - mtx.m[0][0]) * 0.5f;
    rs->SetTransform(storm_render::TransformTexture0, mtx);
}
