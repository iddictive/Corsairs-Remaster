#include "ai_cannon.h"
#include "sea_atlas.hpp"
#include "ai_balls.h"
#include "ship_base.h"
#include "math_inlines.h"
#include "shared/sea_ai/script_defines.h"
#include <algorithm>

uint64_t dwTmpRDTSC;

AICannon::AICannon() : pAHolder(nullptr), eidParent(0), vPos(), vDir(), fSpeedV0(0), vEnemyPos()
{
    bLoad = false;
    bEmpty = true;
    bFired = false;
    fDamaged = 0.0f;
    bRecharged = true;
    bReady2Fire = false;
    fTime2Action = 0.0f;
    bCanRecharge = true;
    fTotalTime2Action = 0.0f;
    CannonType = CANNONTYPE_NORMAL;

    fMaxFireDistance = 100.0f;
}

AICannon::~AICannon()
{
}

void AICannon::Execute(float fDeltaTime)
{
    if (!(fDeltaTime > 0.f)) return;
    if (isFired() && (isDamaged() || isEmpty())) {
        bFired = false; // A lost gun cannot fire an old queue when later repaired.
        return;
    }

    if (fTime2Action >= 0.0f)
    {
        if (isRecharged() && (!bCanRecharge || isEmpty()))
            ;
        else
            fTime2Action -= fDeltaTime;
    }

    if (fTime2Action <= 0.0f && isRecharged())
    {
        bRecharged = false;
        if (!isEmpty())
            bReady2Fire = true;
        return;
    }

    if (fTime2Action <= 0.0f && isFired() && !isDamaged() && !isEmpty())
    {
        RDTSC_B(dwTmpRDTSC);
        RealFire();
        RDTSC_E(dwTmpRDTSC);
    }
}


bool AICannon::UsesFixedBallisticFrame(ATTRIBUTES *character)
{
    auto *cannons = character ? character->FindAClass(character, "Ship.Cannons") : nullptr;
    return cannons && cannons->GetAttributeAsDword("FixedBallisticFrame", 0) != 0;
}

float AICannon::GetBallisticHeightScale(ATTRIBUTES *character)
{
    auto *cannons = character ? character->FindAClass(character, "Ship.Cannons") : nullptr;
    const float height = cannons ? cannons->GetAttributeAsFloat("BallHeightMultiply", 1.f) : 1.f;
    return std::isfinite(height) && height > 0.f ? height : 1.f;
}

float AICannon::CalcHeightFireAngle(float _fSpeedV0, const CVECTOR &vOur, const CVECTOR &vEnemy) const
{
    auto *character = pAHolder->GetACharacter();
    const bool fixedFrame = UsesFixedBallisticFrame(character);
    const float heightScale = fixedFrame ? GetBallisticHeightScale(character) : 1.f;
    return CalcHeightFireAngle(_fSpeedV0, vOur, vEnemy, fixedFrame, heightScale);
}

float AICannon::CalcCharacterAirDragK(ATTRIBUTES *ch, uint32_t cannonType)
{
    if (!ch) return 0.f;
    auto *cannons = static_cast<VDATA *>(core.GetScriptVariable("Cannon"));
    auto *goods = static_cast<VDATA *>(core.GetScriptVariable("Goods"));
    if (!cannons || !cannons->IsArray() || cannonType >= cannons->GetElementsNum() || !goods || !goods->IsArray())
        return 0.f;
    auto *cannon = cannons->GetAClass(cannonType);
    auto *charge = ch->FindAClass(ch, "Ship.Cannons.Charge.Type");
    const uint32_t goodIdx = charge ? charge->GetAttributeAsDword() : 0;
    auto *good = goodIdx < goods->GetElementsNum() ? goods->GetAClass(goodIdx) : nullptr;
    const float pounds = cannon ? cannon->GetAttributeAsFloat("caliber") : 0.f;
    if (!(pounds > 0.f) || !good) return 0.f;
    const float baseMass = std::max(0.5f, pounds * 0.45359237f);
    const float massMul = std::max(0.01f, good->GetAttributeAsFloat("MassMultiply", 1.f));
    const float dragCd = std::max(0.05f, good->GetAttributeAsFloat("DragCd", 0.50f));
    const float sectionScale = std::max(0.02f, good->GetAttributeAsFloat("SectionScale", 1.f));
    const float rBall = std::cbrt((3.f * baseMass) / (4.f * 3.14159265f * 7200.f));
    const float areaM2 = 3.14159265f * rBall * rBall * sectionScale;
    return 0.5f * 1.225f * dragCd * areaM2 / std::max(0.05f, baseMass * massMul);
}

