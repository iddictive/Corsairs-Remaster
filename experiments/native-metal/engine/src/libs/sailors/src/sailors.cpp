#include "sailors.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <dlfcn.h>

#include "animation.h"
#include "core.h"
#include "dx9render.h"
#include "shared/messages.h"
#include "shared/sound.h"
#include "shared/sea_ai/script_defines.h"
#include "ship_fire_model.hpp"
#include "ship_auxiliary_detail.h"
#include "ship_laser_geometry.hpp"
#include "shared/sea_ai/sea_character_collision.hpp"

CREATE_CLASS(Sailors)

namespace
{

constexpr float RUN_SPEED = 0.30f;
constexpr float MOVE_SPEED = 0.15f;
constexpr float CLIMB_SPEED = 0.065f;

constexpr float JUMP_SPEED_X_MASTFALL = 3.0f;

void EmitSailorWaterSplash(const CVECTOR &pos, float waveY, float scale)
{
    using SplashFn = void (*)(void *, const float *, const float *, float);
    static const SplashFn splashFn = []() -> SplashFn {
        return reinterpret_cast<SplashFn>(dlsym(RTLD_DEFAULT, "StormMetalMissileWaterSplash"));
    }();
    if (splashFn)
    {
        if (auto *rs = static_cast<VDX9RENDER *>(core.GetService("dx9render")))
        {
            if (void *nativeDevice = rs->GetNativeDevice())
            {
                const float origin[3] = {pos.x, waveY, pos.z};
                const float up[3] = {0.f, 1.f, 0.f};
                splashFn(nativeDevice, origin, up, scale);
            }
        }
    }
    static auto lastSplashAudio = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - lastSplashAudio >= std::chrono::milliseconds(90))
    {
        lastSplashAudio = now;
        if (const auto sound = core.GetEntityId("sound"))
        {
            core.Send_Message(sound, "lsllllllfff", MSG_SOUND_PLAY, "debris_splash",
                              SOUND_WAV_3D, VOLUME_FX, false, false, false, 0,
                              pos.x, waveY, pos.z);
        }
    }
}

void StartSailorSwimAnimation(MODEL &model)
{
    auto *anim = model.GetAnimation();
    if (!anim) return;
    auto &player = anim->Player(0);
    if (!player.SetAction("flying"))
        player.SetAction("crawl");
    player.SetPosition(rand() / static_cast<float>(RAND_MAX));
    player.SetSpeed(0.55f);
    player.Play();
}

bool CrewDetailVisible(MODEL &model, const CMatrix &viewProjection,
                       const storm_render::Viewport &viewport, bool wasVisible)
{
    auto *node = model.GetNode(0);
    if (!node || !node->geo || !node->next.empty() || !viewport.Width || !viewport.Height)
        return true;
    GEOS::INFO info;
    node->geo->GetInfo(info);
    if (!std::isfinite(info.radius) || info.radius <= 0.f)
        return true;
    // Use the same authored sphere as the model's existing frustum admission.
    // Project its enclosing cube with the current lens, including spyglass.
    const CMatrix clip = (node->loc_mtx * model.mtx) * viewProjection;
    float lowX = INFINITY, lowY = INFINITY, highX = -INFINITY, highY = -INFINITY;
    for (unsigned corner = 0; corner < 8; ++corner)
    {
        const float x = info.boxcenter.x + (corner & 1 ? info.radius : -info.radius);
        const float y = info.boxcenter.y + (corner & 2 ? info.radius : -info.radius);
        const float z = info.boxcenter.z + (corner & 4 ? info.radius : -info.radius);
        const float w = x * clip.m[0][3] + y * clip.m[1][3] + z * clip.m[2][3] + clip.m[3][3];
        const float depth = x * clip.m[0][2] + y * clip.m[1][2] + z * clip.m[2][2] + clip.m[3][2];
        if (!std::isfinite(w) || !std::isfinite(depth) || w <= .00001f || depth < 0.f)
            return true;
        const float px = (x * clip.m[0][0] + y * clip.m[1][0] + z * clip.m[2][0] + clip.m[3][0]) / w;
        const float py = (x * clip.m[0][1] + y * clip.m[1][1] + z * clip.m[2][1] + clip.m[3][1]) / w;
        if (!std::isfinite(px) || !std::isfinite(py))
            return true;
        lowX = std::min(lowX, px); highX = std::max(highX, px);
        lowY = std::min(lowY, py); highY = std::max(highY, py);
    }
    const float pixels = std::max((highX - lowX) * .5f * viewport.Width,
                                  (highY - lowY) * .5f * viewport.Height);
    // Only model rendering is skipped; movement and crew work remain active.
    return pixels >= (wasVisible ? 2.f : 3.f);
}

CVECTOR CrewPoint(const Point &p) { return CVECTOR(p.x, p.y, p.z); }

bool CrewCombatEnabled(SHIP_BASE *ship)
{
    auto *character = ship ? ship->GetACharacter() : nullptr;
    if (!character || !core.GetDeltaTime()) return false;
    const auto *immortal = character->FindAClass(character, "chr_ai.immortal");
    return !immortal || !immortal->GetAttributeAsDword();
}

// The flame field rises from a cell: overhead cloth cannot block a deck below.
// Include the sailor's body and the renderer's maximum flame-height envelope.
bool CrewFireSegmentSafe(const storm_ship_fire::Model &fire, const CVECTOR &from,
                         const CVECTOR &to, bool escaping = false)
{
    for (std::size_t i = 0; i < fire.count; ++i)
    {
        const auto &c = fire.cells[i];
        const float intensity = c.intensity();
        if (intensity <= .025f)
            continue;
        const float bottom = c.y - .16f * c.radius - 1.7f;
        const float top = c.y + (2.1f + 3.9f * intensity) * 1.5f * c.radius;
        if (std::max(from.y, to.y) < bottom || std::min(from.y, to.y) > top)
            continue;
        float lo = 0.f, hi = 1.f;
        const float dy = to.y - from.y;
        if (std::abs(dy) > .00001f)
        {
            const float a = (bottom - from.y) / dy, b = (top - from.y) / dy;
            lo = std::max(lo, std::min(a, b));
            hi = std::min(hi, std::max(a, b));
        }
        if (lo > hi)
            continue;
        const float dx = to.x - from.x, dz = to.z - from.z;
        const float x = from.x - c.x, z = from.z - c.z;
        const float length2 = dx * dx + dz * dz;
        const float t = length2 > .000001f ? std::clamp(-(x * dx + z * dz) / length2, lo, hi) : lo;
        const float radius = c.radius * (1.f + .2f * intensity) + .4f;
        if ((x + t * dx) * (x + t * dx) + (z + t * dz) * (z + t * dz) >= radius * radius)
            continue;
        // Already engulfed sailors may only leave their current flame, moving
        // monotonically outward. This never admits entry into a second flame.
        if (escaping && from.y >= bottom && from.y <= top &&
            x * x + z * z < radius * radius && x * dx + z * dz > .00001f)
            continue;
        return false;
    }
    return true;
}

float CrewFireDistance(const storm_ship_fire::Model &fire, const CVECTOR &p, CVECTOR *source = nullptr)
{
    float nearest = 1.e20f;
    for (std::size_t i = 0; i < fire.count; ++i)
    {
        const auto &c = fire.cells[i];
        if (c.intensity() <= .025f)
            continue;
        const float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz) - c.radius;
        if (distance < nearest)
        {
            nearest = distance;
            if (source)
                *source = CVECTOR(c.x, c.y, c.z);
        }
    }
    return nearest;
}

}

ShipMan::ShipMan(ShipMan &&other) noexcept: modelID{other.modelID},
                                            pos{std::move(other.pos)},
                                            ang{std::move(other.ang)},
                                            ptTo{std::move(other.ptTo)},
                                            angTo{std::move(other.angTo)},
                                            dir{std::move(other.dir)},
                                            spos{std::move(other.spos)},
                                            dieTime{other.dieTime},
                                            inWater{other.inWater},
                                            jumpSpeedX{other.jumpSpeedX},
                                            jumpSpeedY{other.jumpSpeedY},
                                            path{std::move(other.path)},
                                            mode{other.mode},
                                            lastMode{other.lastMode},
                                            newWayPoint{other.newWayPoint},
                                            lastWayPoint{other.lastWayPoint},
                                            targetWayPoint{other.targetWayPoint},
                                            lastTargetPoint{other.lastTargetPoint},
                                            moveTo{other.moveTo},
                                            manSpeed{other.manSpeed},
                                            rotSpeed{other.rotSpeed},
                                            fireResponding{other.fireResponding},
                                            fireWorker{other.fireWorker},
                                            fireWorkRise{other.fireWorkRise},
                                            fireFaceAngle{other.fireFaceAngle},
                                            detailVisible{other.detailVisible},
                                            panicSeconds{other.panicSeconds},
                                            heelFall{other.heelFall},
                                            previousWorld{other.previousWorld},
                                            heelOffset{other.heelOffset},
                                            previousWorldValid{other.previousWorldValid}
{
    other.modelID = invalid_entity;
}

ShipMan & ShipMan::operator=(ShipMan &&other) noexcept
{
    if (this == &other)
        return *this;
    core.EraseEntity(modelID);
    modelID = other.modelID;
    pos = std::move(other.pos);
    ang = std::move(other.ang);
    ptTo = std::move(other.ptTo);
    angTo = std::move(other.angTo);
    dir = std::move(other.dir);
    spos = std::move(other.spos);
    dieTime = other.dieTime;
    inWater = other.inWater;
    jumpSpeedX = other.jumpSpeedX;
    jumpSpeedY = other.jumpSpeedY;
    path = std::move(other.path);
    mode = other.mode;
    lastMode = other.lastMode;
    newWayPoint = other.newWayPoint;
    lastWayPoint = other.lastWayPoint;
    targetWayPoint = other.targetWayPoint;
    lastTargetPoint = other.lastTargetPoint;
    moveTo = other.moveTo;
    manSpeed = other.manSpeed;
    rotSpeed = other.rotSpeed;
    fireResponding = other.fireResponding;
    fireWorker = other.fireWorker;
    fireWorkRise = other.fireWorkRise;
    fireFaceAngle = other.fireFaceAngle;
    detailVisible = other.detailVisible;
    panicSeconds = other.panicSeconds;
    heelFall = other.heelFall;
    previousWorld = other.previousWorld;
    heelOffset = other.heelOffset;
    previousWorldValid = other.previousWorldValid;

    other.modelID = invalid_entity;
    return *this;
}

ShipMan::ShipMan()
{
    pos = CVECTOR(0.0f, 11.0f, 30.0f);
    manSpeed = 0.1f;
    rotSpeed = 0.5f;
    mode = MAN_WALK;
    lastMode = MAN_OFF;
}

ShipMan::~ShipMan()
{
    core.EraseEntity(this->modelID);
}

