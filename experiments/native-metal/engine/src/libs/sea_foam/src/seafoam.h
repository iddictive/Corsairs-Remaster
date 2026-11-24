#pragma once
#include <array>

#include "seafoam_defines.h"
#include "t_carcass.h"
#include "v_sound_service.h"
#include "dx9render.h"
#include "geos.h"
#include "model.h"
#include "sea_base.h"
#include "seafoam_ps.h"
#include "ship_base.h"
#ifdef STORM_METAL_RENDERER_CONSUMERS
#include "bow_spray.h"
#endif

///////////////////////////////////////////////////////////////////
// CLASS DEFINITION
///////////////////////////////////////////////////////////////////
struct tFoamEmitter
{
    CVECTOR center[TRACE_STEPS_Y];
    CVECTOR meanPoint;
    float k;
    CVECTOR finalPos;
};

struct tShipFoamInfo
{
    tFoamEmitter hull[2][TRACE_STEPS_Z];
    CVECTOR levelStarts[2][TRACE_STEPS_Z];
    GEOS::INFO hullInfo;
    entid_t shipID = invalid_entity;
    SHIP_BASE *ship;
    TCarcass *carcass[2];
    SEAFOAM_PS *frontEmitter[3];
    MODEL *shipModel;
    TSD_ID sound;
    bool doSplash;
    bool firstSoundPlay;
    bool enabled;
    float previousBowY = 0.f;
    bool previousBowValid = false;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    bow_spray::State bowSpray;
    storm::ship::deck_wetness::Patches deckWetPatches{};
    std::array<storm::ship::deck_wetness::Cell, 4> deckWetCells{};
    CVECTOR lastWetSamplePos{};
    bool wetSampleTracked = false;
    bool deckSurface = false;
#endif
    unsigned tsunamiSerial = 0;
    bool tsunamiSplashOwned = false;
    unsigned whirlpoolSerial = 0, emergenceGeneration = 0;
    bool emergenceSplashOwned = false;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    bool emergenceRippleEmitted = false;
#endif
    unsigned waterImpactGeneration = 0;
    bool waterImpactOwned = false;
};

class SEAFOAM : public Entity
{
  public:
    SEAFOAM();
    ~SEAFOAM() override;

    bool Init() override;
    uint32_t AttributeChanged(ATTRIBUTES *pA) override;
    uint64_t ProcessMessage(MESSAGE &message) override;
    virtual void Realize(uint32_t dTime);
    virtual void Execute(uint32_t dTime);

    void ProcessStage(Stage stage, uint32_t delta) override
    {
        switch (stage)
        {
        case Stage::execute:
            Execute(delta);
            break;
        case Stage::realize:
            Realize(delta);
            break;
            /*case Stage::lost_render:
                LostRender(delta); break;
            case Stage::restore_render:
                RestoreRender(delta); break;*/
        }
    }

  private:
    void InitializeShipFoam();
    void ReleaseShipFoam();
    void ReleaseShipFoam(tShipFoamInfo &foam);
    void RemoveShip(entid_t shipID);
    void RealizeShipFoam_Particles(tShipFoamInfo &_shipFoamInfo, uint32_t dTime);
    void RealizeShipFoam_Mesh(tShipFoamInfo &_shipFoamInfo, uint32_t dTime);
    void CreateTracePoints(tShipFoamInfo *_shipFoamInfo);
    void InterpolateLeftParticle(tShipFoamInfo &_shipFoamInfo, int z, uint32_t dTime);
    void InterpolateRightParticle(tShipFoamInfo &_shipFoamInfo, int z, uint32_t dTime);
    void AddShip(entid_t pShipEID);
    void ResetTsunamiShore();
    void RealizeTsunamiShore(uint32_t delta);
    struct TsunamiShoreSplash
    {
        std::unique_ptr<SEAFOAM_PS> particles;
        CVECTOR hit, direction;
        unsigned serial = 0;
        uint32_t age = 0, emissionTime = 0, lifeTime = 0;
    };
    std::array<TsunamiShoreSplash, 12> tsunamiShoreSplashes{};

#ifdef STORM_METAL_RENDERER_CONSUMERS
    bool modernBowSpray = false;
    int32_t bowTextures[2] = {-1,-1};
    CVECTOR sprayCamera{};
    uint32_t sprayAmbient = 0;
    float deckRainRate = 0.f;
    storm_render::Light spraySun{};
    std::vector<RS_RECT> sprayBatch[2];
    void PrepareBowSpray();
    void TraceDeckWetness(tShipFoamInfo &ship);
    void AdvanceDeckWetness(tShipFoamInfo &ship, uint32_t delta, float speed, float waveSplash, bool waterContact);
    void CollectBowSpray(tShipFoamInfo &ship, uint32_t delta);
    void DrawBowSpray();
    void AddSurfaceRipple(float x, float z, float hullWidth);
    void DrawSurfaceRipples(uint32_t delta);
    struct SurfaceRipple
    {
        float x = 0.f, z = 0.f, radius = 0.f;
        uint32_t age = 0;
        bool active = false;
    };
    static constexpr std::size_t surfaceRippleCapacity = 8;
    std::array<SurfaceRipple, surfaceRippleCapacity> surfaceRipples{};
    int32_t rippleTexture = -1;
#endif
    VDX9RENDER *renderer;
    entid_t seaID;
    SEA_BASE *sea;
    tShipFoamInfo shipFoamInfo[MAX_SHIPS]{};
    int shipsCount;
    std::unique_ptr<INIFILE> psIni;
    int32_t carcassTexture;
    bool isStorm;
    VSoundService *soundService;
};
