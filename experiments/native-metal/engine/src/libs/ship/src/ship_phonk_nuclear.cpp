#include "ship.h"
#include "ship_debris_bridge.hpp"
#include "ship_hull_cleave_policy.hpp"
#include "../../sea_ai/src/ai_fort.h"
#include "shared/messages.h"
#include <algorithm>
#include <cmath>

bool SHIP::RetainedHullRootBox(CVECTOR &boxCenter, CVECTOR &boxSize) const
{
    auto *model = bMounted ? const_cast<SHIP *>(this)->GetModel() : nullptr;
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    GEOS::INFO info{};
    root->geo->GetInfo(info);
    boxCenter = CVECTOR(info.boxcenter.x, info.boxcenter.y, info.boxcenter.z);
    boxSize = CVECTOR(info.boxsize.x, info.boxsize.y, info.boxsize.z);
    storm_ship_laser::Bounds retained{};
    if (root->geo->HullMaterialBounds(retained) &&
        retained.hi.x > retained.lo.x && retained.hi.y > retained.lo.y && retained.hi.z > retained.lo.z)
    {
        boxCenter = CVECTOR((retained.lo.x + retained.hi.x) * .5f,
                            (retained.lo.y + retained.hi.y) * .5f,
                            (retained.lo.z + retained.hi.z) * .5f);
        boxSize = CVECTOR(retained.hi.x - retained.lo.x,
                          retained.hi.y - retained.lo.y,
                          retained.hi.z - retained.lo.z);
    }
    return std::isfinite(boxSize.x) && std::isfinite(boxSize.y) && std::isfinite(boxSize.z) &&
           boxSize.x > 0.f && boxSize.y > 0.f && boxSize.z > 0.f;
}

bool SHIP::DispatchCleavagePlane(MODEL *model, const storm::ship::phonk::LaserPlane &plane,
                                 const CVECTOR &cutOriginLocal, const CVECTOR &blastCenter, float strength,
                                 float referenceSpan, int32_t owner, ATTRIBUTES *attacker,
                                 const CVECTOR *fragmentImpulse)
{
    CVECTOR worldNormal = model->mtx * plane.normal - model->mtx.Pos();
    if (~worldNormal > 1.e-4f) worldNormal = !worldNormal;
    else worldNormal = CVECTOR(0.f, 0.f, 1.f);
    CVECTOR away = (model->mtx * cutOriginLocal) - blastCenter;
    if (~away > 1.e-4f) away = !away;
    else away = worldNormal;
    CVECTOR push = worldNormal * .75f + away * .45f;
    push.y = std::clamp(push.y, -.15f, .08f);
    if (~push > 1.e-4f) push = !push;
    else push = CVECTOR(worldNormal.x, 0.f, worldNormal.z);
    if (~push > 1.e-4f) push = !push;
    else push = CVECTOR(1.f, 0.f, 0.f);
    const CVECTOR defaultImpulse = push * std::clamp(.8f + strength * 2.0f, .8f, 2.8f) +
                                   CVECTOR(0.f, std::clamp(.08f + strength * .22f, .08f, .30f), 0.f);
    const CVECTOR impulse = fragmentImpulse ? (*fragmentImpulse * .45f + push * .45f) : defaultImpulse;
    return ApplyPhonkLaserCut(plane, false, owner, attacker, false, impulse,
                              std::clamp(referenceSpan * .25f, 3.f, 14.f));
}

namespace {
void configureWoodFracturePlane(storm::ship::phonk::LaserPlane &plane, const CVECTOR &normal,
                              const CVECTOR &boxSize, float cutCoord, size_t existingCuts, bool charred)
{
    CVECTOR grain = normal ^ CVECTOR(0.f, 1.f, 0.f);
    if ((~grain) < 1.e-4f) grain = normal ^ CVECTOR(1.f, 0.f, 0.f);
    grain = grain - normal * (grain | normal);
    const float grainLen = std::sqrt(~grain);
    if (grainLen > 1.e-5f) grain *= 1.f / grainLen;
    else grain = CVECTOR(0.f, 1.f, 0.f);
    const float timberSpan = std::max(1.2f, std::min(boxSize.x, boxSize.y));
    plane.grain = grain;
    // Jagged splintered timber fracture along the hull beam; spacing >= 1.15 m keeps knot counts
    // well below refine()'s 256-knot cap on even the largest Manowar hulls.
    plane.roughness = std::clamp(timberSpan * .14f, .55f, 1.85f);
    plane.spacing = std::clamp(timberSpan * .18f, 1.15f, 2.40f);
    plane.phase = std::clamp(cutCoord * .73f + float(existingCuts) * 3.17f, -1000.f, 1000.f);
    plane.charred = charred;
    plane.laserGlow = false;
}
}