void ShipMan::SetPos(MODEL *ship, SHIP_BASE *ship_base, uint32_t &dltTime, ShipState &shipState)
{
    if (auto model = static_cast<MODEL *>(core.GetEntityPointer(modelID)))
    {
        if (heelFall.phase == deck_fall::Phase::falling)
        {
            const CVECTOR tumbleAng(std::sin(heelFall.yaw * .73f) * .55f,
                                    heelFall.yaw,
                                    std::cos(heelFall.yaw * .91f) * .48f);
            model->mtx = CMatrix(tumbleAng, heelFall.position);
            return;
        }
        if (ship_base && shipState.sea && (shipState.dead || mode == MAN_JUMP || jumpSpeedY))
        {
            // If got in the water - detach from the ship, emit water splash, and swim
            const float waveY = shipState.sea->WaveXZ(model->mtx.Pos().x, model->mtx.Pos().z);
            if (!inWater && model->mtx.Pos().y < waveY - 0.35f)
            {
                inWater = true;
                EmitSailorWaterSplash(model->mtx.Pos(), waveY, 0.65f);
                StartSailorSwimAnimation(*model);

                pos = model->mtx.Pos();

                ang.y += ship_base->GetAng().y;
                ang.x = ang.z = 0;
                angTo.y = static_cast<float>(rand()) * PI * 2.0f / static_cast<float>(RAND_MAX);

                rotSpeed = MOVE_SPEED;
                mode = MAN_SWIM;
            }
        }

        if (!inWater)
        {
            CMatrix mPos, mRot, m1, m2;

            mPos.BuildMatrix(CVECTOR(ang.x, ang.y, ang.z),
                             pos + spos + heelOffset);

            if (ship_base)
            {
                model->mtx = mPos * (*ship_base->GetMatrix());
            }
            else
            {
                model->mtx = mRot * mPos;
            }
        }
        else
        {
            CMatrix mpos, mrot;
            mrot.BuildMatrix(this->ang);
            mpos.BuildPosition(this->pos.x, this->pos.y, this->pos.z);
            model->mtx = mrot * mpos;
        }
    }
}
bool ShipMan::RotateToAngle(uint32_t &dltTime, SailorsPoints &sailorsPoints)
{
    if (fabs(angTo.y - ang.y))
    {
        if (fabs(ang.y - angTo.y) < PI)
        {
            if (angTo.y > ang.y)
                ang.y += rotSpeed * dltTime / 100.0f;
            else
                ang.y -= rotSpeed * dltTime / 100.0f;
        }
        else
        {
            if (angTo.y > ang.y)
                ang.y -= rotSpeed * dltTime / 100.0f;
            else
                ang.y += rotSpeed * dltTime / 100.0f;
        }

        if (ang.y >= PI * 2)
            ang.y -= PI * 2;
        if (ang.y < 0)
            ang.y += PI * 2;

        if (fabs(angTo.y - ang.y) < rotSpeed * dltTime / 100.0f)
            ang = angTo;

        return false;
    }
    return true;
}

int ShipMan::FindRandomPoint(SailorsPoints &sailorsPoints, ShipState &shipState)
{
    // If combat mode or reload, then look for free guns
    for (auto m = 0; m < sailorsPoints.points.count; m++)
    {
        for (auto i = 0; i < sailorsPoints.points.count; i++)
        {
            const int ran = rand() % sailorsPoints.points.count;

            if (sailorsPoints.points.point[ran].IsAvailable() && sailorsPoints.points.point[ran].IsCannon())
            {
                if (ran != targetWayPoint && !sailorsPoints.points.point[ran].buisy &&
                    (!sailorsPoints.points.point[ran].cannonReloaded || shipState.mode == SHIP_WAR))
                {
                    sailorsPoints.points.point[ran].buisy = true;
                    moveTo = MOVE_TO_CANNON;
                    return ran;
                }
            }
        }
    }

    // Looking for free masts
    if (shipState.dead || rand() * 30 / static_cast<float>(RAND_MAX) <= 1)
    {
        for (auto m = 0; m < sailorsPoints.points.count; m++)
        {
            for (auto i = 0; i < sailorsPoints.points.count; i++)
            {
                const int ran = rand() % sailorsPoints.points.count;

                if (sailorsPoints.points.point[ran].IsAvailable())
                {
                    if (sailorsPoints.points.point[ran].IsMast())
                    {
                        if (ran != targetWayPoint && (shipState.dead || !sailorsPoints.points.point[ran].buisy))
                        {
                            sailorsPoints.points.point[ran].buisy = true;
                            moveTo = MOVE_TO_TOP;
                            return ran;
                        }
                    }
                }
            }
        }
    }

    // Looking for simple unoccupied points
    for (auto m = 0; m < sailorsPoints.points.count; m++)
    {
        for (auto i = 0; i < sailorsPoints.points.count; i++)
        {
            const int ran = rand() % sailorsPoints.points.count;

            if (ran != targetWayPoint && sailorsPoints.points.point[ran].IsAvailable() &&
                !sailorsPoints.points.point[ran].buisy &&
                sailorsPoints.points.point[ran].pointType == PT_TYPE_NORMAL)
            {
                moveTo = MOVE_TO_POINT;
                return ran;
            }
        }
    }

    return newWayPoint;
}

int ShipMan::FindRandomPointWithoutType(const SailorsPoints &sailorsPoints) const
// Find any simple point
{
    for (size_t i = 0; i != sailorsPoints.points.count; ++i)
    {
        const auto idx = rand() % sailorsPoints.points.count;
        if (sailorsPoints.points.point[idx].IsAvailable() &&
            sailorsPoints.points.point[idx].pointType == PT_TYPE_NORMAL)
        {
            return idx;
        }
    }

    for (int i = 0; i < sailorsPoints.points.count; ++i)
        if (sailorsPoints.points.point[i].IsAvailable() && sailorsPoints.points.point[i].IsNormal())
            return i;
    return -1;
}

void ShipMan::FindNextPoint(SailorsPoints &sailorsPoints, ShipState &shipState)
{
    // Find the nearest unloaded cannon
    if (moveTo != MOVE_TO_CANNON)
    {
        const auto cannon = GetNearestEmptyCannon(sailorsPoints);
        if (cannon >= 0)
        {
            path.length = 0;
            path.min = -1;

            targetWayPoint = cannon;
            sailorsPoints.points.point[targetWayPoint].buisy = true;
            moveTo = MOVE_TO_CANNON;
            mode = MAN_RUN;
            path = sailorsPoints.findPath(path, newWayPoint, targetWayPoint);

            if (path.min != -1)
            {
                path.currentPointPosition = 0;
                newWayPoint = path.point[path.currentPointPosition];
            }

            if (path.min == -1)
            {
                sailorsPoints.points.point[targetWayPoint].buisy = false;
                ptTo = pos;
                mode = MAN_STAY;
            }
            return;
        }
    }

    // If the path has been passed or if no path, then find a new one
    if (!path.length || path.currentPointPosition == path.length - 1 || path.min == -1)
    {
        path.length = 0;
        path.min = -1;

        lastTargetPoint = targetWayPoint;

        targetWayPoint = FindRandomPoint(sailorsPoints, shipState);

        path = sailorsPoints.findPath(path, newWayPoint, targetWayPoint);

        if (path.min != -1)
        {
            path.currentPointPosition = 0;
            lastWayPoint = newWayPoint;

            if (path.length > 1)
                newWayPoint = path.point[path.currentPointPosition + 1];
            else
                newWayPoint = path.point[path.currentPointPosition];

            ApplyTargetPoint(CVECTOR(sailorsPoints.points.point[newWayPoint].x,
                                     sailorsPoints.points.point[newWayPoint].y,
                                     sailorsPoints.points.point[newWayPoint].z),
                             (sailorsPoints.points.point[newWayPoint].pointType == PT_TYPE_NORMAL), shipState.hull);
        }
        else
        {
            if (targetWayPoint >= 0 && targetWayPoint < sailorsPoints.points.count)
                sailorsPoints.points.point[targetWayPoint].buisy = false;
            ptTo = pos;
            mode = MAN_STAY;
        }

        // Select the next waypoint
    }
    else if (mode == MAN_RUN || mode == MAN_WALK || mode == MAN_CLIMB_UP || mode == MAN_CLIMB_DOWN)
    {
        path.currentPointPosition++;
        lastWayPoint = newWayPoint;

        newWayPoint = path.point[path.currentPointPosition];

        if (!sailorsPoints.points.point[targetWayPoint].IsAvailable())
        {
            path.length = 0;
            FindNextPoint(sailorsPoints, shipState);
            return;
        }

        // If a fight / reload has started, then start running
        if ((shipState.mode == SHIP_WAR || moveTo == MOVE_TO_CANNON) && mode == MAN_WALK)
            mode = MAN_RUN;

        ApplyTargetPoint(CVECTOR(sailorsPoints.points.point[newWayPoint].x, sailorsPoints.points.point[newWayPoint].y,
                                 sailorsPoints.points.point[newWayPoint].z),
                         (sailorsPoints.points.point[newWayPoint].pointType == PT_TYPE_NORMAL), shipState.hull);
    }
}

void ShipMan::ApplyTargetPoint(CVECTOR pt, bool randomWalk, const SHIP_BASE *)
{
    if (randomWalk)
    {
        // spread - 0.50

        ptTo.x = pt.x + (rand() / static_cast<float>(RAND_MAX) - rand() / static_cast<float>(RAND_MAX)) * 0.50f;
        ptTo.y = pt.y;
        ptTo.z = pt.z + (rand() / static_cast<float>(RAND_MAX) - rand() / static_cast<float>(RAND_MAX)) * 0.50f;
    }
    else
    {
        ptTo = pt;
    }

    dir = !(ptTo - pos);

    if (mode != MAN_CLIMB_UP)
    {
        angTo.y = Vector2Angle(dir);
    }
}

bool ShipMan::MoveToPosition(uint32_t &dltTime, SailorsPoints &sailorsPoints, ShipState &shipState)
{
    if (const auto model = static_cast<MODEL *>(core.GetEntityPointer(modelID)))
    {
        const auto dNow = SQR(pos.x - ptTo.x) + SQR(pos.y - ptTo.y) + SQR(pos.z - ptTo.z);

        const auto dFuture = SQR(pos.x + manSpeed * dir.x - ptTo.x) +
                             SQR(pos.y + manSpeed * dir.y - ptTo.y) + SQR(pos.z + manSpeed * dir.z - ptTo.z);

        if (shipState.dead && mode == MAN_CLIMB_UP &&
            dNow < sailorsPoints.points.point[newWayPoint].climbPosition * 10 + 1)
        {
            model->GetAnimation()->Player(0).Pause();
            sailorsPoints.points.point[newWayPoint].climbPosition++;
            mode = MAN_OFF;
            return false;
        }

        if (dFuture < dNow)
        {
            if (RotateToAngle(dltTime, sailorsPoints) || mode == MAN_RUN ||
                (mode == MAN_WALK && fabs(angTo.y - ang.y) < PI / 8))
            {
                pos += dir * (manSpeed * dltTime / 100.0f);
            }

            return false;
        }

        pos = ptTo;
        ang.y = angTo.y;

        return true;
    }

    return false;
}

