#include "core.h"

#include "entity.h"
#include "math_inlines.h"
#include "sea.h"
#include "shared/messages.h"

#include "shared/layers.h"
#include "math3d/plane.h"

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
extern "C" void StormMetalBeginSeaReflectionCube(void*,void*,uint32_t,const float*);
extern "C" void StormMetalCaptureSeaReflectionBackground(void*,void*,uint32_t);
extern "C" void StormMetalCaptureSeaReflectionDepth(void*,void*,uint32_t);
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
    renderer->BeginScene();
    const bool cleared = renderer->SetRenderTarget(surface, depth) == storm_render::result::ok &&
                         renderer->Clear(storm_render::clear::color, color, 1.f) == storm_render::result::ok;
    surface->Release();
    renderer->EndScene();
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
    auto mOldProjection = rs->GetProjection();

    rs->EndScene();
    rs->PushRenderTarget();

    // rs->SetProjection( CMatrix().BuildProjectionMatrix(PI / 2.0f, 256.0f, 256.0f, 1.0f, 4000.0f) );

    auto PlaneHeight = 0.5f;

    const Vector point(0, PlaneHeight, 0), normal(0, 1, 0);
    auto mPlane = Plane(normal, point);

    CMatrix Invertor;
    Invertor.BuildMirrorMatrix(mPlane.N.x, mPlane.N.y, mPlane.N.z, mPlane.D);

    auto mView = rs->GetView();
    auto mViewNew = mView;

    mViewNew = Invertor * mViewNew;

    rs->SetView(mViewNew);

    // for (uint32_t i=0; i<6; i++)
    {
        // if (i == D3DCUBEMAP_FACE_NEGATIVE_Y) continue;
        // if (i != D3DCUBEMAP_FACE_NEGATIVE_Z) continue;

        storm_render::Surface *pReflectionSurface;
        pReflectionSunroad->GetSurfaceLevel(0, &pReflectionSurface);

        rs->BeginScene();
        bool bCool = rs->SetRenderTarget(pReflectionSurface, pZStencil);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, 0x0, 1.0f);

        // CMatrix mView;
        // EnvMap_GetSideMatrix((D3DCUBEMAP_FACES)i, mView);

        // mView.m[3][0] = -(mView.m[0][0] * vCamPos.x - mView.m[1][0] * vCamPos.y + mView.m[2][0] * vCamPos.z);
        // mView.m[3][1] = -(mView.m[0][1] * vCamPos.x - mView.m[1][1] * vCamPos.y + mView.m[2][1] * vCamPos.z);
        // mView.m[3][2] = -(mView.m[0][2] * vCamPos.x - mView.m[1][2] * vCamPos.y + mView.m[2][2] * vCamPos.z);

        // rs->SetView(mView);

        // Render scene here.
        // uint32_t dwSkyCode = MakeHashValue("sky");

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

        rs->EndScene();
        pReflectionSurface->Release();
    }

    rs->PopRenderTarget();
    rs->SetView(mOldView);
    rs->SetProjection(mOldProjection);

    rs->BeginScene();
    mOldView = rs->GetView();

    return true;
}

bool SEA::EnvMap_Render2()
{
    auto mOldView = rs->GetView();
    auto mOldProjection = rs->GetProjection();
    rs->EndScene();
    rs->PushRenderTarget();

    // rs->SetProjection( CMatrix().BuildProjectionMatrix(PI / 2.0f, 256.0f, 256.0f, 1.0f, 4000.0f) );

    auto PlaneHeight = 0.5f;

    const Vector point(0, PlaneHeight, 0), normal(0, 1, 0);
    auto mPlane = Plane(normal, point);

    CMatrix Invertor;
    Invertor.BuildMirrorMatrix(mPlane.N.x, mPlane.N.y, mPlane.N.z, mPlane.D);

    auto mView = rs->GetView();
    CMatrix mViewNew = mView;

    mViewNew = Invertor * mViewNew;

    rs->SetView(mViewNew);

    // rs->SetEffect("FlatSeaReverseCull");
    // Event("SeaReflection");

    // for (uint32_t i=0; i<6; i++)
    {
        // if (i == D3DCUBEMAP_FACE_NEGATIVE_Y) continue;
        // if (i != D3DCUBEMAP_FACE_NEGATIVE_Z) continue;

        storm_render::Surface *pReflectionSurface;
        pReflection->GetSurfaceLevel(0, &pReflectionSurface);

        rs->BeginScene();
        // bool bCool = rs->SetRenderTarget(pEnvMap, i, 0, pZStencil);
        // bool bCool = rs->SetRenderTarget(pEnvMap, i, 0, pZStencil);
        bool bCool = rs->SetRenderTarget(pReflectionSurface, pReflectionSurfaceDepth);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, 0x0, 1.0f);

        // CMatrix mView;
        // EnvMap_GetSideMatrix((D3DCUBEMAP_FACES)i, mView);

        // mView.m[3][0] = -(mView.m[0][0] * vCamPos.x - mView.m[1][0] * vCamPos.y + mView.m[2][0] * vCamPos.z);
        // mView.m[3][1] = -(mView.m[0][1] * vCamPos.x - mView.m[1][1] * vCamPos.y + mView.m[2][1] * vCamPos.z);
        // mView.m[3][2] = -(mView.m[0][2] * vCamPos.x - mView.m[1][2] * vCamPos.y + mView.m[2][2] * vCamPos.z);

        // core.Trace("sea: %.3f, %.3f, %.3f", mView.m[3][0], mView.m[3][1], mView.m[3][2]);
        // rs->SetView(mView);

        // Render scene here.
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION2);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }

        rs->EndScene();
        pReflectionSurface->Release();
    }

    rs->PopRenderTarget();
    rs->SetView(mOldView);
    rs->SetProjection(mOldProjection);

    rs->BeginScene();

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
    CMatrix mOldView = rs->GetView();
    CMatrix mOldProjection = rs->GetProjection();

    rs->EndScene();
    rs->PushRenderTarget();

    rs->SetProjection(CMatrix().BuildProjectionMatrix(PI / 2.0f, 256.0f, 256.0f, 1.0f, 4000.0f));

    bool lowerReady = true;
    const uint32_t firstFace = sunRoadPrimed ? sunRoadFace : 0;
    const uint32_t endFace = sunRoadPrimed ? sunRoadFace + 1 : 6;
    for (uint32_t i = firstFace; i < endFace; i++)
    {
        if (!bUnderSea && i == uint32_t(storm_render::CubeFace::NegativeY))
        {
            if (!sunRoadPrimed)
                lowerReady = clearSeaCubeFace(rs, pSunRoadMap, i, pZStencil, 0u);
            continue;
        }

        rs->BeginScene();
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

        rs->EndScene();
    }

    sunRoadPrimed = lowerReady;
    do
    {
        sunRoadFace = (sunRoadFace + 1) % 6;
    }
    while (!bUnderSea && sunRoadFace == uint32_t(storm_render::CubeFace::NegativeY));

    rs->PopRenderTarget();
    rs->SetView(mOldView);
    rs->SetProjection(mOldProjection);

    rs->BeginScene();
    mOldView = rs->GetView();

    return true;
}

