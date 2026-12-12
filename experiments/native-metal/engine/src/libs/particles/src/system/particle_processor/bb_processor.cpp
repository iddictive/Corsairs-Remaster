#include "bb_processor.h"

#include "core.h"
#include "math_inlines.h"

#include "../../i_common/i_emitter.h"
#include "../../i_common/names.h"
#include "../data_source/data_color.h"
#include "../data_source/data_bool.h"
#include "../data_source/data_graph.h"
#include "../data_source/data_string.h"
#include "../data_source/data_uv.h"
#include "../particle_system/particle_system.h"
#include "physic.h"
#include "string_compare.hpp"
#ifdef STORM_METAL_PARTICLE_BRIDGE
#include "shared/visual_effect_budget.hpp"
#endif

// How many billboards can there be
#define MAX_BILLBOARDS 4096

#define UV_TX1 0
#define UV_TX2 2
#define UV_TY1 3
#define UV_TY2 1

/*
The coefficient of LOD-ing of particles, the higher the lower the load on Fillrate
Must be > 0
0.001 no lods .. 10000000 super lods (all particles in 1 pixel)
*/
//=============================================================
#define PLOD 5.0f
//=============================================================

#ifndef STORM_METAL_PARTICLE_BRIDGE
storm_render::VertexLayout *BillBoardProcessor::vertexDecl_ = nullptr;
#endif

BillBoardProcessor::BillBoardProcessor()
{
    Particles.reserve(MAX_BILLBOARDS);
#ifndef STORM_METAL_PARTICLE_BRIDGE
    pMemArray = new MemArrayItem[MAX_BILLBOARDS];

    for (uint32_t n = 0; n < MAX_BILLBOARDS; n++)
    {
        pMemArray[n].Free = true;
    }
#endif

    pRS = static_cast<VDX9RENDER *>(core.GetService("DX9Render"));
    Assert(pRS);

#ifndef STORM_METAL_PARTICLE_BRIDGE
    CreateVertexDeclaration();

    const int RectVertexSize = sizeof(RECT_VERTEX);

    pVBuffer = pRS->CreateVertexBuffer(0, MAX_BILLBOARDS * RectVertexSize * 4, storm_render::usage::writeOnly | storm_render::usage::dynamic);
    Assert(pVBuffer != -1);

    pIBuffer = pRS->CreateIndexBuffer(MAX_BILLBOARDS * 6 * sizeof(uint16_t));
    Assert(pIBuffer != -1);
    auto *pTrgs = static_cast<uint16_t *>(pRS->LockIndexBuffer(pIBuffer));
    Assert(pTrgs != NULL);

    for (int32_t i = 0; i < MAX_BILLBOARDS; i++)
    {
        pTrgs[i * 6 + 0] = static_cast<uint16_t>(i * 4 + 0);
        pTrgs[i * 6 + 1] = static_cast<uint16_t>(i * 4 + 1);
        pTrgs[i * 6 + 2] = static_cast<uint16_t>(i * 4 + 2);
        pTrgs[i * 6 + 3] = static_cast<uint16_t>(i * 4 + 0);
        pTrgs[i * 6 + 4] = static_cast<uint16_t>(i * 4 + 2);
        pTrgs[i * 6 + 5] = static_cast<uint16_t>(i * 4 + 3);
    }
    pRS->UnLockIndexBuffer(pIBuffer);
#endif
}

BillBoardProcessor::~BillBoardProcessor()
{
#ifndef STORM_METAL_PARTICLE_BRIDGE
    delete pMemArray;

    pRS = static_cast<VDX9RENDER *>(core.GetService("DX9Render"));
    if (pRS != nullptr)
    {
        pRS->ReleaseVertexBuffer(pVBuffer);
        pRS->ReleaseIndexBuffer(pIBuffer);
    }

    pVBuffer = -1;
    pIBuffer = -1;
#endif
}