int ShipMan::GetNearestEmptyCannon(SailorsPoints &sailorsPoints) const
{
    float minDest = 999;
    float dest;
    auto minIndex = -1;

    for (auto i = 0; i < sailorsPoints.points.count; i++)
        if (sailorsPoints.points.point[i].IsCannon() && sailorsPoints.points.point[i].buisy == false &&
            sailorsPoints.points.point[i].cannonReloaded == false && sailorsPoints.points.point[i].IsAvailable())
        {
            dest = Dest(CVECTOR(sailorsPoints.points.point[i].x, sailorsPoints.points.point[i].y,
                                sailorsPoints.points.point[i].z),
                        pos);

            if (dest < minDest)
            {
                minDest = dest;
                minIndex = i;
            }
        }

    return minIndex;

}

bool ShipMan::Swim(uint32_t &dltTime, SailorsPoints &sailorsPoints, ShipState &shipState)
{
    if (dieTime < 9)
    {
        pos.y += ((shipState.sea->WaveXZ(pos.x, pos.z) - 0.85f) - pos.y) * dltTime / 200.0f;
        pos.x += sin(ang.y) * manSpeed * dltTime / 500.0f;
        pos.z += cos(ang.y) * manSpeed * dltTime / 500.0f;

        RotateToAngle(dltTime, sailorsPoints);
    }
    else // The strength is running out - drown
        pos.y -= dltTime / 1000.0f;

    dieTime += 1.5f / static_cast<float>(dltTime);

    if (dieTime >= 10)
        return true;
    return false;
}

bool ShipMan::Stay(uint32_t &dltTime, SailorsPoints &sailorsPoints) const
{
    if (const auto model = static_cast<MODEL *>(core.GetEntityPointer(modelID)))
    {
        return (!model->GetAnimation()->Player(0).IsPlaying());
    }

    return false;
}

bool ShipMan::Turn(uint32_t &dltTime, SailorsPoints &sailorsPoints)
{
    return RotateToAngle(dltTime, sailorsPoints);
}

bool ShipMan::Jump(uint32_t &dltTime, SailorsPoints &sailorsPoints, ShipState &shipState)
{
    pos.y -= jumpSpeedY * dltTime / 1500.0f;

    pos.x += sin(ang.y + PI) * jumpSpeedX * dltTime / 350.0f;
    pos.z += cos(ang.y + PI) * jumpSpeedX * dltTime / 350.0f;

    jumpSpeedY += static_cast<float>(dltTime) / 10.0f;
    jumpSpeedX -= jumpSpeedX * static_cast<float>(dltTime) / 750.0f;

    if (shipState.sea && pos.y <= shipState.sea->WaveXZ(pos.x, pos.z) - 1.4f) // Drown deeper
        pos.y -= jumpSpeedY * static_cast<float>(dltTime) / 1000.0f;

    return false;
}

void ShipMan::SetAnimation(uint32_t dltTime, ShipState &shipState)
{
    if (const auto model = static_cast<MODEL *>(core.GetEntityPointer(modelID)))
    {
        if (const auto ani = model->GetAnimation(); mode == lastMode && ani && ani->Player(0).IsPlaying())
            return;

        switch (mode)
        {
        case MAN_WALK:
            model->GetAnimation()->Player(0).SetAction("walk");
            model->GetAnimation()->Player(0).SetPosition(rand() / static_cast<float>(RAND_MAX));
            model->GetAnimation()->Player(0).Play();

            // TODO: check this
            manSpeed = MOVE_SPEED + rand() * MOVE_SPEED / static_cast<float>(RAND_MAX) / 4.0f -
                       rand() * MOVE_SPEED / static_cast<float>(RAND_MAX) / 4.0f;

            rotSpeed = MOVE_SPEED * 3.0f;
            break;
        case MAN_RUN:
            model->GetAnimation()->Player(0).SetAction("run");
            model->GetAnimation()->Player(0).SetPosition(rand() / static_cast<float>(RAND_MAX));
            model->GetAnimation()->Player(0).Play();

            manSpeed = RUN_SPEED;
            rotSpeed = MOVE_SPEED * 5.0f;
            break;
        case MAN_STAY: {
            float ran = rand() / static_cast<float>(RAND_MAX);

            if (ran < 0.25f)
                model->GetAnimation()->Player(0).SetAction("action1");
            else if (ran < 0.50f)
                model->GetAnimation()->Player(0).SetAction("action2");
            else if (ran < 0.75f)
                model->GetAnimation()->Player(0).SetAction("action3");
            else if (ran < 1.00f)
                model->GetAnimation()->Player(0).SetAction("action4");

            model->GetAnimation()->Player(0).SetPosition(rand() / static_cast<float>(RAND_MAX));
            model->GetAnimation()->Player(0).Play();
        }
            break;
        case MAN_TURNLEFT:
            model->GetAnimation()->Player(0).SetAction("turn_left");
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();
            break;
        case MAN_TURNRIGHT:
            model->GetAnimation()->Player(0).SetAction("turn_right");
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();
            break;
        case MAN_CLIMB_UP:

            manSpeed = CLIMB_SPEED;
            rotSpeed = MOVE_SPEED * 10.0f;

            model->GetAnimation()->Player(0).SetAction("crawl");
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();

            if (shipState.dead || shipState.mode == SHIP_WAR || shipState.mode == SHIP_STORM)
            {
                manSpeed *= 2;
                model->GetAnimation()->Player(0).SetSpeed(model->GetAnimation()->Player(0).GetSpeed() * 2);
            }

            break;
        case MAN_CLIMB_DOWN:

            manSpeed = CLIMB_SPEED;
            rotSpeed = MOVE_SPEED * 10.0f;

            model->GetAnimation()->Player(0).SetAction("crawl_down");
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();

            if (shipState.dead || shipState.mode == SHIP_WAR || shipState.mode == SHIP_STORM)
            {
                manSpeed *= 2;
                model->GetAnimation()->Player(0).SetSpeed(model->GetAnimation()->Player(0).GetSpeed() * 2);
            }
            break;
        case MAN_CANNONRELOAD:

            model->GetAnimation()->Player(0).SetAction("reload");
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();
            break;
        case MAN_FIRE_WORK:
            model->GetAnimation()->Player(0).SetAction("action1");
            model->GetAnimation()->Player(0).SetSpeed(1.2f);
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();
            break;
        case MAN_FIRE_WAIT:
            model->GetAnimation()->Player(0).SetAction("stand");
            model->GetAnimation()->Player(0).SetSpeed(1.f);
            model->GetAnimation()->Player(0).SetPosition(0);
            model->GetAnimation()->Player(0).Play();
            break;
        }

        lastMode = mode;
    }
}

void ShipMan::NewAction(SailorsPoints &sailorsPoints, ShipState &shipState, uint32_t &dltTime)
{
    if (!sailorsPoints.links.count)
        return;

    // If the path is completed, choose a new action
    if (mode != MAN_CLIMB_UP && path.currentPointPosition == path.length - 1 || mode == MAN_STAY)
    {
        if (mode == MAN_CANNONRELOAD &&
            (shipState.mode == SHIP_SAIL || shipState.mode == SHIP_STORM || shipState.mode == SHIP_WAR))
        {
            // Get away from the cannon

            sailorsPoints.points.point[targetWayPoint].buisy = false;
            sailorsPoints.points.point[targetWayPoint].cannonReloaded = true;

            FindNextPoint(sailorsPoints, shipState);
            if (shipState.mode == SHIP_WAR)
                mode = MAN_RUN;
            else
                mode = MAN_WALK;
            return;
        }

        if (targetWayPoint == newWayPoint && moveTo == MOVE_TO_CANNON)
        {
            // Work at the cannon

            mode = MAN_CANNONRELOAD;

            ang.y = angTo.y = Vector2Angle(
                !(CVECTOR(sailorsPoints.points.point[targetWayPoint].x, sailorsPoints.points.point[targetWayPoint].y,
                          sailorsPoints.points.point[targetWayPoint].z) -

                  CVECTOR(sailorsPoints.points.point[lastWayPoint].x, sailorsPoints.points.point[lastWayPoint].y,
                          sailorsPoints.points.point[lastWayPoint].z)));
            return;
        }

        if (mode == MAN_CLIMB_DOWN)
        {
            // Get off and free the point

            mode = MAN_WALK;
            sailorsPoints.points.point[lastTargetPoint].buisy = false;
            return;
        }

        switch (shipState.mode)
        {
        case SHIP_SAIL: {
            float ran = rand() / static_cast<float>(RAND_MAX);

            if (mode != MAN_STAY && ran < 0.1f)
                mode = MAN_RUN;
            else if (ran < 0.6f || mode == MAN_STAY)
                mode = MAN_WALK;
            else
                mode = MAN_STAY;
        }
            break;
        case SHIP_WAR:
        case SHIP_STORM:
            mode = MAN_RUN;
            break;
        }
    }

    // find / continue the path
    FindNextPoint(sailorsPoints, shipState);

    if (sailorsPoints.points.point[newWayPoint].IsMast())
    {
        mode = MAN_CLIMB_UP;
    }
    else if (sailorsPoints.points.point[lastWayPoint].IsMast())
    {
        mode = MAN_CLIMB_DOWN;
    }
    else if (mode == MAN_CLIMB_DOWN)
    {
        mode = MAN_WALK;

        if (lastTargetPoint >= 0 && lastTargetPoint < sailorsPoints.points.count)
            sailorsPoints.points.point[lastTargetPoint].buisy = false;
    }
}