float AICannon::CalcDragLimitedDistance(float vacuumDistance, float dragK)
{
    if (!(vacuumDistance > 1.f) || !(dragK > 1e-5f)) return vacuumDistance;
    const float kEff = 0.72f * dragK;
    return std::log1p(kEff * vacuumDistance) / kEff;
}

float AICannon::CalcHeightFireAngle(float _fSpeedV0, const CVECTOR &vOur, const CVECTOR &vEnemy, bool fixedFrame,
                                    float heightScale) const
{
    auto vTemp = vOur - vEnemy;
    vTemp.y = 0.0f;
    const double rawDist = sqrtf(~vTemp);
    double fDistance = rawDist;
    float kDrag = 0.0f;
    // Compensate air drag so AI and manual aim hold target range accurately.
    if (fDistance > 1.0 && pAHolder && pAHolder->GetACharacter())
    {
        kDrag = CalcCharacterAirDragK(pAHolder->GetACharacter(), CannonType);
        const double kEff = 0.72 * static_cast<double>(kDrag);
        if (kEff * fDistance > 1.0e-4)
            fDistance = std::expm1(std::min(1.6, kEff * fDistance)) / kEff;
    }
    const auto g = static_cast<double>(AIHelper::fGravity);
    const double fHeight = (vEnemy.y - vOur.y) / (fixedFrame ? heightScale : 1.f);
    const double a = SQR(g) / 4.0f;
    const double b = (fHeight * g - SQR(_fSpeedV0));
    const double c = SQR(fHeight) + SQR(fDistance);
    const double d = b * b - 4 * a * c;
    float alpha = 0.68f;
    if (d >= 0.0)
    {
        const double x1 = (-b + sqrt(d)) / (2.0 * a);
        const double x2 = (-b - sqrt(d)) / (2.0 * a);
        const double t1 = sqrt(std::max(0.0, x1));
        const double t2 = sqrt(std::max(0.0, x2));
        const auto T = (CannonType == CANNONTYPE_MORTAR) ? t1 : t2;
        if (T > 1e-6)
        {
            const auto fTemp = fDistance / (_fSpeedV0 * T);
            const auto fAlpha = acos(Clamp(fTemp));
            const auto sy0 = _fSpeedV0 * T * sin(fAlpha) - g * SQR(T) / 2.0;
            const auto sy1 = _fSpeedV0 * T * sin(-fAlpha) - g * SQR(T) / 2.0;
            alpha = (fabs(sy0 - fHeight) < fabs(sy1 - fHeight)) ? static_cast<float>(fAlpha) : static_cast<float>(-fAlpha);
        }
    }
    if (kDrag > 1e-6f && rawDist > 1.0 && CannonType != CANNONTYPE_MORTAR)
    {
        const float targetDist = static_cast<float>(rawDist);
        const float rawDy = vEnemy.y - vOur.y;
        const float gF = static_cast<float>(g);
        const float hScale = (pAHolder && pAHolder->GetACharacter())
            ? GetBallisticHeightScale(pAHolder->GetACharacter())
            : heightScale;
        const float rawSlope = fixedFrame ? 0.f : std::atan2(rawDy, targetDist);
        const float sR = std::sin(rawSlope), cR = std::cos(rawSlope);
        const float matA = cR * cR + hScale * sR * sR;
        const float matB = (1.f - hScale) * sR * cR;
        const float matC = sR * sR + hScale * cR * cR;
        const float ax = -gF * matB;
        const float ay = -gF * matC;
        auto evalYAtDist = [&](float ang) -> float {
            float vx = _fSpeedV0 * (matA * std::cos(ang) + matB * std::sin(ang));
            float vy = _fSpeedV0 * (matB * std::cos(ang) + matC * std::sin(ang));
            if (vx < 1e-3f) return -1e6f;
            float rx = 0.f, ry = 0.f;
            const float estT = targetDist / std::max(1.f, vx * 0.7f);
            const float dt = std::clamp(estT / 10.f, 0.02f, 0.4f);
            for (int step = 0; step < 32; ++step)
            {
                const float prevX = rx, prevY = ry;
                const float spd = std::hypot(vx, vy);
                const float nvx = vx + (ax - kDrag * spd * vx) * dt;
                const float nvy = vy + (ay - kDrag * spd * vy) * dt;
                rx += 0.5f * (vx + nvx) * dt;
                ry += 0.5f * (vy + nvy) * dt;
                vx = nvx; vy = nvy;
                if (rx >= targetDist)
                {
                    const float frac = (rx > prevX + 1e-5f) ? (targetDist - prevX) / (rx - prevX) : 1.f;
                    return prevY + (ry - prevY) * frac;
                }
            }
            return ry;
        };
        for (int iter = 0; iter < 3; ++iter)
        {
            const float curY = evalYAtDist(alpha);
            const float errY = curY - rawDy;
            if (std::fabs(errY) < 0.05f) break;
            const float dAng = 0.006f;
            const float slope = (evalYAtDist(alpha + dAng) - curY) / dAng;
            // Never step across or past the maximum-range apex where dy/dAngle <= 0.
            if (slope <= 0.5f) break;
            const float delta = std::clamp(errY / slope, -0.25f, 0.25f);
            alpha = std::clamp(alpha - delta, -0.65f, 0.76f);
        }
    }
    return alpha;
}