// Allocate memory for particle storage
BB_ParticleData *BillBoardProcessor::AllocParticle()
{
#ifdef STORM_METAL_PARTICLE_BRIDGE
    if (freeParticles.empty())
    {
        particleStorage.emplace_back();
        return &particleStorage.back();
    }
    auto *particle = freeParticles.back();
    freeParticles.pop_back();
    return particle;
#else
    for (uint32_t n = 0; n < MAX_BILLBOARDS; n++)
    {
        if (pMemArray[n].Free)
        {
            pMemArray[n].Free = false;
            return &pMemArray[n].pData;
        }
    }

    return nullptr;
#endif
}

// "Kill" the particle
void BillBoardProcessor::FreeParticle(BB_ParticleData *pItem)
{
#ifdef STORM_METAL_PARTICLE_BRIDGE
    freeParticles.push_back(pItem);
#else
    for (uint32_t n = 0; n < MAX_BILLBOARDS; n++)
    {
        if (&pMemArray[n].pData == pItem)
        {
            pMemArray[n].Free = true;
            return;
        }
    }
#endif
}

void BillboardFields::Refresh(FieldList &f)
{
    trackX = f.FindGraph(PARTICLE_TRACK_X); trackY = f.FindGraph(PARTICLE_TRACK_Y); trackZ = f.FindGraph(PARTICLE_TRACK_Z);
    speedOriented = f.FindBool(PARTICLE_DIR_ORIENT);
    life = f.FindGraph(PARTICLE_LIFE_TIME); mass = f.FindGraph(PARTICLE_MASS); spin = f.FindGraph(PARTICLE_SPIN);
    velocity = f.FindGraph(PARTICLE_VELOCITY_POWER); spinDrag = f.FindGraph(PARTICLE_SPIN_DRAG);
    size = f.FindGraph(PARTICLE_SIZE); frames = f.FindGraph(PARTICLE_ANIMFRAME);
    color = f.FindColor(PARTICLE_COLOR); uv = f.FindUV(PARTICLE_FRAMES);
    transparency = f.FindGraph(PARTICLE_TRANSPARENCY); drag = f.FindGraph(PARTICLE_DRAG);
    physBlend = f.FindGraph(PARTICLE_PHYSIC_BLEND); gravity = f.FindGraph(PARTICLE_GRAVITATION_K);
    addPower = f.FindGraph(PARTICLE_ADDPOWER); attachedEmitter = f.FindString(ATTACHEDEMITTER_NAME);
    revision = f.GetRevision();
    initialized = true;
}

namespace
{
Vector g_lastParticleCamPos(0.0f);
bool g_hasLastParticleCamPos = false;
}

void BillBoardProcessor::AddParticle(ParticleSystem *pSystem, const Vector &velocity_dir, const Vector &pos,
                                     const Matrix &matWorld, float EmitterTime, float EmitterLifeTime,
                                     FieldList *pFields, uint32_t *pActiveCount, uint32_t dwGUID, BillboardFields &fields)
{
#ifdef STORM_METAL_PARTICLE_BRIDGE
    const auto& budget = storm_metal::activeVisualEffectBudget();
    if (!budget.canAdmit(Particles.size()))
    {
        --*pActiveCount;
        return;
    }
    const bool checkDistant = budget.checkDistant(Particles.size());
#else
    const bool checkDistant = Particles.size() >= 1800;
#endif
    if (checkDistant && g_hasLastParticleCamPos)
    {
        const Vector worldPos = pos * matWorld;
        const Vector delta = worldPos - g_lastParticleCamPos;
        if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z > 400.0f * 400.0f)
        {
            *(pActiveCount) = (*(pActiveCount)-1);
            return;
        }
    }

    auto *pData = AllocParticle();

    // It will work if there are particles > MAX_BILLBOARDS, there should not be so many of them
    if (!pData)
    {
        *(pActiveCount) = (*(pActiveCount)-1);
        return;
    }

    if (!fields.initialized || fields.revision != pFields->GetRevision())
        fields.Refresh(*pFields);
    pData->Graph_TrackX = fields.trackX;
    pData->Graph_TrackY = fields.trackY;
    pData->Graph_TrackZ = fields.trackZ;

    Vector PositionOffset;
    PositionOffset.x = pData->Graph_TrackX->GetRandomValue(0.0f, 100.0f);
    PositionOffset.y = pData->Graph_TrackY->GetRandomValue(0.0f, 100.0f);
    PositionOffset.z = pData->Graph_TrackZ->GetRandomValue(0.0f, 100.0f);

    pData->SpeedOriented = fields.speedOriented ? fields.speedOriented->GetValue() : false;
    pData->EmitterGUID = dwGUID;
    pData->ActiveCount = pActiveCount;
    pData->NavalOpacity = pSystem->NavalOpacity();
