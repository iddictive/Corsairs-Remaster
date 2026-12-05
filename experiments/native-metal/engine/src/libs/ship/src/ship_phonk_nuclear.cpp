#include "ship.h"
#include "ship_debris_bridge.hpp"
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

bool SHIP::ApplyBlastHullCleavage(const CVECTOR &center, float strength, int32_t owner,
                                  ATTRIBUTES *attacker, const CVECTOR *fragmentImpulse, bool multiSplit)
{
    if (!bMounted || !(strength > 0.f) || !std::isfinite(strength)) return false;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    CVECTOR boxCenter(0.f), boxSize(0.f);
    if (!RetainedHullRootBox(boxCenter, boxSize)) return false;
    // Keep at least a visible sinking stump rather than slicing micro-slivers away.
    if (std::max(boxSize.x, boxSize.z) < 3.f || std::min(boxSize.x, std::max(boxSize.y, boxSize.z)) < 1.f)
        return false;
    const auto hullCenter = root->glob_mtx * boxCenter;
    CVECTOR direction = center - hullCenter;
    if ((~direction) < .001f) direction = CVECTOR(1.f, 0.f, 0.f);
    direction = !direction;
    const float reach = .5f * (std::abs(direction | root->glob_mtx.Vx()) * boxSize.x +
                               std::abs(direction | root->glob_mtx.Vy()) * boxSize.y +
                               std::abs(direction | root->glob_mtx.Vz()) * boxSize.z);
    if (!(reach > .5f)) return false;
    const auto queuePlane = [&](const CVECTOR &worldNormalDir, const CVECTOR &worldCutPoint) {
        storm::ship::phonk::LaserPlane plane;
        model->mtx.MulToInvNorm(worldNormalDir, plane.normal);
        if ((~plane.normal) < 1.e-6f) return false;
        plane.normal = !plane.normal;
        CVECTOR localPoint;
        model->mtx.MulToInv(worldCutPoint, localPoint);
        plane.distance = plane.normal | localPoint;
        return ApplyPhonkLaserCut(plane, false, owner, attacker, false,
                                  fragmentImpulse ? *fragmentImpulse : CVECTOR(0.f));
    };
    const float clampedStrength = std::clamp(strength, .15f, 1.f);
    const CVECTOR primaryPoint = hullCenter + direction * (reach * std::clamp(1.f - clampedStrength, -.18f, .82f));
    const bool accepted = queuePlane(direction, primaryPoint);
    if (accepted && multiSplit && clampedStrength >= .74f && std::max(boxSize.x, boxSize.z) > 12.f)
    {
        auto side = CVECTOR(0.f, 1.f, 0.f) ^ direction;
        if ((~side) < .01f) side = CVECTOR(1.f, 0.f, 0.f) ^ direction;
        side = !side;
        const CVECTOR secondaryPoint = hullCenter - direction * (reach * .25f);
        queuePlane(side, secondaryPoint);
    }
    return accepted;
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
        auto *model = ship->GetModel();
        auto *root = model ? model->GetNode(0) : nullptr;
        if (!root || !root->geo) continue;
        CVECTOR boxCenter(0.f), boxSize(0.f);
        if (!ship->RetainedHullRootBox(boxCenter, boxSize)) continue;
        const auto position = ship->GetPos();
        storm::ship::phonk::NuclearPressureContact contact;
        contact.ship = id;
        contact.Query(std::max(.001f, std::hypot(position.x - center.x, position.z - center.z)), 0.f);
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
        if (!sourceLive()) return;
        ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        if (!ship || !ATTRIBUTES::IsLive(ship->GetACharacter())) continue;
        auto *attacker = GetACharacter();
        ship->ApplyBlastHullCleavage(center, strength, owner, ATTRIBUTES::IsLive(attacker) ? attacker : nullptr, nullptr, true);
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
                   int32_t(strength >= .4f), int32_t(1), int32_t(blast.surrenderEpoch));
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
