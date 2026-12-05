//============================================================================================
//    Spirenkov Maxim aka Sp-Max Shaman, 2001
//--------------------------------------------------------------------------------------------
//
//--------------------------------------------------------------------------------------------
//    Sharks
//--------------------------------------------------------------------------------------------
//
//============================================================================================

#pragma once

#include "animation.h"
#include "island_base.h"
#include "matrix.h"
#include "dx9render.h"
#include "sea_base.h"
#include "ship_base.h"
#include <array>

class Sharks : public Entity
{
    struct Vertex
    {
        CVECTOR pos;
        uint32_t color;
        float u, v;
    };

    struct FishVertex
    {
        CVECTOR pos;
        uint32_t color;
    };

    struct SeaFish
    {
        CVECTOR pos = CVECTOR(0.f);
        CVECTOR vel = CVECTOR(0.f);
        float yaw = 0.f;
        float pitch = 0.f;
        float speed = 3.5f;
        float length = 1.f;
        float depthOffset = -10.f;
        float phase = 0.f;
        float spawnFade = 0.f;
        uint8_t school = 0;
        bool isRay = false;
    };

    struct FishSchool
    {
        CVECTOR center = CVECTOR(0.f);
        float heading = 0.f;
        float turnTimer = 0.f;
        float baseDepth = -8.f;
    };

    class Shark : public AnimationEventListener
    {
        static uint16_t indeces[];

      public:
        Shark();
        ~Shark() override;

        bool Init(float vp_x, float vp_z, bool isLoadModel = true);

        void Reset(float cam_x, float cam_z);
        void Repulsion(Shark &shr);
        void ShipApply(const CMatrix &shipMtx, const CVECTOR &boxSize, const CVECTOR &shipVel, float dltTime);
        void Coordination(float cam_x, float cam_z, float dltTime, SEA_BASE *sb, ISLAND_BASE *ib);
        void IslandCollision(ISLAND_BASE *ib, int32_t numPnt, float rad, float frc);
        void Event(Animation *animation, int32_t index, int32_t eventID, AnimationEvent event) override;
        int32_t GenerateTrack(uint16_t *inds, Vertex *vrt, uint16_t base, SEA_BASE *sb);

        // Waypoint
        CVECTOR pos;    // Waypoint position
        CVECTOR vel;    // Move direction
        CVECTOR force;  // Directional force
        float yDir;     // The tendency to ascend or sink
        float dirTime;  // Time until next change
        float accs;     // Shark acceleration
        CVECTOR rForce; // Accidental external force
        float rTime;
        // Shark
        CVECTOR fforce; // Directional force
        CVECTOR spos;   // Model position
        CVECTOR impactVel = CVECTOR(0.f); // Physical hull/submarine kick velocity
        CVECTOR angs;   // Model angles
        float turn;     // Angle change rate
        float imspd;    // Dive speed
        float speed;    // Move speed
        float shipY;    // Limit by ship
        float vBase;    // Shark track offset
        entid_t model;  // Shark model
        // Animation
        float aniTime;  // Playing time of the current animation
        float jumpTime; // Time until the next jump
        bool speedUp;
    };

    friend Shark;

    struct Periscope
    {
        CVECTOR pos;
        float ay;
        float time;
        entid_t model;
    };

    // --------------------------------------------------------------------------------------------
    // Construction, destruction
    // --------------------------------------------------------------------------------------------
  public:
    Sharks();
    ~Sharks() override;

    // Initialization
    bool Init() override;
    // Execution
    void Execute(uint32_t delta_time);
    void Realize(uint32_t delta_time);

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

    // --------------------------------------------------------------------------------------------
    // Encapsulation
    // --------------------------------------------------------------------------------------------
  private:
    bool LoadPeriscopeModel();

  private:
    VDX9RENDER *rs;
    static constexpr int32_t kMaxSharks = 8;
    static constexpr int32_t kSchoolCount = 3;
    static constexpr int32_t kFishCount = 27;
    Shark shark[kMaxSharks];
    std::array<FishSchool, kSchoolCount> schools{};
    std::array<SeaFish, kFishCount> fish{};
    bool fishInitialized = false;
    float wildlifeTime = 0.f;
    int32_t numShakes;
    Periscope periscope;
    float waitPTime;
    CVECTOR camPos;
    entid_t sea;
    entid_t island;
    int32_t trackTx;
    uint16_t indeces[kMaxSharks * 10 * 3];
    Vertex vrt[kMaxSharks * 10];
};
