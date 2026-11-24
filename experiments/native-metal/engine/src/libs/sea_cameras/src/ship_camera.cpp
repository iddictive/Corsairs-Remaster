#include "core.h"
#include "save_load.h"
#include "ship_camera.h"
#include "ship_base.h"

#include "math_inlines.h"

#define SCMR_BOXSCALE_X 1.6f
#define SCMR_BOXSCALE_Y 1.3f
#define SCMR_BOXSCALE_Z 1.4f

SHIP_CAMERA::SHIP_CAMERA()
    // A fresh voyage looks ahead from above the aft quarter. Load restores both angles.
    : vAng(-0.53f, PI + 0.23f, 0.f), fModelAy(0.0f), pSea(nullptr), pIsland(nullptr), lIlsInitCnt(0), pRS(nullptr)
{
    SetOn(false);
    SetActive(false);
}

bool SHIP_CAMERA::Init()
{
    SetDevices();

    return true;
}

void SHIP_CAMERA::SetDevices()
{
    pRS = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    Assert(pRS);

    pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
}

void SHIP_CAMERA::Execute(uint32_t dwDeltaTime)
{
    if (!isOn())
        return;
    if (!FindShip())
        return;

    SetPerspective(AttributesPointer->GetAttributeAsFloat("Perspective"));

    // Camera interaction is in the player's time, not the ship simulation's.
    const auto fDeltaTime = core.GetTimeScale() > 0.f ? 0.001f * static_cast<float>(core.GetRDeltaTime()) : 0.f;

    const auto *pModel = GetModelPointer();
    Assert(pModel);
    const auto * mtx = &pModel->mtx;
    vCenter = mtx->Pos();

    fModelAy = atan2(mtx->Vz().x, mtx->Vz().z);

    Move(fDeltaTime);
}

void SHIP_CAMERA::Realize(uint32_t dwDeltaTime) const
{
    pRS->DrawEllipsoid(GetAIObj()->GetPos(), a, b, c, fModelAy, 0x900C0C0C);
    pRS->DrawSphere(vCenter, 5.0f, 0xFFFFFFFF);
}