VAI_OBJBASE *AICannon::GetAIObjPointer() const
{
    return static_cast<VAI_OBJBASE *>(core.GetEntityPointer(GetParentEID()));
}

bool AICannon::isDamaged() const
{
    if (fDamaged >= 1.f) return true;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    auto *rawParent = core.GetEntityPointer(eidParent);
    if (!rawParent) return false;
    if (supportParent != eidParent || supportParentEntity != rawParent)
    {
        supportParent = eidParent;
        supportParentEntity = rawParent;
        supportParentShip = dynamic_cast<SHIP_BASE *>(rawParent);
        supportRevision = uint32_t(-1);
    }
    auto *ship = supportParentShip;
    if (!ship || !ship->GetHullContourRevision()) return false;
    auto *model = ship->GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    const uint64_t generation = root && root->geo ? root->geo->GeometryGeneration() : 0;
    const auto revision = ship->GetHullContourRevision();
    if (supportParent != eidParent || supportGeneration != generation || supportRevision != revision)
    {
        supportRetained = ship->IsHullPositionRetained(vPos);
        supportParent = eidParent; supportGeneration = generation; supportRevision = revision;
    }
    return !supportRetained;
#else
    return false;
#endif
}

float AICannon::GetDirY() const
{
    CMatrix mRot;
    auto *pAIObj = GetAIObjPointer();

    (*pAIObj->GetMatrix()).Get3X3(mRot);

    const auto vDirTemp = mRot * vDir;
    return NormalizeAngle(atan2f(vDirTemp.x, vDirTemp.z));
}

CVECTOR AICannon::GetDir() const
{
    CMatrix mRot;
    auto *pAIObj = GetAIObjPointer();
    (*pAIObj->GetMatrix()).Get3X3(mRot);
    return mRot * vDir;
}

CVECTOR AICannon::GetPos() const
{
    return *GetAIObjPointer()->GetMatrix() * vPos;
}