void ShipMan::UpdatePos(uint32_t &dltTime, SailorsPoints &sailorsPoints, ShipState &shipState)
{
    if (mode == MAN_JUMP || mode == MAN_SWIM || mode == MAN_OFF || inWater)
        panicSeconds = 0.f;
    if (panicSeconds > 0.f)
    {
        if (!dltTime || shipState.firePaused)
            return;
        panicSeconds = std::max(0.f, panicSeconds - float(dltTime) * .001f);
        if (panicSeconds == 0.f)
        {
            path = {};
            mode = MAN_STAY;
            lastMode = MAN_OFF;
            NewAction(sailorsPoints, shipState, dltTime);
        }
    }
    if (fireResponding && (mode == MAN_JUMP || mode == MAN_SWIM || mode == MAN_OFF || inWater))
        fireResponding = fireWorker = false;
    if (fireResponding || panicSeconds > 0.f)
    {
        if (shipState.firePaused || !dltTime)
            return;
        if (mode == MAN_RUN)
        {
            RotateToAngle(dltTime, sailorsPoints);
            const float distance = Dest(pos, ptTo);
            const float step = RUN_SPEED * float(dltTime) / 100.f;
            pos += dir * std::min(distance, step);
            if (distance <= step && ++path.currentPointPosition < path.length)
            {
                lastWayPoint = newWayPoint;
                newWayPoint = path.point[path.currentPointPosition];
                ApplyTargetPoint(CrewPoint(sailorsPoints.points.point[newWayPoint]), false, shipState.hull);
            }
            else if (distance <= step)
            {
                pos = ptTo;
                mode = fireWorker ? MAN_FIRE_WORK : MAN_FIRE_WAIT;
                angTo.y = fireFaceAngle;
            }
        }
        else if (mode == MAN_FIRE_WORK)
        {
            RotateToAngle(dltTime, sailorsPoints);
            if (Stay(dltTime, sailorsPoints))
            {
                fireWorkRise = !fireWorkRise;
                lastMode = MAN_OFF;
            }
        }
        else if (mode == MAN_FIRE_WAIT)
            RotateToAngle(dltTime, sailorsPoints);
        SetAnimation(dltTime, shipState);
        return;
    }
    switch (mode)
    {
    case MAN_WALK:
    case MAN_RUN:
    case MAN_CLIMB_UP:
    case MAN_CLIMB_DOWN:

        if (MoveToPosition(dltTime, sailorsPoints, shipState))
            NewAction(sailorsPoints, shipState, dltTime);
        break;

    case MAN_STAY:
    case MAN_CANNONRELOAD:
        if (Stay(dltTime, sailorsPoints))
            NewAction(sailorsPoints, shipState, dltTime);
        break;

    case MAN_TURNLEFT:
    case MAN_TURNRIGHT:

        if (Turn(dltTime, sailorsPoints))
            NewAction(sailorsPoints, shipState, dltTime);
        break;

    case MAN_SWIM:
        Swim(dltTime, sailorsPoints, shipState);
        break;
    case MAN_JUMP:
        Jump(dltTime, sailorsPoints, shipState);
        break;
    }

    SetAnimation(dltTime, shipState);
}

void ShipWalk::RespondToFire(uint32_t dltTime)
{
    if (shipMan.empty())
        return;
    const auto *fire = ship ? ship->GetCrewFireModel() : nullptr;
    auto *character = ship ? ship->GetACharacter() : nullptr;
    const auto *summary = character ? character->FindAClass(character, "Ship.FireState") : nullptr;
    const bool burning = fire && !shipState.dead && summary && summary->GetAttributeAsDword("active");
    shipState.firePaused = burning && (!dltTime || !summary || !summary->GetAttributeAsDword("enabled"));
    if (shipState.firePaused)
        return;
    if (!burning)
    {
        fireRouteClock = 0;
        fireModelSeconds = -1.f;
        for (auto &man : shipMan)
            if (man.fireResponding && man.panicSeconds <= 0.f)
            {
                man.fireResponding = man.fireWorker = man.fireWorkRise = false;
                man.path = {};
                man.moveTo = MOVE_TO_POINT;
                man.mode = shipState.mode == SHIP_SAIL ? MAN_WALK : MAN_RUN;
                man.lastMode = MAN_OFF;
                man.NewAction(sailorsPoints, shipState, dltTime);
            }
        return;
    }

    const auto eligible = std::count_if(shipMan.begin(), shipMan.end(), [](const ShipMan &man) {
        return man.mode != MAN_JUMP && man.mode != MAN_SWIM && man.mode != MAN_OFF &&
               !man.inWater && man.panicSeconds <= 0.f;
    });
    if (!eligible)
        return;

    // Reuse the authored graph. Mask burning nodes and complete link segments;
    // testing only destination points would still send sailors through flames.
    fireRouteClock += dltTime;
    const bool plan = fireModelSeconds != fire->seconds || fireRouteClock >= 250 ||
        std::none_of(shipMan.begin(), shipMan.end(), [](const ShipMan &m) { return m.fireResponding; });
    if (plan)
    {
        fireRouteClock = 0;
        fireModelSeconds = fire->seconds;
        const int count = std::min(sailorsPoints.points.count, MAX_POINTS);
        bool safe[MAX_POINTS] = {};
        bool edges[MAX_POINTS][MAX_POINTS] = {};
        float fireDistance[MAX_POINTS] = {};
        CVECTOR fireSource[MAX_POINTS];
        for (int i = 0; i < count; ++i)
        {
            const auto &p = sailorsPoints.points.point[i];
            safe[i] = p.IsAvailable() && !p.IsMast() && CrewFireSegmentSafe(*fire, CrewPoint(p), CrewPoint(p));
            if (safe[i])
                fireDistance[i] = CrewFireDistance(*fire, CrewPoint(p), &fireSource[i]);
        }
        for (const auto &link : sailorsPoints.links.link)
            if (link.first >= 0 && link.first < count && link.next >= 0 && link.next < count &&
                safe[link.first] && safe[link.next] &&
                CrewFireSegmentSafe(*fire, CrewPoint(sailorsPoints.points.point[link.first]),
                                    CrewPoint(sailorsPoints.points.point[link.next])))
                edges[link.first][link.next] = edges[link.next][link.first] = true;

        int workers = int(std::ceil(float(eligible) * storm_ship_fire::unit(summary->GetAttributeAsFloat("duty"))));
        for (auto &man : shipMan)
        {
            if (man.panicSeconds > 0.f)
                continue;
            if (man.mode == MAN_JUMP || man.mode == MAN_SWIM || man.mode == MAN_OFF ||
                man.inWater)
            {
                man.fireResponding = man.fireWorker = false;
                continue;
            }
            const bool responding = man.fireResponding;
            const bool worker = man.fireWorker;
            if (!man.fireResponding)
            {
                if (man.targetWayPoint >= 0 && man.targetWayPoint < count)
                    sailorsPoints.points.point[man.targetWayPoint].buisy = false;
                if (man.lastTargetPoint >= 0 && man.lastTargetPoint < count && man.mode == MAN_CLIMB_DOWN)
                    sailorsPoints.points.point[man.lastTargetPoint].buisy = false;
                man.fireResponding = true;
                man.fireWorkRise = false;
                man.lastMode = MAN_OFF;
                man.moveTo = MOVE_TO_POINT;
            }
            man.fireWorker = workers-- > 0;
            // Revalidate the remaining route without resetting its progress.
            // Choosing the closest endpoint every tick sends an in-flight man
            // back to the waypoint he just left, so a long link never finishes.
            const int current = man.path.currentPointPosition;
            bool routeValid = responding && worker == man.fireWorker && man.mode == MAN_RUN &&
                man.path.length > 0 && man.path.length <= MAX_POINTS &&
                current >= 0 && current < man.path.length &&
                man.newWayPoint >= 0 && man.newWayPoint < count &&
                man.targetWayPoint >= 0 && man.targetWayPoint < count &&
                man.path.point[current] == man.newWayPoint &&
                man.path.point[man.path.length - 1] == man.targetWayPoint &&
                safe[man.newWayPoint] && safe[man.targetWayPoint] &&
                sailorsPoints.points.point[man.targetWayPoint].IsNormal() &&
                CrewFireSegmentSafe(*fire, man.pos, CrewPoint(sailorsPoints.points.point[man.newWayPoint]), true);
            for (int i = current + 1; routeValid && i < man.path.length; ++i)
            {
                const int from = man.path.point[i - 1], to = man.path.point[i];
                routeValid = from < count && to < count && edges[from][to];
            }
            int start = -1;
            float distance = 1.e20f;
            if (routeValid)
            {
                start = man.newWayPoint;
                distance = Dest(man.pos, CrewPoint(sailorsPoints.points.point[start]));
            }
            else for (const int i : {man.newWayPoint, man.lastWayPoint})
                if (i >= 0 && i < count && safe[i] &&
                    CrewFireSegmentSafe(*fire, man.pos, CrewPoint(sailorsPoints.points.point[i]), true))
                {
                    const float d = Dest(man.pos, CrewPoint(sailorsPoints.points.point[i]));
                    if (d < distance) { distance = d; start = i; }
                }
            if (start < 0)
            {
                man.path = {};
                man.mode = MAN_FIRE_WAIT;
                continue; // No safe escape exists: stop, never continue casual wandering.
            }
            int previous[MAX_POINTS], queue[MAX_POINTS], head = 0, tail = 0;
            std::fill_n(previous, MAX_POINTS, -1);
            previous[start] = start;
            queue[tail++] = start;
            int target = start;
            float best = man.fireWorker ? 1.e20f : -1.e20f;
            while (head < tail)
            {
                const int at = queue[head++];
                const auto p = CrewPoint(sailorsPoints.points.point[at]);
                const float score = man.fireWorker ? fireDistance[at] + Dest(man.pos, p) * .05f :
                    std::min(fireDistance[at], 12.f) - Dest(man.pos, p) * .05f;
                if (sailorsPoints.points.point[at].IsNormal() &&
                    (man.fireWorker ? score < best : score > best)) { best = score; target = at; }
                for (int next = 0; next < count; ++next)
                    if (edges[at][next] && previous[next] == -1)
                    {
                        previous[next] = at;
                        queue[tail++] = next;
                    }
            }
            if (routeValid && target == man.targetWayPoint)
            {
                man.fireFaceAngle = Vector2Angle(!(fireSource[target] - CrewPoint(sailorsPoints.points.point[target])));
                continue;
            }
            man.path = {};
            man.mode = MAN_FIRE_WAIT;
            int reverse[MAX_POINTS], length = 0, at = target;
            do { reverse[length++] = at; at = previous[at]; } while (at != previous[at] && length < MAX_POINTS);
            if (reverse[length - 1] != start && length < MAX_POINTS)
                reverse[length++] = start;
            man.path.length = uint8_t(length);
            man.path.min = 0.f;
            man.path.currentPointPosition = 0;
            for (int i = 0; i < length; ++i)
                man.path.point[i] = uint8_t(reverse[length - i - 1]);
            man.targetWayPoint = target;
            man.newWayPoint = start;
            man.fireFaceAngle = Vector2Angle(!(fireSource[target] - CrewPoint(sailorsPoints.points.point[target])));
            if (length > 1 || distance > .12f)
            {
                man.mode = MAN_RUN;
                man.ApplyTargetPoint(CrewPoint(sailorsPoints.points.point[start]), false, ship);
            }
            else if (man.fireWorker)
                man.mode = MAN_FIRE_WORK;
            if (man.mode != MAN_RUN)
                man.angTo.y = man.fireFaceAngle;
        }
    }
}

void ShipWalk::ReloadCannons(int bort)
{
    for (auto i = 0; i < sailorsPoints.points.count; i++)
        if ((sailorsPoints.points.point[i].pointType == PT_TYPE_CANNON_L && (bort == 0 || bort == 1)) ||
            (sailorsPoints.points.point[i].pointType == PT_TYPE_CANNON_R && (bort == 0 || bort == 2)) ||
            (sailorsPoints.points.point[i].pointType == PT_TYPE_CANNON_F && (bort == 0 || bort == 3)) ||
            (sailorsPoints.points.point[i].pointType == PT_TYPE_CANNON_B && (bort == 0 || bort == 4)))
            sailorsPoints.points.point[i].cannonReloaded = false;

}