#ifdef STORM_METAL_PARTICLE_BRIDGE
    pData->CloseSmokeDetail = pSystem->CloseSmokeDetail();
#endif
    pData->RenderPos = (pos + PositionOffset) * matWorld;
    pData->Velocity = matWorld.MulNormal(velocity_dir);
    pData->ElapsedTime = 0.0f;
    pData->matWorld = matWorld;

    pData->Angle = 0.0f;
    pData->RenderAngle = 0.0f;
    pData->ExternalForce = Vector(0.0f, 0.0f, 0.0f);
    pData->PhysPos = pData->RenderPos;

    pData->OldRenderPos = pData->RenderPos;
    pData->OldRenderAngle = pData->RenderAngle;

    pData->LifeTime = fields.life ? fields.life->GetRandomValue(EmitterTime, EmitterLifeTime) : 0.0f;
    pData->Mass = fields.mass ? fields.mass->GetRandomValue(EmitterTime, EmitterLifeTime) : 0.0f;
    pData->Spin = fields.spin ? fields.spin->GetRandomValue(EmitterTime, EmitterLifeTime) : 0.0f;
    pData->Spin = pData->Spin * MUL_DEGTORAD;

    const auto VelocityPower = fields.velocity ? fields.velocity->GetRandomValue(EmitterTime, EmitterLifeTime) : 0.0f;
    pData->Velocity = pData->Velocity * VelocityPower;
    pData->UMass = fabsf(pData->Mass);

    pData->Graph_SpinDrag = fields.spinDrag;
    pData->Graph_Size = fields.size;
    pData->Graph_Frames = fields.frames;
    pData->Graph_Color = fields.color;
    pData->Graph_UV = fields.uv;
    pData->Graph_Transparency = fields.transparency;
    pData->Graph_Drag = fields.drag;
    pData->Graph_PhysBlend = fields.physBlend;
    pData->graph_GravK = fields.gravity;
    pData->graph_AddPower = fields.addPower;

    pData->DragK = FRAND(1.0f);
    pData->SpinDragK = FRAND(1.0f);
    pData->SizeK = FRAND(1.0f);
    pData->ColorK = FRAND(1.0f);
    pData->AlphaK = FRAND(1.0f);
    pData->FrameK = FRAND(1.0f);
    pData->GravKK = FRAND(1.0f);
    pData->AddPowerK = FRAND(1.0f);

    pData->KPhysBlend = FRAND(1.0f);
    pData->KTrackX = FRAND(1.0f);
    pData->KTrackY = FRAND(1.0f);
    pData->KTrackZ = FRAND(1.0f);

    const auto *const pEmitterName = fields.attachedEmitter ? fields.attachedEmitter->GetValue() : "";
    if (storm::iEquals(pEmitterName, "none"))
    {
        pData->AttachedEmitter = nullptr;
    }
    else
    {
        pData->AttachedEmitter = pSystem->FindEmitter(pEmitterName);
        if (pData->AttachedEmitter)
            pData->AttachedEmitter->SetAttachedFlag(true);
    }

    Particles.push_back(pData);
}

