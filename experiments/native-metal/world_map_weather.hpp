#pragma once
#include "core.h"
#include "weather_engine.hpp"
#include "weather_base.h"
#include "wdm_render_object.h"
#include "wdm_objects.h"
#include "world_map.h"
#include "world_map_resources.hpp"
#include "sea_atlas.hpp"
#include "metal_world_map_bridge.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

// WEATHER owns fronts and their calendar. This projects the same multi-zone
// cells onto the WorldMap with cloud decks, slanted rain curtains, lightning,
// open-sea fog fronts, and coastal/mini-island mist banks around islands & bays.
class WdmWeatherRegions final : public WdmRenderObject
{
    static constexpr unsigned puffs = 18;
    struct MistAnchor
    {
        float x = 0.f;
        float z = 0.f;
        float radius = 18.f;
        uint32_t seed = 1u;
    };

    std::array<RS_RECT, storm_weather::Engine::frontCount * puffs> cloudRects{};
    std::vector<MistAnchor> mistAnchors;
    const storm_sea_atlas::Layout *cachedAtlas = nullptr;
    bool anchorsPrimed = false;
    storm_render::VertexLayout *declaration = nullptr;
    int32_t cloudTexture = -1, cloudLight = -1, lightningTexture = -1;
    int32_t rainTexture = -1, mistTexture = -1;
    double animationSeconds = 0.0;

    static float noise(uint32_t id, unsigned index)
    {
        uint32_t v = id ^ (index * 0x9e3779b9u);
        v ^= v >> 16;
        v *= 0x7feb352du;
        v ^= v >> 15;
        v *= 0x846ca68bu;
        v ^= v >> 16;
        return float(v >> 8) / 16777216.f;
    }

    static uint32_t hashString(const char *s)
    {
        uint32_t h = 2166136261u;
        if (!s)
            return h;
        while (*s)
        {
            h ^= static_cast<uint8_t>(*s++);
            h *= 16777619u;
        }
        return h ? h : 1u;
    }

