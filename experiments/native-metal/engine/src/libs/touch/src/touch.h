#pragma once

#include "island_base.h"
#include "dx9render.h"
#include "ship_base.h"
#include <vector>

#define D3DTLVERTEX_FORMAT (storm_render::vertexFormat::xyzwTransformed | storm_render::vertexFormat::diffuse)

using D3DTLVERTEX = struct
{
    CVECTOR vPos;
    float fRHW;
    uint32_t dwDiffuse;
};

struct TOUCH_SHIP
{
    entid_t eID;                  // ship id
    CVECTOR vContourTemp[2][128]; // temporary storage / must be deleted
    TOUCH_PARAMS TP[2];           // touch params    for collision
    bool shorePredictionValid = false; // successful native prediction in this shoreline pass
    SHIP_BASE *pShip;             // ship pointer
    CVECTOR vKickPoint;           // temp
    CVECTOR vKickAngle;           // temp
    CVECTOR vContour[128];        // initial contour // must be dynamic
    CVECTOR vCoastContour[128];    // unexpanded model contour, rebuilt after load
    int32_t iNumCoastContour = 0;
    unsigned contourRevision = 0;
    CVECTOR vContourRect[4];      // rect contour
    int32_t iNumVContour;            // num points in contour
};

class TOUCH : public Entity
{
  protected:
    VDX9RENDER *pRS;
    ISLAND_BASE *pIslandBase;

    bool bUseTouch;

    float fScale;
    float fCollisionDepth;

    uint32_t dwDeltaTime;
    int32_t iDeltaTime;

    std::vector<TOUCH_SHIP *> pShips;
    int32_t iNumShips;
    entid_t mastContacts = 0; // Owned late-frame mast coordinator.

    BOOL BuildContour(int32_t ship_idx);

    bool TouchIsland(int32_t idx);
    void ResolveShips(bool reuseShorePredictions);
    struct IslandContact
    {
        CVECTOR point, normal; // world normal points into solid ground
        float time = 1.f, closing = 0.f;
    };
    BOOL IsIntersectIsland(int32_t idx, IslandContact &contact);
    int32_t GetTouchPoint(int32_t iIdx, const CVECTOR &vPos);

    void DrawLine(std::vector<RS_LINE2D> &aLines, float x1, float y1, float x2, float y2, uint32_t color);
    void DrawShips();
    CVECTOR GetPoint(float x, float y, float xx, float yy, float xscale, float yscale, float fCos, float fSin,
                     storm_render::Point ss);

    void SetDevices();

  public:
    ~TOUCH() override;
    TOUCH();
    void LoadServices();
    bool Init() override;
    void Realize(uint32_t Delta_Time);
    void Execute(uint32_t Delta_Time);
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