// Calculate physics, tracks, etc.
void BillBoardProcessor::Process(float DeltaTime)
{
    // DWORD t;
    // RDTSC_B (t);

    for (uint32_t n = 0; n < Particles.size(); n++)
    {
        Particles[n]->ElapsedTime += DeltaTime;

        const auto Time = Particles[n]->ElapsedTime;
        const auto LifeTime = Particles[n]->LifeTime;

        //        _mm_prefetch ((const char *)Particles[n+1], _MM_HINT_T0);

        // immediately kill the dead
        if (Time > LifeTime || (Particles[n]->NavalOpacity && *Particles[n]->NavalOpacity <= 0.f))
        {
            *(Particles[n]->ActiveCount) = (*(Particles[n]->ActiveCount) - 1);
            FreeParticle(Particles[n]);
            // Particles.ExtractNoShift(n);
            Particles[n] = Particles.back();
            Particles.pop_back();
            n--;
            continue;
        }

        auto Drag = Particles[n]->Graph_Drag->GetValue(Time, LifeTime, Particles[n]->DragK);
        Drag = 1.0f - (Drag * 0.01f);
        if (Drag < 0.0f)
            Drag = 0.0f;
        if (Drag > 1.0f)
            Drag = 1.0f;

        const auto GravK = Particles[n]->graph_GravK->GetValue(Time, LifeTime, Particles[n]->GravKK);

        AddGravityForce(Particles[n]->ExternalForce, Particles[n]->Mass, GravK);
        SolvePhysic(Particles[n]->PhysPos, Particles[n]->Velocity, Particles[n]->ExternalForce, Particles[n]->UMass,
                    Drag, DeltaTime);
        Particles[n]->ExternalForce = Vector(0.0f);

        // FIX ME !!!
        auto SpinDrag = Particles[n]->Graph_SpinDrag->GetValue(Time, LifeTime, Particles[n]->SpinDragK);
        SpinDrag = 1.0f - (SpinDrag * 0.01f);
        if (SpinDrag < 0.0f)
            SpinDrag = 0.0f;
        if (SpinDrag > 1.0f)
            SpinDrag = 1.0f;
        Particles[n]->Angle += (Particles[n]->Spin * SpinDrag) * DeltaTime;

        Vector TrackPos;
        TrackPos.x = Particles[n]->Graph_TrackX->GetValue(Time, LifeTime, Particles[n]->KTrackX);
        TrackPos.y = Particles[n]->Graph_TrackY->GetValue(Time, LifeTime, Particles[n]->KTrackY);
        TrackPos.z = Particles[n]->Graph_TrackZ->GetValue(Time, LifeTime, Particles[n]->KTrackZ);
        TrackPos = TrackPos * Particles[n]->matWorld;

        // FIX ME !!!
        auto BlendPhys = Particles[n]->Graph_PhysBlend->GetValue(Time, LifeTime, Particles[n]->KPhysBlend);
        BlendPhys = 1.0f - (BlendPhys * DeltaTime);
        if (BlendPhys < 0.0f)
            BlendPhys = 0.0f;
        if (BlendPhys > 1.0f)
            BlendPhys = 1.0f;

        // Save old positions
        Particles[n]->OldRenderPos = Particles[n]->RenderPos;
        // Particles[n]->OldRenderAngle = Particles[n]->RenderAngle;

        Particles[n]->RenderPos.Lerp(TrackPos, Particles[n]->PhysPos, BlendPhys);
        Particles[n]->PhysPos = Particles[n]->RenderPos;

        // Particles[n]->RenderPos    = Particles[n]->PhysPos;
        Particles[n]->RenderAngle = Particles[n]->Angle;
    }

    // emit particles that are attached to our particle

    for (uint32_t n = 0; n < Particles.size(); n++)
    {
        if (Particles[n]->AttachedEmitter)
        {
            //            core.Trace("%d, %3.2f, %3.2f, %3.2f", n, Particles[n]->RenderPos.x, Particles[n]->RenderPos.y,
            // Particles[n]->RenderPos.z);             Particles[n]->AttachedEmitter->SaveTime();
            Particles[n]->AttachedEmitter->Teleport(Matrix(Particles[n]->OldRenderAngle, Particles[n]->OldRenderPos));
            Particles[n]->AttachedEmitter->SetTransform(Matrix(Particles[n]->RenderAngle, Particles[n]->RenderPos));
            Particles[n]->AttachedEmitter->BornParticles(DeltaTime);

            // if (n < Particles.size()-1)    Particles[n]->AttachedEmitter->RestoreTime();
        }
    }

    // RDTSC_E (t);
    // core.Trace("Time - %d", t);
}

