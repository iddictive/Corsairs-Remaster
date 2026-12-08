#pragma once

#include "weather_base.h"
#include "sea_base.h"
#include "ship_base.h"
#include "typedef.h"
#include <string>
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
#include "rain_field.hpp"
#endif
#include <vector>

#define NUM_SEA_DROPS 500
#define D3DRAINVERTEX_FORMAT (storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse)
#define D3DSEADROPVERTEX_FORMAT (storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1)

using RAINVERTEX = struct
{
    CVECTOR vPos;
    uint32_t dwColor;
};

struct SEADROPVERTEX
{
    CVECTOR vPos;
    uint32_t dwColor;
    float tu, tv;
};

using rainblock_t = struct
{
    float fWindFlaw, fWindSpeedJitter;
    uint32_t dwTime;
    CVECTOR vPos;
    CVECTOR vAng;
};

class RAIN : public Entity
{
    struct ship_t
    {
        entid_t eid;
        SHIP_BASE *pShip;
    };

    struct seadrop_t
    {
        CVECTOR vPos;
        float fTime;
        float fLifeTime;
    };

    struct drop_t
    {
        CVECTOR vPos;
        float fLifeTime;
        int32_t iShip;
        bool solid;
        uint8_t crownSize; // Fixed at contact; never re-roll a live sprite.
        float crownEnergy() const { const float u=float(crownSize)*(1.f/255.f); return u*u; }
        float duration(float base,bool varied) const { return varied ? base*(.42f+.65f*crownEnergy()) : base; }
    };

  private:
    int32_t iRainDropsTexture;
    // Fractional drop counts in each authored zone (not one shared clock).
    double nearDropRemainder=0., farDropRemainder=0.;
    std::vector<RS_RECT> aRects;
    std::vector<drop_t> aDrops;
    std::vector<seadrop_t> aSeaDrops;
    std::vector<ship_t> aShips;

    bool bShow;
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    storm_metal::rain::Field field;
    bool useField = false, fieldReady = false, fieldAdvanced = false;
    void DrawRainField();
#endif

    WEATHER_BASE *pWeather;

    uint32_t dwRainMaxBlend, dwRainColor, dwRainR, dwRainG, dwRainB;
    float fDropLength, fRainWindSpeed, fRainSpeed, fWindPower, fWindAngle, fRainJitter, fRainWindSpeedJitter;

    bool bRainbowEnable;
    int32_t iRainbowTex;
    std::string sRainbowTexture;

    uint32_t dwRainTimeBlend;
    uint32_t dwNumRainBlocks;
    rainblock_t *pRainBlocks;

    CVECTOR vCamPos, vCamAng;

    float fRainHeight, fRainRadius;
    uint32_t dwNumDrops;

    int32_t iVertexBuffer;

    uint32_t dwDropsColor;
    uint32_t dwDropsNearNum, dwDropsFarNum;
    float fDropsNearRadius, fDropsFarRadius;
    float fDropsLifeTime;
    float fDropsSize;
    std::string sDropsTexture, sSeaDropsTexture;

    int32_t iSeaDropTex;
    int32_t iIBSeaDrops;
    int32_t iVBSeaDrops;

    VDX9RENDER *rs;
    COLLIDE *cs;

    void GenerateRandomDrop(CVECTOR *vPos) const;
    void GenerateRain();
    bool PrepareLegacyStreaks();
    void InitialSomeBlockParameters(int32_t iIdx) const;
    void Release();
    void RealizeDrops(uint32_t Delta_Time);

  public:
    RAIN();
    ~RAIN() override;

    void SetDevice();
    bool Init() override;
    void Realize(uint32_t Delta_Time);
    void Execute(uint32_t Delta_Time);
    bool CreateState(ENTITY_STATE_GEN *state_gen);
    bool LoadState(ENTITY_STATE *state);
    uint64_t ProcessMessage(MESSAGE &message) override;
    uint32_t AttributeChanged(ATTRIBUTES *pAttribute) override;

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
};