bool SHIP::CleaveHullAtLocalZ(float targetLocalZ, const CVECTOR &blastCenter, float strength,
                              int32_t owner, ATTRIBUTES *attacker, const CVECTOR *fragmentImpulse,
                              bool charred, float tiltSign)
{
    if (!bMounted || !GetACharacter() || !(strength > 0.f) || !std::isfinite(strength)) return false;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    CVECTOR boxCenter(0.f), boxSize(0.f);
    if (!RetainedHullRootBox(boxCenter, boxSize)) return false;
    if (boxSize.x < 1.5f || boxSize.y < 1.5f || boxSize.z < 2.8f) return false;

    float liveMinZ = boxCenter.z - boxSize.z * .5f;
    float liveMaxZ = boxCenter.z + boxSize.z * .5f;
    auto clampQueuedPlane = [&](const storm::ship::phonk::LaserCutRequest &req) {
        if (req.releaseOnly || !req.plane.beams.empty() || std::abs(req.plane.normal.z) < .5f) return;
        const float planeZ = (req.plane.distance - req.plane.normal.x * boxCenter.x - req.plane.normal.y * boxCenter.y) /
                             req.plane.normal.z;
        if (!std::isfinite(planeZ)) return;
        if (req.plane.normal.z > 0.f) liveMaxZ = std::min(liveMaxZ, planeZ);
        else liveMinZ = std::max(liveMinZ, planeZ);
    };
    if (phonkLaserWork.active) clampQueuedPlane(*phonkLaserWork.active);
    for (const auto &req : phonkLaserWork.requests) clampQueuedPlane(req);

    const float liveSpan = liveMaxZ - liveMinZ;
    if (liveSpan < 2.6f) return false;
    const float liveCenter = (liveMinZ + liveMaxZ) * .5f;
    const float margin = std::clamp(liveSpan * .18f, .9f, liveSpan * .34f);
    const float cutZ = std::clamp(targetLocalZ, liveMinZ + margin, liveMaxZ - margin);
    const float dirZ = (cutZ >= liveCenter) ? 1.f : -1.f;
    // Organic per-cut slant variation so broken hulls never share an identical straight-line angle.
    const float slantVar = std::sin(cutZ * 1.91f + float(phonkLaser.cuts.size()) * 2.37f);
    const float pitchVar = std::cos(cutZ * 1.37f - float(phonkLaser.cuts.size()) * 1.73f);
    CVECTOR localNormal(tiltSign * (.26f + .16f * slantVar), -.22f + .12f * pitchVar, dirZ);
    localNormal = !localNormal;
    storm::ship::phonk::LaserPlane plane{};
    plane.normal = localNormal;
    plane.distance = plane.normal | CVECTOR(boxCenter.x, boxCenter.y, cutZ);
    configureWoodFracturePlane(plane, localNormal, boxSize, cutZ, phonkLaser.cuts.size(), charred);

    if (!DispatchCleavagePlane(model, plane, CVECTOR(boxCenter.x, boxCenter.y, cutZ),
                               blastCenter, strength, liveSpan, owner, attacker, fragmentImpulse))
        return false;
    ++phonkLaser.fractureCount;
    if (isDead() && vDeadDir.y > 0.f) vDeadDir.y = std::max(vDeadDir.y, 0.48f + 0.12f * FRAND(1.0f));
    return true;
}