// Calculate distance to billboards
uint32_t BillBoardProcessor::CalcDistanceToCamera()
{
    if (Particles.empty())
        return 0;
    uint32_t VisParticles = 0;
    const Matrix mView;
    const Matrix mProj;
    pRS->GetTransform(storm_render::TransformView, mView);
    pRS->GetTransform(storm_render::TransformProjection, mProj);
    g_lastParticleCamPos = mView.GetCamPos();
    g_hasLastParticleCamPos = true;
    const float tanX = (mProj.m[0][0] > 1e-4f) ? (1.0f / mProj.m[0][0]) : 2.0f;
    const float tanY = (mProj.m[1][1] > 1e-4f) ? (1.0f / mProj.m[1][1]) : 2.0f;
    constexpr float kMaxParticleDist = 1800.0f;
    constexpr float kFrustumPad = 36.0f;
    for (uint32_t j = 0; j < Particles.size(); j++)
    {
        const Vector viewPos = Particles[j]->RenderPos * mView;
        Particles[j]->CamDistance = viewPos.z;

        //        _mm_prefetch ((const char *)Particles[j+1], _MM_HINT_T0);

        if (viewPos.z > 0.0f && viewPos.z < kMaxParticleDist &&
            fabsf(viewPos.x) <= viewPos.z * tanX + kFrustumPad &&
            fabsf(viewPos.y) <= viewPos.z * tanY + kFrustumPad)
        {
            Particles[j]->Visible = true;
            VisParticles++;
        }
        else
        {
            Particles[j]->Visible = false;
        }
    }
    return VisParticles;
}

// Compare function when sorting
BOOL BillBoardProcessor::CompareFunction(BB_ParticleData *e1, BB_ParticleData *e2)
{
    if (e1->CamDistance > e2->CamDistance)
        return true;
    return false;
}