void ShipWalk::ReconcileMastWaypoints()
{
    const int count = sailorsPoints.points.count;
    const auto available = [&](int i) {
        return i >= 0 && i < count && sailorsPoints.points.point[i].IsAvailable();
    };
    for (auto &man : shipMan)
    {
        if (man.inWater || man.mode == MAN_SWIM || man.mode == MAN_JUMP)
            continue;
        const bool onMast = man.mode == MAN_CLIMB_UP || man.mode == MAN_CLIMB_DOWN || man.mode == MAN_OFF;
        if (onMast && (!available(man.newWayPoint) || !available(man.lastWayPoint)))
        {
            for (const int i : {man.targetWayPoint, man.lastTargetPoint, man.newWayPoint})
                if (i >= 0 && i < count)
                    sailorsPoints.points.point[i].buisy = false;
            man.path = {};
            man.fireResponding = man.fireWorker = man.fireWorkRise = false;
            man.mode = MAN_JUMP;
            man.jumpSpeedX = JUMP_SPEED_X_MASTFALL;
            man.jumpSpeedY = 0.f;
            man.spos = CVECTOR(0.f, 0.f, 0.f);
            continue;
        }
        bool routeValid = available(man.newWayPoint) && available(man.targetWayPoint);
        for (int i = std::max(0, man.path.currentPointPosition); routeValid && i < man.path.length; ++i)
            routeValid = available(man.path.point[i]);
        if (routeValid)
            continue;
        for (const int i : {man.targetWayPoint, man.lastTargetPoint})
            if (i >= 0 && i < count)
                sailorsPoints.points.point[i].buisy = false;
        // Keep the current position and rejoin the surviving end of the authored
        // edge, rather than teleporting or continuing toward a removed station.
        int start = -1;
        float distance = INFINITY;
        for (const int i : {man.newWayPoint, man.lastWayPoint})
            if (available(i) && Dest(man.pos, CrewPoint(sailorsPoints.points.point[i])) < distance)
            {
                start = i;
                distance = Dest(man.pos, CrewPoint(sailorsPoints.points.point[i]));
            }
        man.path = {};
        man.fireResponding = man.fireWorker = man.fireWorkRise = false;
        man.moveTo = MOVE_TO_POINT;
        if (start >= 0)
        {
            man.mode = MAN_WALK;
            man.newWayPoint = man.lastWayPoint = man.targetWayPoint = start;
            man.ApplyTargetPoint(CrewPoint(sailorsPoints.points.point[start]), false, ship);
        }
        else
        {
            // Both endpoints were severed or disabled: drop the sailor instead of freezing in mid-air.
            ReleaseWork(man);
            man.mode = MAN_JUMP;
            man.jumpSpeedX = JUMP_SPEED_X_MASTFALL;
            man.jumpSpeedY = 0.f;
            man.spos = CVECTOR(0.f, 0.f, 0.f);
        }
        man.lastMode = MAN_OFF;
    }
}

void ShipWalk::CreateNewMan(SailorsPoints &sailorsPoints)
{
    if (std::size(shipMan) >= 50 || !sailorsPoints.points.count)
    {
        return;
    }

    ShipMan candidate;
    const int spawn = candidate.FindRandomPointWithoutType(sailorsPoints);
    if (spawn < 0)
        return;
    auto & man = shipMan.emplace_back();
    man.modelID = core.CreateEntity("MODELR");
    int modelIdx = rand() % std::size(shipManModels_);
    core.Send_Message(man.modelID, "ls", MSG_MODEL_LOAD_GEO, shipManModels_[modelIdx].c_str());

    if (!core.Send_Message(man.modelID, "ls", MSG_MODEL_LOAD_ANI, "Lo_Man"))
    {
        throw std::runtime_error("cannot load animation 'Lo_Man'");
    }

    man.SetAnimation(0, shipState);

    if (sailorsPoints.points.count > 0)
    {
        man.newWayPoint = man.lastWayPoint = man.targetWayPoint = spawn;

        man.pos.x = sailorsPoints.points.point[man.newWayPoint].x;
        man.pos.y = sailorsPoints.points.point[man.newWayPoint].y;
        man.pos.z = sailorsPoints.points.point[man.newWayPoint].z;

        uint32_t dltTime = 0;
        man.NewAction(sailorsPoints, shipState, dltTime);
    }
}

bool ShipWalk::Init(entid_t _shipID, int editorMode, const char *shipType, std::vector<std::string> &&shipManModels)
{
    bHide = false;
    shipID = _shipID;

    const auto seaID = core.GetEntityId("sea");
    shipState.sea = static_cast<SEA_BASE *>(core.GetEntityPointer(seaID));

    if (!editorMode)
    {
        // Game mode - ship created

        ship = static_cast<SHIP_BASE *>(core.GetEntityPointer(_shipID));
        shipState.hull = ship;
        shipModel = ship->GetModel();

        // Load points
        std::string fileName = "RESOURCE\\MODELS\\Ships\\SAILORSPOINTS\\";
        fileName += shipType;
        fileName += ".ini";

        // GUARD_SAILORS(sailorsPoints.ReadFromFile)
        sailorsPoints.ReadFromFile(fileName);
        // UN//GUARD_SAILORS

        if (sailorsPoints.points.count <= 0 || sailorsPoints.links.count <= 0)
            return false;

        // Find broken masts
        auto *attr = ship->GetACharacter();
        const auto *mastsAttr = attr->FindAClass(attr, "Ship.Masts");

        if (mastsAttr == nullptr)
        {
            spdlog::error("Cannot initialize ShipWalk: Ship.Masts is empty");
            return false;
        }

        const int iNumMasts = mastsAttr->GetAttributesNum();

        for (auto i = 0; i < iNumMasts; i++)
        {
            if (mastsAttr->GetAttributeClass(i)->GetAttributeAsFloat())
                SetMastBroken(((iNumMasts - 1) - i) + 1); // ??? The masts are opposite ???
        }

        // Also disable deck/rigging waypoints on any hull section already severed (e.g. loaded save).
        bool disabledCutPoints = false;
        const int initPointCount = std::min(sailorsPoints.points.count, MAX_POINTS);
        for (int i = 0; i < initPointCount; ++i)
        {
            auto &pt = sailorsPoints.points.point[i];
            if (!pt.disabled && !ship->IsHullPositionRetained(CVECTOR(pt.x, pt.y, pt.z)))
            {
                pt.hullRetained = false;
                pt.disabled = true;
                disabledCutPoints = true;
            }
        }
        if (disabledCutPoints)
            sailorsPoints.UpdateLinks();

        if (!shipManModels.empty())
        {
            shipManModels_ = std::move(shipManModels);
        }

        // people count
        // ATTRIBUTES *att = ship->GetACharacter();
        const auto *paShip = ship->GetAShip();
        auto peopleCount = 5;
        if (paShip)
        {
            peopleCount = paShip->GetAttributeAsDword("lowpolycrew", peopleCount);
        }
        // ATTRIBUTES *crewAttr = att->FindAClass(attr, "ship.crew");
        // int peopleCount = (int) ceilf(CREW2VISIBLE((float) crewAttr->GetAttributeAsDword("quantity", 1)));

        if (peopleCount > 100)
            peopleCount = 100;
        if (peopleCount < 0)
            peopleCount = 0;

        for (auto i = 0; i < peopleCount; i++)
            CreateNewMan(sailorsPoints);
    }
    else // Editor mode
    {
        ship = nullptr;
    }

    return true;
}

void ShipWalk::SetMastBroken(int iMastIndex)
{
    for (auto i = 0; i < sailorsPoints.points.count; i++)
    {
        if (sailorsPoints.points.point[i].pointType == PT_TYPE_MAST_1 && iMastIndex == 1)
            sailorsPoints.points.point[i].disabled = true;

        if (sailorsPoints.points.point[i].pointType == PT_TYPE_MAST_2 && iMastIndex == 2)
            sailorsPoints.points.point[i].disabled = true;

        if (sailorsPoints.points.point[i].pointType == PT_TYPE_MAST_3 && iMastIndex == 3)
            sailorsPoints.points.point[i].disabled = true;

        if (sailorsPoints.points.point[i].pointType == PT_TYPE_MAST_4 && iMastIndex == 4)
            sailorsPoints.points.point[i].disabled = true;

        if (sailorsPoints.points.point[i].pointType == PT_TYPE_MAST_5 && iMastIndex == 5)
            sailorsPoints.points.point[i].disabled = true;
    }

    for (auto &man : shipMan)
    {
        if (man.inWater || man.mode == MAN_SWIM || man.mode == MAN_JUMP || man.mode == MAN_OFF) continue;
        const bool badNew = man.newWayPoint >= 0 && man.newWayPoint < sailorsPoints.points.count &&
                            sailorsPoints.points.point[man.newWayPoint].disabled;
        const bool badLast = man.lastWayPoint >= 0 && man.lastWayPoint < sailorsPoints.points.count &&
                             sailorsPoints.points.point[man.lastWayPoint].disabled;
        if (badNew || badLast)
        {
            ReleaseWork(man);
            man.mode = MAN_JUMP;
            man.jumpSpeedX = JUMP_SPEED_X_MASTFALL;
        }
    }
    sailorsPoints.UpdateLinks();
    fireModelSeconds = -1.f;
    ReconcileMastWaypoints();
}

void ShipWalk::ReleaseWork(ShipMan &man)
{
    for (int point : {man.targetWayPoint, man.lastTargetPoint})
        if (point >= 0 && point < sailorsPoints.points.count)
            sailorsPoints.points.point[point].buisy = false;
    man.fireResponding = man.fireWorker = man.fireWorkRise = false;
    man.panicSeconds = 0.f;
    man.moveTo = MOVE_TO_POINT;
    man.path = {};
    man.lastMode = MAN_OFF;
}