bool SHIP::CleaveHullAtLocalX(float targetLocalX, const CVECTOR &blastCenter, float strength,
                              int32_t owner, ATTRIBUTES *attacker, const CVECTOR *fragmentImpulse,
                              bool charred, float tiltSign)
{
    if (!bMounted || !GetACharacter() || !(strength > 0.f) || !std::isfinite(strength)) return false;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    CVECTOR boxCenter(0.f), boxSize(0.f);
    if (!RetainedHullRootBox(boxCenter, boxSize)) return false;
    if (boxSize.x < 2.2f || boxSize.y < 1.5f || boxSize.z < 2.2f) return false;

    float liveMinX = boxCenter.x - boxSize.x * .5f;
    float liveMaxX = boxCenter.x + boxSize.x * .5f;
    auto clampQueuedPlane = [&](const storm::ship::phonk::LaserCutRequest &req) {
        if (req.releaseOnly || !req.plane.beams.empty() || std::abs(req.plane.normal.x) < .5f) return;
        const float planeX = (req.plane.distance - req.plane.normal.y * boxCenter.y - req.plane.normal.z * boxCenter.z) /
                             req.plane.normal.x;
        if (!std::isfinite(planeX)) return;
        if (req.plane.normal.x > 0.f) liveMaxX = std::min(liveMaxX, planeX);
        else liveMinX = std::max(liveMinX, planeX);
    };
    if (phonkLaserWork.active) clampQueuedPlane(*phonkLaserWork.active);
    for (const auto &req : phonkLaserWork.requests) clampQueuedPlane(req);

    const float liveSpan = liveMaxX - liveMinX;
    if (liveSpan < 2.0f) return false;
    const float liveCenter = (liveMinX + liveMaxX) * .5f;
    const float margin = std::clamp(liveSpan * .20f, .6f, liveSpan * .34f);
    const float cutX = std::clamp(targetLocalX, liveMinX + margin, liveMaxX - margin);
    const float dirX = (cutX >= liveCenter) ? 1.f : -1.f;
    CVECTOR localNormal(dirX * .92f, -.18f, tiltSign * .24f);
    localNormal = !localNormal;
    storm::ship::phonk::LaserPlane plane{};
    plane.normal = localNormal;
    plane.distance = plane.normal | CVECTOR(cutX, boxCenter.y, boxCenter.z);
    configureWoodFracturePlane(plane, localNormal, boxSize, cutX, phonkLaser.cuts.size(), charred);

    if (!DispatchCleavagePlane(model, plane, CVECTOR(cutX, boxCenter.y, boxCenter.z),
                               blastCenter, strength, std::max(liveSpan, boxSize.z), owner, attacker, fragmentImpulse))
        return false;
    ++phonkLaser.fractureCount;
    if (isDead() && vDeadDir.y > 0.f) vDeadDir.y = std::max(vDeadDir.y, 0.48f + 0.12f * FRAND(1.0f));
    return true;
}

bool SHIP::ApplyBlastHullCleavage(const CVECTOR &center, float strength, int32_t owner,
                                  ATTRIBUTES *attacker, const CVECTOR *fragmentImpulse, bool multiSplit, bool charred)
{
    if (!bMounted || !GetACharacter() || !(strength > 0.f) || !std::isfinite(strength)) return false;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    CVECTOR boxCenter(0.f), boxSize(0.f);
    if (!RetainedHullRootBox(boxCenter, boxSize)) return false;
    if (boxSize.y < 1.5f || (boxSize.z < 2.8f && boxSize.x < 2.2f)) return false;

    CVECTOR localPoint;
    model->mtx.MulToInv(center, localPoint);
    const float spanZ = std::max(boxSize.z, 2.f);
    const float minCutZ = boxCenter.z - spanZ * .32f;
    const float maxCutZ = boxCenter.z + spanZ * .32f;
    const float targetZ = std::clamp(localPoint.z, minCutZ, maxCutZ);
    const float tiltSign = (localPoint.x >= boxCenter.x ? 1.f : -1.f);

    bool accepted = false;
    const bool preferXCut = (spanZ < boxSize.x * 1.15f) && (boxSize.x >= 2.6f);
    if (preferXCut)
    {
        accepted = CleaveHullAtLocalX(localPoint.x, center, strength, owner, attacker, fragmentImpulse, charred,
                                       (localPoint.z >= boxCenter.z ? 1.f : -1.f));
    }
    if (!accepted)
        accepted = CleaveHullAtLocalZ(targetZ, center, strength, owner, attacker, fragmentImpulse, charred, tiltSign);
    if (!accepted)
        accepted = CleaveHullAtLocalX(localPoint.x, center, strength, owner, attacker, fragmentImpulse, charred,
                                      (localPoint.z >= boxCenter.z ? 1.f : -1.f));

    if (accepted && multiSplit && strength >= .65f)
    {
        if (boxSize.z >= 9.f)
        {
            const float secondaryZ = (targetZ >= boxCenter.z)
                ? std::clamp(boxCenter.z - spanZ * .24f, minCutZ, maxCutZ)
                : std::clamp(boxCenter.z + spanZ * .24f, minCutZ, maxCutZ);
            if (std::abs(secondaryZ - targetZ) >= 2.2f)
                CleaveHullAtLocalZ(secondaryZ, center, strength * .85f, owner, attacker, fragmentImpulse, charred, -tiltSign);
        }
        else if (boxSize.x >= 3.2f)
        {
            CleaveHullAtLocalX(boxCenter.x - tiltSign * boxSize.x * .18f, center, strength * .85f, owner, attacker,
                               fragmentImpulse, charred, -tiltSign);
        }
    }
    return accepted;
}

