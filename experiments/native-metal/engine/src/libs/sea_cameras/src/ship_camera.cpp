#include "core.h"
#include "save_load.h"
#include "ship_camera.h"
#include "ship_base.h"
#include "camera_borrower.h"
#include "ocean_floor.hpp"

#include "math_inlines.h"

#define SCMR_BOXSCALE_X 1.6f
#define SCMR_BOXSCALE_Y 1.3f
#define SCMR_BOXSCALE_Z 1.4f

SHIP_CAMERA::SHIP_CAMERA()
    // A fresh voyage looks ahead from above the aft quarter. Load restores both angles.
    : vAng(-0.53f, PI + 0.23f, 0.f), fModelAy(0.0f), pSea(nullptr), pRS(nullptr)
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

    if (mtx->Vz().x * mtx->Vz().x + mtx->Vz().z * mtx->Vz().z > 1e-4f)
        fModelAy = atan2(mtx->Vz().x, mtx->Vz().z);

    if (const auto *shipObj = dynamic_cast<const SHIP_BASE *>(GetAIObj());
        shipObj && shipObj->HasSubmarineMode() && hasPrevModelAy)
    {
        const bool manualTurn = core.Controls->GetAsyncKeyState('A') < 0 || core.Controls->GetAsyncKeyState('D') < 0 ||
                                core.Controls->GetAsyncKeyState(0x25) < 0 || core.Controls->GetAsyncKeyState(0x27) < 0;
        if (!manualTurn)
            vAng.y = std::remainder(vAng.y - (fModelAy - prevModelAy), 6.28318530718f);
    }
    prevModelAy = fModelAy;
    hasPrevModelAy = true;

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

    if (fDeltaTime > 0.f && !storm_sea_cameras::FollowActive())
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
        const float zoomIn = zoomAmount("ShipCamera_Forward") +
            (core.Controls->GetAsyncKeyState('Z') < 0 ? dt * 1.25f : 0.f);
        const float zoomOut = zoomAmount("ShipCamera_Backward") +
            (core.Controls->GetAsyncKeyState('X') < 0 ? dt * 1.25f : 0.f);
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
                            fMinAngleX, std::max(fMaxAngleX, 1.28f));
    }

    const auto *modelMtx = GetAIObj()->GetMatrix();
    const auto *shipObj = dynamic_cast<const SHIP_BASE *>(GetAIObj());
    auto boxSize = GetAIObj()->GetBoxsize();
    const float hullY = modelMtx->v.pos.y;
    const float shipSurfaceY = shipObj ? shipObj->GetPos().y : hullY;
    // Physical field translation must not change the camera's hull dimensions.
    // Ordinary wave/immersion framing retains its inherited zero-field behavior.
    const float rawWaveY = pSea->WaveXZ(modelMtx->v.pos.x, modelMtx->v.pos.z);
    // Only engage underwater chase framing in Submarine mode or when the ship's actual waterline
    // sinks more than 4.5 m below the sea surface; never trigger on ordinary surface wave troughs.
    const bool subMode = shipObj && shipObj->HasSubmarineMode();
    const bool subCamera = subMode || (shipObj && shipSurfaceY < rawWaveY - 4.5f);
    const float subTarget = (subCamera && shipSurfaceY < rawWaveY - 2.0f) ? 1.f : 0.f;
    if (fDeltaTime <= 0.f && !subCamera)
        submergedBlend = 0.f;
    else
        submergedBlend += (subTarget - submergedBlend) * -std::expm1(-5.5f * std::clamp(fDeltaTime, 0.f, .1f));
    if (subCamera)
        vAng.x = std::clamp(vAng.x, fMinAngleX, std::max(fMaxAngleX, 1.28f));
    else
        vAng.x = std::clamp(vAng.x, fMinAngleX, fMaxAngleX);
    if (!hasSmoothedWaveRef || fDeltaTime <= 0.f) {
        smoothedWaveRef = rawWaveY;
        hasSmoothedWaveRef = true;
    } else {
        smoothedWaveRef += (rawWaveY - smoothedWaveRef) * (1.f - std::exp(-3.5f * std::min(fDeltaTime, .1f)));
    }
    // Continuous waterline/flight/submarine reference: submerged submarine follows
    // hullY smoothly beneath the surface without bouncing off wave chop.
    const float framingReference = subCamera ? hullY : std::max(smoothedWaveRef, hullY);
    // Recalculate box size: (box size + immersion) * hand-fitted scale
    boxSize.y += hullY - framingReference;
    boxSize *= CVECTOR(SCMR_BOXSCALE_X * 0.5f, SCMR_BOXSCALE_Y * 0.5f, SCMR_BOXSCALE_Z * 0.5f);
    boxSize.y = boxSize.y + (std::min(boxSize.y, 4.5f) - boxSize.y) * submergedBlend;
    // Project real height (with masts); smoothly blend mast projection underwater while preserving wide X zoom-out.
    const auto realBoxSize = GetAIObj()->GetRealBoxsize();
    const float subMast = std::clamp(realBoxSize.y * .72f, 24.f, 44.f);
    const float mastProj = realBoxSize.y + (subMast - realBoxSize.y) * submergedBlend;
    boxSize.x += mastProj;
    boxSize.z += mastProj;

    const auto stockFar = boxSize.z * 2.0f;
    // Keep close and medium views unchanged, then gradually extend the far
    // orbit. Zoom target, time-domain smoothing and saved 0..1 range are unchanged.
    const float outer = std::max(0.f, (fDistance - .50f) * 2.f);
    const float extension = outer * outer;
    const float extraRadius = stockFar * .25f * extension;
    // Semi-axes of the ellipsoid along which the camera moves.
    a = boxSize.x * 1.2f + fDistance * (stockFar - boxSize.x * 1.2f) + extraRadius;
    const float normalB = boxSize.y * 1.5f + fDistance * (70.0f - boxSize.y * 1.5f) + 12.f * extension;
    const float subB = 14.0f + fDistance * 42.0f;
    b = normalB + (subB - normalB) * submergedBlend;
    c = boxSize.z * 1.2f + fDistance * (stockFar - boxSize.z * 1.2f) + extraRadius;
    // Find the position of the camera on the ellipsoid
    vCenter.y += (0.5f * boxSize.y) + (2.0f - 0.5f * boxSize.y) * submergedBlend;
    CVECTOR vPos;
    if (vAng.x <= 0.0f || subCamera)
    {
        // Spherical chase orbit (above surface, or full 3D orbit underwater)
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
    const float liftY = std::min(vCenter.y + fDistance * 2.0f * boxSize.y, framingReference + boxSize.y);
    vCenter.y = liftY + (vCenter.y - liftY) * submergedBlend;
    if (!subCamera && vAng.x > 0.0f)
        vCenter.y += realBoxSize.y * vAng.x * 6.0f;
    // Limit the height from the bottom on ordinary ships; submarine mode freely dives underwater.
    const auto sampleAboveWaveEnvelope = [&](const CVECTOR &camPos) {
        float waveMax = pSea->WaveXZ(camPos.x, camPos.z);
        const float dx = vCenter.x - camPos.x;
        const float dz = vCenter.z - camPos.z;
        const float horizLen = std::hypot(dx, dz);
        if (horizLen > 1.e-4f)
        {
            const float fx = dx / horizLen;
            const float fz = dz / horizLen;
            const float rx = -fz;
            const float rz = fx;
            waveMax = std::max(waveMax, pSea->WaveXZ(camPos.x + fx * 0.7f, camPos.z + fz * 0.7f));
            waveMax = std::max(waveMax, pSea->WaveXZ(camPos.x + fx * 1.8f, camPos.z + fz * 1.8f));
            waveMax = std::max(waveMax, pSea->WaveXZ(camPos.x + fx * 0.8f + rx * 0.9f, camPos.z + fz * 0.8f + rz * 0.9f));
            waveMax = std::max(waveMax, pSea->WaveXZ(camPos.x + fx * 0.8f - rx * 0.9f, camPos.z + fz * 0.8f - rz * 0.9f));
        }
        return waveMax;
    };
    const auto fWaveY = subCamera ? pSea->WaveXZ(vPos.x, vPos.z) : sampleAboveWaveEnvelope(vPos);
    const float floorClampY = storm_metal::oceanFloorHeight(vPos.x, vPos.z) + 2.8f;
    if (!subCamera)
    {
        if (vPos.y - fWaveY < fMinHeightOnSea)
            vPos.y = fWaveY + fMinHeightOnSea;
    }
    else
    {
        vPos.y = std::max(vPos.y, floorClampY);
        if (shipSurfaceY < fWaveY - 2.0f && std::abs(vPos.y - fWaveY) < .35f)
            vPos.y = fWaveY + (vPos.y >= fWaveY ? .35f : -.35f);
    }
    const auto oldPosY = vPos.y;
    // Ships collision
    ShipsCollision(vPos);
    // Island collision
    if (IslandCollision(vPos))
    {
        ShipsCollision(vPos);
        IslandCollision(vPos);
    }
    if (subCamera)
    {
        vPos.y = std::max(vPos.y, storm_metal::oceanFloorHeight(vPos.x, vPos.z) + 2.8f);
    }
    // Smooth camera height relative to the ship hull so wave chop never shakes the camera,
    // while takeoff, diving, and flight track vertical ship motion with zero step jump or lag.
    (void)oldPosY;
    const float postCollisionWaveY = subCamera ? fWaveY : sampleAboveWaveEnvelope(vPos);
    const float relPosY = vPos.y - hullY;
    if (!hasSmoothedPosY || fDeltaTime <= 0.f) {
        smoothedPosY = relPosY;
        hasSmoothedPosY = true;
    } else {
        const float rate = relPosY > smoothedPosY ? 14.f : 8.f;
        smoothedPosY += (relPosY - smoothedPosY) * (1.f - std::exp(-rate * std::min(fDeltaTime, .1f)));
        vPos.y = subCamera ? std::max(hullY + smoothedPosY, storm_metal::oceanFloorHeight(vPos.x, vPos.z) + 2.8f) :
            std::max(hullY + smoothedPosY, postCollisionWaveY + fMinHeightOnSea);
    }
    // Set new camera
    pRS->SetCamera(vPos, vCenter, CVECTOR(0.0f, 1.0f, 0.0f));
    pRS->SetPerspective(GetPerspective());
}