bool SEA::EnvMap_Render()
{
    CMatrix mOldView = rs->GetView();
    CMatrix mOldProjection = rs->GetProjection();
    rs->EndScene();
    rs->PushRenderTarget();

    rs->SetProjection(CMatrix().BuildProjectionMatrix(PI / 2.0f, 256.0f, 256.0f, 1.0f, 4000.0f));

#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    const float captureOrigin[] = {vCamPos.x, -vCamPos.y, vCamPos.z};
    StormMetalBeginSeaReflectionCube(rs->GetNativeDevice(), pEnvMap, bUnderSea ? 0x3fu : 0x37u, captureOrigin);
#endif

    // If the reflected scene has no authored pixel, it recedes into the
    // current sea atmosphere, not a face-dependent debug swatch.
    uint32_t horizonColor = 0;
    rs->GetRenderState(storm_render::RenderFogColor, &horizonColor);
    horizonColor = 0xff000000u | (horizonColor & 0x00ffffffu);
    for (uint32_t i = 0; i < 6; i++)
    {
        if (!bUnderSea && i == uint32_t(storm_render::CubeFace::NegativeY))
        {
            if (!sunRoadPrimed || reflectionLowerColor != horizonColor)
                reflectionLowerColor = clearSeaCubeFace(rs, pEnvMap, i, pZStencil, horizonColor) ? horizonColor : 0u;
            continue;
        }
        // if (i != D3DCUBEMAP_FACE_NEGATIVE_Z) continue;

        rs->BeginScene();
        bool bCool = rs->SetRenderTarget(pEnvMap, i, 0, pZStencil);
        bCool = storm_render::result::ok != rs->Clear(storm_render::clear::depth | storm_render::clear::color, horizonColor, 1.0f);

        CMatrix mView;
        EnvMap_GetSideMatrix(static_cast<storm_render::CubeFace>(i), mView);

        mView.m[3][0] = -(mView.m[0][0] * vCamPos.x - mView.m[1][0] * vCamPos.y + mView.m[2][0] * vCamPos.z);
        mView.m[3][1] = -(mView.m[0][1] * vCamPos.x - mView.m[1][1] * vCamPos.y + mView.m[2][1] * vCamPos.z);
        mView.m[3][2] = -(mView.m[0][2] * vCamPos.x - mView.m[1][2] * vCamPos.y + mView.m[2][2] * vCamPos.z);

        // core.Trace("sea: %.3f, %.3f, %.3f", mView.m[3][0], mView.m[3][1], mView.m[3][2]);
        rs->SetView(mView);

        // Render scene here.
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
        // Current background layer owns sky/clouds/lightning; finite island,
        // sails and ship geometry belong to SEA_REFLECTION2 below.
        StormMetalCaptureSeaReflectionBackground(rs->GetNativeDevice(), pEnvMap, i);
#endif
        {
            auto &&entities = core.GetEntityIds(SEA_REFLECTION2);
            for (auto ent_id : entities)
            {
                core.Send_Message(ent_id, "ll", MSG_SEA_REFLECTION_DRAW, static_cast<int32_t>(bSimpleSea));
            }
        }

        rs->EndScene();
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
        StormMetalCaptureSeaReflectionDepth(rs->GetNativeDevice(), pEnvMap, i);
#endif
    }

    rs->PopRenderTarget();
    rs->SetView(mOldView);
    rs->SetProjection(mOldProjection);

    rs->BeginScene();

    return true;
}
