//============================================================================================
//    Spirenkov Maxim aka Sp-Max Shaman, 2001
//--------------------------------------------------------------------------------------------
//
//--------------------------------------------------------------------------------------------
//    TornadoParticles
//--------------------------------------------------------------------------------------------
//
//============================================================================================

#pragma once

#include "dx9render.h"
#include "matrix.h"
#include "pillar.h"
#include "sea_base.h"

class TornadoParticles
{
    struct Particle
    {
        CVECTOR pos;
        float angle;
        float size;
        float alpha;
        float k;
    };

    struct PillarParticle : public Particle
    {
        float ang;
        float sz;
    };

    struct GroundParticle : public Particle
    {
        float a;  // Angle in radial coordinate system
        float r;  // Start radius
        float t;  // Relative travel time
        float dt; // Relative travel time
        float p;  // The degree of curvature of the trajectory
    };

    struct Vertex
    {
        CVECTOR pos;
        uint32_t color;
        float u, v;
    };

    // --------------------------------------------------------------------------------------------
    // Construction, destruction
    // --------------------------------------------------------------------------------------------
  public:
    TornadoParticles(Pillar &_pillar);
    virtual ~TornadoParticles();

    void SetSea();

    void Update(float dltTime);
    void Draw(VDX9RENDER *rs, uint32_t mist, uint32_t water);

    int32_t txtPillarPrts;
    int32_t txtGroundPrts;

    void SetGlobalAlpha(float a);

    // --------------------------------------------------------------------------------------------
    // Encapsulation
    // --------------------------------------------------------------------------------------------
  private:
    void EnsureBuffers(VDX9RENDER *rs);
    void DrawParticles(VDX9RENDER *rs, void *prts, int32_t num, int32_t size, uint32_t tint, const char *tech);
    static float GetRand(float r, float dev = 0.5f); // dev = 0..1, return 0..r

  private:
    Pillar &pillar;
    entid_t seaID;
    float galpha;
    CMatrix camMtx;
    GroundParticle groundPrt[128];
    PillarParticle pillarPrt[1024];
    static constexpr int32_t MaxParticles = 1024;
    VDX9RENDER *renderer = nullptr;
    int32_t vertexBuffer = -1;
    int32_t indexBuffer = -1;
};

// kUse = 0..1, return 0..r
inline float TornadoParticles::GetRand(float r, float dev)
{
    return r * (1.0f - dev + rand() * dev / RAND_MAX);
}