// Draws all the billboards
void BillBoardProcessor::Draw()
{
    const uint32_t VisibleParticles = CalcDistanceToCamera();
    if (VisibleParticles == 0)
        return;
    auto visibleEnd = std::partition(Particles.begin(), Particles.end(), [](const BB_ParticleData *p) { return p->Visible; });
    std::sort(Particles.begin(), visibleEnd, [](const BB_ParticleData *a, const BB_ParticleData *b) {
        return a->CamDistance > b->CamDistance;
    });

#ifdef STORM_METAL_PARTICLE_BRIDGE
    nativeParticles.clear();
    nativeParticles.reserve(VisibleParticles);
    // Separate alpha blending can alter the destination even for a zero source.
    uint32_t separateAlphaBlend = 1;
    pRS->GetRenderState(storm_render::RenderSeparateAlphaBlend, &separateAlphaBlend);
#else
    auto *pVerts = static_cast<RECT_VERTEX *>(pRS->LockVertexBuffer(pVBuffer, storm_render::lock::discard));
#endif
    // RECT_VERTEX * pVerts = (RECT_VERTEX*)pVBuffer->Lock(0, 0, D3DLOCK_DISCARD);
    // RECT_VERTEX * pVerts = (RECT_VERTEX*)pVBuffer->Lock();

    int32_t Index = 0;
    uint32_t ParticlesCount = 0;
    Matrix cachedMatView;
    bool hasCachedMatView = false;
    const uint32_t renderCount = static_cast<uint32_t>(std::distance(Particles.begin(), visibleEnd));
    for (uint32_t j = 0; j < renderCount; j++)
    {
        auto pR = Particles[j];

        if (!pR->Visible)
            continue;

        auto SpeedOriented = pR->SpeedOriented;
        auto fSize = pR->Graph_Size->GetValue(pR->ElapsedTime, pR->LifeTime, pR->SizeK);
        if (fSize <= 0.000001f || fSize < pR->CamDistance * 0.0012f)
            continue;

        auto Alpha = pR->Graph_Transparency->GetValue(pR->ElapsedTime, pR->LifeTime, pR->AlphaK);
        Alpha = Alpha * 0.01f;
        Alpha = 1.0f - Alpha;
        if (Alpha < 0.0f)
            Alpha = 0.0f;
        if (Alpha > 1.0f)
            Alpha = 1.0f;
        if (pR->NavalOpacity && *pR->NavalOpacity < 1.f) Alpha *= *pR->NavalOpacity;
        Alpha = Alpha * 255.0f;

#ifdef STORM_METAL_PARTICLE_BRIDGE
        if (static_cast<uint8_t>(Alpha) == 0 && !separateAlphaBlend)
            continue;
#endif

        //        _mm_prefetch ((const char *)Particles[j+1], _MM_HINT_T0);

        auto fAngle = pR->RenderAngle;
        auto vPos = pR->RenderPos;
        uint32_t dwColor = pR->Graph_Color->GetValue(pR->ElapsedTime, pR->LifeTime, pR->ColorK);

        auto AddPower = pR->graph_AddPower->GetValue(pR->ElapsedTime, pR->LifeTime, pR->AddPowerK);
        AddPower = AddPower * 0.01f;
        AddPower = 1.0f - AddPower;
        if (AddPower < 0.0f)
            AddPower = 0.0f;
        if (AddPower > 1.0f)
            AddPower = 1.0f;

        // AddPower = 0.0f;

        auto FrameIndex = pR->Graph_Frames->GetValue(pR->ElapsedTime, pR->LifeTime, pR->FrameK);
        auto FrameIndexLong = fftol(FrameIndex);
        auto FrameBlendK = 1.0f - (FrameIndex - FrameIndexLong);
        const auto &UV_WH1 = pR->Graph_UV->GetValue(FrameIndexLong);
        const auto &UV_WH2 = pR->Graph_UV->GetValue(FrameIndexLong + 1);

        // Maximum particle size limiter
        // =============================================================
        auto SizeK = pR->CamDistance / fSize;
        if (SizeK < PLOD)
            fSize = pR->CamDistance / PLOD;
        //=============================================================

#ifndef STORM_METAL_PARTICLE_BRIDGE
        auto *pV = &pVerts[Index * 4];
        Index++;
#endif

        auto DirAngle = 0.0f;
        auto ScaleF = 1.0f;

        if (SpeedOriented)
        {
            if (!hasCachedMatView)
            {
                pRS->GetTransform(storm_render::TransformView, cachedMatView);
                hasCachedMatView = true;
            }
            auto SpeedVector = pR->Velocity;
            // pR->RenderPos - pR->OldRenderPos;
            SpeedVector = cachedMatView.MulNormal(SpeedVector);
            SpeedVector.Normalize();
            ScaleF = 1.0f - fabsf(SpeedVector.z);

            if (ScaleF < 0.3f)
                ScaleF = 0.3f;
            Alpha *= ScaleF;

            SpeedVector.z = SpeedVector.y;
            DirAngle = SpeedVector.GetAY(pR->OldRenderAngle);

            pR->OldRenderAngle = DirAngle;
        }

        uint32_t dwAlpha = static_cast<uint8_t>(Alpha) << 24;
        dwColor = dwColor & 0x00FFFFFF;
        dwColor = dwColor | dwAlpha;

#ifdef STORM_METAL_PARTICLE_BRIDGE
        // The bridge disables depth writes and uses premultiplied alpha.
        // Preserve orientation updates above, but omit fragments with no effect.
        if (dwAlpha == 0 && !separateAlphaBlend)
            continue;
        StormMetalAdvancedParticle native{};
        native.center[0] = vPos.x;
        native.center[1] = vPos.y;
        native.center[2] = vPos.z;
        native.halfWidth = fSize;
        native.halfHeight = fSize * (SpeedOriented ? ScaleF : 1.0f);
        native.angle = SpeedOriented ? DirAngle : fAngle;
        native.color = dwColor;
        for (int32_t component = 0; component < 4; ++component)
        {
            native.uv0[component] = UV_WH1.v4[component];
            native.uv1[component] = UV_WH2.v4[component];
        }
        native.frameBlend = FrameBlendK;
        native.addPower = AddPower;
        // The authored large_smoke key has a small additive bias (~1.15%).
        // Allow that bias without processing genuinely additive billboards.
        native.closeSmokeDetail = pR->CloseSmokeDetail && AddPower >= .98f;
        nativeParticles.push_back(native);
#else
        // if (j == 0)    core.Trace("fAngle[0]: %3.2f", fAngle);

        pV[0].vRelativePos = Vector(-fSize, -fSize, 0.0f);
        pV[0].dwColor = dwColor;
        pV[0].tu1 = UV_WH1.v4[UV_TX1];
        pV[0].tv1 = UV_WH1.v4[UV_TY1];
        pV[0].tu2 = UV_WH2.v4[UV_TX1];
        pV[0].tv2 = UV_WH2.v4[UV_TY1];
        pV[0].angle = fAngle;
        pV[0].BlendK = FrameBlendK;
        pV[0].vParticlePos = vPos;
        pV[0].AddPowerK = AddPower;

        // if (SpeedOriented) pV[0].DirK = 0.0f; else pV[0].DirK = 1.0f;

        if (SpeedOriented)
        {
            pV[0].angle = DirAngle;
            pV[0].vRelativePos.y *= ScaleF;
        }

        pV[1].vRelativePos = Vector(-fSize, fSize, 0.0f);
        pV[1].dwColor = dwColor;
        pV[1].tu1 = UV_WH1.v4[UV_TX1];
        pV[1].tv1 = UV_WH1.v4[UV_TY2];
        pV[1].tu2 = UV_WH2.v4[UV_TX1];
        pV[1].tv2 = UV_WH2.v4[UV_TY2];
        pV[1].angle = fAngle;
        pV[1].BlendK = FrameBlendK;
        pV[1].vParticlePos = vPos;
        pV[1].AddPowerK = AddPower;
        // if (SpeedOriented) pV[1].DirK = 0.0f; else pV[1].DirK = 1.0f;

        if (SpeedOriented)
        {
            pV[1].angle = DirAngle;
            pV[1].vRelativePos.y *= ScaleF;
        }

        pV[2].vRelativePos = Vector(fSize, fSize, 0.0f);
        pV[2].dwColor = dwColor;
        pV[2].tu1 = UV_WH1.v4[UV_TX2];
        pV[2].tv1 = UV_WH1.v4[UV_TY2];
        pV[2].tu2 = UV_WH2.v4[UV_TX2];
        pV[2].tv2 = UV_WH2.v4[UV_TY2];
        pV[2].angle = fAngle;
        pV[2].BlendK = FrameBlendK;
        pV[2].vParticlePos = vPos;
        pV[2].AddPowerK = AddPower;
        // if (SpeedOriented) pV[2].DirK = 0.0f; else pV[2].DirK = 1.0f;

        if (SpeedOriented)
        {
            pV[2].angle = DirAngle;
            pV[2].vRelativePos.y *= ScaleF;
        }

        pV[3].vRelativePos = Vector(fSize, -fSize, 0.0f);
        pV[3].dwColor = dwColor;
        pV[3].tu1 = UV_WH1.v4[UV_TX2];
        pV[3].tv1 = UV_WH1.v4[UV_TY1];
        pV[3].tu2 = UV_WH2.v4[UV_TX2];
        pV[3].tv2 = UV_WH2.v4[UV_TY1];
        pV[3].angle = fAngle;
        pV[3].BlendK = FrameBlendK;
        pV[3].vParticlePos = vPos;
        pV[3].AddPowerK = AddPower;
        // if (SpeedOriented) pV[3].DirK = 0.0f; else pV[3].DirK = 1.0f;

        if (SpeedOriented)
        {
            pV[3].angle = DirAngle;
            pV[3].vRelativePos.y *= ScaleF;
        }
#endif

        ParticlesCount++;
    }

#ifdef STORM_METAL_PARTICLE_BRIDGE
    // The Metal path submits compact records, so the CPU quad index stays unused.
    (void)Index;
    StormMetalDrawAdvancedParticles(pRS->GetNativeDevice(), nativeParticles.data(), nativeParticles.size(),
                                     StormMetalParticlePremultipliedAlpha);
    return;
#else
    pRS->UnLockVertexBuffer(pVBuffer);

    Vector4 const1(0.0416666f, 1.0f, 0.0f, -0.5f);
    Vector4 const2(0.159155f, 0.5f, 0.25f, 6.28319f);
    Vector4 const3(-3.14159f, 0.0000247609f, -0.00138884f, -0.000000252399f);

    Vector4 cGlobal(0.0f, 1.0f, 0.5f, 0.0f);

    pRS->SetVertexDeclaration(vertexDecl_);

    pRS->SetVertexShaderConstantF(0, static_cast<const float *>(const1.v4), 1);
    pRS->SetVertexShaderConstantF(1, static_cast<const float *>(const2.v4), 1);
    pRS->SetVertexShaderConstantF(2, static_cast<const float *>(const3.v4), 1);
    pRS->SetVertexShaderConstantF(13, static_cast<const float *>(cGlobal.v4), 1);

    Matrix matOldView, matView, matProjection;
    pRS->GetTransform(storm_render::TransformView, matView);
    pRS->GetTransform(storm_render::TransformProjection, matProjection);

    matOldView = matView;
    matView.Transposition();
    matProjection.Transposition();

    pRS->SetVertexShaderConstantF(3, static_cast<const float *>(matView.matrix), 4);
    pRS->SetVertexShaderConstantF(7, static_cast<const float *>(matProjection.matrix), 4);

    pRS->SetTransform(storm_render::TransformView, Matrix());
    pRS->SetTransform(storm_render::TransformWorld, Matrix());
    pRS->DrawBuffer(pVBuffer, sizeof(RECT_VERTEX), pIBuffer, 0, ParticlesCount * 4, 0, ParticlesCount * 2,
                    "AdvancedParticles");

    pRS->SetTransform(storm_render::TransformView, matOldView);

    // pRS->Print(20, 20, "PSYS 2.0 : Draw %d billboard particles", ParticlesCount);
#endif
}

