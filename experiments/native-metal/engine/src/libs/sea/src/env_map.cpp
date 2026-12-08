#include "core.h"

#include "entity.h"
#include "math_inlines.h"
#include "sea.h"
#include "shared/messages.h"

#include "shared/layers.h"
#include "math3d/plane.h"
#include <algorithm>
#include <cmath>

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
extern "C" uint32_t StormMetalBeginSeaReflectionCube(void*,void*,uint32_t,uint32_t,const float*);
extern "C" uint32_t StormMetalSeaReflectionMissingBackgroundMask(void*,void*,uint32_t);
extern "C" void StormMetalCaptureSeaReflectionBackgroundMask(void*,void*,uint32_t);
extern "C" void StormMetalEndSeaReflectionGeometryFace(void*,void*,uint32_t);
extern "C" void StormMetalCaptureSeaReflectionDepthMask(void*,void*,uint32_t);
#endif

namespace
{
// The lower hemisphere is not rendered above the surface, but steep local
// facets and cube-edge filtering still address it. Initialize the color only;
// never submit sky, islands or ships for this face. Bind the surface explicitly:
// the legacy cube overload returns its temporary surface's reference count.
bool clearSeaCubeFace(VDX9RENDER *renderer, storm_render::CubeTexture *cube, uint32_t face,
                      storm_render::Surface *depth, uint32_t color)
{
    storm_render::Surface *surface = nullptr;
    if (!cube || cube->GetCubeMapSurface(static_cast<storm_render::CubeFace>(face), 0, &surface) != storm_render::result::ok)
        return false;
    const bool cleared = renderer->SetRenderTarget(surface, depth) == storm_render::result::ok &&
                         renderer->Clear(storm_render::clear::color, color, 1.f) == storm_render::result::ok;
    surface->Release();
    return cleared;
}
}

void SEA::EnvMap_GetSideMatrix(storm_render::CubeFace Face, CMatrix &mView)
{
    CVECTOR vLookTo, vUp;

    switch (Face)
    {
    case storm_render::CubeFace::PositiveX:
        vLookTo = CVECTOR(1.0f, 0.0f, 0.0f);
        vUp = CVECTOR(0.0f, 1.0f, 0.0f);
        break;
    case storm_render::CubeFace::NegativeX:
        vLookTo = CVECTOR(-1.0f, 0.0f, 0.0f);
        vUp = CVECTOR(0.0f, 1.0f, 0.0f);
        break;
    case storm_render::CubeFace::PositiveY:
        vLookTo = CVECTOR(0.0f, 1.0f, 0.0f);
        vUp = CVECTOR(0.0f, 0.0f, -1.0f);
        break;
    case storm_render::CubeFace::NegativeY:
        vLookTo = CVECTOR(0.0f, -1.0f, 0.0f);
        vUp = CVECTOR(0.0f, 0.0f, 1.0f);
        break;
    case storm_render::CubeFace::PositiveZ:
        vLookTo = CVECTOR(0.0f, 0.0f, 1.0f);
        vUp = CVECTOR(0.0f, 1.0f, 0.0f);
        break;
    case storm_render::CubeFace::NegativeZ:
        vLookTo = CVECTOR(0.0f, 0.0f, -1.0f);
        vUp = CVECTOR(0.0f, 1.0f, 0.0f);
        break;
    }

    mView.BuildViewMatrix(0.0f, vLookTo, vUp);
}

bool SEA::SunRoad_Render2()
{
    auto mOldView = rs->GetView();

    auto PlaneHeight = 0.5f;

    const Vector point(0, PlaneHeight, 0), normal(0, 1, 0);
    auto mPlane = Plane(normal, point);

    CMatrix Invertor;
    Invertor.BuildMirrorMatrix(mPlane.N.x, mPlane.N.y, mPlane.N.z, mPlane.D);

    auto mViewNew = Invertor * mOldView;

    rs->SetView(mViewNew);

    {
        storm_render::Surface *pReflectionSurface;
        pReflectionSunroad->GetSurfaceLevel(0, &pReflectionSurface);

        bool bCool = rs->SetRenderTarget(pReflectionSurface, pZStencil);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, 0x0, 1.0f);

        if (!core.IsLayerFrozen(SEA_REFLECTION2))
        {
            auto &&entities = core.GetEntityIds(SEA_SUNROAD);
            for (auto ent_id : entities)
            {
                const auto hash = core.GetClassCode(ent_id);
                if (hash != dwShipCode && hash != dwSailCode && hash != dwIslandCode)
                {
                    core.Send_Message(ent_id, "ll", MSG_SEA_SUNROAD_DRAW, static_cast<int32_t>(bSimpleSea));
                }
            }
        }

        pReflectionSurface->Release();
    }

    rs->SetView(mOldView);

    return true;
}