void SHIP::AccumulateHullZoneStress(const CVECTOR &worldPoint, float nominalDamage, float kineticEnergy,
                                    int32_t owner, ATTRIBUTES *attacker, bool isExplosion,
                                    float blastStrength, bool allowLowHpOnly)
{
    if (!bMounted || !GetACharacter()) return;
    auto *model = GetModel();
    if (!model || !model->GetNode(0) || !model->GetNode(0)->geo) return;
    if (!std::isfinite(nominalDamage) && !std::isfinite(kineticEnergy)) return;
    CVECTOR boxCenter(0.f), boxSize(0.f);
    if (!RetainedHullRootBox(boxCenter, boxSize)) return;
    if (boxSize.x < 1.5f || boxSize.y < 1.5f || (boxSize.z < 2.8f && boxSize.x < 2.2f)) return;

    CVECTOR localHit;
    model->mtx.MulToInv(worldPoint, localHit);
    const float halfZ = boxSize.z * .5f;
    const float normZ = std::clamp((localHit.z - (boxCenter.z - halfZ)) / std::max(boxSize.z, 1.f), 0.f, .9999f);
    const size_t zones = storm::ship::phonk::LaserState::HullStressZones;
    const size_t zone = std::min(zones - 1, size_t(normZ * float(zones)));

    auto *shipAttr = GetACharacter()->GetAttributeClass("Ship");
    const float curHP = isDead() ? 0.f : std::max(0.f, shipAttr ? shipAttr->GetAttributeAsFloat("HP") : 0.f);
    const float maxHP = std::max(400.f, GetAShip() ? GetAShip()->GetAttributeAsFloat("HP") : std::max(1200.f, curHP));
    const float hpFraction = std::clamp(curHP / maxHP, 0.f, 1.f);
    // Only dead wrecks (0 HP left to debit) fall back to raw kinetic energy.
    // Live hulls must pay cleavage stress from real admitted HP so a 20-50% hit cannot bypass evaluateHullCleavage.
    const float keEquiv = isDead() ? std::max(0.f, kineticEnergy) * .0018f : 0.f;
    const float effectiveWork = std::max(std::max(0.f, nominalDamage), keEquiv);
    if (effectiveWork <= 1.f && blastStrength <= .05f) return;

    const float integrityScale = isDead() ? .58f : (.65f + .35f * hpFraction);
    const float zoneCapacity = std::max(280.f, maxHP * .42f) * integrityScale;
    const float deltaStress = effectiveWork / zoneCapacity + std::max(0.f, blastStrength) * (isExplosion ? .30f : 0.f);
    if (deltaStress <= .005f) return;

    // Healthy live hulls (>25% HP) accumulate stress up to 0.88 without splitting prematurely;
    // cleavage via accumulated stress only triggers once crippled (<=25% HP) or dead.
    const bool liveHealthyGate = !isDead() && hpFraction > .25f;
    const float stressCap = liveHealthyGate ? .88f : 4.f;
    phonkLaser.zoneStress[zone] = std::min(stressCap, phonkLaser.zoneStress[zone] + deltaStress);
    if (zone > 0) phonkLaser.zoneStress[zone - 1] = std::min(stressCap, phonkLaser.zoneStress[zone - 1] + deltaStress * .25f);
    if (zone + 1 < zones) phonkLaser.zoneStress[zone + 1] = std::min(stressCap, phonkLaser.zoneStress[zone + 1] + deltaStress * .25f);

    if (liveHealthyGate) return;
    if (!isExplosion && phonkLaser.time - phonkLaser.lastGunCleavedAt < .75) return;
    if (phonkLaser.time - phonkLaser.zoneLastCleavedAt[zone] < .35) return;
    const uint32_t maxFractures = std::min<uint32_t>(storm_hull_damage::MaxSplitPlanes / 2u, 10u);
    if (phonkLaser.fractureCount >= maxFractures) return;

    const float totalStress = phonkLaser.zoneStress[zone];
    const float overkill = deltaStress;
    float chance = 0.f;
    if (overkill >= .72f)
        chance = std::clamp((overkill - .52f) * 1.45f + (1.f - hpFraction) * .20f, .35f, 1.f);
    else if (totalStress >= 1.f)
        chance = std::clamp((totalStress - .82f) * 1.55f + (isExplosion ? .18f : 0.f) + (isDead() ? .15f : 0.f), .28f, 1.f);

    if (chance <= 0.f) return;
    const float roll = float(std::rand()) / float(RAND_MAX);
    if (roll > chance)
    {
        phonkLaser.zoneStress[zone] = std::max(phonkLaser.zoneStress[zone], 1.05f);
        return;
    }

    const float sliceCenterZ = (boxCenter.z - halfZ) + (float(zone) + .5f) / float(zones) * boxSize.z;
    const float cutStrength = std::clamp(std::max(blastStrength, overkill * .75f), .28f, 1.f);
    const float tiltSign = (localHit.x >= boxCenter.x ? 1.f : -1.f);
    const bool multiSplit = (overkill >= 1.75f && boxSize.z >= 9.f && isExplosion);
    if (ApplyBlastHullCleavage(worldPoint, cutStrength, owner, attacker, nullptr, multiSplit, isExplosion) ||
        CleaveHullAtLocalZ(sliceCenterZ, worldPoint, cutStrength, owner, attacker, nullptr, isExplosion, tiltSign))
    {
        phonkLaser.zoneLastCleavedAt[zone] = phonkLaser.time;
        if (!isExplosion) phonkLaser.lastGunCleavedAt = phonkLaser.time;
        phonkLaser.zoneStress[zone] = 0.f;
    }
}

