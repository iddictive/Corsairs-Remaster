#pragma once

#include <string>
#include <string_view>

#include "animation.h"
#include "dx9render.h"
#include "geometry.h"
#include "model.h"
#include "combat_damage.h"

class NODER : public NODE
{
    friend class MODELR;
    friend class NoderLightPathTestAccessor;

    std::string sys_modelName_base;
    std::string sys_modelName_full;
    std::string sys_LightPath;
    std::string sys_TexPath;
    std::string sys_lmPath;
    bool isReleased;
    bool lightingDayOnly=false, environmentIsDay=true, lightingHidden=false;
    int lightingSavedFlags=0;
    bool pendingLighting=false, pendingLightingDay=true;
    std::string pendingLightPath;
    float TraceQuery(const CVECTOR &src, const CVECTOR &dst, bool material);

    bool UsesLightPath(std::string_view lightPath) const;
    bool SetLightPath(std::string_view lightPath);
    bool UsesEnvironmentLighting(std::string_view lightPath, bool isDay) const;
    bool PrepareEnvironmentLighting(std::string_view lightPath, bool isDay);
    bool PrepareLightingTree(std::string_view lightPath, bool isDay);
    void CommitEnvironmentLighting();
    void CommitLightingTree();
    void CancelEnvironmentLighting();
    void ApplyLightingPhase(bool isDay);

    static int32_t depth, node;
    uintptr_t idGeoGroup; // id of "geometry" string
    char technique[256], name[256];

    // local radius and center of geometry
    float geo_radius;
    CVECTOR geo_center;

    float max_view_dist;
    float distance_blend;

  public:
    // local radius and center of whole node with children
    float radius;
    CVECTOR center;

    static VGEOMETRY *gs;
    static VDX9RENDER *rs;

    bool Init(const char *lightPath, const char *pname, const char *oname, const CMatrix &m, const CMatrix &globm,
              NODER *par, const char *lmPath) override;
    NODER();
    ~NODER() override;
    void Draw(float inheritedDistanceBlend = -1.f);
    float Trace(const CVECTOR &src, const CVECTOR &dst) override;
    float TraceLaserMaterial(const CVECTOR &src, const CVECTOR &dst) override;
    NODER *GetNode(int32_t n);
    NODER *FindNode(const char *cNodeName);
    float Update(CMatrix &mtx, CVECTOR &cnt);
    const char *GetName() override;
    bool Clip();

    // unlink node
    NODE *Unlink() override;
    // unlink node to model
    entid_t Unlink2Model() override;
    // link node to node
    void Link(NODE *node) override;
    // link model to node
    void Link(entid_t model, bool transform = true) override;

    void SetTechnique(const char *name) override;
    const char *GetTechnique() override;
    
    // replace only this node model without touching anything else
    void SubstituteGeometry(const std::string &new_model) override;

    void ReleaseGeometry();
    void RestoreGeometry();

    void SetMaxViewDist(float fDist);
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
    bool HasBakedBaseShadow() const;
#endif

};

#define MODEL_ANI_MAXBUFFERS 16

class MODELR : public MODEL
{
    std::string LightPath, lmPath;
    bool environmentIsDay=true, pendingEnvironmentDay=true, pendingEnvironmentReady=false;
    std::string pendingEnvironmentPath;

    struct ANIBUFFER
    {
        FVF_VERTEX *v;
        int32_t num;
        int32_t vb;
    };

    VDX9RENDER *rs;
    VGEOMETRY *GeometyService;
    Animation *ani;
    float aniPos[ANI_MAX_ACTIONS];

    bool bSetupFog;
    bool inheritWeatherFog = false;
    bool bFogEnable;
    float fFogDensity;

    int32_t nAniVerts;

    ANIBUFFER aniVerts[MODEL_ANI_MAXBUFFERS];
    void AniRender();
    NODE *colideNode = nullptr;
    void FindPlanes(const CMatrix &view, const CMatrix &proj);
    storm_render::VertexBuffer *d3dDestVB;

    unsigned short *idxBuff;
    std::unique_ptr<CombatDamage> combatDamage;

  public:
    NODER *root;

    MODELR();
    ~MODELR() override;
    bool Init() override;
    void Realize(uint32_t Delta_Time, float distanceBlend = -1.f);
    uint64_t ProcessMessage(MESSAGE &message) override;
    void LostRender();
    void RestoreRender();

    void ProcessStage(Stage stage, uint32_t delta) override
    {
        switch (stage)
        {
            // case Stage::execute:
            //    Execute(delta); break;
        case Stage::realize:
            Realize(delta);
            break;
        case Stage::lost_render:
            LostRender();
            break;
        case Stage::restore_render:
            RestoreRender();
            break;
        }
    }

    NODE *GetNode(int32_t n) override;
    NODE *FindNode(const char *cNodeName) override;
    void Update() override;
    Animation *GetAnimation() override;
    bool ApplyCombatDamage(const CVECTOR &, const CVECTOR &, int, bool, int) override;
    bool GetCombatDetachedPart(CMatrix &, float &) const override;
    void SetCombatDetachedTransform(const CMatrix &) override;

    float Trace(const CVECTOR &src, const CVECTOR &dst) override;
    float TraceLaserMaterial(const CVECTOR &src, const CVECTOR &dst) override;
    float TraceQuery(const CVECTOR &src, const CVECTOR &dst, bool material);
    const char *GetCollideMaterialName() override;
    bool GetCollideTriangle(TRIANGLE &triangle) override;
    bool Clip(const PLANE *planes, int32_t nplanes, const CVECTOR &center, float radius,
              ADD_POLYGON_FUNC addpoly) override;

    NODE *GetCollideNode() override;
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
    bool HasBakedBaseShadow() const override;
#endif

  protected:
    float pickupGlowSeconds = 0.0f;
    bool useBlend;
    uint32_t blendTime, passedTime;
    std::string blendTechnique;
    float alpha1, alpha2;
};
