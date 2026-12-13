#pragma once

#include "ai_helper.h"
#include "cannon_trace.h"
#include <v_particle_system.h>
#include <array>

namespace storm::ship::phonk::airdefense { struct Contact; }

struct BALL_PARAMS
{
    void Save(CSaveLoad *pSL);
    void Load(CSaveLoad *pSL);

    CVECTOR vFirstPos, vPos; // first and current ball position
    VPARTICLE_SYSTEM *pParticle;
    std::string sBallEvent;
    int32_t iBallOwner;    // ball owner(character index)
    float fTime;        // ball time: in seconds
    float fSpeedV0;     // initial speed: in m/s
    float fDirX, fDirZ; // X/Z identity moving(cos(dir),sin(dir))

    float fSinAngle; // initial angle: sin(a)
    float fCosAngle; // initial angle: cos(a)

    float fHeightMultiply;    // Height position multiply
    float fSizeMultiply;      // Size of ball multiply
    float fTimeSpeedMultiply; // Time speed multiply
    float fMaxFireDistance;
    float fRawAng;
    uint32_t dwCannonType; // Additional parameter
    uint32_t surrenderEpoch = 0;
    // Transient caches; Save/Load retain the existing four-lane binary layout.
    int32_t dartGood = -1;
    CVECTOR dartTarget{};
    int32_t dartTargetIndex = -1;
    bool dartViewLaunch = false;
    bool closestPassReported = false;
    bool launchedUnderwater = false;
    bool waterEntered = false;
    float waterPlungeRemaining = -1.f;
    CVECTOR waterVel = CVECTOR(0.f);
    // Transient air-ballistics caches; recomputed lazily after Save/Load.
    float airDragK = 0.0f;
    float airMassKg = 0.0f;
    float sectionAreaCm2 = 121.5f;
    float initialSpeedWorld = 0.0f;
    CVECTOR airVel = CVECTOR(0.f);
    bool airVelReady = false;
};

// ============================================================================
// One ball type, contain common parameters
// ============================================================================
struct BALL_TYPE
{
    std::string sName;              // ball name
    std::string sParticleName;      // particle name
    uint32_t dwSubTexIndex;         //
    uint32_t dwGoodIndex;           //
    float fSize;                    // ball size(sprite size in meters)
    float fWeight;                  // ball weight
    std::vector<BALL_PARAMS> Balls; // container with current balls

    // constructor for initialization
    // BALL_TYPE() : Balls(_FL_, 64) {};
};

// ============================================================================
// Master class AIBalls
// Contains functions of balls : drawing, physics and collision
// ============================================================================
class AIBalls : public Entity
{
  private:
    CANNON_TRACE_BASE *pSail, *pSea, *pFort, *pIsland;

    float fDeltaTimeMultiplier;
    float fBallFlySoundDistance;

    std::string sTextureName;          // texture name
    uint32_t dwTextureIndex{};         // texture index
    uint32_t dwSubTexX{}, dwSubTexY{}; // all balls must be in one texture
    uint32_t dwFireBallFromCameraTime;

    std::vector<BALL_TYPE> aBallTypes; // Balls types container
    std::vector<RS_RECT> aBallRects;   // Balls container for render
    std::vector<RS_RECT> dartRects;
    std::vector<CVECTOR> dartDirections;
    struct TracerRibbon
    {
        CVECTOR head{};
        CVECTOR tail{};
        float halfWidth = 0.05f;
        float minPixels = 1.4f;
        uint32_t outerColor = 0xC0201E1Cu;
        uint32_t coreColor = 0xF2FFF0C4u;
    };
    std::vector<TracerRibbon> tracerRibbons;
    std::vector<RS_LINE> tracerVertices;
    void DrawTracerRibbons();
    struct BlastWave { CVECTOR center{}; float age = -1.0f; bool shrapnel = false; };
    static constexpr size_t MaxBlastWaves = 32;
    std::array<BlastWave, MaxBlastWaves> blastWaves{};
    std::vector<RS_LINE> blastWaveVertices;
    void AddBlastWave(const CVECTOR &center, bool shrapnel);
    void AdvanceBlastWaves(float seconds);
    void DrawBlastWaves();
    int32_t dartTexture = -1;
    static constexpr float DefaultDartSize = .4f;
    float dartSize = DefaultDartSize;
    uint32_t dartSequence = 0, dartHits = 0;
    bool hadPlayerDarts = false;

    VDX9RENDER *rs{};

    void AddBall(ATTRIBUTES *pABall);
    bool TryAirburst(BALL_PARAMS &ball, const CVECTOR &src, const CVECTOR &dst, std::vector<BALL_PARAMS> &fragments,
                     std::vector<CVECTOR> &visualBursts);
    void BombBlast(BALL_PARAMS &ball, const CVECTOR &burst, entid_t directShip);
    static bool AirDefenseAcquire(void *context, int32_t defender, CVECTOR origin, float range,
                                  uint32_t budget, uint32_t *cursor, storm::ship::phonk::airdefense::Contact *out);
    static uint32_t AirDefenseIntercept(void *context, int32_t defender, CVECTOR center, float radius,
                                        uint32_t budget, uint32_t *cursor, uint32_t maximum);
    uint32_t airDefenseSelection = 0;

    // inherited functions from Entity
    bool Init() override;
    void SetDevice();

    void Realize(uint32_t Delta_Time);
    void Execute(uint32_t Delta_Time);

    void FireBallFromCamera();

    uint32_t AttributeChanged(ATTRIBUTES *pAttributeChanged) override;

    uint64_t ProcessMessage(MESSAGE &message) override;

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

  public:
    static AIBalls *pAIBalls;

    AIBalls();
    ~AIBalls() override;

    float GetMultiplier() const
    {
        return fDeltaTimeMultiplier;
    }

    void Save(CSaveLoad *pSL);
    void Load(CSaveLoad *pSL);
};