void SHIP_CAMERA::Move(float fDeltaTime)
{
    if (!pSea)
        return;
    if (!isActive())
        return;

    fDistance = std::clamp(fDistance, 0.f, 1.f);
    if (zoomTarget < 0.f || fDeltaTime <= 0.f)
        zoomTarget = fDistance;

    if (fDeltaTime > 0.f)
    {
        CONTROL_STATE cs{};
        const auto dt = std::min(fDeltaTime, .1f);
        const auto zoomAmount = [&](const char *control) {
            core.Controls->GetControlState(control, cs);
            if (cs.state != CST_ACTIVE && cs.state != CST_ACTIVATED)
                return 0.f;
            // PCS publishes 12 units per accumulated wheel notch (120 * .1),
            // but 1 for a remapped held key. Count every notch in long frames.
            return cs.fValue >= 12.f ? cs.fValue / 12.f * .125f : dt * 1.25f;
        };
        const float zoomIn = zoomAmount("ShipCamera_Forward");
        const float zoomOut = zoomAmount("ShipCamera_Backward");
        zoomTarget = std::clamp(zoomTarget + (zoomOut - zoomIn) * (fSensivityDistance / 30.f), 0.f, 1.f);
        if (fDistance != zoomTarget)
        {
            // Land on the wheel stop without overshoot; the same elapsed real
            // time gives the same easing at 30 or 120 Hz.
            fDistance += (zoomTarget - fDistance) * -std::expm1(-24.f * dt);
            if (std::abs(zoomTarget - fDistance) < .0001f)
                fDistance = zoomTarget;
        }

        // These are accumulated relative mouse *displacements*, already scaled
        // by the user's sensitivity. Multiplying by dt again ties a gesture to
        // framerate and leaves the camera rotating after the hand stops.
        core.Controls->GetControlState("ShipCamera_Turn_H", cs);
        vAng.y += fInvertMouseX * cs.fValue * fSensivityAzimuthAngle * .075f;
        core.Controls->GetControlState("ShipCamera_Turn_V", cs);
        vAng.x = std::clamp(vAng.x + fInvertMouseY * cs.fValue * fSensivityHeightAngle * .1f,
                            fMinAngleX, fMaxAngleX);
    }

    const auto *modelMtx = GetAIObj()->GetMatrix();
    auto boxSize = GetAIObj()->GetBoxsize();
    // Physical field translation must not change the camera's hull dimensions.
    // Ordinary wave/immersion framing retains its inherited zero-field behavior.
    const float seaReference = pSea->GetWhirlpoolSample(modelMtx->v.pos.x, modelMtx->v.pos.z).height;
    const auto *ship = dynamic_cast<const SHIP_BASE *>(GetAIObj());
    // Rigid flight translates the camera with the ship's waterline frame;
    // altitude is not an increase in hull size or a sea-level look target.
    const bool airborne = ship && (ship->HasRigidFlight() || ship->GetPos().y > seaReference + 0.5f);
    const float framingReference = airborne ? ship->GetPos().y : seaReference;
    // Recalculate box size: (box size + immersion) * hand-fitted scale
    boxSize.y += modelMtx->v.pos.y - framingReference;
    boxSize *= CVECTOR(SCMR_BOXSCALE_X * 0.5f, SCMR_BOXSCALE_Y * 0.5f, SCMR_BOXSCALE_Z * 0.5f);
    // Project real height (with masts)
    const auto realBoxSize = GetAIObj()->GetRealBoxsize();
    boxSize.x += realBoxSize.y;
    boxSize.z += realBoxSize.y;

    const auto stockFar = boxSize.z * 2.0f;
    // Keep close and medium views unchanged, then gradually extend the far
    // orbit. Zoom target, time-domain smoothing and saved 0..1 range are unchanged.
    const float outer = std::max(0.f, (fDistance - .50f) * 2.f);
    const float extension = outer * outer;
    const float extraRadius = stockFar * .25f * extension;
    // Semi-axes of the ellipsoid along which the camera moves.
    a = boxSize.x * 1.2f + fDistance * (stockFar - boxSize.x * 1.2f) + extraRadius;
    b = boxSize.y * 1.5f + fDistance * (70.0f - boxSize.y * 1.5f) + 12.f * extension;
    c = boxSize.z * 1.2f + fDistance * (stockFar - boxSize.z * 1.2f) + extraRadius;
    // Find the position of the camera on the ellipsoid
    vCenter.y += 0.5f * boxSize.y;
    CVECTOR vPos;
    if (vAng.x <= 0.0f)
    {
        // Above 0 driving on an ellipsoid
        vPos.x = a * cosf(-vAng.x) * sinf(vAng.y);
        vPos.y = b * sinf(-vAng.x);
        vPos.z = c * cosf(-vAng.x) * cosf(vAng.y);
    }
    else
    {
        // Below 0 driving on an elliptical cylinder
        vPos.x = a * sinf(vAng.y);
        vPos.y = 0.0f;
        vPos.z = c * cosf(vAng.y);
    }
    vPos = CMatrix(CVECTOR(0.0f, fModelAy, 0.0f), vCenter) * vPos;
    vCenter.y += fDistance * 2.0f * boxSize.y;
    if (!airborne)
        vCenter.y = std::min(vCenter.y, framingReference + boxSize.y);
    if (vAng.x > 0.0f)
        vCenter.y += realBoxSize.y * vAng.x * 6.0f;
    // Limit the height from the bottom
    const auto fWaveY = pSea->WaveXZ(vPos.x, vPos.z);
    if (vPos.y - fWaveY < fMinHeightOnSea)
        vPos.y = fWaveY + fMinHeightOnSea;
    const auto oldPosY = vPos.y;
    // Ships collision
    ShipsCollision(vPos);
    // Island collision
    if (IslandCollision(vPos))
    {
        ShipsCollision(vPos);
        IslandCollision(vPos);
    }
    // Keep vCenter stable on the ship without wave-jerk
    (void)oldPosY;
    // Set new camera
    pRS->SetCamera(vPos, vCenter, CVECTOR(0.0f, 1.0f, 0.0f));
    pRS->SetPerspective(GetPerspective());
}

void SHIP_CAMERA::SetCharacter(ATTRIBUTES *_pACharacter)
{
    // Deck/exterior hand-offs and save restores resume the visible zoom, not
    // an unseen wheel destination from before the switch.
    zoomTarget = -1.f;
    const auto previousModel = GetEID();
    pACharacter = _pACharacter;
    auto *const currentSea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
    if ((_pACharacter && FindShip() && previousModel != GetEID()) || pSea != currentSea)
    {
        pIsland = nullptr;
        lIlsInitCnt = 0;
    }
    pSea = currentSea;
}