bool SEA::EnvMap_Render2()
{
    auto mOldView = rs->GetView();

    auto PlaneHeight = 0.5f;

    const Vector point(0, PlaneHeight, 0), normal(0, 1, 0);
    auto mPlane = Plane(normal, point);

    CMatrix Invertor;
    Invertor.BuildMirrorMatrix(mPlane.N.x, mPlane.N.y, mPlane.N.z, mPlane.D);

    CMatrix mViewNew = Invertor * mOldView;

    rs->SetView(mViewNew);

    {
        storm_render::Surface *pReflectionSurface;
        pReflection->GetSurfaceLevel(0, &pReflectionSurface);

        bool bCool = rs->SetRenderTarget(pReflectionSurface, pReflectionSurfaceDepth);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, 0x0, 1.0f);

        // Render scene here.
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }
        if (!bUnderSea)
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION2);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }
        else
        {
            // When submerged, avoid mirroring player/submerged hulls onto the water surface ahead of camera.
            auto &&entities = core.GetEntityIds(SEA_REFLECTION2);
            for (auto ent_id : entities)
            {
                const auto hash = core.GetClassCode(ent_id);
                if (hash == dwShipCode || hash == dwSailCode) continue;
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }

        pReflectionSurface->Release();
    }

    rs->SetView(mOldView);

    CMatrix mTex;
    mTex.BuildScale(CVECTOR(0.5f, -0.5f, 0.5f));
    mTex.v.pos = CVECTOR(0.5f, 0.5f, 0.5f);

    CMatrix mProj = rs->GetProjection();
    mProj = mProj * mTex;

    CMatrix mCurWorld = rs->GetWorld();
    CMatrix mCurView = rs->GetView();

    mTexProjection = (mCurWorld * mCurView) * mProj;

    return true;
}

bool SEA::SunRoad_Render()
{
    bool lowerReady = true;
    const uint32_t firstFace = sunRoadPrimed ? sunRoadFace : 0;
    const uint32_t endFace = sunRoadPrimed ? sunRoadFace + 1 : 6;
    for (uint32_t i = firstFace; i < endFace; i++)
    {
        if (i == uint32_t(storm_render::CubeFace::NegativeY))
        {
            if (!sunRoadPrimed)
                lowerReady = clearSeaCubeFace(rs, pSunRoadMap, i, nullptr, 0u);
            continue;
        }

        bool bCool = rs->SetRenderTarget(pSunRoadMap, i, 0, pZStencil);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, 0x0, 1.0f);

        CMatrix mView;
        EnvMap_GetSideMatrix(static_cast<storm_render::CubeFace>(i), mView);

        mView.m[3][0] = -(mView.m[0][0] * vCamPos.x - mView.m[1][0] * vCamPos.y + mView.m[2][0] * vCamPos.z);
        mView.m[3][1] = -(mView.m[0][1] * vCamPos.x - mView.m[1][1] * vCamPos.y + mView.m[2][1] * vCamPos.z);
        mView.m[3][2] = -(mView.m[0][2] * vCamPos.x - mView.m[1][2] * vCamPos.y + mView.m[2][2] * vCamPos.z);

        rs->SetView(mView);

        // Render scene here.
        if (!core.IsLayerFrozen(SEA_REFLECTION2))
        {
            auto &&entities = core.GetEntityIds(SEA_SUNROAD);
            for (auto ent_id : entities)
            {
                const auto hash = core.GetClassCode(ent_id);
                if (hash != dwShipCode && hash != dwSailCode && hash != dwIslandCode)
                {
                    core.Send_Message(ent_id, "ll", MSG_SEA_SUNROAD_DRAW, static_cast<int32_t>(bSimpleSea));
                }
            }
        }
    }

    sunRoadPrimed = lowerReady;
    do
    {
        sunRoadFace = (sunRoadFace + 1) % 6;
    }
    while (sunRoadFace == uint32_t(storm_render::CubeFace::NegativeY));

    return true;
}