void AICannon::RealFire()
{
    CMatrix mRot;
    // calculate real world cannon position and direction,
    // calculate fire height and azimuth angle, and call script
    auto *pAIObj = GetAIObjPointer();
    auto *character = pAHolder ? pAHolder->GetACharacter() : nullptr;
    auto *ship = dynamic_cast<SHIP_BASE *>(pAIObj);
    // eidParent is a generation-bearing handle. Do not consume or release a
    // queued round on a removed, substituted or sinking ship.
    if (!pAIObj || !ATTRIBUTES::IsLive(character) ||
        (ship && (ship->GetACharacter() != character || ship->isDead()))) {
        bFired = false;
        return;
    }
    const auto parent = eidParent;

    const auto vPosTemp = *pAIObj->GetMatrix() * vPos;
    (*pAIObj->GetMatrix()).Get3X3(mRot);

    const bool fixedFrame = UsesFixedBallisticFrame(pAHolder->GetACharacter());
    // Fixed-frame ammo and explicit sky shots queue a world launch direction;
    // ordinary point-target shots keep their world target semantics.
    // A point target already contains the controller's moving-target lead and
    // this gun's firing delay. Re-solve from the muzzle that actually fires;
    // translating a queued direction with the ship would translate its hit.
    // Explicit sky pitches and loaded queues retain the saved launch vector.
    const bool fixedPoint = fixedFrame && dartCameraTargetValid;
    const auto vEnemyDir = (fixedFrame && !fixedPoint) || directLaunch ? vEnemyPos
        : !((fixedPoint ? dartCameraTarget : vEnemyPos) - vPosTemp);
    const auto fFireDirection = NormalizeAngle(atan2f(vEnemyDir.x, vEnemyDir.z));
    const auto fFireHeightAngle = (fixedFrame && !fixedPoint) || directLaunch
        ? atan2f(vEnemyDir.y, std::hypot(vEnemyDir.x, vEnemyDir.z))
        : CalcHeightFireAngle(fSpeedV0, vPosTemp, fixedPoint ? dartCameraTarget : vEnemyPos);

    const auto vDirTemp = mRot * vDir;
    const auto fDirY = NormalizeAngle(atan2f(vDirTemp.x, vDirTemp.z));

    float fAngle = 0.f;
    if (!fixedFrame && !directLaunch)
    {
        const CVECTOR vFlatEnemyDir = !(CVECTOR(vEnemyPos.x, vPosTemp.y, vEnemyPos.z) - vPosTemp);
        const float dp = vFlatEnemyDir | vEnemyDir;
        if (dp >= 1.0f) fAngle = 0.0f;
        else if (dp <= -1.0f) fAngle = PI;
        else fAngle = acosf(dp);
        if (vEnemyPos.y < vPosTemp.y) fAngle = -fAngle;
    }

    if (AIBalls::pAIBalls && AIBalls::pAIBalls->AttributesPointer)
    {
        auto *shot = AIBalls::pAIBalls->AttributesPointer;
        const CVECTOR cameraTarget = fixedFrame ? dartCameraTarget : vEnemyPos;
        shot->SetAttributeUseFloat("TargetX", cameraTarget.x);
        shot->SetAttributeUseFloat("TargetY", cameraTarget.y);
        shot->SetAttributeUseFloat("TargetZ", cameraTarget.z);
        shot->SetAttributeUseDword("TargetIndex", targetCharacter);
        shot->SetAttributeUseDword("TargetValid", !directLaunch && (!fixedFrame || dartCameraTargetValid));
    }
    core.Event(CANNON_FIRE, "afffffffff", character, vPosTemp.x, vPosTemp.y, vPosTemp.z, fSpeedV0,
               fFireDirection, fFireHeightAngle, fDirY, fMaxFireDistance, fAngle);

    if (core.GetEntityPointer(parent) != pAIObj || !ATTRIBUTES::IsLive(character)) return;
    pAIObj->Fire(*pAIObj->GetMatrix() * (vPos + vDir));

    bFired = false;
    bEmpty = true;
    Recharge();
}

bool AICannon::CanFireTo(const CVECTOR &_vFirePos, bool horizontalOnly) const
{
    if (!isReady2Fire() || isFired() || isRecharged() || isDamaged() || isEmpty() ||
        !std::isfinite(_vFirePos.x) || !std::isfinite(_vFirePos.y) || !std::isfinite(_vFirePos.z))
        return false;

    auto *pAIObj = GetAIObjPointer();
    const auto vPosTemp = *pAIObj->GetMatrix() * vPos;
    CMatrix mRot;
    (*pAIObj->GetMatrix()).Get3X3(mRot);

    auto vFireDir = _vFirePos - vPosTemp;
    auto vDirTemp = mRot * vDir;
    auto *shipBase = dynamic_cast<SHIP_BASE *>(pAIObj);
    const bool subMode = shipBase && shipBase->HasSubmarineMode();
    if (horizontalOnly || subMode || UsesFixedBallisticFrame(pAHolder->GetACharacter()))
    {
        vFireDir.y = vDirTemp.y = 0.f;
        if (~vFireDir < 1e-8f) return false;
        if (~vDirTemp < 1e-8f) return horizontalOnly;
        vDirTemp = !vDirTemp;
    }
    vFireDir = !vFireDir;
    const auto fDot = (vFireDir | vDirTemp);
    return std::isfinite(fDot) && fDot >= 0.3f;
}

