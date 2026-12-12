#pragma once

#include "typedef.h"
#include <string>
#include <vector>
#include "authored_sky.hpp"
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
#include "authored_solar.hpp"
#include "authored_sea_fill.hpp"
#endif

class SKY : public Entity
{
  public:
    SKY();
    ~SKY() override;

    bool Init() override;
    void SetDevice();
    void Realize(uint32_t Delta_Time);
    bool CreateState(ENTITY_STATE_GEN *state_gen);
    bool LoadState(ENTITY_STATE *state);
    uint32_t AttributeChanged(ATTRIBUTES *pAttribute) override;
    uint64_t ProcessMessage(MESSAGE &message) override;

    void RestoreRender();

    void ProcessStage(Stage stage, uint32_t delta) override
    {
        switch (stage)
        {
        case Stage::realize:
            Realize(delta);
            break;
        case Stage::restore_render:
            RestoreRender();
            break;
        }
    }

    float CalculateAlphaForSun(const CVECTOR &vSunPos, float fSunSize);
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    void PrepareVisualSun(uint32_t deltaTime);
    float GetAuthoredSun(CVECTOR &direction) const { direction=authoredSunDirection; return authoredSunGain; }
#endif

  private:
    enum
    {
        FOGVERTEX_FORMAT = storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse,
        SKYVERTEX_FORMAT = storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex2 | storm_render::vertexFormat::texCoord2,
        SKY_NUM_TEXTURES = 5,
        SKY_NUM_VERTEX = 40,

        ENUMSKY_FORCE_DWORD = 0x7FFFFFFF
    };

    static constexpr float kR = 2000.0f;
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    // Keep the same vertex budget while replacing the eight visible fog facets.
    static constexpr uint32_t kNumLevels = 8U;
    static constexpr uint32_t kNumAngles = 64U;
#else
    static constexpr uint32_t kNumLevels = 64U;
    static constexpr uint32_t kNumAngles = 8U;
#endif

    static constexpr uint32_t kFogVertsNum = kNumAngles *kNumLevels + 1;
    static constexpr uint32_t kFogTrgsNum = 3 * (kNumAngles + (kNumLevels - 1) * kNumAngles * 2);

    // string        sSkyDir;
    std::vector<std::string> aSkyDirArray;
    uint32_t dwSkyColor;
    float fSkySpeedRotate, fSkySize, fAngleY, fSkyAngle;
    std::string sTechSky = "Sky";
    std::string sTechSkyBlend = "SkyBlend";
    std::string sTechSkyBlendAlpha = "Skyblend_alpha";
    std::string sTechSkyFog = "SkyFog";

    VDX9RENDER *pRS;
    int32_t TexturesID[SKY_NUM_TEXTURES];
    int32_t TexturesNextID[SKY_NUM_TEXTURES];
    float fTimeFactor = 0.f;
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    int32_t StormTexturesID[SKY_NUM_TEXTURES];
    int32_t StormTexturesNextID[SKY_NUM_TEXTURES];
    int32_t stormCurrent = -1, stormNext = -1;
    float stormTextureBlend = 0.f;
    float stormAmount = 0.f;
    bool stormTexturesReady = false;
    std::array<storm_metal::AuthoredSolarSource,4> solarSources{};
    std::array<storm_metal::AuthoredSeaFill,4> diffuseSources{};
    CVECTOR authoredSunDirection{0.f, -5000.f, 0.f};
    float authoredSunGain=0.f;
    void CacheSolarSource(int32_t (&textures)[SKY_NUM_TEXTURES]);
#endif

    int32_t iSkyVertsID = -1;
    int32_t iSkyIndexID = -1;
    int32_t iFogVertsID = -1;
    int32_t iFogIndexID = -1;

    Entity *pAstronomy;
    Entity *pSunGlow;

    // sky section
    void GenerateSky(bool initialize);
    void LoadTextureSet(int32_t (&textures)[SKY_NUM_TEXTURES], const std::string &directory);
    void LoadTextures();
    void Release();
#ifdef STORM_METAL_DYNAMIC_SKY_BRIDGE
    void UpdateStormTextures(float hour);
    void BindStormTextures(int32_t face);
    void PhotoWeights(float (&weights)[4]) const;
    void PublishFogEnvironment();
#endif

    // fog section
    void UpdateFogSphere(bool initialize);

    void FillSkyDirArray(ATTRIBUTES *pAttribute);
    void GetSkyDirStrings(std::string &sSkyDir, std::string &sSkyDirNext);
    void UpdateTimeFactor();

    uint32_t GetPixelColor(storm_render::Texture *pTex, float fu, float fv) const;
};