uint32_t BillBoardProcessor::GetCount() const
{
    return Particles.size();
}

void BillBoardProcessor::DeleteWithGUID(uint32_t dwGUID, uint32_t GUIDRange)
{
    for (uint32_t j = 0; j < Particles.size(); j++)
    {
        if (Particles[j]->EmitterGUID >= dwGUID && Particles[j]->EmitterGUID < dwGUID + GUIDRange)
        {
            *(Particles[j]->ActiveCount) = (*(Particles[j]->ActiveCount) - 1);
            FreeParticle(Particles[j]);
            // Particles.ExtractNoShift(j);
            Particles[j] = Particles.back();
            Particles.pop_back();
            j--;
        }
    }
}

void BillBoardProcessor::Clear()
{
    for (uint32_t j = 0; j < Particles.size(); j++)
    {
        *(Particles[j]->ActiveCount) = (*(Particles[j]->ActiveCount) - 1);
        FreeParticle(Particles[j]);
    }
    Particles.clear();
}


#ifndef STORM_METAL_PARTICLE_BRIDGE
void BillBoardProcessor::CreateVertexDeclaration() const
{
    if (vertexDecl_ != nullptr)
        return;

    const storm_render::VertexElement VertexElements[] = {
        {0, 0, storm_render::VertexComponent::Float3, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Position, 0},
        {0, 12, storm_render::VertexComponent::Color, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Color, 0},
        {0, 16, storm_render::VertexComponent::Float2, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 0},
        {0, 24, storm_render::VertexComponent::Float2, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 1},
        {0, 32, storm_render::VertexComponent::Float1, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Tangent, 0},
        {0, 36, storm_render::VertexComponent::Float1, storm_render::VertexMethod::Default, storm_render::VertexSemantic::BlendWeight, 0},
        {0, 40, storm_render::VertexComponent::Float3, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 2},
        {0, 52, storm_render::VertexComponent::Float1, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 3},
        storm_render::vertexLayoutTerminator()};

    pRS->CreateVertexDeclaration(VertexElements, &vertexDecl_);
}
#endif