void SHIP::ApplyPhonkNuclearImpact(const CVECTOR &center, float radius, int32_t owner,
                                 storm::ship::phonk::NuclearBlast &blast)
{
    if (!std::isfinite(radius) || radius <= 0.f || !std::isfinite(center.x) ||
        !std::isfinite(center.y) || !std::isfinite(center.z)) return;
    const auto sourceId = GetId();
    const auto generation = phonkOrdnanceGeneration;
    const auto seed = blast.seed;
    const auto blastSeaId = sea_id;
    auto *const blastSea = pSea;
    const auto sourceLive = [&] {
        return core.GetEntityPointer(sourceId) == this && phonkOrdnanceGeneration == generation && blast.seed == seed &&
               pSea == blastSea && core.GetEntityPointer(blastSeaId) == blastSea &&
               core.GetEntityId("sea") == blastSeaId;
    };
    if (pIsland) pIsland->BlastWorldWeapon(center, radius, owner);
    if (!sourceLive()) return;
    // Fort HP must not depend on the optional island mesh-cut policy.
    if (AIFort::pAIFort)
    {
        auto hit = center;
        AIFort::pAIFort->AddFortHit(owner, hit, radius, nullptr, true);
    }
    if (!sourceLive()) return;
    storm::ship::debris::Blast(center, radius);
    auto ships = core.GetEntityIds("ship");
    if (blast.allowOwner || blast.intercepted) {
        const auto self = std::find(ships.begin(), ships.end(), sourceId);
        if (self != ships.end()) std::iter_swap(self, ships.end() - 1);
    }
    blast.contacts.reserve(ships.size());
    for (const auto id : ships)
    {
        auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        auto *character = ship ? ship->GetACharacter() : nullptr;
        if (!ship || !ship->bMounted || !ATTRIBUTES::IsLive(character)) continue;
        auto *model = ship->GetModel();
        auto *root = model ? model->GetNode(0) : nullptr;
        if (!root || !root->geo) continue;
        CVECTOR boxCenter(0.f), boxSize(0.f);
        if (!ship->RetainedHullRootBox(boxCenter, boxSize)) continue;
        const auto position = ship->GetPos();
        const float horizDist = std::max(.001f, std::hypot(position.x - center.x, position.z - center.z));
        const float hullReach = .75f * std::max({boxSize.x, boxSize.y, boxSize.z});
        // Skip script admission events completely for ships outside both the fireball and pressure envelope.
        if (horizDist > std::max(radius, blast.yield.effectRadius) + hullReach) continue;
        const auto characterIndex = character->GetAttributeAsDword("index", uint32_t(-1));
        // Reuse the same policy before geometry/crew damage, including native
        // cuts which cannot rely on the later HP handler to protect immortals.
        const bool ownerAllowed = blast.allowOwner || blast.intercepted;
        auto *admitted = core.Event(ownerAllowed ? "SeaPhonk_InterceptNuclearWave" : "SeaPhonk_NuclearWave", "alf", character, owner, 0.f);
        if (!sourceLive()) return;
        if (!admitted || admitted->GetInt() == 0) continue;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        character = ship ? ship->GetACharacter() : nullptr;
        if (!ship || !ship->bMounted || !ATTRIBUTES::IsLive(character) ||
            character->GetAttributeAsDword("index", uint32_t(-1)) != characterIndex) continue;
        model = ship->GetModel();
        root = model ? model->GetNode(0) : nullptr;
        if (!root || !root->geo) continue;
        if (!ship->RetainedHullRootBox(boxCenter, boxSize)) continue;
        storm::ship::phonk::NuclearPressureContact contact;
        contact.ship = id;
        contact.Query(horizDist, 0.f);
        blast.contacts.push_back(contact);
        // Wrecks can still be cut, but must not settle hull death a second time.
        const bool wasDead = ship->isDead();
        const bool canFloat = !wasDead && ship->CanFloatPhonkNuclearWreck();
        CVECTOR local; root->glob_mtx.MulToInv(center, local);
        const CVECTOR closest(std::clamp(local.x, boxCenter.x - boxSize.x * .5f, boxCenter.x + boxSize.x * .5f),
                              std::clamp(local.y, boxCenter.y - boxSize.y * .5f, boxCenter.y + boxSize.y * .5f),
                              std::clamp(local.z, boxCenter.z - boxSize.z * .5f, boxCenter.z + boxSize.z * .5f));
        const float distance = std::sqrt(~(root->glob_mtx * closest - center));
        if (!std::isfinite(distance) || distance >= radius) continue;
        blast.contacts.back().directDamage = true;
        const float strength = 1.f - distance / radius;
        // Geometry owns breakup/flooding; the blast below pays partial HP once.
        if (auto sailors = core.GetEntityId("sailors"))
            core.Send_Message(sailors, "laffffff", MSG_PEOPLES_ON_SHIP_HULLHIT, character,
                center.x, center.y, center.z, radius, radius * .6f, 35.f * strength);
        ship->ApplyBlastMastDamage(center, radius, strength * 2.5f);
        if (!sourceLive()) return;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        if (!ship || !ATTRIBUTES::IsLive(ship->GetACharacter())) continue;
        auto *attacker = GetACharacter();
        auto *attackerPtr = ATTRIBUTES::IsLive(attacker) ? attacker : nullptr;
        auto *shipAttr = ship->GetACharacter()->GetAttributeClass("Ship");
        const float curHP = wasDead ? 0.f : std::max(0.f, shipAttr ? shipAttr->GetAttributeAsFloat("HP") : 0.f);
        const float maxHP = std::max(400.f, ship->GetAShip() ? ship->GetAShip()->GetAttributeAsFloat("HP") : std::max(1500.f, curHP));
        const float yieldWork = 4000.f * float(std::max(1u, blast.yield.tier)) * strength;
        const auto decision = storm::ship::evaluateHullCleavage(yieldWork, maxHP, curHP, wasDead, strength);
        bool cleaved = false;
        if (decision.shouldCleave)
        {
            cleaved = ship->ApplyBlastHullCleavage(center, decision.strength, owner, attackerPtr, nullptr, decision.multiSplit);
        }
        if (!cleaved)
        {
            ship->AccumulateHullZoneStress(center, yieldWork * .75f, strength * 14000.f,
                                           owner, attackerPtr, true, std::max(strength * .75f, .30f));
        }
        if (!sourceLive()) return;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        character = ship ? ship->GetACharacter() : nullptr;
        if (!ship || !ship->bMounted || !ATTRIBUTES::IsLive(character) ||
            character->GetAttributeAsDword("index", uint32_t(-1)) != characterIndex) continue;
        // Ignite any ship engulfed inside the fireball immediately (even if this hit sank it)
        // so dead sinking hulls burn visibly until submerged.
        const float engulfFire = std::max(.65f, storm::ship::phonk::nuclearFireStrength(blast.yield, distance));
        ship->IgnitePhonkNuclearFire(center, engulfFire, owner, ships, true);
        if (!sourceLive()) return;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        character = ship ? ship->GetACharacter() : nullptr;
        if (!ATTRIBUTES::IsLive(character) || character->GetAttributeAsDword("index", uint32_t(-1)) != characterIndex) continue;
        if (wasDead) continue;
        // Script death/quests, perks and attribution retain their existing owner.
        core.Event(ownerAllowed ? "SeaPhonk_InterceptNuclearHullCut" : "SeaPhonk_NuclearHullCut", "alflll", character, owner, strength,
                   int32_t(cleaved), int32_t(1), int32_t(blast.surrenderEpoch));
        if (!sourceLive()) return;
    }
}