bool AICannon::Fire(float _fSpeedV0, const CVECTOR &_vFirePos, float fireDelay, int32_t targetIndex,
                    float rawFireAngle)
{
    if (!CanFireTo(_vFirePos, std::isfinite(rawFireAngle)))
        return false;

    bFired = true;
    bReady2Fire = false;

    vEnemyPos = _vFirePos;
    directLaunch = !UsesFixedBallisticFrame(pAHolder->GetACharacter()) && std::isfinite(rawFireAngle);
    if (directLaunch)
    {
        const CVECTOR muzzle = GetPos();
        const float yaw = atan2f(_vFirePos.x - muzzle.x, _vFirePos.z - muzzle.z);
        const float horizontal = std::max(0.f, cosf(rawFireAngle));
        vEnemyPos = CVECTOR(horizontal * sinf(yaw), sinf(rawFireAngle), horizontal * cosf(yaw));
    }
    if (UsesFixedBallisticFrame(pAHolder->GetACharacter()))
    {
        const CVECTOR muzzle = GetPos();
        const float angle = std::isfinite(rawFireAngle) ? rawFireAngle
            : CalcHeightFireAngle(_fSpeedV0, muzzle, _vFirePos);
        const float yaw = atan2f(_vFirePos.x - muzzle.x, _vFirePos.z - muzzle.z);
        const float horizontal = std::isfinite(rawFireAngle) ? std::max(0.f, cosf(angle)) : cosf(angle);
        vEnemyPos = CVECTOR(horizontal * sinf(yaw), sinf(angle), horizontal * cosf(yaw));
        dartCameraTarget = _vFirePos;
        // This is a world aim point even when the optional camera is disabled
        // or the receiver is water. A finite raw angle instead owns sky intent.
        dartCameraTargetValid = !std::isfinite(rawFireAngle);
    }
    targetCharacter = targetIndex;
    fSpeedV0 = _fSpeedV0;

    // Ship batteries provide an ordered delay; direct and fort calls retain
    // the existing script event and the same RealFire/reload lifecycle.
    if (fireDelay < 0.f)
    {
        auto *pVData = core.Event(CANNON_GET_FIRE_TIME, "a", pAHolder->GetACharacter());
        Assert(pVData);
        fireDelay = pVData->GetFloat();
    }
    fTotalTime2Action = fTime2Action = fireDelay;
    return true;
}

void AICannon::Unload()
{
    // call script
    if (!isDamaged() && !isEmpty())
    {
        core.Event(CANNON_UNLOAD, "a", pAHolder->GetACharacter());
    }
    bReady2Fire = false;
    bRecharged = false;
    bEmpty = true;
    bFired = false;
}

void AICannon::Load()
{
    auto *pVData = core.Event(CANNON_LOAD, "a", pAHolder->GetACharacter());
    Assert(pVData);
    bEmpty = pVData->GetInt() == 0;
}

void AICannon::Recharge()
{
    if (isFired() || isDamaged())
        return;
    if (!isEmpty())
        Unload();
    if (bCanRecharge)
        Load();
    bReady2Fire = false;
    bRecharged = true;

    // calculate in script recharge time, and possibility of recharge
    auto *pVData = core.Event(CANNON_GET_RECHARGE_TIME, "a", pAHolder->GetACharacter());
    Assert(pVData);
    fTotalTime2Action = fTime2Action = pVData->GetFloat();
}

void AICannon::QuickRecharge(bool bHaveEnoughBalls)
{
    Recharge();
    fTime2Action = (bHaveEnoughBalls) ? 0.0f : fTotalTime2Action;
}

float AICannon::GetRechargePercent()
{
    if (isRecharged() && fTotalTime2Action <= 0.0f) return 1.0f;
    return (isRecharged()) ? 1.0f - fTime2Action / fTotalTime2Action : 1.0f;
}

float AICannon::CalcMaxFireDistance(float fFireHeight, float fSpeedV0, float fAngle)
{
    const auto a = -AIHelper::fGravity / 2.0f;
    const auto b = fSpeedV0 * sinf(fAngle);
    const auto c = fFireHeight;
    const auto d = b * b - 4.0f * a * c;
    const auto t1 = (-b - sqrtf(d)) / (2.0f * a);
    // float t2 = (-b + sqrtf(d)) / (2.0f * a);

    const auto fDistance = fSpeedV0 * t1 * cosf(fAngle);
    // float s2 = fSpeedV0 * t2 * cosf(fAngle);

    return fDistance;
}