    static float smooth01(float value)
    {
        const float t = std::clamp(value, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    void ensureMistAnchors()
    {
        const auto *atlas = storm_map_resources::ActiveAtlas();
        if (anchorsPrimed && atlas == cachedAtlas && !mistAnchors.empty())
            return;

        mistAnchors.clear();
        cachedAtlas = atlas;
        if (atlas && !atlas->Regions().empty())
        {
            mistAnchors.reserve(atlas->Regions().size() * 2);
            for (const auto &region : atlas->Regions())
            {
                const float ox = static_cast<float>(region.mapOrigin[0]);
                const float oz = static_cast<float>(region.mapOrigin[1]);
                if (!std::isfinite(ox) || !std::isfinite(oz))
                    continue;
                const uint32_t seed = hashString(region.id.c_str());
                mistAnchors.push_back({ox, oz, 19.f + 7.f * noise(seed, 1), seed});
                if (!region.approaches.empty())
                {
                    const float ax = 0.65f * ox + 0.35f * static_cast<float>(region.approaches.front()[0]);
                    const float az = 0.65f * oz + 0.35f * static_cast<float>(region.approaches.front()[1]);
                    const float d2 = (ax - ox) * (ax - ox) + (az - oz) * (az - oz);
                    if (d2 > 36.f)
                    {
                        mistAnchors.push_back({ax, az, 15.f + 5.f * noise(seed, 2), seed ^ 0x5bd1e995u});
                    }
                }
            }
            anchorsPrimed = true;
            return;
        }

        auto *root = (wdmObjects && wdmObjects->wm) ? wdmObjects->wm->AttributesPointer : nullptr;
        auto *islandsAttr = root ? root->FindAClass(root, "islands") : nullptr;
        if (islandsAttr)
        {
            const uint32_t count = islandsAttr->GetAttributesNum();
            for (uint32_t i = 0; i < count; ++i)
            {
                auto *isl = islandsAttr->GetAttributeClass(i);
                auto *pos = isl ? isl->FindAClass(isl, "position") : nullptr;
                if (!pos)
                    continue;
                const float ox = pos->GetAttributeAsFloat("rx", pos->GetAttributeAsFloat("x", 0.f));
                const float oz = pos->GetAttributeAsFloat("rz", pos->GetAttributeAsFloat("z", 0.f));
                const uint32_t seed = hashString(isl->GetThisName());
                mistAnchors.push_back({ox, oz, 18.f + 6.f * noise(seed, 3), seed});
            }
            anchorsPrimed = !mistAnchors.empty();
        }
    }

    float diurnalCoastalMist() const
    {
        if (!wdmObjects || wdmObjects->attrHour[0] < '0' || wdmObjects->attrHour[0] > '9')
            return 0.14f;
        const float h = static_cast<float>(std::clamp(std::atoi(wdmObjects->attrHour), 0, 23));
        // Tropical dawn (04..09) and dusk/night cooling produce thicker bay & archipelago mist
        const float dawn = std::exp(-0.5f * ((h - 6.5f) / 2.6f) * ((h - 6.5f) / 2.6f));
        const float night = (h >= 19.f) ? smooth01((h - 19.f) / 3.5f) : (h <= 5.f ? smooth01((5.5f - h) / 3.5f) : 0.f);
        return std::clamp(0.09f + 0.22f * std::max(dawn, 0.75f * night), 0.08f, 0.34f);
    }

    void drawCoastalAndSeaMist(
        VDX9RENDER *rs,
        WEATHER_BASE *weather,
        const std::array<storm_weather::Front, storm_weather::Engine::frontCount> &fronts,
        const std::array<bool, storm_weather::Engine::frontCount> &frontValid,
        const CVECTOR &camera,
        float zoom)
    {
        if (mistTexture < 0)
            return;
        ensureMistAnchors();

        CMatrix identity;
        rs->SetTransform(storm_render::TransformWorld, identity);
        rs->SetTransform(storm_render::TransformTexture0, identity);
        rs->TextureSet(0, mistTexture);
        rs->TextureSet(1, -1);

        const float baseDiurnal = diurnalCoastalMist();
        // Visible both in close ship sailing view (subtle atmospheric veil) and strategic zoom
        const float mistViewGain = 0.42f + 0.58f * zoom;
        const float maxDist2 = (460.f + 680.f * zoom) * (460.f + 680.f * zoom);
        const float t = static_cast<float>(animationSeconds);

        const auto sampleMistFronts = [&](float x, float z) {
            float m = 0.f;
            for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
            {
                if (!frontValid[slot] || fronts[slot].mist <= 0.01f || fronts[slot].radius <= 1.f)
                    continue;
                const float dx = (x - fronts[slot].x) / fronts[slot].radius;
                const float dz = (z - fronts[slot].z) / fronts[slot].radius;
                const float k = smooth01(1.f - dx * dx - dz * dz);
                m = 1.f - (1.f - m) * (1.f - fronts[slot].mist * k);
            }
            return m;
        };

        // 1. Coastal, harbor bay & mini-island mist banks
        for (const auto &anchor : mistAnchors)
        {
            const float cdx = anchor.x - camera.x;
            const float cdz = anchor.z - camera.z;
            if (cdx * cdx + cdz * cdz > maxDist2)
                continue;

            float rain = 0.f, storm = 0.f, coverage = 0.25f;
            CVECTOR windDir(0.f, 0.f, 1.f);
            float windSpeed = 8.f;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
            weather->GetWeatherAt(anchor.x, anchor.z, rain, storm, coverage);
            windSpeed = weather->GetWindAt(anchor.x, anchor.z, windDir);
#endif
            const float wLen = std::sqrt(windDir.x * windDir.x + windDir.z * windDir.z);
            const float wx = wLen > 1e-4f ? windDir.x / wLen : -0.85f;
            const float wz = wLen > 1e-4f ? windDir.z / wLen : 0.52f;
            const float worldSpan = (wdmObjects && wdmObjects->worldSizeX > 0.f)
                ? std::min(wdmObjects->worldSizeX, wdmObjects->worldSizeZ)
                : 2300.f;
            const auto oro = storm_weather::evaluateOrography(anchor.x, anchor.z, wx, wz, worldSpan);
            const float frontMist = sampleMistFronts(anchor.x, anchor.z);
            // Sheltered leeward bays (Beliz, Maracaibo, Guadeloupe, Gonave) retain thicker coastal mist,
            // while exposed windward capes disperse fair-weather mist faster under brisk trade winds.
            const float windCalm = std::clamp(
                1.f - 0.55f * std::clamp((windSpeed - 12.f) / 16.f, 0.f, 1.f) +
                0.28f * oro.leeShelter - 0.16f * oro.windwardUplift,
                0.20f, 1.25f);
            const float shelteredMist = (0.22f * oro.bayMistRetention + 0.10f * oro.leeShelter) *
                (1.f - 0.65f * std::clamp(storm, 0.f, 1.f));
            const float intensity = std::clamp(
                baseDiurnal * windCalm + shelteredMist + 0.62f * frontMist + 0.34f * rain +
                0.16f * std::max(0.f, coverage - 0.42f),
                0.f, 0.86f);
            if (intensity < 0.07f)
                continue;

            for (unsigned layer = 0; layer < 3; ++layer)
            {
                const float phase = std::fmod(t * (0.045f + 0.015f * layer) + noise(anchor.seed, 10 + layer), 1.f);
                const float pulse = 0.72f + 0.28f * std::sin((phase + noise(anchor.seed, 20 + layer)) * 6.2831853f);
                const float drift = (phase - 0.5f) * anchor.radius * 0.55f;
                const float spreadAng = noise(anchor.seed, 30 + layer) * 6.2831853f;
                const float spreadRad = anchor.radius * (0.20f + 0.28f * noise(anchor.seed, 40 + layer));

                const CVECTOR center(
                    anchor.x + std::sin(spreadAng) * spreadRad + wx * drift,
                    2.4f + 1.45f * static_cast<float>(layer),
                    anchor.z + std::cos(spreadAng) * spreadRad + wz * drift);

                const float rot = noise(anchor.seed, 50 + layer) * 6.2831853f +
                                  t * 0.03f * ((layer & 1u) ? 1.f : -1.f);
                const CVECTOR axisX(std::cos(rot), 0.f, -std::sin(rot));
                const CVECTOR axisY(std::sin(rot), 0.05f, std::cos(rot));
                const float halfW = anchor.radius * (0.85f + 0.22f * layer);
                const float halfH = anchor.radius * (0.62f + 0.18f * layer);

                const float alphaF = std::clamp(intensity * mistViewGain * pulse * (0.46f - 0.07f * layer), 0.f, 0.56f);
                const uint32_t alpha = static_cast<uint32_t>(alphaF * 255.f);
                if (alpha < 4u)
                    continue;

                const float wetShade = std::clamp(0.55f * rain + 0.45f * storm, 0.f, 1.f);
                const uint32_t cr = static_cast<uint32_t>(224.f - 48.f * wetShade);
                const uint32_t cg = static_cast<uint32_t>(235.f - 42.f * wetShade);
                const uint32_t cb = static_cast<uint32_t>(242.f - 32.f * wetShade);
                const uint32_t color = (alpha << 24) | (cr << 16) | (cg << 8) | cb;

                const WdmMetalQuad3D quad{center, axisX, axisY, halfW, halfH, color, {0.f, 0.f, 1.f, 1.f}};
                WdmMetalDrawQuad3D(rs, quad, "WdmWarringShipClouds");
            }
        }

        // 2. Open-sea advection fog & mist banks inside active mist fronts
        for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
        {
            if (!frontValid[slot])
                continue;
            const auto &front = fronts[slot];
            const float seaFog = std::max(front.mist, 0.35f * front.rain * (1.f - 0.5f * front.storm));
            if (seaFog < 0.12f || front.radius <= 1.f)
                continue;

            for (unsigned bank = 0; bank < 6; ++bank)
            {
                const float ang = noise(front.id, 400 + bank * 3) * 6.2831853f;
                const float rad = std::sqrt(noise(front.id, 401 + bank * 3)) * 0.58f * front.radius;
                const CVECTOR center(
                    front.x + std::sin(ang) * rad,
                    3.8f + 1.1f * (bank % 3),
                    front.z + std::cos(ang) * rad);
                const float cdx = center.x - camera.x;
                const float cdz = center.z - camera.z;
                if (cdx * cdx + cdz * cdz > maxDist2 * 1.35f)
                    continue;

                const float rot = front.windAngle + noise(front.id, 402 + bank * 3) * 3.14159f +
                                  t * 0.02f * ((bank & 1u) ? 1.f : -1.f);
                const CVECTOR axisX(std::cos(rot), 0.f, -std::sin(rot));
                const CVECTOR axisY(std::sin(rot), 0.04f, std::cos(rot));
                const float halfW = front.radius * (0.24f + 0.08f * noise(front.id, 430 + bank));
                const float halfH = halfW * 0.72f;
                const float radialFade = 1.f - (rad / (0.65f * front.radius)) * (rad / (0.65f * front.radius));
                const float alphaF = std::clamp(seaFog * mistViewGain * radialFade * 0.36f, 0.f, 0.44f);
                const uint32_t alpha = static_cast<uint32_t>(alphaF * 255.f);
                if (alpha < 4u)
                    continue;

                const uint32_t color = (alpha << 24) | 0x00d4e0e8u;
                const WdmMetalQuad3D quad{center, axisX, axisY, halfW, halfH, color, {0.f, 0.f, 1.f, 1.f}};
                WdmMetalDrawQuad3D(rs, quad, "WdmWarringShipClouds");
            }
        }
    }

    void drawRainCurtains(
        VDX9RENDER *rs,
        const std::array<storm_weather::Front, storm_weather::Engine::frontCount> &fronts,
        const std::array<bool, storm_weather::Engine::frontCount> &frontValid,
        const CVECTOR &camera,
        const CMatrix &cameraView,
        float opacity)
    {
        if (rainTexture < 0)
            return;

        CMatrix identity;
        rs->SetTransform(storm_render::TransformWorld, identity);
        rs->SetTransform(storm_render::TransformTexture0, identity);
        rs->TextureSet(0, rainTexture);
        rs->TextureSet(1, -1);

        const float t = static_cast<float>(animationSeconds);
        const float rainVisibility = std::clamp(0.28f + 0.56f * opacity, 0.22f, 0.84f);
        // Foreshorten vertical rain shafts when looking steeply downward so they
        // read as soft atmospheric shower veils instead of long white diagonal bars.
        const float lookDown = std::clamp(std::fabs(cameraView.Vz().y), 0.f, 1.f);
        const float curtainHalfH = 7.4f - 3.6f * lookDown;
        const float curtainCenterY = 7.8f - 2.6f * lookDown;
        const float pitchAlpha = 1.0f - 0.38f * lookDown;

        for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
        {
            if (!frontValid[slot])
                continue;
            const auto &front = fronts[slot];
            if (front.rain <= 0.14f || front.radius <= 1.f)
                continue;

            const float windX = std::sin(front.windAngle);
            const float windZ = std::cos(front.windAngle);
            const float slant = (0.10f + 0.16f * front.storm + 0.08f * front.rain) * (1.0f - 0.45f * lookDown);
            CVECTOR axisY(-windX * slant, -1.0f, -windZ * slant);
            const float ayLen = std::sqrt(~axisY);
            if (ayLen > 1e-5f)
                axisY *= (1.0f / ayLen);

            const unsigned shaftCount = 5u + static_cast<unsigned>(std::round(6.0f * front.rain));
            for (unsigned s = 0; s < shaftCount; ++s)
            {
                const float baseAng = noise(front.id, 600 + s * 4) * 6.2831853f;
                const float baseRad = std::sqrt(noise(front.id, 601 + s * 4)) * 0.52f;
                const float driftCycle = std::fmod(t * (0.08f + 0.05f * front.storm) + noise(front.id, 602 + s * 4), 1.f) - 0.5f;
                const float cx = front.x + (std::sin(baseAng) * baseRad + windX * driftCycle * 0.20f) * front.radius;
                const float cz = front.z + (std::cos(baseAng) * baseRad + windZ * driftCycle * 0.20f) * front.radius;

                const float cdx = cx - camera.x;
                const float cdz = cz - camera.z;
                if (cdx * cdx + cdz * cdz > 1350.f * 1350.f)
                    continue;

                const float worldSpan = (wdmObjects && wdmObjects->worldSizeX > 0.f)
                    ? std::min(wdmObjects->worldSizeX, wdmObjects->worldSizeZ)
                    : 2300.f;
                const auto oro = storm_weather::evaluateOrography(cx, cz, windX, windZ, worldSpan);
                const float oroRainGain = std::clamp(1.f + 0.30f * oro.windwardUplift - 0.20f * oro.leeShelter, 0.68f, 1.32f);

                const CVECTOR center(cx, curtainCenterY, cz);
                CVECTOR toCam = camera - center;
                CVECTOR axisX = toCam ^ axisY;
                const float axLen2 = ~axisX;
                if (axLen2 > 1e-5f)
                    axisX *= (1.0f / std::sqrt(axLen2));
                else
                    axisX = cameraView.Vx();

                const float coreWeight = 1.f - baseRad * baseRad;
                const float pulse = 0.84f + 0.16f * std::sin(t * 1.6f + noise(front.id, 603 + s * 4) * 6.2831853f);
                const float alphaF = std::clamp(front.rain * oroRainGain * rainVisibility * pitchAlpha * coreWeight * pulse * 0.24f, 0.f, 0.26f);
                const uint32_t alpha = static_cast<uint32_t>(alphaF * 255.f);
                if (alpha < 4u)
                    continue;

                const float vScroll = -std::fmod(t * (1.20f + 0.55f * front.rain) + noise(front.id, 700 + s), 1.0f);
                const float halfW = front.radius * (0.14f + 0.06f * noise(front.id, 740 + s));
                const uint32_t shadeR = static_cast<uint32_t>(156.f - 24.f * front.storm);
                const uint32_t shadeG = static_cast<uint32_t>(178.f - 20.f * front.storm);
                const uint32_t shadeB = static_cast<uint32_t>(204.f - 14.f * front.storm);
                const uint32_t color = (alpha << 24) | (shadeR << 16) | (shadeG << 8) | shadeB;

                const WdmMetalQuad3D curtain{center, axisX, axisY, halfW, curtainHalfH, color, {0.f, vScroll, 1.f, 1.0f}};
                WdmMetalDrawQuad3D(rs, curtain, "WdmRain");
            }
        }
    }

    void drawClouds(VDX9RENDER *rs, unsigned count, int32_t light)
    {
        if (!count || light < 0)
            return;
        rs->SetVertexDeclaration(declaration);
        rs->TextureSet(0, cloudTexture);
        rs->TextureSet(1, light);
        CMatrix view, constants;
        rs->GetTransform(storm_render::TransformView, view);
        view.Transposition();
        rs->GetTransform(storm_render::TransformProjection, constants);
        rs->SetVertexShaderConstantF(0, constants, 4);
        constants.matrix[0] = view.matrix[1];
        constants.matrix[1] = view.matrix[5];
        constants.matrix[2] = view.matrix[9];
        constants.matrix[3] = view.matrix[13] - 24.f;
        constants.matrix[4] = 40.f * 1.4f;
        constants.matrix[5] = 0.f;
        constants.matrix[6] = 200.f * 1.4f;
        constants.matrix[7] = .5f;
        constants.matrix[8] = .8f;
        constants.matrix[9] = .6f;
        constants.matrix[10] = 1.f;
        constants.matrix[11] = 1.f;
        rs->SetVertexShaderConstantF(4, constants, 3);
        rs->DrawRects(cloudRects.data(), count, "WdmClouds", 2, 2);
    }

  public:
    void Update(float deltaSeconds) override
    {
        if (std::isfinite(deltaSeconds) && deltaSeconds > 0.f)
            animationSeconds += deltaSeconds;
    }

    WdmWeatherRegions()
    {
        auto *rs = wdmObjects->rs;
        cloudTexture = rs->TextureCreate("\\WorldMap\\clouds.tga");
        cloudLight = rs->TextureCreate("\\WorldMap\\cloudslight.tga");
        lightningTexture = rs->TextureCreate("\\WorldMap\\lightnings.tga");
        rainTexture = rs->TextureCreate("\\WorldMap\\rain.tga");
        mistTexture = rs->TextureCreate("\\WorldMap\\csmoke.tga");
        const storm_render::VertexElement elements[] = {
            {0, 0, storm_render::VertexComponent::Float3, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Position, 0},
            {0, 12, storm_render::VertexComponent::Color, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Color, 0},
            {0, 16, storm_render::VertexComponent::Float2, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 0},
            storm_render::vertexLayoutTerminator()};
        rs->CreateVertexDeclaration(elements, &declaration);
    }

    ~WdmWeatherRegions() override
    {
        auto *rs = wdmObjects->rs;
        for (int32_t texture : {cloudTexture, cloudLight, lightningTexture, rainTexture, mistTexture})
            if (texture >= 0)
                rs->TextureRelease(texture);
        if (declaration)
            declaration->Release();
    }

    void LRender(VDX9RENDER *rs) override
    {
        const auto id = core.GetEntityId("weather");
        if (!id || !rs || !wdmObjects || !declaration || cloudTexture < 0)
            return;
        auto *weather = static_cast<WEATHER_BASE *>(core.GetEntityPointer(id));
        if (!weather)
            return;

        CMatrix view;
        rs->GetTransform(storm_render::TransformView, view);
        CVECTOR camera;
        view.MulToInv(CVECTOR(0.f), camera);
        CMatrix cameraView(view);
        cameraView.Transposition();

        // The native Tab overview rises to 500; ship view starts around 50..60.
        float zoom = std::clamp((camera.y - 60.f) / 360.f, 0.f, 1.f);
        zoom = zoom * zoom * (3.f - 2.f * zoom);
        const float opacity = .14f + .81f * zoom;

        std::array<storm_weather::Front, storm_weather::Engine::frontCount> fronts{};
        std::array<bool, storm_weather::Engine::frontCount> frontValid{};
        for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
        {
            frontValid[slot] = weather->GetWeatherFront(slot, fronts[slot]) && fronts[slot].coverage > .01f;
        }

        // Low-lying coastal/mini-island mist banks and open-sea fog fronts (y = 2.4..6.0)
        drawCoastalAndSeaMist(rs, weather, fronts, frontValid, camera, zoom);

        // Wind-slanted rain curtains beneath precipitating fronts (y = 1.0..22.0)
        drawRainCurtains(rs, fronts, frontValid, camera, cameraView, opacity);

        // Multi-zone cloud decks (y = 22.8..25.4)
        unsigned cloudCount = 0;
        const float t = static_cast<float>(animationSeconds);
        const float worldSpan = (wdmObjects && wdmObjects->worldSizeX > 0.f)
            ? std::min(wdmObjects->worldSizeX, wdmObjects->worldSizeZ)
            : 2300.f;
        for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
        {
            if (!frontValid[slot])
                continue;
            const auto &front = fronts[slot];
            const float fwx = std::sin(front.windAngle);
            const float fwz = std::cos(front.windAngle);
            // Cyclonic storms spin counter-clockwise in the Northern Hemisphere.
            const float swirlDir = (front.storm >= 0.35f) ? -1.f : ((slot & 1u) ? 1.f : -1.f);
            const float swirlRate = (front.storm >= 0.35f) ? (0.024f + 0.045f * front.storm) : 0.012f;
            for (unsigned puff = 0; puff < puffs; ++puff)
            {
                const float baseNoise = noise(front.id, puff * 4 + 1);
                const float radial = (front.storm >= 0.65f)
                    ? (0.14f + std::sqrt(baseNoise) * 0.58f)
                    : (std::sqrt(baseNoise) * 0.70f);
                const float angle = noise(front.id, puff * 4) * 6.2831853f +
                                    swirlRate * t * (0.4f + front.storm) * ((front.storm >= 0.35f) ? swirlDir : ((puff & 1u) ? 1.f : -1.f));
                auto &r = cloudRects[cloudCount++];
                const float px = front.x + std::sin(angle) * radial * front.radius;
                const float pz = front.z + std::cos(angle) * radial * front.radius;
                const auto oro = storm_weather::evaluateOrography(px, pz, fwx, fwz, worldSpan);
                const float oroCoverGain = std::clamp(1.f + 0.20f * oro.windwardUplift - 0.12f * oro.leeShelter, 0.78f, 1.24f);
                const float layerY = 23.0f + 2.2f * noise(front.id, puff * 4 + 2) + 0.9f * oro.windwardUplift;
                r.vPos = CVECTOR(px, layerY, pz);
                r.fSize = front.radius * (.26f + .10f * noise(front.id, puff * 4 + 2));
                r.fAngle = noise(front.id, puff * 4 + 3) * 6.2831853f +
                           t * (0.018f + 0.032f * front.storm) * ((front.storm >= 0.35f) ? swirlDir : ((puff & 1u) ? 1.f : -1.f));
                r.dwSubTexture = puff % 4;
                const float puffCover = std::clamp(front.coverage * oroCoverGain, 0.f, 1.f);
                const uint32_t alpha = uint32_t(255.f * opacity * puffCover * (1.f - radial * radial));
                const float core = 1.f - radial * radial;
                const float effectiveRain = std::clamp(front.rain * (1.f + 0.25f * oro.windwardUplift), 0.f, 1.f);
                const uint32_t shade = uint32_t(245.f - (95.f * effectiveRain + 34.f * front.storm) * core);
                const uint32_t size = uint32_t(255.f * std::clamp((r.fSize - 40.f) / 200.f, 0.f, 1.f));
                r.dwColor = (alpha << 24) | (shade << 16) | size;
            }
        }
        drawClouds(rs, cloudCount, cloudLight);

        // Storm lightning bolts across active thunderstorm cores
        if (lightningTexture >= 0)
        {
            for (unsigned slot = 0; slot < storm_weather::Engine::frontCount; ++slot)
            {
                if (!frontValid[slot])
                    continue;
                const auto &front = fronts[slot];
                if (front.storm < .45f)
                    continue;
                const double cycle = 7.5 - 3.0 * double(std::clamp(front.storm, 0.f, 1.f));
                const double rawClock = animationSeconds + double(noise(front.id, 190)) * 11.0;
                const auto strikeIndex = static_cast<unsigned>(std::floor(rawClock / cycle));
                const float phase = static_cast<float>(std::fmod(rawClock, cycle));
                if (phase > .18f)
                    continue;
                const float strikeAng = noise(front.id ^ strikeIndex, 210) * 6.2831853f;
                const float strikeRad = std::sqrt(noise(front.id ^ strikeIndex, 211)) * 0.36f * front.radius;
                const float lx = front.x + std::sin(strikeAng) * strikeRad;
                const float lz = front.z + std::cos(strikeAng) * strikeRad;
                rs->TextureSet(0, lightningTexture);
                rs->TextureSet(1, -1);
                const uint32_t color = (uint32_t(215.f * std::max(0.35f, opacity) * front.storm) << 24) | 0x00e0e8ffu;
                const WdmMetalQuad3D bolt{{lx, 12.f, lz}, cameraView.Vx(),
                    {0.f, -1.f, 0.f}, 6.f, 12.f, color,
                    {float((front.id + strikeIndex) % 4) * .25f, .01f, .25f, .98f}};
                WdmMetalDrawQuad3D(rs, bolt, "WdmLightning");
            }
        }
    }
};