void SHIP::AdvancePhonkNuclearPressure(storm::ship::phonk::NuclearBlast &blast,
                                     const std::vector<entid_t> &receivers)
{
    using namespace storm::ship::phonk;
    const float front = nuclearPressureFront(blast.yield, blast.age);
    const float reach = blast.yield.effectRadius;
    const auto sourceId = GetId();
    const auto generation = phonkOrdnanceGeneration;
    const auto blastSeaId = sea_id;
    auto *const blastSea = pSea;
    const auto center = blast.center;
    const auto owner = blast.owner;
    const auto seed = blast.seed;
    for (const auto id : receivers)
    {
        auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        if (!ship || !ship->bMounted || !ship->GetACharacter()) continue;
        const auto position = ship->GetPos();
        const float dx = position.x - center.x, dz = position.z - center.z;
        const float distance = std::hypot(dx, dz);
        if (!std::isfinite(distance)) continue;
        auto contact = std::find_if(blast.contacts.begin(), blast.contacts.end(),
            [id](const auto &entry) { return entry.ship == id; });
        if (contact == blast.contacts.end()) {
            blast.contacts.push_back({}); contact = blast.contacts.end() - 1; contact->ship = id;
        }
        if (!contact->Query(distance, front) || distance >= reach) continue;
        const bool wasDead = ship->isDead();
        const bool canFloat = !wasDead && ship->CanFloatPhonkNuclearWreck();
        const float fire = nuclearFireStrength(blast.yield, distance);
        const float damage = contact->directDamage || wasDead ? 0.f : nuclearPressureDamage(blast.yield, distance);
        // Script owns live/owner/protection admission and the normal HP/death path.
        auto *character = ship->GetACharacter();
        if (!ATTRIBUTES::IsLive(character)) continue;
        const auto characterIndex = character->GetAttributeAsDword("index", uint32_t(-1));
        const bool ownerAllowed = blast.allowOwner || blast.intercepted;
        auto *accepted = core.Event(ownerAllowed ? "SeaPhonk_InterceptNuclearPressure" : "SeaPhonk_NuclearPressure", "alfl", character, owner, damage,
                                    int32_t(blast.surrenderEpoch));
        if (core.GetEntityPointer(sourceId) != this) return;
        if (phonkOrdnanceGeneration != generation) return;
        if (pSea != blastSea || core.GetEntityPointer(blastSeaId) != blastSea ||
            core.GetEntityId("sea") != blastSeaId) return;
        if (blast.seed != seed) return;
        if (!accepted || accepted->GetInt() == 0) continue;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        character = ship ? ship->GetACharacter() : nullptr;
        if (!ship || !ATTRIBUTES::IsLive(character) || !ship->bMounted ||
            character->GetAttributeAsDword("index", uint32_t(-1)) != characterIndex) continue;
        // Strength slots are skipped by passive wreck Move. The shared physical
        // owner updates saved momentum for living, Phonk and dead hulls alike.
        const float impulse = nuclearPressureImpulse(blast.yield, distance) / std::max(.001f, distance);
        ship->ApplyHullContactMotion(CVECTOR(KNOTS2METERS(dx * impulse), 0.f, KNOTS2METERS(dz * impulse)),
                                    0.f, position, 0.f, 0);
        if (fire > 0.f) ship->IgnitePhonkNuclearFire(center, fire, owner, receivers);
    }
}