uint32_t SHIP_CAMERA::AttributeChanged(ATTRIBUTES *pAttr)
{
    if (*pAttr == "SensivityDistance")
        fSensivityDistance = pAttr->GetAttributeAsFloat();
    if (*pAttr == "SensivityAzimuthAngle")
        fSensivityAzimuthAngle = pAttr->GetAttributeAsFloat();
    if (*pAttr == "SensivityHeightAngle")
        fSensivityHeightAngle = pAttr->GetAttributeAsFloat();
    if (*pAttr == "SensivityHeightAngleOnShip")
        fSensivityHeightAngleOnShip = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MaxAngleX")
        fMaxAngleX = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MinAngleX")
        fMinAngleX = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MaxHeightOnShip")
        fMaxHeightOnShip = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MinHeightOnSea")
        fMinHeightOnSea = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MaxDistance")
        fMaxDistance = pAttr->GetAttributeAsFloat();
    if (*pAttr == "MinDistance")
        fMinDistance = pAttr->GetAttributeAsFloat();
    if (*pAttr == "Distance")
    {
        fDistance = std::clamp(pAttr->GetAttributeAsFloat(), 0.f, 1.f);
        zoomTarget = -1.f;
    }
    if (*pAttr == "InvertMouseX")
        fInvertMouseX = pAttr->GetAttributeAsFloat();
    if (*pAttr == "InvertMouseY")
        fInvertMouseY = pAttr->GetAttributeAsFloat();

    return 0;
}

void SHIP_CAMERA::ShipsCollision(CVECTOR &pos)
{
    auto &&entities = core.GetEntityIds("ship");
    for (const auto ent : entities)
    {
        // Object pointer
        auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(ent));
        if (!ship)
            break;
        if (ship == GetAIObj())
            continue;
        // Camera position in the ship system
        Assert(ship->GetMatrix());
        CVECTOR p;
        ship->GetMatrix()->MulToInv(pos, p);
        // Check if hitting the box
        auto s = ship->GetBoxsize() * CVECTOR(SCMR_BOXSCALE_X * 0.5f, SCMR_BOXSCALE_Y * 0.5f, SCMR_BOXSCALE_Z * 0.5f);
        if (s.x <= 0.0f || s.y <= 0.0f || s.z <= 0.0f)
            continue;
        // Building an ellipsoid
        const auto a = s.z + s.y; // z
        const auto b = s.x + s.y; // x
        auto k1 = s.z / a;
        auto k2 = s.x / b;
        const auto c = s.y / sqrtf(1.0f - k1 * k1 - k2 * k2); // y
        // Calculate height
        k1 = p.z / a;
        k2 = p.x / b;
        auto h = (1.0f - k1 * k1 - k2 * k2);
        if (h <= 0.0f)
            continue;
        h = b * b * h; //^2
        h = sqrtf(h);
        if (h > s.y)
            h = s.y * (1.0f + 0.1f * (h - s.y) / (c - s.y));
        if (p.y < h)
            p.y = h;
        s = ship->GetMatrix()[0] * p;
        if (pos.y < s.y)
            pos.y = s.y;
    }
}

bool SHIP_CAMERA::IslandCollision(CVECTOR &pos)
{
    constexpr auto camRadius = 0.4f;
    // Island
    if (pIsland == nullptr)
    {
        if (lIlsInitCnt < 10)
        {
            if (const auto island_id = core.GetEntityId("island"))
                pIsland = static_cast<ISLAND_BASE *>(core.GetEntityPointer(island_id));
            lIlsInitCnt++;
            if (pIsland == nullptr)
                return false;
        }
        else
            return false;
    }
    // Model
    const auto islandModels = pIsland->GetIslandModels();
    if (islandModels.empty())
        return false;
    const auto traceIsland = [&](const CVECTOR &from, const CVECTOR &to) {
        float nearest = 2.f;
        for (const auto id : islandModels) if (auto *model = dynamic_cast<MODEL *>(core.GetEntityPointer(id)))
            nearest = std::min(nearest, model->Trace(from, to));
        return nearest;
    };
    // Find direction, distance
    auto dir = pos - vCenter;
    auto dist = ~dir;
    if (dist <= 0.0f)
        return false;
    dist = sqrtf(dist);
    dir *= 1.0f / dist;
    const auto dr = dir * (dist + camRadius);
    // First check
    float kArr[5];
    kArr[0] = traceIsland(vCenter, vCenter + dr);
    // Basis
    auto left = dir ^ CVECTOR(0.0f, 1.0f, 0.0f);
    const auto l = ~left;
    if (l <= 0.0f)
    {
        if (kArr[0] < 1.0f)
            pos = vCenter + (pos - vCenter) * kArr[0] - dir * camRadius;
        return kArr[0] < 1.0f;
    }
    left *= 1.0f / sqrtf(l);
    const auto up = dir ^ left;
    CVECTOR src = vCenter + left * camRadius;
    kArr[1] = traceIsland(src, src + dr);
    src = vCenter - left * camRadius;
    kArr[2] = traceIsland(src, src + dr);
    src = vCenter + up * camRadius;
    kArr[3] = traceIsland(src, src + dr);
    src = vCenter - up * camRadius;
    kArr[4] = traceIsland(src, src + dr);
    auto kRes = 2.0f;
    for (const float k : kArr)
    {
        if (kRes > k)
            kRes = k;
    }
    if (kRes < 1.0f)
        pos = vCenter + (pos - vCenter) * kRes - dir * camRadius;
    return kRes < 1.0f;
}