bool SEA::EnvMap_Render()
{
    const float captureOrigin[] = {
        vCamPos.x,
        bUnderSea ? std::max(1.5f, WaveXZ(vCamPos.x, vCamPos.z) + 1.5f) : std::min(-vCamPos.y, -0.5f),
        vCamPos.z
    };
    const CVECTOR currentOrigin(captureOrigin[0], captureOrigin[1], captureOrigin[2]);
    const uint32_t expectedMask = 0x37u;

    // If the reflected scene has no authored pixel, it recedes into the
    // current sea atmosphere, not a face-dependent debug swatch.
    uint32_t horizonColor = 0;
    rs->GetRenderState(storm_render::RenderFogColor, &horizonColor);
    horizonColor = 0xff000000u | (horizonColor & 0x00ffffffu);

    auto channelDelta = [](uint32_t a, uint32_t b) {
        const int dr = std::abs(int((a >> 16) & 255u) - int((b >> 16) & 255u));
        const int dg = std::abs(int((a >> 8) & 255u) - int((b >> 8) & 255u));
        const int db = std::abs(int(a & 255u) - int(b & 255u));
        return std::max({dr, dg, db});
    };

    const CVECTOR deltaOrigin = currentOrigin - envMapLastOrigin;
    const CVECTOR deltaGeoOrigin = currentOrigin - envMapLastGeoOrigin;
    const float deltaSq = ~deltaOrigin;
    const float deltaGeoSq = ~deltaGeoOrigin;
    // Keep all 5 geometry faces synchronized at currentOrigin each frame to
    // prevent stale-face clipping/tearing, while rotating sky background passes
    // (1 face/frame after initial prime; StormMetalCaptureSeaReflectionBackgroundMask
    // blits the cached sky background onto the remaining geometry-dirty faces).
    const bool skyFullPrime = !envMapPrimed || (bUnderSea != envMapLastUnderSea) ||
                              (bSimpleSea != envMapLastSimpleSea) ||
                              (channelDelta(horizonColor, envMapLastHorizonColor) >= 2);
    uint32_t skyMask = 0;
    if (skyFullPrime)
    {
        skyMask = expectedMask;
    }
    else
    {
        for (uint32_t step = 0; step < 6; ++step)
        {
            const uint32_t f = (envMapFaceCursor + step) % 6u;
            if (expectedMask & (1u << f))
            {
                skyMask = (1u << f);
                envMapFaceCursor = (f + 1u) % 6u;
                break;
            }
        }
    }

    const bool syncGeo = true;
    CVECTOR passOrigin = currentOrigin;
    uint32_t dirtyMask = expectedMask;

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    const float passOriginArr[] = {passOrigin.x, passOrigin.y, passOrigin.z};
    if (const uint32_t backendMask = StormMetalBeginSeaReflectionCube(rs->GetNativeDevice(), pEnvMap, expectedMask, expectedMask, passOriginArr))
    {
        dirtyMask = backendMask;
        skyMask |= StormMetalSeaReflectionMissingBackgroundMask(rs->GetNativeDevice(), pEnvMap, dirtyMask);
    }
    else
    {
        dirtyMask = expectedMask;
        skyMask = expectedMask;
        passOrigin = currentOrigin;
    }
#else
    skyMask = expectedMask;
    passOrigin = currentOrigin;
#endif

    const uint32_t lowerClearColor = bUnderSea ? 0xff031a24u : horizonColor;
    if (!envMapPrimed || reflectionLowerColor != lowerClearColor)
    {
        reflectionLowerColor = clearSeaCubeFace(rs, pEnvMap, uint32_t(storm_render::CubeFace::NegativeY), nullptr, lowerClearColor) ? lowerClearColor : 0u;
    }

    auto setCubeFaceView = [&](uint32_t i) {
        CMatrix mView;
        EnvMap_GetSideMatrix(static_cast<storm_render::CubeFace>(i), mView);
        mView.m[3][0] = -(mView.m[0][0] * passOrigin.x + mView.m[1][0] * passOrigin.y + mView.m[2][0] * passOrigin.z);
        mView.m[3][1] = -(mView.m[0][1] * passOrigin.x + mView.m[1][1] * passOrigin.y + mView.m[2][1] * passOrigin.z);
        mView.m[3][2] = -(mView.m[0][2] * passOrigin.x + mView.m[1][2] * passOrigin.y + mView.m[2][2] * passOrigin.z);
        rs->SetView(mView);
    };

    // Pass 1: Background sky/clouds/lightning without depth for skyMask faces.
    for (uint32_t i = 0; i < 6; i++)
    {
        if (!(skyMask & (1u << i)))
            continue;
        rs->SetRenderTarget(pEnvMap, i, 0, nullptr);
        rs->Clear(storm_render::clear::color, horizonColor, 1.0f);
        setCubeFaceView(i);
        auto &&entities = core.GetEntityIds(SEA_REFLECTION);
        for (auto ent_id : entities)
        {
            core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
        }
    }

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    // Current background layer owns sky/clouds/lightning; finite island,
    // sails and ship geometry belong to SEA_REFLECTION2 below.
    StormMetalCaptureSeaReflectionBackgroundMask(rs->GetNativeDevice(), pEnvMap, skyMask);
#endif

    // Pass 2: Finite geometry into pEnvMap + per-face depth slice for all dirty faces.
    for (uint32_t i = 0; i < 6; i++)
    {
        if (!(dirtyMask & (1u << i)))
            continue;
        rs->SetRenderTarget(pEnvMap, i, 0, pZStencil);
        rs->Clear(storm_render::clear::depth, horizonColor, 1.0f);
        setCubeFaceView(i);
        auto &&entities = core.GetEntityIds(SEA_REFLECTION2);
        for (auto ent_id : entities)
        {
            if (bUnderSea)
            {
                const auto hash = core.GetClassCode(ent_id);
                if (hash == dwShipCode || hash == dwSailCode) continue;
            }
            core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
        }
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
        StormMetalEndSeaReflectionGeometryFace(rs->GetNativeDevice(), pEnvMap, i);
#endif
    }

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    StormMetalCaptureSeaReflectionDepthMask(rs->GetNativeDevice(), pEnvMap, dirtyMask);
#endif

    if (syncGeo)
    {
        envMapLastGeoOrigin = passOrigin;
        envMapGeoAge = 0u;
    }
    else
    {
        ++envMapGeoAge;
    }
    envMapPrimed = true;
    envMapLastUnderSea = bUnderSea;
    envMapLastSimpleSea = bSimpleSea;
    envMapLastHorizonColor = horizonColor;
    envMapLastOrigin = currentOrigin;

    return true;
}