bool SHIP::CanFloatPhonkNuclearWreck() const
{
    if (!pSea || bGroundSupported || bGroundFalling || bLandContact || phonkJet.active) return false;
    const float water = pSea->WaveXZ(State.vPos.x + fXOffset, State.vPos.z + fZOffset);
    return std::isfinite(water) && std::isfinite(State.vPos.y) &&
        std::abs(State.vPos.y - water) <= std::max(1.f, State.vBoxSize.y * .1f);
}

void SHIP::PreservePhonkNuclearWreck()
{
    if (!bMounted || !isDead()) return;
    // SetDead and its script event already settled death and quests. The native
    // save stream owns these vectors, so this floating pose survives reload.
    vDeadDir = CVECTOR(0.f);
    vCurDeadDir.y = 0.f;
#ifdef STORM_METAL_SHIP_FIRE
    for (const auto &link : fireHulls) {
        auto &cell = shipFire.cells[link.cell];
        if (cell.available && IsHullPositionRetained(CVECTOR(cell.x, cell.y, cell.z)))
            cell.charred = std::max(cell.charred, .85f);
    }
    auto *character = GetACharacter();
    auto *state = character->CreateSubAClass(character, "Ship.FireState");
    state->SetAttributeUseDword("nuclearWreck", 1);
    fireStateDirty = true;
    SaveShipFire();
#endif
}

