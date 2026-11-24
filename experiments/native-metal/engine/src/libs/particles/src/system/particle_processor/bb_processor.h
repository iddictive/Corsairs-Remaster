//****************************************************************
//*
//*  Author : Sergey Makeev aka Joker, 2003
//*
//*
//****************************************************************

#pragma once

#include "dx9render.h"
#include "math3d/matrix.h"
#include "../../gmx_qsort.h"
#include "metal_particle_bridge.h"

#include "../../i_common/particle.h"
#include "../data_source/field_list.h"
#ifdef STORM_METAL_PARTICLE_BRIDGE
#include <deque>
#endif

class ParticleSystem;

// Per-emitter references to the descriptor fields; values stay live in the editor.
struct BillboardFields
{
    uint64_t revision = 0;
    bool initialized = false;
    DataGraph *trackX = nullptr, *trackY = nullptr, *trackZ = nullptr, *life = nullptr, *mass = nullptr, *spin = nullptr, *velocity = nullptr;
    DataGraph *spinDrag = nullptr, *size = nullptr, *frames = nullptr, *transparency = nullptr, *drag = nullptr, *physBlend = nullptr, *gravity = nullptr, *addPower = nullptr;
    DataColor *color = nullptr;
    DataUV *uv = nullptr;
    DataBool *speedOriented = nullptr;
    DataString *attachedEmitter = nullptr;
    void Refresh(FieldList &fields);
};

class BillBoardProcessor
{
#ifndef STORM_METAL_PARTICLE_BRIDGE
    static storm_render::VertexLayout *vertexDecl_;
    void CreateVertexDeclaration() const;

    struct RECT_VERTEX
    {
        Vector vRelativePos;
        uint32_t dwColor;
        float tu1, tv1;
        float tu2, tv2;
        float angle;
        float BlendK;
        Vector vParticlePos;
        float AddPowerK;
    };

    // Legacy expanded quad storage: the native bridge never allocates it.
    // Buffers for rendering billboards
    int32_t pVBuffer;
    int32_t pIBuffer;

    struct MemArrayItem
    {
        BB_ParticleData pData;
        bool Free;

        MemArrayItem()
            : pData()
        {
            Free = true;
        }
    };

#endif
    VDX9RENDER *pRS;

#ifdef STORM_METAL_PARTICLE_BRIDGE
    // The native draw bridge has no fixed vertex/index-buffer particle limit.
    std::deque<BB_ParticleData> particleStorage;
    std::vector<BB_ParticleData *> freeParticles;
    // Reuse the compact submission storage instead of allocating every draw.
    std::vector<StormMetalAdvancedParticle> nativeParticles;
#else
    MemArrayItem *pMemArray;
#endif

    std::vector<BB_ParticleData *> Particles;

    GMXQSort<BB_ParticleData *> ParticleSorter;

    // Counts distance to billboards
    uint32_t CalcDistanceToCamera();

    // Compare function when sorting
    static BOOL CompareFunction(BB_ParticleData *e1, BB_ParticleData *e2);

    BB_ParticleData *AllocParticle();
    void FreeParticle(BB_ParticleData *pItem);

  public:
    BillBoardProcessor();
    ~BillBoardProcessor();

    void AddParticle(ParticleSystem *pSystem, const Vector &velocity_dir, const Vector &pos, const Matrix &matWorld,
                     float EmitterTime, float EmitterLifeTime, FieldList *pFields, uint32_t *pActiveCount,
                     uint32_t dwGUID, BillboardFields &fieldsCache);

    void Process(float DeltaTime);
    void Draw();

    uint32_t GetCount() const;

    void DeleteWithGUID(uint32_t dwGUID, uint32_t GUIDRange = GUIDSTEP);

    void Clear();
};