void ShipWalk::FleeImpact(ShipMan &man, const CVECTOR &hit, float seconds)
{
    ReleaseWork(man);
    const int count = std::min(sailorsPoints.points.count, MAX_POINTS);
    const auto *fire = ship ? ship->GetCrewFireModel() : nullptr;
    const auto safe = [&](int i) {
        return i >= 0 && i < count && sailorsPoints.points.point[i].IsAvailable() &&
            !sailorsPoints.points.point[i].IsMast();
    };
    const auto segmentSafe = [&](const CVECTOR &a, const CVECTOR &b) {
        // An escape may leave its current danger, never cross towards the hit
        // or enter flames. The existing retained graph owns deck connectivity.
        return ((a - hit) | (b - a)) >= -.01f &&
            (!fire || CrewFireSegmentSafe(*fire, a, b, true));
    };
    int start = -1;
    float nearest = 1.e20f;
    for (int i : {man.newWayPoint, man.lastWayPoint})
        if (safe(i) && segmentSafe(man.pos, CrewPoint(sailorsPoints.points.point[i])))
        {
            const float d = Dest(man.pos, CrewPoint(sailorsPoints.points.point[i]));
            if (d < nearest) { nearest = d; start = i; }
        }
    man.panicSeconds = seconds;
    man.mode = MAN_FIRE_WAIT;
    man.angTo.y = man.ang.y;
    if (start < 0)
        return;
    int previous[MAX_POINTS], queue[MAX_POINTS], head = 0, tail = 0;
    std::fill_n(previous, MAX_POINTS, -1);
    previous[start] = start;
    queue[tail++] = start;
    int target = start;
    float best = -1.e20f;
    while (head < tail)
    {
        const int at = queue[head++];
        const auto p = CrewPoint(sailorsPoints.points.point[at]);
        const float score = std::min(12.f, Dest(hit, p)) - .08f * Dest(man.pos, p);
        if (sailorsPoints.points.point[at].IsNormal() && score > best)
        { best = score; target = at; }
        for (const auto &link : sailorsPoints.links.link)
        {
            const int next = link.first == at ? link.next : link.next == at ? link.first : -1;
            if (!safe(next) || previous[next] != -1 ||
                !segmentSafe(p, CrewPoint(sailorsPoints.points.point[next]))) continue;
            previous[next] = at;
            queue[tail++] = next;
        }
    }
    int reverse[MAX_POINTS], length = 0, at = target;
    do { reverse[length++] = at; if (at == start) break; at = previous[at]; } while (length < count);
    man.path.length = uint8_t(length);
    man.path.currentPointPosition = 0;
    man.path.min = 0.f;
    for (int i = 0; i < length; ++i) man.path.point[i] = uint8_t(reverse[length - i - 1]);
    man.targetWayPoint = target;
    man.newWayPoint = start;
    if (length > 1 || nearest > .12f)
    {
        man.mode = MAN_RUN;
        man.ApplyTargetPoint(CrewPoint(sailorsPoints.points.point[start]), false, ship);
    }
}

void ShipWalk::BleedMan(ShipMan &man, const CVECTOR &impulse)
{
    auto *model = static_cast<MODEL *>(core.GetEntityPointer(man.modelID));
    if (!model) return;
    uint32_t zero = 0;
    man.SetPos(shipModel, ship, zero, shipState);
    const auto body = model->mtx * CVECTOR(0.f, .9f, 0.f);
    if (auto particles = core.GetEntityId("particles"))
        core.Send_Message(particles, "lsffffffl", PS_CREATE, "blood_big",
            body.x, body.y, body.z, 0.f, 1.f, 0.f, 900);
    if (!bloodID)
    {
        bloodID = core.CreateEntity("Blood");
        if (bloodID) core.Send_Message(bloodID, "li", MSG_BLOOD_SET_SHIP, shipID);
    }
    if (bloodID)
    {
        const auto down = shipModel->mtx * CVECTOR(0.f, -1.f, 0.f) - shipModel->mtx.Pos();
        // A central pool plus dispersed droplets; the Blood owner traces each
        // ray against this receiver and clips the splat onto its actual mesh.
        for (unsigned n = 0; n < 6; ++n)
        {
            const float angle = float(n) * 2.39996323f;
            const float spread = n ? .35f + .28f * float(n) : 0.f;
            const auto origin = shipModel->mtx * (man.pos + man.spos +
                CVECTOR(std::cos(angle) * spread, 1.1f, std::sin(angle) * spread));
            core.Send_Message(bloodID, "lffffff", MSG_BLOOD_SHIP_HIT, origin.x, origin.y, origin.z, down.x, down.y, down.z);
        }
        const float speed = std::sqrt(~impulse);
        if (speed > .01f)
        {
            const auto direction = impulse * (1.f / speed);
            core.Send_Message(bloodID, "lffffff", MSG_BLOOD_SHIP_HIT, body.x, body.y, body.z,
                direction.x, direction.y, direction.z);
        }
    }
}

void ShipWalk::KillMan(ShipMan &man, const CVECTOR &impulse, bool laser,
                       CrewGore &gore, VDX9RENDER &renderer)
{
    auto *model = static_cast<MODEL *>(core.GetEntityPointer(man.modelID));
    if (!model) return;
    BleedMan(man, impulse);
    ReleaseWork(man);
    if (gore.capture(*model, renderer, impulse, laser))
    {
        core.EraseEntity(man.modelID);
        man.modelID = invalid_entity;
        man.mode = MAN_OFF;
        man.dieTime = 11.f;
    }
    else
    {
        // Exhausting the visual pool must never duplicate or respawn a body.
        man.mode = MAN_JUMP;
        man.jumpSpeedY = -std::max(8.f, impulse.y);
        man.jumpSpeedX = std::sqrt(impulse.x * impulse.x + impulse.z * impulse.z) * .35f;
        CVECTOR localImpulse;
        shipModel->mtx.MulToInvNorm(impulse, localImpulse);
        man.ang.y = std::atan2(-localImpulse.x, -localImpulse.z);
    }
}

void ShipWalk::OnHullHit(const CVECTOR &v, float radius, float lethalRadius, float impulse, float casualtyFraction,
                         CrewGore &gore, VDX9RENDER &renderer)
{
    if (!CrewCombatEnabled(ship) || !shipModel || !std::isfinite(radius) || !std::isfinite(lethalRadius) ||
        !std::isfinite(impulse) || !std::isfinite(casualtyFraction) ||
        radius <= 0.f || lethalRadius < 0.f || impulse <= 0.f) return;
    radius = std::min(radius, 16.f);
    lethalRadius = std::min(lethalRadius, radius);
    impulse = std::min(impulse, 30.f);
    const auto visibleCrew = std::count_if(shipMan.begin(), shipMan.end(), [](const ShipMan &man) {
        return man.mode != MAN_JUMP && man.mode != MAN_SWIM && man.mode != MAN_OFF && !man.inWater;
    });
    // Low-poly sailors represent the real crew, not one person each. Preserve
    // at most two unrepresented bodies when a hit misses the deck proxies;
    // the next positive-loss deck hit can spend them without a delayed swarm.
    const float maxVisualBodies = impulse >= 16.f ? 3.f : 1.5f;
    casualtyVisualRemainder = std::min(maxVisualBodies, float(visibleCrew) * std::clamp(casualtyFraction, 0.f, 1.f) + casualtyVisualRemainder);
    int deathsRemaining = casualtyFraction > 0.f && casualtyVisualCooldown <= 0.f ? int(casualtyVisualRemainder) : 0;
    CVECTOR localHit;
    shipModel->mtx.MulToInv(v, localHit);
    ShipMan *wounded = nullptr;
    CVECTOR woundedImpulse(0.f);
    float woundedDistance = lethalRadius;
    bool deathEmitted = false;
    for (auto &man : shipMan)
    {
        if (man.mode == MAN_JUMP || man.mode == MAN_SWIM || man.mode == MAN_OFF || man.inWater) continue;
        const CVECTOR body = shipModel->mtx * (man.pos + man.spos + CVECTOR(0.f, .9f, 0.f));
        const CVECTOR delta = body - v;
        const float distance = std::sqrt(~delta);
        if (!std::isfinite(distance) || distance > radius) continue;
        const CVECTOR outward = distance > .01f ? delta * (1.f / distance) : CVECTOR(1.f, 0.f, 0.f);
        const CVECTOR bodyImpulse = outward * impulse + CVECTOR(0.f, impulse * .55f, 0.f);
        if (casualtyFraction > 0.f && distance <= woundedDistance)
        {
            wounded = &man;
            woundedDistance = distance;
            woundedImpulse = bodyImpulse;
        }
        if (distance <= lethalRadius && deathsRemaining > 0)
        {
            KillMan(man, bodyImpulse, false, gore, renderer);
            --deathsRemaining;
            casualtyVisualRemainder -= 1.f;
            deathEmitted = true;
        }
        else FleeImpact(man, localHit, 2.f + 2.f * (1.f - distance / radius));
    }
    // A fractional real casualty can bleed without deleting a whole deck
    // sailor. A represented death already emitted this hit's blood feedback.
    if (deathEmitted) casualtyVisualCooldown = .75f;
    else if (wounded) BleedMan(*wounded, woundedImpulse);
}

void ShipWalk::OnHullCut(const CVECTOR &normal, float distance, int cutMode,
                         CrewGore &gore, VDX9RENDER &renderer)
{
    const float length = std::sqrt(~normal);
    if (!ship || !shipModel || !std::isfinite(length) || !std::isfinite(distance) || length < .001f) return;
    const bool combatCrew = CrewCombatEnabled(ship);
    const CVECTOR n = normal * (1.f / length);
    const float d = distance / length;
    const CVECTOR worldNormal = shipModel->mtx * n - shipModel->mtx.Pos();
    std::vector<storm_hull_damage::BeamSample> samples;
    if (cutMode == 2 || cutMode == 3)
    {
        if (!combatCrew) return;
        // Mode 2's distance slot identifies the just-committed finite record;
        // modes 0/1 retain the original message arity and plane semantics.
        auto *saved = ship->GetACharacter()->FindAClass(ship->GetACharacter(),cutMode==3?"Ship.HullMaterial":"Ship.PhonkLaserCuts");
        auto *entry = cutMode==3?(saved?saved->GetAttributeClass("event"):nullptr):saved && distance >= 0.f && distance < storm_hull_damage::MaxCutRecords ?
            saved->GetAttributeClass("c" + std::to_string(unsigned(distance))) : nullptr;
        if (!entry) return;
        if (!storm_hull_damage::readBeamSamples(entry, samples) || samples.empty()) return;
        for (const auto &beam : samples) if (!storm_ship_laser::valid(beam)) return;
    }
    else
    {
        // Planar hull cleavage: disable every deck & rigging waypoint on the detached half (offset > 0)
        // in O(points) once at cut time — zero per-frame raycasts, no sailors walking on invisible decks.
        bool disabledAny = false;
        const int pointCount = std::min(sailorsPoints.points.count, MAX_POINTS);
        for (int i = 0; i < pointCount; ++i)
        {
            auto &pt = sailorsPoints.points.point[i];
            if (pt.disabled) continue;
            const float ptOffset = (CVECTOR(pt.x, pt.y, pt.z) | n) - d;
            if (ptOffset > -.35f || !ship->IsHullPositionRetained(CVECTOR(pt.x, pt.y, pt.z)))
            {
                pt.hullRetained = false;
                pt.disabled = true;
                disabledAny = true;
            }
        }
        if (disabledAny)
        {
            sailorsPoints.UpdateLinks();
            fireModelSeconds = -1.f;
            ReconcileMastWaypoints();
        }
    }
    for (auto &man : shipMan)
    {
        if (man.mode == MAN_JUMP || man.mode == MAN_SWIM || man.mode == MAN_OFF || man.inWater) continue;
        const CVECTOR body = man.pos + man.spos + CVECTOR(0.f, .9f, 0.f);
        if (cutMode == 2 || cutMode == 3)
        {
            bool hit = false, nearby = false;
            for (const auto &beam : samples)
            {
                hit |= storm_ship_laser::beamIntersectsBox(beam, {body.x, body.y, body.z}, {.3f, .65f, .3f});
                nearby |= storm_ship_laser::beamIntersectsBox(beam, {body.x, body.y, body.z}, {1.3f, 1.65f, 1.3f});
            }
            if (hit) KillMan(man, worldNormal * 5.f + CVECTOR(0.f, 3.f, 0.f), true, gore, renderer);
            else if (nearby) FleeImpact(man, body - n, 3.f);
            continue;
        }
        const float offset = (body | n) - d;
        // Project the upright body envelope onto the same hull-cut plane.
        const float bodyRadius = .3f + .65f * std::abs(n.y);
        const bool onDisabledNode =
            (man.newWayPoint >= 0 && man.newWayPoint < sailorsPoints.points.count && sailorsPoints.points.point[man.newWayPoint].disabled) ||
            (man.lastWayPoint >= 0 && man.lastWayPoint < sailorsPoints.points.count && sailorsPoints.points.point[man.lastWayPoint].disabled);
        if (combatCrew && std::abs(offset) <= bodyRadius)
            KillMan(man, worldNormal * (offset < 0.f ? -5.f : 5.f) + CVECTOR(0.f, 3.f, 0.f), cutMode != 0, gore, renderer);
        else if (offset > -.25f || onDisabledNode)
        {
            ReleaseWork(man);
            man.mode = MAN_JUMP;
            man.jumpSpeedX = JUMP_SPEED_X_MASTFALL;
        }
        else if (combatCrew && std::abs(offset) < 5.f)
            FleeImpact(man, body - n * offset, 3.f);
    }
}