void SHIP_CAMERA::Save(CSaveLoad *pSL)
{
    // TODO: remove
    pSL->SaveLong({});
    pSL->SaveLong({});

    pSL->SaveFloat(fMinHeightOnSea);
    pSL->SaveFloat(fMaxHeightOnShip);
    pSL->SaveFloat(fDistance);
    pSL->SaveFloat(fMaxDistance);
    pSL->SaveFloat(fMinDistance);
    // Retired velocity/inertia pairs retain their original binary slots, with
    // no latent input for an older executable reopening a newly written save.
    pSL->SaveFloat(0.f);
    pSL->SaveFloat(15.f);
    pSL->SaveFloat(fMinAngleX);
    pSL->SaveFloat(fMaxAngleX);
    pSL->SaveFloat(0.f);
    pSL->SaveFloat(12.f);
    pSL->SaveFloat(0.f);
    pSL->SaveFloat(10.f);
    pSL->SaveFloat(fSensivityDistance);
    pSL->SaveFloat(fSensivityAzimuthAngle);
    pSL->SaveFloat(fSensivityHeightAngle);
    pSL->SaveFloat(fSensivityHeightAngleOnShip);
    pSL->SaveFloat(fInvertMouseX);
    pSL->SaveFloat(fInvertMouseY);
    pSL->SaveVector(vCenter);
    pSL->SaveVector(vAng);
    pSL->SaveFloat(fModelAy);
    pSL->SaveLong(lIlsInitCnt);

    pSL->SaveDword(isOn());
    pSL->SaveDword(isActive());
    pSL->SaveFloat(GetPerspective());
    pSL->SaveAPointer("character", pACharacter);
}

void SHIP_CAMERA::Load(CSaveLoad *pSL)
{
    // TODO: remove
    pSL->LoadLong();
    pSL->LoadLong();

    fMinHeightOnSea = pSL->LoadFloat();
    fMaxHeightOnShip = pSL->LoadFloat();
    fDistance = pSL->LoadFloat();
    fMaxDistance = pSL->LoadFloat();
    fMinDistance = pSL->LoadFloat();
    pSL->LoadFloat(); // legacy zoom velocity and inertia
    pSL->LoadFloat();
    fMinAngleX = pSL->LoadFloat();
    fMaxAngleX = pSL->LoadFloat();
    pSL->LoadFloat(); // legacy pitch and yaw velocity/inertia pairs
    pSL->LoadFloat();
    pSL->LoadFloat();
    pSL->LoadFloat();
    fSensivityDistance = pSL->LoadFloat();
    fSensivityAzimuthAngle = pSL->LoadFloat();
    fSensivityHeightAngle = pSL->LoadFloat();
    fSensivityHeightAngleOnShip = pSL->LoadFloat();
    fInvertMouseX = pSL->LoadFloat();
    fInvertMouseY = pSL->LoadFloat();
    vCenter = pSL->LoadVector();
    vAng = pSL->LoadVector();
    fModelAy = pSL->LoadFloat();
    lIlsInitCnt = pSL->LoadLong();

    SetOn(pSL->LoadDword() != 0);
    SetActive(pSL->LoadDword() != 0);
    SetPerspective(pSL->LoadFloat());
    SetCharacter(pSL->LoadAPointer("character"));
}