void AICannon::Init(AIAttributesHolder *_pAHolder, const entid_t eid, GEOS::LABEL &lbl)
{
    pAHolder = _pAHolder;
    eidParent = eid;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    supportRevision = uint32_t(-1);
#endif

    CMatrix m;
    memcpy(&m.m[0][0], &lbl.m[0][0], sizeof(m));

    vPos = m.Pos();
    vDir = CVECTOR(m.Vz().x, 0.0f, m.Vz().z);
    // vDir = atan2f(m.Vz().x,m.Vz().z);
}

void AICannon::Save(CSaveLoad *pSL) const
{
    pSL->SaveVector(vPos);
    pSL->SaveVector(vDir);
    pSL->SaveFloat(fTime2Action);
    pSL->SaveFloat(fTotalTime2Action);
    pSL->SaveFloat(fSpeedV0);
    const bool point = bFired && UsesFixedBallisticFrame(pAHolder->GetACharacter()) && dartCameraTargetValid;
    pSL->SaveVector(point ? dartCameraTarget : vEnemyPos);
    pSL->SaveDword(bEmpty);
    pSL->SaveFloat(fDamaged);
    // Bit 1 identifies a vector rather than a world point without changing the
    // record size. Old saves contain only boolean values 0 and 1.
    const bool direction = !point && (directLaunch || UsesFixedBallisticFrame(pAHolder->GetACharacter()));
    const uint32_t target = point && targetCharacter >= 0 && targetCharacter < 0x1fffffff
        ? static_cast<uint32_t>(targetCharacter) + 1u : 0u;
    pSL->SaveDword((bFired ? 1u : 0u) | (bFired && direction ? 2u : 0u) | (point ? 4u : 0u) | (target << 3));
    pSL->SaveDword(bReady2Fire);
    pSL->SaveDword(bRecharged);
    pSL->SaveDword(bLoad);
    pSL->SaveDword(bCanRecharge);
}

void AICannon::Load(CSaveLoad *pSL, AIAttributesHolder *_pAHolder, const entid_t eid,
                    const storm_sea_atlas::Frame *worldFrame)
{
    pAHolder = _pAHolder;
    eidParent = eid;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    supportRevision = uint32_t(-1);
#endif

    vPos = pSL->LoadVector();
    vDir = pSL->LoadVector();
    fTime2Action = pSL->LoadFloat();
    fTotalTime2Action = pSL->LoadFloat();
    fSpeedV0 = pSL->LoadFloat();
    vEnemyPos = pSL->LoadVector();
    targetCharacter = -1;
    dartCameraTargetValid = false;
    bEmpty = pSL->LoadDword() != 0;
    fDamaged = pSL->LoadFloat();
    const auto firedState = pSL->LoadDword();
    bFired = (firedState & 1u) != 0;
    const bool fixedFrame = UsesFixedBallisticFrame(pAHolder->GetACharacter());
    const bool point = bFired && (firedState & 4u) != 0;
    if (point && (firedState >> 3) != 0)
        targetCharacter = static_cast<int32_t>((firedState >> 3) - 1u);
    // Legacy fixed-frame queues (state 1) stored a direction, not a point.
    const bool direction = bFired && !point && ((firedState & 2u) != 0 || fixedFrame);
    directLaunch = direction && !fixedFrame;
    if (worldFrame)
    {
        vPos = worldFrame->Point(vPos);
        vDir = worldFrame->Point(vDir)-worldFrame->Point(CVECTOR(0.f));
        vEnemyPos = direction ? worldFrame->Vector(vEnemyPos) : worldFrame->Point(vEnemyPos);
    }
    else if (const auto pose = storm_sea_atlas::Frame::LegacyPose(pAHolder->GetACharacter()))
        vEnemyPos = direction ? pose->Vector(vEnemyPos) : pose->Point(vEnemyPos);
    if (point)
    {
        dartCameraTarget = vEnemyPos;
        dartCameraTargetValid = true;
    }
    bReady2Fire = pSL->LoadDword() != 0;
    bRecharged = pSL->LoadDword() != 0;
    bLoad = pSL->LoadDword() != 0;
    bCanRecharge = pSL->LoadDword() != 0;
}