void ShipWalk::AdvanceHeelFall(ShipMan &man, uint32_t dltTime)
{
    using namespace deck_fall;
    if (!ship || !shipModel || !shipState.sea || !dltTime) return;
    CMatrix &matrix = *ship->GetMatrix();
    if (man.heelFall.phase != Phase::falling)
    {
        if (man.inWater || man.mode == MAN_JUMP || man.mode == MAN_SWIM || man.mode == MAN_OFF ||
            man.mode == MAN_CLIMB_UP || man.mode == MAN_CLIMB_DOWN)
        { man.previousWorldValid = false; man.heelOffset = CVECTOR(0.f); return; }
        CVECTOR gravity;
        matrix.MulToInvNorm(CVECTOR(0.f, -1.f, 0.f), gravity);
        gravity.y = 0.f;
        const float slope = std::sqrt(~gravity);
        CVECTOR target(0.f);
        if (slope > .08f)
            target = gravity * (std::min(.25f, (slope - .08f) * .5f) / slope);
        CVECTOR shift = (target - man.heelOffset) * std::min(1.f, float(dltTime) * .003f);
        if (~shift > .0001f && slope > .28f && matrix.Vy().y >= .55f)
        {
            // Only raycast against deck bulwarks during sharp heeling; normal roll skips per-sailor traces.
            NODE *path = shipModel->FindNode("path");
            const int32_t flags = path ? path->flags : 0;
            if (path) path->flags &= ~NODE::CLIP_ENABLE;
            const CVECTOR from = matrix * (man.pos + man.spos + man.heelOffset + CVECTOR(0.f, .8f, 0.f));
            const CVECTOR to = matrix * (man.pos + man.spos + man.heelOffset + shift + CVECTOR(0.f, .8f, 0.f));
            const float hit = shipModel->Trace(from, to);
            if (path) path->flags = flags;
            if (hit >= 0.f && hit <= 1.f) shift *= std::max(0.f, hit - .02f);
            man.heelOffset += shift;
        }
        else
        {
            man.heelOffset += shift;
        }
        const CVECTOR world = matrix * (man.pos + man.spos + man.heelOffset);
        CVECTOR velocity(0.f);
        if (man.previousWorldValid) velocity = (world - man.previousWorld) * (1000.f / float(dltTime));
        man.previousWorld = world; man.previousWorldValid = true;
        const float deckWaveY = shipState.sea->WaveXZ(world.x, world.z);
        const bool waveWash = (shipState.mode == SHIP_STORM || slope > .22f) && deckWaveY > world.y + .30f;
        if (matrix.Vy().y >= .55f && !waveWash) return;
        if (waveWash)
        {
            CVECTOR outward = world - matrix.Pos();
            outward.y = 0.f;
            if (~outward > .01f) velocity += (!outward) * 3.2f + CVECTOR(0.f, 1.1f, 0.f);
            else velocity += CVECTOR(0.f, 1.4f, 0.f);
        }
        ReleaseWork(man);
        detach(man.heelFall, world, velocity, man.ang.y + ship->GetAng().y);
        man.heelOffset = CVECTOR(0.f);
        man.spos = CVECTOR(0.f);
        man.mode = MAN_JUMP;
        man.previousWorldValid = false;
        if (auto *model = static_cast<MODEL *>(core.GetEntityPointer(man.modelID)))
            if (auto *animation = model->GetAnimation())
            {
                if (animation->Player(0).SetAction("flying") || animation->Player(0).SetAction("crawl_down"))
                {
                    animation->Player(0).SetSpeed(1.35f);
                    animation->Player(0).Play();
                }
            }
    }
    const auto box = ship->GetBoxsize();
    const float hx = std::max(box.x * .55f, 3.f), hy = std::max(box.y * .7f, 6.f), hz = std::max(box.z * .55f, 6.f);
    auto wave = [&](float x, float z) { return shipState.sea->WaveXZ(x, z); };
    auto sweep = [&](const CVECTOR &origin, const CVECTOR &delta, float &fraction, CVECTOR &normal) {
        if (matrix.Vy().y < .35f) return false; // inverted/capsizing hull drops crew straight to sea without mesh traces
        CVECTOR local;
        matrix.MulToInv(origin, local);
        if (std::abs(local.x) > hx || local.y < -hy || local.y > hy * 2.5f || std::abs(local.z) > hz)
            return false;
        return sea_character_collision::trace(*shipModel, origin, delta, fraction, normal);
    };
    // A stalled frame must not multiply per-person collision work without bound.
    fall(man.heelFall, float(std::min(dltTime, uint32_t(50))) * .001f, sweep, wave);
    if (man.heelFall.phase == Phase::falling)
    {
        // Dynamic tumble spin in air while falling
        man.heelFall.yaw += 4.5f * float(dltTime) * 0.001f;
    }
    if (man.heelFall.phase == Phase::water)
    {
        const float waterWaveY = shipState.sea->WaveXZ(man.heelFall.position.x, man.heelFall.position.z);
        EmitSailorWaterSplash(man.heelFall.position, waterWaveY, 0.65f);
        if (auto *model = static_cast<MODEL *>(core.GetEntityPointer(man.modelID)))
            StartSailorSwimAnimation(*model);
        man.inWater = true;
        man.pos = man.heelFall.position;
        man.ang = CVECTOR(0.f, man.heelFall.yaw, 0.f);
        man.angTo = man.ang;
        man.mode = man.lastMode = MAN_SWIM;
        man.manSpeed = man.rotSpeed = MOVE_SPEED;
        man.dieTime = 0.f;
        man.heelFall = {};
        return;
    }
    if (matrix.Vy().y <= .8f || ~(man.heelFall.velocity) >= 4.f) return;
    float contact = 1.f;
    CVECTOR normal;
    if (!sea_character_collision::trace(*shipModel, man.heelFall.position + CVECTOR(0.f, .1f, 0.f),
                                        CVECTOR(0.f, -.3f, 0.f), contact, normal) || normal.y < .7f) return;
    CVECTOR local;
    matrix.MulToInv(man.heelFall.position, local);
    int nearest = -1; float best = INFINITY;
    for (int i = 0; i < sailorsPoints.points.count; ++i)
    {
        const auto &point = sailorsPoints.points.point[i];
        if (!point.IsAvailable() || !point.IsNormal()) continue;
        const CVECTOR delta = CrewPoint(point) - local;
        if (std::abs(delta.y) > .75f || ~delta >= best) continue;
        best = ~delta; nearest = i;
    }
    if (nearest < 0) return;
    man.pos = local;
    man.ang.y = man.heelFall.yaw - ship->GetAng().y;
    man.heelFall = {};
    man.newWayPoint = man.lastWayPoint = man.targetWayPoint = nearest;
    man.mode = MAN_WALK; man.lastMode = MAN_OFF;
    man.ApplyTargetPoint(CrewPoint(sailorsPoints.points.point[nearest]), true, ship);
}

void ShipWalk::CheckPosition(const uint32_t &dltTime)
{
    for (auto &man : shipMan)
    {
        man.spos.x -= man.spos.x / 100.0f * static_cast<float>(dltTime) / 10.0f;
        man.spos.z -= man.spos.z / 100.0f * static_cast<float>(dltTime) / 10.0f;
    }

    for (auto &man1 : shipMan)
    {
        for (auto &man2 : shipMan)
        {
            if (&man1 != &man2 && Dest(man1.pos, man2.pos, 1) &&
                (man1.mode == MAN_WALK || man1.mode == MAN_RUN) &&
                man1.path.currentPointPosition >= 0 &&
                man1.path.currentPointPosition < man1.path.length && man2.path.currentPointPosition >= 0 &&
                man2.path.currentPointPosition < man2.path.length)
            {
                const float d = Dest(man1.pos, man2.pos);

                if (d < 1.0f)
                {
                    // if go in different directions
                    if (man1.path.point[man1.path.currentPointPosition] !=
                        man2.path.point[man2.path.currentPointPosition])
                    {
                        man1.spos.x += 0.2f * (+man1.dir.z * (1 - d) - man1.spos.x) / 15.0f *
                                             static_cast<float>(dltTime) / 20.0f;
                        man1.spos.z += 0.2f * (-man1.dir.x * (1 - d) - man1.spos.z) / 15.0f *
                                             static_cast<float>(dltTime) / 20.0f;
                    }
                    else
                    {
                        if (&man1 < &man2)
                        {
                            man1.spos.x += 0.2f * (+man1.dir.z * (1 - d) - man1.spos.x) / 15.0f *
                                                 static_cast<float>(dltTime) / 20.0f;
                            man1.spos.z += 0.2f * (-man1.dir.x * (1 - d) - man1.spos.z) / 15.0f *
                                                 static_cast<float>(dltTime) / 20.0f;
                        }
                        else
                        {
                            man1.spos.x += 0.2f * (-man1.dir.z * (1 - d) - man1.spos.x) / 15.0f *
                                                 static_cast<float>(dltTime) / 20.0f;
                            man1.spos.z += 0.2f * (+man1.dir.x * (1 - d) - man1.spos.z) / 15.0f *
                                                 static_cast<float>(dltTime) / 20.0f;
                        }
                    }

                    break;
                }
            }
        }
    }
}