void SHIP::IgnitePhonkNuclearFire(const CVECTOR &center, float strength, int32_t owner,
                                const std::vector<entid_t> &receivers, bool engulfing)
{
#ifdef STORM_METAL_SHIP_FIRE
    if (!bMounted || !GetModel() || !(strength > 0.f)) return;
    struct Site { std::size_t cell; CVECTOR point; float squared; };
    std::vector<Site> sites;
    sites.reserve(fireHulls.size());
    auto *model = GetModel();
    for (const auto &link : fireHulls) {
        const auto &cell = shipFire.cells[link.cell];
        const CVECTOR local(cell.x, cell.y, cell.z);
        if (!cell.available || cell.cloth || cell.fuel <= 0.f || !IsHullPositionRetained(local)) continue;
        const auto world = model->mtx * local;
        // Submerged wood retains its fuel/heat, but thermal flash needs exposure.
        if (pSea && world.y < pSea->WaveXZ(world.x, world.z)) continue;
        sites.push_back({link.cell, world, ~(world - center)});
    }
    std::sort(sites.begin(), sites.end(), [](const auto &a, const auto &b) { return a.squared < b.squared; });
    const unsigned requested = 2u + unsigned(std::lround(4.f * std::clamp(strength, 0.f, 1.f)));
    const float heat = .48f + .45f * std::clamp(strength, 0.f, 1.f);
    unsigned ignited = 0;
    for (const auto &site : sites) {
        const float distance = std::sqrt(site.squared);
        if (!std::isfinite(distance) || distance <= .001f) continue;
        const float tolerance = (shipFire.cells[site.cell].radius + 1.f) / distance;
        if (!engulfing) {
            if (pIsland) {
                entid_t receiver = 0;
                const float hit = pIsland->TraceWorldWeapon(center, site.point, receiver);
                if (hit >= 0.f && hit < 1.f - tolerance) continue;
            }
            const float ownHit = model->Trace(center, site.point);
            if (ownHit >= 0.f && ownHit < 1.f - tolerance) continue;
            bool shadowed = false;
            for (const auto id : receivers) {
                if (id == GetId()) continue;
                auto *other = static_cast<SHIP *>(core.GetEntityPointer(id));
                auto *occluder = other && other->bMounted ? other->GetModel() : nullptr;
                if (!occluder) continue;
                const float hit = occluder->Trace(center, site.point);
                if (hit >= 0.f && hit < 1.f - tolerance) { shadowed = true; break; }
            }
            if (shadowed) continue;
        }
        // Reuse spatial heat, finite fuel, spread, repair, SAVE and fire damage.
        shipFire.ignite(site.cell, heat, owner);
        if (++ignited >= requested) break;
    }
    if (ignited) { fireStateDirty = true; SaveShipFire(); }
#endif
}
