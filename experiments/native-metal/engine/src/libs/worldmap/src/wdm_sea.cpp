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

#define WDM_SEA_SECTIONS_X 48
#define WDM_SEA_SECTIONS_Z 48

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
WEATHER_BASE * FindWorldMapWeather()
{
    const auto id = core.GetEntityId("weather");
    return id ? static_cast<WEATHER_BASE *>(core.GetEntityPointer(id)) : nullptr;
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

    // Vertices
    auto *vertex = static_cast<Vertex *>(wdmObjects->rs->LockVertexBuffer(vb));
    Assert(vertex);
    for (int32_t z = 0, p = 0; z <= WDM_SEA_SECTIONS_Z; z++)
    {
        for (int32_t x = 0; x <= WDM_SEA_SECTIONS_X; x++, p++)
        {
            auto &v = vertex[p];
            v.x = (x / static_cast<float>(WDM_SEA_SECTIONS_X) - 0.5f) * seaSizeX;
            v.y = 0.0f;
            v.z = (0.5f - z / static_cast<float>(WDM_SEA_SECTIONS_Z)) * seaSizeZ;
            v.color = 0x88ffffffu;
            v.tu = x / static_cast<float>(WDM_SEA_SECTIONS_X);
            v.tv = z / static_cast<float>(WDM_SEA_SECTIONS_Z);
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

void WdmSea::UpdateWeatherSurface()
{
    if (vb < 0 || !wdmObjects || !wdmObjects->rs)
        return;
    auto *weather = FindWorldMapWeather();
    auto *vertex = static_cast<Vertex *>(wdmObjects->rs->LockVertexBuffer(vb));
    if (!vertex)
        return;

    for (int32_t p = 0; p < WDM_SEA_NV; ++p)
    {
        auto &v = vertex[p];
        float rain = 0.0f, storm = 0.0f, coverage = 0.25f;
        float windSpeed = 9.0f;
        CVECTOR windDir(0.0f, 0.0f, 1.0f);
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
        if (weather)
        {
            weather->GetWeatherAt(v.x, v.z, rain, storm, coverage);
            windSpeed = weather->GetWindAt(v.x, v.z, windDir);
        }
        else
#endif
        {
            windSpeed = wdmObjects->GetWind(v.x, v.z, windDir) * 18.0f;
        }

        rain = std::clamp(rain, 0.0f, 1.0f);
        storm = std::clamp(storm, 0.0f, 1.0f);
        coverage = std::clamp(coverage, 0.0f, 1.0f);
        const float overcast = std::clamp((coverage - 0.24f) / 0.76f, 0.0f, 1.0f);
        const float windNorm = std::clamp((windSpeed - 3.5f) / 20.0f, 0.0f, 1.0f);

        // Multi-zone Caribbean ocean tint:
        // - Clear trade-wind zones stay vibrant sunlit turquoise/azure (1.0, 1.0, 1.0)
        // - Overcast & rain squall cells shift to cool slate-blue
        // - Deep thunderstorm cores darken to brooding steel-indigo
        float r = 1.0f - 0.14f * overcast - 0.24f * rain - 0.20f * storm;
        float g = 1.0f - 0.10f * overcast - 0.19f * rain - 0.17f * storm;
        float b = 1.0f - 0.05f * overcast - 0.12f * rain - 0.12f * storm;
        r = std::clamp(r, 0.42f, 1.0f);
        g = std::clamp(g, 0.50f, 1.0f);
        b = std::clamp(b, 0.62f, 1.0f);

        // Vertex alpha modulates WdmSeaDraw3 animated ripple energy per weather zone.
        const float agitation = std::clamp(0.40f + 0.36f * windNorm + 0.16f * rain + 0.28f * storm, 0.34f, 1.0f);
        const uint32_t ca = static_cast<uint32_t>(agitation * 255.0f + 0.5f);
        const uint32_t cr = static_cast<uint32_t>(r * 255.0f + 0.5f);
        const uint32_t cg = static_cast<uint32_t>(g * 255.0f + 0.5f);
        const uint32_t cb = static_cast<uint32_t>(b * 255.0f + 0.5f);
        v.color = (ca << 24) | (cr << 16) | (cg << 8) | cb;
    }

    wdmObjects->rs->UnLockVertexBuffer(vb);
    weatherSurfacePrimed = true;
}

void WdmSea::Update(float dltTime)
{
    if (!std::isfinite(dltTime) || dltTime < 0.0f)
        return;

    auto *weather = FindWorldMapWeather();
    float focusX = 0.0f, focusZ = 0.0f, playerAng = 0.0f;
    if (wdmObjects->playerShip)
        wdmObjects->playerShip->GetPosition(focusX, focusZ, playerAng);
    if (wdmObjects->camera)
    {
        focusX = 0.5f * (focusX + wdmObjects->camera->pos.x);
        focusZ = 0.5f * (focusZ + wdmObjects->camera->pos.z);
    }

    // Regional wind vector drives animated surface UV drift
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

    // Animated ripple frame rate speeds up gently in brisk wind
    const float fpsScale = 0.85f + 0.032f * std::clamp(focusWindSpeed, 0.0f, 30.0f);
    aniFrame += dltTime * WDM_SEA_ANIFPS * fpsScale;
    const float maxAni = static_cast<float>(sizeof(aniTextures) / sizeof(int32_t));
    aniFrame /= maxAni;
    aniFrame = (aniFrame - static_cast<int32_t>(aniFrame)) * maxAni;
    if (aniFrame < 0.0f)
        aniFrame = 0.0f;
    Assert(aniFrame < maxAni);

    // Refresh multi-zone vertex weather tint & agitation at ~8 Hz
    weatherRefreshAccum += dltTime;
    if (!weatherSurfacePrimed || weatherRefreshAccum >= 0.125f)
    {
        weatherRefreshAccum = 0.0f;
        UpdateWeatherSurface();
    }

    // Wind-aligned mini-waves & whitecaps in open water
    const float halfWorldX = wdmObjects->worldSizeX * 0.54f;
    const float halfWorldZ = wdmObjects->worldSizeZ * 0.54f;
    const float spawnSpan = 340.0f;
    const int32_t maxWaves = static_cast<int32_t>(sizeof(wh) / sizeof(WhiteHorses));
    int32_t spawnBudget = 4;
    for (int32_t i = 0; i < maxWaves; i++)
    {
        if (wh[i].textureIndex >= 0)
        {
            wh[i].curTime += wh[i].kTime * dltTime;
            if (wh[i].curTime >= 1.0f)
            {
                wh[i].textureIndex = -1;
                continue;
            }
            wh[i].x += wh[i].speed * dltTime * sinf(wh[i].angle);
            wh[i].z += wh[i].speed * dltTime * cosf(wh[i].angle);
            // Break & dissipate promptly if a drifting crest reaches a shoreline
            if (wdmObjects->islands && wdmObjects->islands->ObstacleTest(wh[i].x, wh[i].z, wh[i].size * 0.35f))
            {
                wh[i].curTime = std::min(1.0f, wh[i].curTime + dltTime * 2.2f);
            }
        }
        else if (whiteHorses[0] >= 0 && spawnBudget > 0)
        {
            --spawnBudget;
            const float rx = (rand() * (2.0f / RAND_MAX) - 1.0f) * spawnSpan;
            const float rz = (rand() * (2.0f / RAND_MAX) - 1.0f) * spawnSpan;
            const float wx = std::clamp(focusX + rx, -halfWorldX, halfWorldX);
            const float wz = std::clamp(focusZ + rz, -halfWorldZ, halfWorldZ);

            float rain = 0.0f, storm = 0.0f, coverage = 0.25f;
            CVECTOR wDir(0.0f, 0.0f, 1.0f);
            float wSpeed = 9.0f;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
            if (weather)
            {
                weather->GetWeatherAt(wx, wz, rain, storm, coverage);
                wSpeed = weather->GetWindAt(wx, wz, wDir);
            }
            else
#endif
            {
                wSpeed = wdmObjects->GetWind(wx, wz, wDir) * 18.0f;
            }

            // Calm doldrums stay smooth; breezy trade-wind lanes and squalls spawn whitecaps
            if (wSpeed < 6.2f && storm < 0.08f)
                continue;
            const float windNorm = std::clamp((wSpeed - 6.0f) / 18.0f, 0.0f, 1.0f);
            const float spawnProb = std::clamp(0.18f + 0.55f * windNorm + 0.45f * storm, 0.0f, 0.95f);
            if ((rand() * (1.0f / RAND_MAX)) > spawnProb)
                continue;

            const float size = 4.2f + (3.6f + 5.8f * windNorm + 5.2f * storm) * (0.65f + 0.70f * rand() * (1.0f / RAND_MAX));
            if (wdmObjects->islands && wdmObjects->islands->ObstacleTest(wx, wz, size * 0.65f))
                continue;

            const float baseAngle = atan2f(wDir.x, wDir.z);
            const float jitter = (rand() * (2.0f / RAND_MAX) - 1.0f) * 0.20f;
            wh[i].textureIndex = 0;
            wh[i].x = wx;
            wh[i].z = wz;
            wh[i].angle = baseAngle + jitter;
            wh[i].size = size;
            wh[i].speed = 1.8f + 4.4f * windNorm + 4.2f * storm;
            wh[i].curTime = 0.0f;
            wh[i].kTime = 1.0f / (2.6f + 2.4f * rand() * (1.0f / RAND_MAX));
            wh[i].peakAlpha = std::clamp(0.20f + 0.38f * windNorm + 0.30f * storm, 0.16f, 0.82f);
            wh[i].stormTint = std::clamp(0.5f * rain + 0.8f * storm, 0.0f, 1.0f);
        }
    }

    // Sun glints (flares) modulated by local clear-sky sun visibility
    for (int32_t i = 0; i < static_cast<int32_t>(sizeof(flare) / sizeof(flare[0])); i++)
    {
        auto &f = flare[i];
        if (f.index < 0)
            continue;
        f.time += dltTime * f.k;
        if (f.time >= 1.0f)
        {
            flareCount--;
            for (auto j = f.index; j < flareCount; j++)
            {
                flare[flareRect[j + 1].dwColor & 0xffff].index--;
                flareRect[j] = flareRect[j + 1];
            }
            f.index = -1;
            continue;
        }
        auto &r = flareRect[f.index];
        const auto k = 1.0f - (f.time - 0.5f) * (f.time - 0.5f) * 4.0f;
        r.fSize = k * 0.3f;
        const float envelope = k * k * k * k * k * k * f.sunScale;
        r.dwColor = (r.dwColor & 0xffff) | (static_cast<int32_t>(std::clamp(envelope, 0.0f, 1.0f) * 255.0f) << 24);
        r.fAngle += dltTime * 8.0f * sinf(f.phase + f.time * 6.0f);
    }

    Assert(wdmObjects->playerShip);
    float playerX = 0.0f, playerZ = 0.0f;
    wdmObjects->playerShip->GetPosition(playerX, playerZ, playerAng);
    const auto flareBurnTime = 0.0005f;
    for (flareCerateCounter += dltTime; flareCerateCounter > flareBurnTime; flareCerateCounter -= flareBurnTime)
    {
        if (rand() & 1)
        {
            const auto pang = rand() * (2.0f * PI / RAND_MAX);
            const auto prad = rand() * (300.0f / RAND_MAX);
            const float fx = playerX + prad * sinf(pang);
            const float fz = playerZ + prad * cosf(pang);

            float sunScale = 1.0f;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
            if (weather)
            {
                float rain = 0.0f, storm = 0.0f, coverage = 0.0f;
                weather->GetWeatherAt(fx, fz, rain, storm, coverage);
                sunScale = std::clamp((1.0f - 0.80f * coverage) * (1.0f - 0.92f * rain) * (1.0f - 0.95f * storm), 0.0f, 1.0f);
            }
#endif
            if (sunScale < 0.08f)
                continue;

            unsigned int slot;
            for (slot = 0; slot < sizeof(flare) / sizeof(flare[0]); slot++)
            {
                if (flare[slot].index < 0)
                    break;
            }
            if (slot >= sizeof(flare) / sizeof(flare[0]))
                break;
            Assert(flareCount < static_cast<int32_t>(sizeof(flareRect) / sizeof(flareRect[0])));
            auto &f = flare[slot];
            f.index = flareCount++;
            f.time = 0.0f;
            f.k = 1.0f / (0.8f + 0.5f * rand() * (1.0f / RAND_MAX));
            f.phase = rand() * (2.0f * PI / RAND_MAX);
            f.sunScale = sunScale;
            auto &r = flareRect[f.index];
            r.vPos.x = fx;
            r.vPos.y = 0.0f;
            r.vPos.z = fz;
            r.fSize = 0.0f;
            r.fAngle = rand() * (6.28f / RAND_MAX);
            r.dwColor = slot; // Only alpha is used, in color the index of the control structure
            r.dwSubTexture = 0;
        }
    }
}

void WdmSea::PRender(VDX9RENDER *rs)
{
    if (!weatherSurfacePrimed)
        UpdateWeatherSurface();
    rs->TextureSet(0, baseTexture);
    PresetMain(rs);
    Render(rs, "WdmSeaDraw1");
}

void WdmSea::RenderWhitecaps(VDX9RENDER *rs) const
{
    if (whiteHorses[0] < 0)
        return;

    CMatrix view;
    rs->GetTransform(storm_render::TransformView, view);
    view.Transposition();
    const CVECTOR camPos = view.Pos();
    // Fade fine mini-waves smoothly at extreme Tab overview altitude while keeping storm crests visible
    const float heightFade = std::clamp(1.18f - (camPos.y - 90.0f) / 380.0f, 0.30f, 1.0f);

    CMatrix identity;
    rs->SetTransform(storm_render::TransformWorld, identity);
    rs->SetTransform(storm_render::TransformTexture0, identity);
    rs->TextureSet(0, whiteHorses[0]);
    rs->TextureSet(1, -1);

    const int32_t maxWaves = static_cast<int32_t>(sizeof(wh) / sizeof(WhiteHorses));
    for (int32_t i = 0; i < maxWaves; ++i)
    {
        const auto &w = wh[i];
        if (w.textureIndex < 0 || w.curTime <= 0.0f || w.curTime >= 1.0f)
            continue;
        const float dx = w.x - camPos.x;
        const float dz = w.z - camPos.z;
        if (dx * dx + dz * dz > 520.0f * 520.0f)
            continue;

        const float lifeEnv = sinf(w.curTime * 3.14159265f);
        const float alphaF = std::clamp(w.peakAlpha * lifeEnv * heightFade, 0.0f, 1.0f);
        const uint32_t alpha = static_cast<uint32_t>(alphaF * 255.0f);
        if (alpha < 3u)
            continue;

        const uint32_t cr = static_cast<uint32_t>(236.0f - 44.0f * w.stormTint);
        const uint32_t cg = static_cast<uint32_t>(247.0f - 32.0f * w.stormTint);
        const uint32_t cb = static_cast<uint32_t>(255.0f - 18.0f * w.stormTint);
        const uint32_t color = (alpha << 24) | (cr << 16) | (cg << 8) | cb;

        const CVECTOR forward(sinf(w.angle), 0.0f, cosf(w.angle));
        const CVECTOR crestRight(forward.z, 0.0f, -forward.x);
        const float halfW = w.size * (0.55f + 0.40f * w.curTime);
        const float halfH = w.size * (0.22f + 0.10f * lifeEnv);
        const CVECTOR center(w.x, 0.06f, w.z);

#ifdef STORM_METAL_RENDERER_CONSUMERS
        const WdmMetalQuad3D quad{center, crestRight, forward, halfW, halfH, color, {0.0f, 0.06f, 1.0f, 0.88f}};
        if (WdmMetalDrawQuad3D(rs, quad, "WdmWarringShipClouds"))
            continue;
#endif
        Vertex quadVerts[4];
        const CVECTOR p0 = center - crestRight * halfW - forward * halfH;
        const CVECTOR p1 = center + crestRight * halfW - forward * halfH;
        const CVECTOR p2 = center - crestRight * halfW + forward * halfH;
        const CVECTOR p3 = center + crestRight * halfW + forward * halfH;
        quadVerts[0] = {p0.x, p0.y, p0.z, color, 0.0f, 0.06f};
        quadVerts[1] = {p1.x, p1.y, p1.z, color, 1.0f, 0.06f};
        quadVerts[2] = {p2.x, p2.y, p2.z, color, 0.0f, 0.94f};
        quadVerts[3] = {p3.x, p3.y, p3.z, color, 1.0f, 0.94f};
        rs->DrawPrimitiveUP(
            storm_render::PrimitiveTriangleStrip,
            storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
            2, quadVerts, sizeof(Vertex), "WdmWarringShipClouds");
    }
}

void WdmSea::LRender(VDX9RENDER *rs)
{
    if (!weatherSurfacePrimed)
        UpdateWeatherSurface();

    // Base weather-tinted water surface over reflections
    rs->TextureSet(0, baseTexture);
    PresetMain(rs);
    rs->SetRenderState(storm_render::RenderTextureFactor, WDM_SEA_CLR(0xff - WDM_SEA_MBR, 0xff));
    Render(rs, "WdmSeaDraw2");

    // Wind-drifted animated ripple pass (alpha modulated per-vertex by local agitation)
    PresetAnimated(rs);
    Render(rs, "WdmSeaDraw3");

    // Directional wind-driven mini-wave whitecaps
    RenderWhitecaps(rs);

    // Sun glints in clear-sky zones
    if (flareCount > 0)
    {
        CMatrix view;
        rs->GetTransform(storm_render::TransformView, view);
        view.Transposition();
        auto y = view.Pos().y;
        const auto maxy = 135.0f;
        const auto miny = 80.0f;
        if (y < maxy)
        {
            y = (y - miny) / (maxy - miny);
            if (y < 0.0f)
                y = 0.0f;
            y = (1.0f - y) * (1.0f - y);
            const auto c = static_cast<int32_t>(y * 255.0f);
            rs->TextureSet(0, flareTexture);
            rs->SetRenderState(storm_render::RenderTextureFactor, (c << 24) | (c << 16) | (c << 8) | c);
            rs->DrawRects(flareRect, flareCount, "WdmSeaDrawFlare");
        }
    }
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