Sailors::Sailors()
    : rs(nullptr)
{
    editorMode = false;
    disabled = false;
}

Sailors::~Sailors()
{
    for (const auto &walk : shipWalk)
        if (walk.bloodID) core.EraseEntity(walk.bloodID);
}

bool Sailors::Init()
{
    rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));

    core.SetLayerType(SEA_REALIZE, layer_type_t::realize);
    core.AddToLayer(SEA_REALIZE, GetId(), 65530);

    return true;
}

void Sailors::Realize(uint32_t dltTime)
{
    if (dltTime > 500)
    {
        dltTime = 500;
    }

    if (disabled)
        return;

    rs->SetRenderState(storm_render::RenderLighting, true);

    CMatrix view, projection;
    rs->GetTransform(storm_render::TransformView, view);
    rs->GetTransform(storm_render::TransformProjection, projection);
    const CMatrix viewProjection = view * projection;
    storm_render::Viewport viewport{};
    const bool detailViewportValid = SUCCEEDED(rs->GetViewport(&viewport));

#ifdef SAILORS_DEBUG
    if (core.Controls->GetDebugAsyncKeyState(VK_F7) < 0)
    {
        for (int i = 0; i < shipsCount; i++)
        {
            shipWalk[i].SetMastBroken(3);
            shipWalk[i].SetMastBroken(2);
            shipWalk[i].SetMastBroken(1);
        }
    }
#endif

    for (auto walk = std::begin(shipWalk); walk != std::end(shipWalk); ++walk)
    {
        // If the ship and all people are dead then delete the object
        if (walk->shipState.dead && walk->shipMan.empty())
        {
            // Blood belongs to the remaining wreck even after its final man
            // dies; its receiver id, rather than the cached ship pointer, owns
            // liveness throughout sinking and scene removal.
            if (core.GetEntityPointer(walk->shipID))
                if (auto *blood = core.GetEntityPointer(walk->bloodID))
                {
                    blood->ProcessStage(Entity::Stage::execute, dltTime);
                    blood->ProcessStage(Entity::Stage::realize, dltTime);
                    continue;
                }
            if (walk->bloodID) core.EraseEntity(walk->bloodID);
            shipWalk.erase(walk);
            rs->SetRenderState(storm_render::RenderLighting, false);
            return;
        }

        walk->RespondToFire(dltTime);
        walk->casualtyVisualCooldown = std::max(0.f, walk->casualtyVisualCooldown - float(dltTime) * .001f);

        auto *character = walk->ship ? walk->ship->GetACharacter() : nullptr;
        const bool preserveDetail = editorMode || !detailViewportValid || !character;
        const bool shipDetailVisible = preserveDetail || !walk->ship || walk->ship->IsAuxiliaryDetailVisible();
        storm::ship::AuxiliaryDetailScope auxiliaryDetailScope(rs->GetNativeDevice(), shipDetailVisible);

        // Updating and drawing
        for (auto &man : walk->shipMan)
        {
            walk->AdvanceHeelFall(man, dltTime);
            if (man.heelFall.phase != deck_fall::Phase::falling)
                man.UpdatePos(dltTime, walk->sailorsPoints, walk->shipState);
            if (!shipDetailVisible)
            {
                man.detailVisible = false;
                continue;
            }
            man.SetPos(walk->shipModel, walk->ship, dltTime, walk->shipState);

            // The body owns drying even if this crewman is briefly hidden.
            auto *model=static_cast<MODEL *>(core.GetEntityPointer(man.modelID));
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
            if (model && walk->ship && dltTime) {
                const auto &rain=walk->ship->DeckRain();
                float exposure=0.f;
                if (rain.rate>0.f && !man.inWater && man.heelFall.phase!=deck_fall::Phase::falling) {
                    const CVECTOR foot=man.pos+man.spos+man.heelOffset;
                    exposure=rain.exposure(foot.x,foot.y+1.72f,foot.z);
                }
                model->rainBody.advance(float(dltTime)*.001f,man.inWater ? 1.f : rain.rate*exposure);
            }
#endif
            if (!walk->bHide)
            {
                if (model)
                {
                    man.detailVisible = preserveDetail || (shipDetailVisible &&
                        CrewDetailVisible(*model, viewProjection, viewport, man.detailVisible));
                    if (man.detailVisible)
                        model->ProcessStage(Entity::Stage::realize, dltTime);
                }
            }
        }

        std::erase_if(walk->shipMan, [](const ShipMan &man) {
            return man.dieTime > 10 || man.pos.y < -100;
        });

        if (auto *blood = core.GetEntityPointer(walk->bloodID))
        {
            blood->ProcessStage(Entity::Stage::execute, dltTime);
            blood->ProcessStage(Entity::Stage::realize, dltTime);
        }

        // Setting ship state
        if (!walk->shipState.dead)
        {
            walk->CheckPosition(dltTime);

            if (walk->ship && !walk->shipState.dead && !editorMode)
            {
                // shipState
                auto *shipAttr = walk->ship->GetACharacter();
                const auto *shipModeAttr = shipAttr->FindAClass(shipAttr, "ship.POS.mode");
                if (shipModeAttr)
                {
                    walk->shipState.mode = shipModeAttr->GetAttributeAsDword();
                }
            }
        }
    }

    auto *sea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
    gore.updateDraw(*rs, sea, float(dltTime) * .001f, true);
    rs->SetRenderState(storm_render::RenderLighting, false);
}

uint64_t Sailors::ProcessMessage(MESSAGE &message)
{
    const auto msgId = message.Long();
    switch (msgId)
    {
    // Add people to the ship
    case AI_MESSAGE_ADD_SHIP: {

        const auto shipID = message.EntityID();
        const std::string &c = message.String();
        std::vector<std::string> shipManModels;

        if (message.GetFormat() == "lise")
        {
            auto* pvd = message.ScriptVariablePointer();

            if (pvd != nullptr)
            {
                const auto nq = pvd->GetElementsNum();
                shipManModels.reserve(nq);

                for (auto i = 0; i < nq; i++)
                {
                    const char* pstr;
                    pvd->Get(pstr, i);
                    shipManModels.push_back(pstr);
                }
            }
        }

        auto & walk = shipWalk.emplace_back();
        if (!walk.Init(shipID, editorMode, c.c_str(), std::move(shipManModels)))
        {
            shipWalk.pop_back();   
            core.Trace("Sailors: cannot init %s", c.c_str());
            return 0;
        }
        break;
    }

    // Reloading the cannons
    case AI_MESSAGE_CANNON_RELOAD: {
        auto shipID = message.EntityID();
        const std::string &bortName = message.String();

        const auto walk = std::ranges::find_if(shipWalk,
                                               [shipID](const auto &walk) { return walk.shipID == shipID;
                                               });
        if (walk != std::end(shipWalk))
        {
            if (!strcmp(bortName.c_str(), "cannonl"))
            {
                walk->ReloadCannons(1);
            }
            else if (!strcmp(bortName.c_str(), "cannonr"))
            {
                walk->ReloadCannons(2);
            }
            else if(!strcmp(bortName.c_str(), "cannonf"))
            {
                walk->ReloadCannons(3);
            }
            else if(!strcmp(bortName.c_str(), "cannonb"))
            {
                walk->ReloadCannons(4);
            }
            else
            {
                walk->ReloadCannons(0);
            }
        }

        break;
    }

    // Fall of the mast
    case MSG_PEOPLES_ON_SHIP_MASTFALL: {
        if (auto *const attrs = message.AttributePointer())
        {
            const auto walk = std::ranges::find_if(shipWalk,
                                                   [attrs](const auto &walk) { return walk.ship->GetACharacter() == attrs; });
            if (walk != std::end(shipWalk))
            {
                walk->SetMastBroken(message.Long());
            }
        }
        break;
    }

    // Cannonball hit the ship
    case MSG_PEOPLES_ON_SHIP_HULLHIT: {
        if (auto *const attrs = message.AttributePointer())
        {
            const auto walk = std::ranges::find_if(shipWalk,
                                                   [attrs](const auto &walk) { return walk.ship->GetACharacter() == attrs; });
            if (walk != std::end(shipWalk))
            {
                const auto x = message.Float();
                const auto y = message.Float();
                const auto z = message.Float();

                float radius = 4.f, lethalRadius = 1.f, impulse = 10.f, casualtyFraction = 1.f;
                if (message.GetFormat() == "laffffff" || message.GetFormat() == "lafffffff")
                {
                    radius = message.Float();
                    lethalRadius = message.Float();
                    impulse = message.Float();
                    if (message.GetFormat() == "lafffffff") casualtyFraction = message.Float();
                }
                walk->OnHullHit(CVECTOR(x, y, z), radius, lethalRadius, impulse, casualtyFraction, gore, *rs);
            }
        }

        break;
    }

    case MSG_PEOPLES_ON_SHIP_HULLCUT: {
        auto *attrs = message.AttributePointer();
        const auto walk = std::ranges::find_if(shipWalk, [attrs](const auto &walk) {
            return attrs && walk.ship && walk.ship->GetACharacter() == attrs;
        });
        if (walk != shipWalk.end())
        {
            const float x = message.Float(), y = message.Float(), z = message.Float();
            const float distance = message.Float();
            const int cutMode = message.Long();
            walk->OnHullCut(CVECTOR(x, y, z), distance, cutMode, gore, *rs);
        }
        break;
    }

    // Physical retirement differs from a sinking ship with living crew.
    case MSG_SHIP_RELEASE: {
        const auto shipID = message.EntityID();
        const auto walk = std::ranges::find_if(shipWalk, [shipID](const auto &entry) { return entry.shipID == shipID; });
        if (walk != shipWalk.end())
        {
            if (walk->bloodID) core.EraseEntity(walk->bloodID);
            shipWalk.erase(walk);
        }
        break;
    }

    // Removing a ship
    case MSG_SHIP_DELETE: {
        
        if (auto *const attrs = message.AttributePointer())
        {
            const auto walk = std::ranges::find_if(shipWalk,
                                                   [attrs](const auto &walk) { return walk.ship->GetACharacter() == attrs; });
            if (walk != std::end(shipWalk))
            {
                walk->shipState.dead = true;
                walk->shipState.mode = SHIP_STORM;
            }
        }
        break;
    }
    default: ;
        break;
    }

    return 0;
}

uint32_t Sailors::AttributeChanged(ATTRIBUTES *attr)
{
    // Remove people from deck
    if (*attr == "IsOnDeck")
    {
        if (attr->GetAttributeAsDword() != 0)
        {
            const auto walk = std::ranges::find_if(shipWalk, [](const auto &walk) {
                return walk.ship->GetACharacter()->GetAttribute("MainCharacter");
            });
            if (walk != std::end(shipWalk))
            {
                walk->bHide = true;
            }
        }
        else
        {
            for (auto & walk : shipWalk)
            {
                walk.bHide = false;
            }
        }
        return 0;
    }

    return 0;
};