void SHIP_CAMERA::SetCharacter(ATTRIBUTES *_pACharacter)
{
    // Deck/exterior hand-offs and save restores resume the visible zoom, not
    // an unseen wheel destination from before the switch.
    zoomTarget = -1.f;
    hasSmoothedWaveRef = false;
    hasSmoothedPosY = false;
    hasPrevModelAy = false;
    submergedBlend = 0.f;
    pACharacter = _pACharacter;
    if (_pACharacter) FindShip();
    pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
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
        // Camera already beneath this ship's keel passes cleanly underwater instead of snapping onto its masts.
        if (p.y < -3.0f)
            continue;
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
    // Resolve the current scene, including atlas arrivals, without retaining a
    // stale island pointer or retiring collision in the first ten frames.
    auto *island = dynamic_cast<ISLAND_BASE *>(core.GetEntityPointer(core.GetEntityId("island")));
    if (!island)
        return false;
    auto dir = pos - vCenter;
    auto dist = ~dir;
    if (!(dist > 0.f))
        return false;
    dist = sqrtf(dist);
    dir *= 1.f / dist;
    const float traceDistance = dist + camRadius;
    const auto dr = dir * traceDistance;
    const auto candidates = island->GetCameraObstacles(vCenter, vCenter + dr, camRadius);
    if (candidates.empty())
        return false;

    const auto traceIsland = [&](const CVECTOR &from, const CVECTOR &to) {
        float nearest = 2.f;
        for (const auto id : candidates)
            if (auto *model = dynamic_cast<MODEL *>(core.GetEntityPointer(id)))
                nearest = std::min(nearest, model->Trace(from, to));
        return nearest;
    };
    const auto placeBefore = [&](float hit) {
        pos = vCenter + dir * std::clamp(hit * traceDistance - camRadius, 0.f, dist);
    };
    float kArr[5];
    kArr[0] = traceIsland(vCenter, vCenter + dr);
    // Basis
    auto left = dir ^ CVECTOR(0.0f, 1.0f, 0.0f);
    const auto l = ~left;
    if (l <= 0.0f)
    {
        if (kArr[0] < 1.0f)
            placeBefore(kArr[0]);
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
        placeBefore(kRes);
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
    pSL->SaveLong(0); // retired island-probe count; preserve the save slot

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
    (void)pSL->LoadLong(); // retired island-probe count

    SetOn(pSL->LoadDword() != 0);
    SetActive(pSL->LoadDword() != 0);
    SetPerspective(pSL->LoadFloat());
    SetCharacter(pSL->LoadAPointer("character"));
}
