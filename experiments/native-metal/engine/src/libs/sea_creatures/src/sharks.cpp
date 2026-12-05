//============================================================================================
//    Spirenkov Maxim aka Sp-Max Shaman, 2001
//--------------------------------------------------------------------------------------------
//
//--------------------------------------------------------------------------------------------
//    Sharks
//--------------------------------------------------------------------------------------------
//
//============================================================================================

#include "sharks.h"
#include "ocean_floor.hpp"
#include "entity.h"
#include "core.h"
#include "geometry.h"
#include "string_compare.hpp"
#include "shared/messages.h"

#include <SDL_timer.h>
#include <algorithm>
#include <cmath>

CREATE_CLASS(Sharks)

//============================================================================================
// Fish
//============================================================================================

#define SHARK_PI 3.14159265f
#define SHARK_REPULSION 80.0f // Coefficient of shark repulsion
#define SHARK_REPULSION_DIST 55.0f // Distance of shark repulsion
#define SHARK_MAX_RSPEED 8.1f // Maximum speed of movement of the follow point
#define SHARK_PULL_DIST 72.0f // Pull distance around player/camera
#define SHARK_REPPUL_DIST 10.0f // Repulsion distance
#define SHARK_MAX_Y 0.01f // Upper swimming limit
#define SHARK_MIN_Y -36.0f // Lower swimming limit
#define SHARK_MAX_TURN 0.2f // Maximum turn speed
#define SHARK_KROW_TURN 2.0f // Tilt factor when turning max = turn * SHARK_MAX_TURN
#define SHARK_IMSPD_ACC 0.1f // Dive acceleration
#define SHARK_MAX_IMSPD 1.0f // Maximum dive speed
#define SHARK_KAX_IMSPD 0.3f // Angle versus dive speed
#define SHARK_MAX_SPEED 8.0f // Shark top speed
#define SHARK_MIN_SPEED 5.0f // Minimum shark speed

//============================================================================================
// Shark
//============================================================================================

uint16_t Sharks::Shark::indeces[] = {
    0, 1, 2, 0, 2, 3, 1, 4, 2, 2, 4, 5, 2, 5, 6, 2, 6, 3, 4, 7, 8, 4, 8, 5, 5, 8, 6, 6, 8, 9,
};

Sharks::Shark::Shark() : fforce(), spos(), angs(), vBase(0), model(0)
{
    pos = 0.0f;
    vel = 0.0f;
    force = 0.0f;
    yDir = 0.0f;
    dirTime = 0.0f;
    turn = 0.0f;
    imspd = 0.0f;
    speed = (SHARK_MAX_SPEED + SHARK_MIN_SPEED) * 0.5f;
    aniTime = 0.0f;
    jumpTime = 10.0f + rand() * 30.0f / RAND_MAX;
    accs = 0.007f + rand() * 0.008f / RAND_MAX;
    rForce = 0.0f;
    rTime = 0.0f;
    shipY = 0.0f;
    speedUp = false;
}

Sharks::Shark::~Shark()
{
    core.EraseEntity(model);
}

bool Sharks::Shark::Init(float vp_x, float vp_z, bool isLoadModel)
{
    // Position
    const auto radius = SHARK_PULL_DIST * (0.4f + rand() * 1.6f / RAND_MAX);
    const auto ang = SHARK_PI * rand() * (2.0f / RAND_MAX);
    pos.x = vp_x + radius * cosf(ang);
    pos.z = vp_z + radius * sinf(ang);
    pos.y = SHARK_MIN_Y + (SHARK_MAX_Y - SHARK_MIN_Y) * rand() * 1.0f / RAND_MAX;
    spos = pos;
    angs.y = SHARK_PI * rand() * (2.0f / RAND_MAX);
    if (!isLoadModel)
        return true;
    // Loading the model
    if (!(model = core.CreateEntity("modelr")))
        return false;
    // Path to textures
    auto *gs = static_cast<VGEOMETRY *>(core.GetService("geometry"));
    if (!gs)
    {
        core.Trace("Can't create geometry service!");
        return false;
    }
    gs->SetTexturePath("Animals\\");
    if (!core.Send_Message(model, "ls", MSG_MODEL_LOAD_GEO, "Animals\\shark"))
    {
        gs->SetTexturePath("");
        core.Trace("Shark model 'shark' not loaded");
        core.EraseEntity(model);
        return false;
    }
    gs->SetTexturePath("");
    if (!core.Send_Message(model, "ls", MSG_MODEL_LOAD_ANI, "shark"))
    {
        core.Trace("Shark animation 'shark' not loaded");
        core.EraseEntity(model);
        return false;
    }
    // Set the default animation
    auto *mdl = static_cast<MODEL *>(core.GetEntityPointer(model));
    if (!mdl || !mdl->GetAnimation())
        return false;
    mdl->GetAnimation()->SetEvent(ae_end, 0, this);
    mdl->GetAnimation()->Player(0).SetAction("stand");
    mdl->GetAnimation()->Player(0).Play();
    auto *node = mdl->GetNode(0);
    if (!node)
        return false;
    node->SetTechnique("Shark");
    return true;
}

inline void Sharks::Shark::Reset(float cam_x, float cam_z)
{
    force = 0.0f;
    fforce = 0.0f;
    // If further away from the camera than allowed, then teleport
    const auto dx = cam_x - pos.x;
    const auto dz = cam_z - pos.z;
    const auto max = SHARK_PULL_DIST * 4.0f;
    if (dx * dx + dz * dz > max * max)
    {
        Init(cam_x, cam_z, false);
        pos.y = std::max(SHARK_MIN_Y * 0.7f, storm_metal::oceanFloorHeight(pos.x, pos.z) + 3.0f);
    }
    shipY = SHARK_MAX_Y;
}

inline void Sharks::Shark::Repulsion(Shark &shr)
{
    auto v = pos - shr.pos;
    auto k = ~v;
    if (k > 0.0f && k < SHARK_REPULSION_DIST * SHARK_REPULSION_DIST)
    {
        v *= SHARK_REPULSION / k;
        force += v;
        shr.force -= v;
    }
    v = spos - shr.spos;
    k = ~v;
    if (k > 0.0f && k < 15.0f * 15.0f)
    {
        v *= 5.0f / k;
        fforce += v;
        shr.fforce -= v;
    }
}

inline void Sharks::Shark::ShipApply(const CMatrix &shipMtx, const CVECTOR &boxSize, const CVECTOR &shipVel, float dltTime)
{
    const CVECTOR rel = spos - shipMtx.Pos();
    const float dx = -rel.x;
    const float dz = -rel.z;
    const float d = dx * dx + dz * dz;
    const float r2 = (boxSize.x * boxSize.x + boxSize.z * boxSize.z) * 3.0f;

    const float lx = rel | shipMtx.Vx();
    const float ly = rel | shipMtx.Vy();
    const float lz = rel | shipMtx.Vz();
    const float hx = std::max(boxSize.x * 0.5f, 1.5f) + 1.8f;
    const float hy = std::max(boxSize.y * 0.5f, 1.5f) + 1.4f;
    const float hz = std::max(boxSize.z * 0.5f, 2.5f) + 2.2f;

    if (std::abs(lx) < hx && std::abs(ly) < hy && std::abs(lz) < hz)
    {
        const float px = hx - std::abs(lx);
        const float py = hy - std::abs(ly);
        const float pz = hz - std::abs(lz);
        CVECTOR outN(0.f);
        float pen = px;
        if (px <= py && px <= pz)
        {
            outN = shipMtx.Vx() * (lx >= 0.f ? 1.f : -1.f);
            pen = px;
        }
        else if (pz <= py)
        {
            outN = shipMtx.Vz() * (lz >= 0.f ? 1.f : -1.f);
            pen = pz;
        }
        else
        {
            outN = shipMtx.Vy() * (ly >= 0.f ? 1.f : -1.f);
            pen = py;
        }
        const float shipSpd = std::sqrt(~shipVel);
        const float kickMag = std::clamp(11.0f + shipSpd * 1.45f, 11.0f, 38.0f);
        const CVECTOR kick = outN * kickMag + shipVel * 0.75f;
        spos += outN * (pen + 0.35f);
        pos += outN * (pen + 3.0f);
        vel += kick * 0.45f;
        fforce += kick * 6.0f;
        force += kick * 3.0f;
        impactVel = kick;
        turn = std::clamp(turn + ((outN.x * cosf(angs.y) - outN.z * sinf(angs.y)) >= 0.f ? SHARK_MAX_TURN : -SHARK_MAX_TURN),
            -SHARK_MAX_TURN, SHARK_MAX_TURN);
        (void)dltTime;
        return;
    }

    // Gentle depth clearance only outside immediate collision envelope so submarines can collide/kick sharks.
    auto fy = 0.0f;
    if (d < r2 && d > hx * hx + hz * hz && std::abs(ly) < hy + 6.0f)
    {
        const auto k = sqrtf(d / std::max(1.0f, r2));
        fy = -(1.0f - k) * 32.0f;
        shipY = std::min(shipY, SHARK_MIN_Y + (SHARK_MAX_Y - SHARK_MIN_Y) * k);
    }
    if (dx * vel.x + dz * vel.z < 0.0f)
        fy *= 0.5f;
    force.y += fy;
    fforce.y += fy;
}

inline void Sharks::Shark::Coordination(float cam_x, float cam_z, float dltTime, SEA_BASE *sb, ISLAND_BASE *ib)
{
    // get a model
    auto *mdl = static_cast<MODEL *>(core.GetEntityPointer(model));
    if (!mdl)
        return;
    // Repulsion force
    auto l = ~force;
    if (l > 1600.0f)
        force *= 40.0f / sqrtf(l);
    // Random force
    rTime -= dltTime;
    if (rTime < 0.0f)
    {
        const auto radius = rand() * 10.0f / RAND_MAX;
        const auto ang = SHARK_PI * rand() * (2.0f / RAND_MAX);
        rForce.x = radius * sinf(ang);
        rForce.z = radius * cosf(ang);
        rTime = 1.0f + rand() * 10.0f;
    }
    force += rForce;
    // Direction to camera
    auto vx = cam_x - pos.x;
    auto vz = cam_z - pos.z;
    const auto k = vx * vx + vz * vz;
    // If closer than, then repulse the point
    if (k < SHARK_REPPUL_DIST * SHARK_REPPUL_DIST)
    {
        force.x -= vx * 1.0f / SHARK_REPPUL_DIST;
        force.z -= vz * 1.0f / SHARK_REPPUL_DIST;
    }
    else
    {
        // Pulling towards the camera
        vx *= 0.1f;
        vz *= 0.1f;
        l = sqrtf(k) * 0.1f;
        if (l > 20.0f * 20.0f)
        {
            l = 20.0f / l;
            vx *= l;
            vz *= l;
        }
        force.x += vx;
        force.z += vz;
    }
    // Moving vertically
    force.y += 0.4f * (yDir - pos.y);
    // Noise
    force.x += (0.5f - (rand() & 15) * 1.0f / 15.0f) * 0.001f;
    force.y += (0.5f - (rand() & 15) * 1.0f / 15.0f) * 0.001f;
    force.z += (0.5f - (rand() & 15) * 1.0f / 15.0f) * 0.001f;
    // Move speed
    vel += accs * force * dltTime;
    l = ~vel;
    if (l > SHARK_MAX_RSPEED * SHARK_MAX_RSPEED)
        vel *= SHARK_MAX_RSPEED / sqrtf(l);
    // Position
    pos += vel * dltTime;
    const float posFloorY = storm_metal::oceanFloorHeight(pos.x, pos.z) + 2.5f;
    if (pos.y > 0.1f)
        pos.y = 0.1f;
    if (pos.y < SHARK_MIN_Y)
        pos.y = SHARK_MIN_Y;
    if (pos.y < posFloorY)
        pos.y = posFloorY;
    // Swimming altitude trend
    dirTime -= dltTime;
    if (dirTime <= 0.0f)
    {
        const auto p = rand() * 1.0f / RAND_MAX;
        yDir = SHARK_MIN_Y + (SHARK_MAX_Y - SHARK_MIN_Y) * (1.0f - p * p);
        dirTime = 5.0f + 10.0f * rand() * 1.0f / RAND_MAX;
    }
    // Fish
    // Force of gravity
    auto fff = pos - spos;
    l = ~fff;
    if (l > 1.0f)
        fff *= 1.0f / sqrtf(l);
    // The power of repulsion
    l = ~fforce;
    if (l > 100.0f)
        fforce *= 10.0f / sqrtf(l);
    fforce += fff;
    // Steer away from shallow island shelves and reefs in O(1) using shared coast/floor model.
    if (true)
    {
        IslandCollision(ib, 8, 22.0f, 65.0f);
    }
    // Determine the direction of the fish relative to the follow point
    const auto sx = sinf(angs.y);
    const auto sz = cosf(angs.y);
    vx = fforce.x;
    vz = fforce.z;
    l = vx * vx + vz * vz;
    if (l > 0.0f)
    {
        l = 1.0f / sqrtf(l);
        vx *= l;
        vz *= l;
    }
    else
    {
        vx = sx;
        vz = sz;
    }
    const auto sn = sx * vz - sz * vx;
    const auto cs = sx * vx + sz * vz;
    turn -= 0.4f * sn * dltTime;
    if (turn > SHARK_MAX_TURN)
        turn = SHARK_MAX_TURN;
    if (turn < -SHARK_MAX_TURN)
        turn = -SHARK_MAX_TURN;
    angs.y += turn * dltTime;
    // Tilt angle when turning
    angs.z = -turn * SHARK_KROW_TURN;
    // Speed
    speed += 0.3f * cs * dltTime;
    speedUp = cs > 0.0f;
    if (speed > SHARK_MAX_SPEED)
        speed = SHARK_MAX_SPEED;
    if (speed < SHARK_MIN_SPEED)
        speed = SHARK_MIN_SPEED;
    // Depth change
    if (fforce.y < 0.0f)
    {
        if (spos.y > SHARK_MIN_Y)
        {
            imspd -= SHARK_IMSPD_ACC * dltTime;
            if (imspd < -SHARK_MAX_IMSPD)
                imspd = -SHARK_MAX_IMSPD;
        }
        else
        {
            imspd += SHARK_IMSPD_ACC * dltTime;
        }
    }
    else
    {
        imspd += SHARK_IMSPD_ACC * dltTime;
        if (imspd > SHARK_MAX_IMSPD)
            imspd = SHARK_MAX_IMSPD;
    }
    // Dive angle
    angs.x = -imspd * SHARK_KAX_IMSPD;
    // New position
    Assert(speed >= SHARK_MIN_SPEED);
    spos.x += speed * sinf(angs.y) * dltTime;
    spos.y += imspd * dltTime;
    spos.z += speed * cosf(angs.y) * dltTime;
    if ((~impactVel) > 0.01f)
    {
        spos += impactVel * dltTime;
        impactVel *= std::exp(-3.5f * std::max(0.f, dltTime));
    }
    const float floorY = storm_metal::oceanFloorHeight(spos.x, spos.z) + 2.0f;
    if (spos.y < floorY)
    {
        spos.y = floorY;
        if (imspd < 0.f) imspd = 0.f;
        if (impactVel.y < 0.f) impactVel.y = 0.f;
    }
    auto rpos = spos;
    if (sb)
    {
        CVECTOR n;
        const auto seaY = sb->WaveXZ(spos.x, spos.z, &n);
        if (rpos.y > seaY)
            rpos.y = seaY;
    }
    if (rpos.y > shipY)
        rpos.y = shipY;
    rpos.y = std::max(rpos.y, floorY);
    // Tilt limit by depth
    if (rpos.y > -3.0f)
    {
        l = rpos.y;
        if (l > 0.0f)
            l = 0.0f;
        l = 1.0f - (3.0f + l) / 3.0f;
        angs.x *= l * l;
    }
    // Animation
    aniTime -= dltTime;
    jumpTime -= dltTime;
    // Track
    vBase += 0.2f * speed * dltTime;
    if (vBase > 1.0f)
        vBase -= 1.0f;
    // Matrix update
    mdl->mtx.BuildMatrix(angs, rpos);
    /*
    if(core.Controls->GetAsyncKeyState('Z') >= 0)
    {
      if(core.Controls->GetAsyncKeyState('X') < 0) rpos.y += 30.0f;
      mdl->mtx.BuildMatrix(angs, rpos);
    }else{
      mdl->mtx.BuildMatrix(angs, pos + CVECTOR(0.0f, 30.0f, 0.0f));
    }
    //*/
}

inline void Sharks::Shark::IslandCollision(ISLAND_BASE *, int32_t numPnt, float rad, float frc)
{
    const auto step = 2.0f * SHARK_PI / std::max(1, numPnt);
    auto vx = 0.0f;
    auto vz = 0.0f;
    for (int32_t i = 0; i < numPnt; i++)
    {
        const auto x = sinf(i * step);
        const auto z = cosf(i * step);
        const auto xp = spos.x + rad * x;
        const auto zp = spos.z + rad * z;
        const float floorY = storm_metal::oceanFloorHeight(xp, zp);
        // Only steer away from actual shallow coastlines/reefs; deep seabed height never locks open-water sharks.
        if (floorY > -4.2f)
        {
            const float weight = std::clamp((floorY + 4.2f) * 0.35f, 0.25f, 1.0f);
            vx -= x * weight;
            vz -= z * weight;
        }
    }
    const float len = vx * vx + vz * vz;
    if (len > 1.0f)
    {
        const float inv = 1.0f / sqrtf(len);
        vx *= inv;
        vz *= inv;
    }
    fforce.x += vx * frc;
    fforce.z += vz * frc;
}

void Sharks::Shark::Event(Animation *animation, int32_t index, int32_t eventID, AnimationEvent event)
{
    if (aniTime > 0.0f)
        return;
    static const auto *actStand = "stand";
    static const auto *actSwim = "Shark_Swim";
    static const auto *actJump = "Shark_Jump";
    const auto *const act = animation->Player(0).GetAction();
    const int32_t rnd = rand();
    animation->Player(0).Stop();
    if (angs.x > 0.0f && (rnd & 1) || speedUp)
    {
        animation->Player(0).SetAction(actSwim);
        aniTime = 3.0f + rand() * 3.0f / RAND_MAX;
    }
    if (storm::iEquals(act, actSwim) || (rnd & 1))
    {
        animation->Player(0).SetAction(actStand);
        aniTime = 3.0f + rand() * 3.0f / RAND_MAX;
    }
    else
    {
        if (jumpTime <= 0.0f && spos.y > -0.1f && ~(rnd & 0xf0)) //~!~
        {
            // jump out of the water
            animation->Player(0).SetAction(actJump);
            jumpTime = 60.0f + rand() * 100.0f / RAND_MAX;
            aniTime = -0.1f;
        }
        else
        {
            animation->Player(0).SetAction(actSwim);
            aniTime = 2.0f + rand() * 3.0f / RAND_MAX;
        }
    }
    animation->Player(0).Play();
}

int32_t Sharks::Shark::GenerateTrack(uint16_t *inds, Vertex *vrt, uint16_t base, SEA_BASE *sb)
{
    // get a model
    auto *mdl = static_cast<MODEL *>(core.GetEntityPointer(model));
    if (!mdl)
        return 0;
    auto k = mdl->mtx.Pos().y;
    if (k <= -1.2f)
        return 0;
    if (k > 0.0f)
        k = 0.0f;
    k = (1.2f + k) / 1.2f;
    // Fin parameters
    const auto length = 2.0f * 3.0f * k;
    const auto width = 1.0f * 1.5f * k;
    // Indexes
    Assert(sizeof(indeces) / sizeof(uint16_t) == 30);
    for (int32_t i = 0; i < 30; i++)
        inds[i] = indeces[i] + base;
    // Vertices
    const CVECTOR s(0.0f, 0.0f, 0.75f);
    vrt[0].pos = s;
    vrt[7].pos = s + CVECTOR(-width, 0.0f, -length);
    vrt[9].pos = s + CVECTOR(width, 0.0f, -length);
    vrt[8].pos = (vrt[7].pos + vrt[9].pos) * 0.5f;
    vrt[1].pos = s + (vrt[7].pos - s) * 0.333f;
    vrt[2].pos = s + (vrt[8].pos - s) * 0.333f;
    vrt[3].pos = s + (vrt[9].pos - s) * 0.333f;
    vrt[4].pos = s + (vrt[7].pos - s) * 0.666f;
    vrt[5].pos = s + (vrt[8].pos - s) * 0.666f;
    vrt[6].pos = s + (vrt[9].pos - s) * 0.666f;
    vrt[0].u = 0.5f;
    vrt[0].v = 0.0f;
    vrt[1].u = 0.0f;
    vrt[1].v = 0.333f;
    vrt[2].u = 0.5f;
    vrt[2].v = 0.333f;
    vrt[3].u = 1.0f;
    vrt[3].v = 0.333f;
    vrt[4].u = 0.0f;
    vrt[4].v = 0.666f;
    vrt[5].u = 0.5f;
    vrt[5].v = 0.666f;
    vrt[6].u = 1.0f;
    vrt[6].v = 0.666f;
    vrt[7].u = 0.0f;
    vrt[7].v = 1.0f;
    vrt[8].u = 0.5f;
    vrt[8].v = 1.0f;
    vrt[9].u = 1.0f;
    vrt[9].v = 1.0f;
    for (int32_t i = 0; i < 10; i++)
    {
        vrt[i].pos = mdl->mtx * CVECTOR(vrt[i].pos);
        vrt[i].pos.y = sb->WaveXZ(vrt[i].pos.x, vrt[i].pos.z) + 0.001f;
        vrt[i].color = 0x4fffffff;
        vrt[i].v -= vBase;
    }
    vrt[7].color = 0;
    vrt[8].color = 0;
    vrt[9].color = 0;
    return 10;
}

// ============================================================================================
// Construction, destruction
// ============================================================================================

Sharks::Sharks() : sea(0), island(0), indeces{}, vrt{}
{
    rs = nullptr;
    camPos = 0.0f;
    numShakes = 4 + (SDL_GetTicks() % 3);
    if (numShakes > kMaxSharks) numShakes = kMaxSharks;
    trackTx = -1;
    periscope.time = -1.0;
    waitPTime = -1.0f;
}

Sharks::~Sharks()
{
    core.EraseEntity(periscope.model);
    if (rs)
        rs->TextureRelease(trackTx);
}

// Initialization
bool Sharks::Init()
{
    rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    if (!rs)
        throw std::runtime_error("No service: dx9render");
    for (int32_t i = 0; i < numShakes; i++)
        if (!shark[i].Init(0.0f, 0.0f))
            return false;
    // Execution layers
    const int32_t emdl = AttributesPointer->GetAttributeAsDword("executeModels", 77);
    const int32_t rmdl = AttributesPointer->GetAttributeAsDword("realizeModels", 77);
    const int32_t eprt = AttributesPointer->GetAttributeAsDword("executeParticles", 77);
    const int32_t rprt = AttributesPointer->GetAttributeAsDword("realizeParticles", 100000);
    // Set the execution layers
    core.AddToLayer(SEA_EXECUTE, GetId(), eprt);
    core.AddToLayer(SEA_REALIZE, GetId(), rprt);
    for (int32_t i = 0; i < numShakes; i++)
    {
        core.AddToLayer(SEA_EXECUTE, shark[i].model, emdl);
        core.AddToLayer(SEA_REALIZE, shark[i].model, rmdl);
    }
    // Load the texture
    trackTx = rs->TextureCreate("Animals\\SharkTrack.tga");
    // Analyzing the possibility of creating a periscope
    auto *v = static_cast<VDATA *>(core.GetScriptVariable("Environment"));
    if (v)
    {
        auto *root = v->GetAClass();
        if (root)
        {
            const auto time = root->GetAttributeAsFloat("time");
            if (time > 9.0f && time < 20.0f)
            {
                root = root->FindAClass(root, "date");
                if (root)
                {
                    const auto year = root->GetAttributeAsFloat("year");
                    if (year >= 1633.0f)
                    {
                        const auto month = root->GetAttributeAsDword("month");
                        if (month & 1)
                        {
                            const auto day = root->GetAttributeAsDword("day");
                            if (day == 7)
                            {
                                if ((SDL_GetTicks() & 7) == 5)
                                {
                                    waitPTime = 60.0f + rand() * 500.0f / RAND_MAX;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

// Execution
void Sharks::Execute(uint32_t delta_time)
{
    CVECTOR a;
    if (delta_time & 1)
        rand();
    rs->GetCamera(camPos, a, a.x);
    const auto dltTime = std::min(delta_time * 0.001f, 0.1f);
    wildlifeTime += dltTime;
    const auto num = numShakes;
    CVECTOR anchorPos = camPos;
    // The sea
    auto *sb = static_cast<SEA_BASE *>(core.GetEntityPointer(sea));
    if (!sb)
    {
        sea = core.GetEntityId("sea");
        sb = static_cast<SEA_BASE *>(core.GetEntityPointer(sea));
        if (!sb)
            return;
    }
    auto *ib = static_cast<ISLAND_BASE *>(core.GetEntityPointer(island));
    if (!ib)
    {
        island = core.GetEntityId("island");
        ib = static_cast<ISLAND_BASE *>(core.GetEntityPointer(island));
    }

    auto &&entities = core.GetEntityIds("ship");
    for (auto ent : entities)
    {
        auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(ent));
        if (!ship)
            continue;
        auto *ch = ship->GetACharacter();
        if (ch && ch->GetAttributeAsDword("MainCharacter", 0) != 0 && ship->GetMatrix())
        {
            anchorPos = ship->GetMatrix()->Pos();
            break;
        }
    }

    // Keep sharks roaming actively in open water; relocate quietly in outer zone if > 240m away.
    for (int32_t i = 0; i < num; i++)
    {
        const float dx = shark[i].spos.x - anchorPos.x;
        const float dz = shark[i].spos.z - anchorPos.z;
        if (dx * dx + dz * dz > 240.f * 240.f)
        {
            const float r = 85.f + 55.f * (rand() * 1.f / RAND_MAX);
            const float ang = SHARK_PI * 2.f * (rand() * 1.f / RAND_MAX);
            shark[i].spos.x = anchorPos.x + cosf(ang) * r;
            shark[i].spos.z = anchorPos.z + sinf(ang) * r;
            shark[i].spos.y = std::clamp(-4.f - 18.f * (rand() * 1.f / RAND_MAX),
                storm_metal::oceanFloorHeight(shark[i].spos.x, shark[i].spos.z) + 3.0f, -2.f);
            shark[i].pos = shark[i].spos;
            shark[i].impactVel = CVECTOR(0.f);
        }
        shark[i].Reset(anchorPos.x, anchorPos.z);
    }
    // calculate the forces
    for (int32_t i = 0; i < num - 1; i++)
        for (auto j = i + 1; j < num; j++)
            shark[i].Repulsion(shark[j]);
    // take into account ships
    for (auto ent : entities)
    {
        // Object pointer
        auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(ent));
        if (!ship)
            break;
        auto *shipMtx = ship->GetMatrix();
        if (!shipMtx)
            continue;
        auto *sbShip = dynamic_cast<SHIP_BASE *>(ship);
        const CVECTOR shipVel = sbShip ? sbShip->State.vSpeed : CVECTOR(0.f);
        const auto s = ship->GetBoxsize();
        // Tell sharks about ships (and physically kick them on submarine/hull impact)
        for (int32_t i = 0; i < num; i++)
            shark[i].ShipApply(*shipMtx, s, shipVel, dltTime);
    }
    // Calculating new positions (works both with islands AND in open ocean where ib == nullptr)
    for (int32_t i = 0; i < num; i++)
        shark[i].Coordination(anchorPos.x, anchorPos.z, dltTime, sb, ib);

    // Update sparse, independently roaming fish shoals & deep manta rays (never hugging the ship).
    const int32_t kRayStart = kFishCount - 3;
    if (!fishInitialized)
    {
        fishInitialized = true;
        for (int32_t s = 0; s < kSchoolCount; ++s)
        {
            const float ang = float(s) * (SHARK_PI * 2.f / float(kSchoolCount)) + 0.55f;
            const float dist = 80.f + float(s) * 32.f;
            schools[s].center = CVECTOR(anchorPos.x + cosf(ang) * dist, -6.f - float(s) * 4.5f, anchorPos.z + sinf(ang) * dist);
            schools[s].heading = ang + 1.45f;
            schools[s].turnTimer = 6.f + float(s) * 4.f;
            schools[s].baseDepth = -5.5f - float(s) * 5.0f;
        }
        for (int32_t i = 0; i < kFishCount; ++i)
        {
            auto &f = fish[i];
            f.isRay = i >= kRayStart;
            f.school = uint8_t(f.isRay ? (i - kRayStart) : (i / 8) % kSchoolCount);
            if (f.isRay)
            {
                const float ang = float(i - kRayStart) * (SHARK_PI * 2.f / 3.f) + 1.1f;
                const float dist = 105.f + float(i - kRayStart) * 28.f;
                const float fx = anchorPos.x + cosf(ang) * dist;
                const float fz = anchorPos.z + sinf(ang) * dist;
                f.pos = CVECTOR(fx, storm_metal::oceanFloorHeight(fx, fz) + 4.0f, fz);
                f.yaw = ang + 1.57f;
                f.speed = 4.6f;
                f.length = 2.9f;
                f.depthOffset = -18.f - float(i - kRayStart) * 5.f;
            }
            else
            {
                const auto &sc = schools[f.school];
                const float spreadAng = float(i % 8) * (SHARK_PI * 2.f / 8.f);
                const float spreadR = 6.f + float((i * 5) % 9) * 1.4f;
                f.pos = CVECTOR(sc.center.x + cosf(spreadAng) * spreadR,
                                sc.baseDepth - float(i % 4) * 1.4f,
                                sc.center.z + sinf(spreadAng) * spreadR);
                f.yaw = sc.heading;
                f.speed = 3.2f + float(i % 4) * 0.45f;
                f.length = 0.55f + float(i % 4) * 0.16f;
                f.depthOffset = sc.baseDepth - float(i % 5) * 1.2f;
            }
            f.phase = float(i) * 1.15f;
            f.spawnFade = 1.f;
        }
    }
    for (int32_t s = 0; s < kSchoolCount; ++s)
    {
        auto &sc = schools[s];
        sc.turnTimer -= dltTime;
        if (sc.turnTimer <= 0.f)
        {
            sc.turnTimer = 9.f + float((s * 37 + SDL_GetTicks()) % 11);
            sc.heading += ((SDL_GetTicks() + s * 17) & 1 ? 0.65f : -0.65f);
        }
        const float stepX = sinf(sc.heading) * 2.6f * dltTime;
        const float stepZ = cosf(sc.heading) * 2.6f * dltTime;
        sc.center.x += stepX;
        sc.center.z += stepZ;
        // Turn gently away from shallow coastline shelves
        if (storm_metal::oceanFloorHeight(sc.center.x, sc.center.z) > -5.5f)
            sc.heading += 1.6f * dltTime;
        const float sdx = sc.center.x - anchorPos.x;
        const float sdz = sc.center.z - anchorPos.z;
        if (sdx * sdx + sdz * sdz > 235.f * 235.f)
        {
            const float ang = SHARK_PI * 2.f * (float((s * 97 + SDL_GetTicks() / 13) % 360) / 360.f);
            const float r = 175.f + 35.f * float((s * 29 + SDL_GetTicks()) % 100) * 0.01f;
            sc.center.x = anchorPos.x + cosf(ang) * r;
            sc.center.z = anchorPos.z + sinf(ang) * r;
            sc.heading = atan2f(anchorPos.x - sc.center.x, anchorPos.z - sc.center.z) + 0.85f;
        }
    }
    for (int32_t i = 0; i < kFishCount; ++i)
    {
        auto &f = fish[i];
        const float dxA = f.pos.x - anchorPos.x;
        const float dzA = f.pos.z - anchorPos.z;
        if (dxA * dxA + dzA * dzA > 245.f * 245.f)
        {
            if (!f.isRay)
            {
                const auto &sc = schools[f.school];
                const float sdx = sc.center.x - anchorPos.x;
                const float sdz = sc.center.z - anchorPos.z;
                const float sd2 = sdx * sdx + sdz * sdz;
                const float spreadAng = float(i % 8) * (SHARK_PI * 2.f / 8.f);
                const float spreadR = 7.f + float(i % 6) * 1.8f;
                if (sd2 >= 165.f * 165.f && sd2 <= 225.f * 225.f)
                {
                    f.pos.x = sc.center.x + cosf(spreadAng) * spreadR;
                    f.pos.z = sc.center.z + sinf(spreadAng) * spreadR;
                }
                else
                {
                    const float ang = SHARK_PI * 2.f * (float((i * 73 + SDL_GetTicks() / 17) % 360) / 360.f);
                    const float r = 180.f + float(i % 8) * 4.5f;
                    f.pos.x = anchorPos.x + cosf(ang) * r;
                    f.pos.z = anchorPos.z + sinf(ang) * r;
                }
            }
            else
            {
                const float ang = SHARK_PI * 2.f * (float((i * 113 + SDL_GetTicks() / 19) % 360) / 360.f);
                const float r = 185.f + float(i - kRayStart) * 10.f;
                f.pos.x = anchorPos.x + cosf(ang) * r;
                f.pos.z = anchorPos.z + sinf(ang) * r;
            }
            f.pos.y = std::clamp(f.depthOffset, storm_metal::oceanFloorHeight(f.pos.x, f.pos.z) + 1.8f, -2.f);
            f.spawnFade = 0.f;
        }
        f.spawnFade = std::min(1.f, f.spawnFade + dltTime * 0.25f);
        CVECTOR cruiseDir(sinf(f.yaw), 0.f, cosf(f.yaw));
        float targetY = f.depthOffset;
        if (f.isRay)
        {
            const float loopAng = wildlifeTime * 0.045f + float(i - kRayStart) * 2.094f;
            const float orbitR = 95.f + float(i - kRayStart) * 20.f;
            const CVECTOR trackPos(anchorPos.x + cosf(loopAng) * orbitR, 0.f, anchorPos.z + sinf(loopAng) * orbitR);
            const CVECTOR tangent(-sinf(loopAng), 0.f, cosf(loopAng));
            CVECTOR toTrack = trackPos - f.pos;
            toTrack.y = 0.f;
            cruiseDir = tangent + toTrack * 0.045f;
            targetY = storm_metal::oceanFloorHeight(f.pos.x, f.pos.z) + 3.8f + float(i - kRayStart) * 1.5f;
        }
        else
        {
            const auto &sc = schools[f.school];
            const float slotAng = float(i % 8) * (SHARK_PI * 2.f / 8.f) + f.phase * 0.15f;
            const float slotR = 6.5f + float(i % 4) * 2.4f;
            const CVECTOR slotPos(sc.center.x + cosf(slotAng) * slotR, 0.f, sc.center.z + sinf(slotAng) * slotR);
            CVECTOR toSlot = slotPos - f.pos;
            toSlot.y = 0.f;
            // Lead with steady school heading and softly blend slot correction so fish never flip 180 deg at goal.
            cruiseDir = CVECTOR(sinf(sc.heading), 0.f, cosf(sc.heading)) * 1.15f + toSlot * 0.085f;
            targetY = std::max(storm_metal::oceanFloorHeight(f.pos.x, f.pos.z) + 2.0f,
                               f.depthOffset + sinf(wildlifeTime * 0.32f + f.phase) * 0.9f);
        }
        // Avoid ships/submarines smoothly
        float boost = 1.f;
        for (auto ent : entities)
        {
            auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(ent));
            if (!ship || !ship->GetMatrix()) continue;
            const CVECTOR sp = ship->GetMatrix()->Pos();
            CVECTOR away = f.pos - sp;
            away.y = 0.f;
            const float d2 = ~away;
            const float clearR = std::max(ship->GetBoxsize().z * .75f, 18.f);
            if (d2 < clearR * clearR && d2 > .01f)
            {
                const float inv = 1.f / std::sqrt(d2);
                cruiseDir += away * (inv * 2.5f);
                boost = 1.45f;
            }
        }
        const float cLen = std::sqrt(cruiseDir.x * cruiseDir.x + cruiseDir.z * cruiseDir.z);
        const float steerYaw = cLen > 1e-4f ? atan2f(cruiseDir.x, cruiseDir.z) : f.yaw;
        const float maxTurnRate = (f.isRay ? 0.65f : 1.35f) * dltTime;
        const float yawDiff = std::remainder(steerYaw - f.yaw, 6.2831853f);
        f.yaw += std::clamp(yawDiff * std::min(1.f, dltTime * 3.0f), -maxTurnRate, maxTurnRate);
        const float swimSpd = f.speed * boost;
        const float waveCeil = sb->WaveXZ(f.pos.x, f.pos.z) - (f.isRay ? 2.8f : 1.4f);
        const float floorMin = storm_metal::oceanFloorHeight(f.pos.x, f.pos.z) + (f.isRay ? 2.2f : 1.6f);
        targetY = std::clamp(targetY, floorMin, std::max(floorMin, waveCeil));
        const float targetVy = std::clamp((targetY - f.pos.y) * 1.4f, -1.8f, 1.8f);
        const float vyBlend = 1.f - std::exp(-3.0f * dltTime);
        f.vel.x = sinf(f.yaw) * swimSpd;
        f.vel.z = cosf(f.yaw) * swimSpd;
        f.vel.y += (targetVy - f.vel.y) * vyBlend;
        f.pos += f.vel * dltTime;
        f.pos.y = std::clamp(f.pos.y, floorMin, std::max(floorMin, waveCeil));
        const float targetPitch = std::clamp(-f.vel.y * 0.10f, -0.35f, 0.35f);
        f.pitch += (targetPitch - f.pitch) * vyBlend;
    }
    // Processing the periscope
    if (!ib)
    {
        if (periscope.time >= 0.0f)
        {
            periscope.time -= dltTime;
            if (periscope.time < 10.0f)
            {
                periscope.pos.y -= dltTime;
            }
            else
            {
                periscope.pos.y += 2.0f * dltTime;
                if (periscope.pos.y > 0.0f)
                    periscope.pos.y = 0.0f;
            }
            auto *mdl = static_cast<MODEL *>(core.GetEntityPointer(periscope.model));
            if (mdl)
            {
                mdl->mtx.BuildMatrix(CVECTOR(0.0f, periscope.ay, 0.0f), periscope.pos + CVECTOR(0.0f, 1.0f, 0.0f));
                periscope.pos.x += mdl->mtx.Vz().x * dltTime * 5.0f;
                periscope.pos.z += mdl->mtx.Vz().z * dltTime * 5.0f;
            }
            if (periscope.time < 0.0f)
            {
                periscope.time = -1.0f;
                core.EraseEntity(periscope.model);
            }
        }
        else
        {
            if (waitPTime > 0.0f)
            {
                waitPTime -= dltTime;
                if (waitPTime <= 0.0f)
                {
                    periscope.pos = 0.0f;
                    periscope.ay = rand() * (6.14f / RAND_MAX);
                    if (LoadPeriscopeModel())
                    {
                        periscope.time = 30.0f + rand() * (20.0f / RAND_MAX);
                        CVECTOR dummy;
                        rs->GetCamera(periscope.pos, dummy, periscope.pos.y);
                    }
                    periscope.pos.y = -10.0f;
                    waitPTime = -1.0f;
                }
            }
        }
    }
}

bool Sharks::LoadPeriscopeModel()
{
    if (!(periscope.model = core.CreateEntity("modelr")))
        return false;
    auto *gs = static_cast<VGEOMETRY *>(core.GetService("geometry"));
    if (!gs)
        return false;
    gs->SetTexturePath("Animals\\");
    if (!core.Send_Message(periscope.model, "ls", MSG_MODEL_LOAD_GEO, "Animals\\periscope"))
    {
        gs->SetTexturePath("");
        core.EraseEntity(periscope.model);
        return false;
    }
    gs->SetTexturePath("");
    auto *mdl = static_cast<MODEL *>(core.GetEntityPointer(periscope.model));
    if (!mdl)
    {
        core.EraseEntity(periscope.model);
        return false;
    }
    core.AddToLayer(SEA_REALIZE, periscope.model, 10);
    return true;
}

void Sharks::Realize(uint32_t delta_time)
{
    auto *sb = static_cast<SEA_BASE *>(core.GetEntityPointer(sea));
    if (!sb)
        return;
    int32_t num = 0;
    for (int32_t i = 0; i < numShakes; i++)
    {
        num += shark[i].GenerateTrack(indeces + num * 3, vrt + num, static_cast<uint16_t>(num), sb);
    }
    if (num)
    {
        rs->TextureSet(0, trackTx);
        rs->SetTransform(storm_render::TransformWorld, CMatrix());
        rs->SetFVF(storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1);
        rs->DrawIndexedPrimitiveUP(storm_render::PrimitiveTriangleList, 0, num, num, indeces, storm_render::IndexFormat::UInt16, vrt, sizeof(Vertex),
                                   "SharkTrack");
    }

    if (fishInitialized)
    {
        static thread_local std::vector<FishVertex> fishVerts;
        fishVerts.clear();
        fishVerts.reserve(kFishCount * 24);

        // Match Shark.gm scene lighting: sample active directional sunlight + scene ambient color.
        uint32_t ambRaw = 0x40404040u;
        rs->GetRenderState(storm_render::RenderAmbient, &ambRaw);
        float ambR = float((ambRaw >> 16) & 0xff) / 255.f;
        float ambG = float((ambRaw >> 8) & 0xff) / 255.f;
        float ambB = float(ambRaw & 0xff) / 255.f;
        CVECTOR sunDir(0.3f, -0.85f, 0.4f);
        float sunR = 0.65f, sunG = 0.65f, sunB = 0.60f;
        for (uint32_t li = 0; li < 4; ++li)
        {
            BOOL enabled = false;
            storm_render::Light lt{};
            if (rs->GetLightEnable(li, &enabled) && enabled && rs->GetLight(li, &lt) &&
                lt.Type == storm_render::LightKind::Directional)
            {
                const CVECTOR d(lt.Direction.x, lt.Direction.y, lt.Direction.z);
                if ((~d) > 1e-4f) sunDir = !d;
                sunR = std::max(0.f, lt.Diffuse.r);
                sunG = std::max(0.f, lt.Diffuse.g);
                sunB = std::max(0.f, lt.Diffuse.b);
                break;
            }
        }
        uint32_t activeAlpha = 0xff000000u;
        const auto shadeTri = [&](const CVECTOR &p0, const CVECTOR &p1, const CVECTOR &p2, uint32_t baseCol, bool doubleSided = false) {
            CVECTOR n = (p1 - p0) ^ (p2 - p0);
            const float nLen = std::sqrt(~n);
            if (nLen > 1e-5f) n *= 1.f / nLen;
            else n = CVECTOR(0.f, 1.f, 0.f);
            float ndotl = -(n | sunDir);
            if (doubleSided) ndotl = std::abs(ndotl);
            const float diff = std::clamp(ndotl, 0.f, 1.f);
            const float sky = 0.5f + 0.5f * std::clamp(n.y, -1.f, 1.f);
            const float lr = std::clamp(ambR * (0.75f + 0.25f * sky) + sunR * diff, 0.05f, 1.25f);
            const float lg = std::clamp(ambG * (0.75f + 0.25f * sky) + sunG * diff, 0.05f, 1.25f);
            const float lb = std::clamp(ambB * (0.75f + 0.25f * sky) + sunB * diff, 0.05f, 1.25f);
            const uint32_t r = std::min(255u, uint32_t(((baseCol >> 16) & 0xff) * lr));
            const uint32_t g = std::min(255u, uint32_t(((baseCol >> 8) & 0xff) * lg));
            const uint32_t b = std::min(255u, uint32_t((baseCol & 0xff) * lb));
            const uint32_t col = activeAlpha | (r << 16) | (g << 8) | b;
            fishVerts.push_back({p0, col});
            fishVerts.push_back({p1, col});
            fishVerts.push_back({p2, col});
        };

        // Muted pelagic palette matching Shark.gm skin contrast (no unlit neon pop)
        static const uint32_t palette[4] = {0xff4a585eu, 0xff3f5258u, 0xff525d56u, 0xff586268u};
        for (int32_t i = 0; i < kFishCount; ++i)
        {
            const auto &f = fish[i];
            const float camDx = f.pos.x - camPos.x;
            const float camDz = f.pos.z - camPos.z;
            const float distSq = camDx * camDx + camDz * camDz;
            if (distSq > 195.f * 195.f || f.spawnFade <= 0.02f)
                continue;
            const float dist = std::sqrt(distSq);
            const float distFade = std::clamp((195.f - dist) / 35.f, 0.f, 1.f);
            const float fade = f.spawnFade * distFade;
            if (fade <= 0.02f)
                continue;
            activeAlpha = uint32_t(fade * 255.f) << 24;
            const float L = f.length;
            const float cp = cosf(f.pitch), sp = sinf(f.pitch);
            const float cy = cosf(f.yaw), sy = sinf(f.yaw);
            const CVECTOR fwd(sy * cp, -sp, cy * cp);
            const CVECTOR right(cy, 0.f, -sy);
            const CVECTOR up = fwd ^ right;
            const float wag = sinf(wildlifeTime * (f.isRay ? 2.4f : 4.8f) + f.phase) * L * (f.isRay ? 0.14f : 0.12f);
            if (f.isRay)
            {
                const float span = L * 1.15f;
                const CVECTOR nose = f.pos + fwd * (L * 0.55f);
                const CVECTOR tail = f.pos - fwd * (L * 0.95f) + right * (wag * 0.45f);
                const CVECTOR mid = f.pos + fwd * (L * 0.05f);
                const CVECTOR dorsal = mid + up * (L * 0.14f);
                const CVECTOR lWing = f.pos - fwd * (L * 0.1f) - right * span + up * wag;
                const CVECTOR rWing = f.pos - fwd * (L * 0.1f) + right * span + up * wag;
                const uint32_t topCol = 0xff2b373eu, bellyCol = 0xff6e7a80u;
                shadeTri(nose, dorsal, lWing, topCol, true);
                shadeTri(nose, rWing, dorsal, topCol, true);
                shadeTri(dorsal, tail, lWing, bellyCol, true);
                shadeTri(dorsal, rWing, tail, bellyCol, true);
            }
            else
            {
                const float w = L * 0.22f, h = L * 0.26f;
                const CVECTOR nose = f.pos + fwd * (L * 0.52f);
                const CVECTOR base = f.pos - fwd * (L * 0.35f) + right * (wag * 0.5f);
                const CVECTOR tipTop = f.pos - fwd * (L * 0.72f) + right * wag + up * (h * 0.95f);
                const CVECTOR tipBot = f.pos - fwd * (L * 0.72f) + right * wag - up * (h * 0.75f);
                const CVECTOR top = f.pos + up * h, bot = f.pos - up * (h * 0.7f);
                const CVECTOR lft = f.pos - right * w, rgt = f.pos + right * w;
                const uint32_t mainCol = palette[f.school % 4];
                const uint32_t bellyCol = 0xff7c878du;
                shadeTri(nose, lft, top, mainCol);
                shadeTri(nose, top, rgt, mainCol);
                shadeTri(nose, rgt, bot, bellyCol);
                shadeTri(nose, bot, lft, bellyCol);
                shadeTri(top, base, rgt, mainCol);
                shadeTri(top, lft, base, mainCol);
                shadeTri(bot, rgt, base, bellyCol);
                shadeTri(bot, base, lft, bellyCol);
                shadeTri(base, tipTop, tipBot, mainCol, true);
            }
        }
        if (!fishVerts.empty())
        {
            struct State { storm_render::RenderStateField field; uint32_t value, previous; };
            State states[] = {
                {storm_render::RenderLighting, 0, 0},
                {storm_render::RenderAlphaTest, 0, 0},
                {storm_render::RenderBlend, 1, 0},
                {storm_render::RenderSourceBlend, storm_render::BlendSourceAlpha, 0},
                {storm_render::RenderDestinationBlend, storm_render::BlendInverseSourceAlpha, 0},
                {storm_render::RenderCullMode, storm_render::CullNone, 0},
                {storm_render::RenderDepthTest, storm_render::DepthEnabled, 0},
                {storm_render::RenderDepthCompare, storm_render::CompareLessEqual, 0},
                {storm_render::RenderDepthWrite, 1, 0}
            };
            struct StageState { unsigned stage; storm_render::StageField field; uint32_t value, previous; };
            StageState stages[] = {
                {0, storm_render::StageColorOp, storm_render::TextureOpSelectArg1, 0},
                {0, storm_render::StageColorArg1, storm_render::textureArg::diffuse, 0},
                {0, storm_render::StageAlphaOp, storm_render::TextureOpSelectArg1, 0},
                {0, storm_render::StageAlphaArg1, storm_render::textureArg::diffuse, 0},
                {0, storm_render::StageResultArg, storm_render::textureArg::current, 0},
                {1, storm_render::StageColorOp, storm_render::TextureOpDisable, 0},
                {1, storm_render::StageAlphaOp, storm_render::TextureOpDisable, 0}
            };
            rs->SetTransform(storm_render::TransformWorld, CMatrix());
            for (auto &s : states) { rs->GetRenderState(s.field, &s.previous); rs->SetRenderState(s.field, s.value); }
            for (auto &s : stages) { rs->GetTextureStageState(s.stage, s.field, &s.previous); rs->SetTextureStageState(s.stage, s.field, s.value); }
            rs->DrawPrimitiveUP(storm_render::PrimitiveTriangleList,
                storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse,
                uint32_t(fishVerts.size() / 3), fishVerts.data(), sizeof(FishVertex), nullptr);
            for (const auto &s : stages) rs->SetTextureStageState(s.stage, s.field, s.previous);
            for (const auto &s : states) rs->SetRenderState(s.field, s.previous);
        }
    }

    /*
    ISLAND_BASE * ib = (ISLAND_BASE *)core.GetEntityPointer(island);
    if(!ib) return;
    float maxRad = 0.0f;
    int32_t s = 30;
    for(int32_t i = 0; i < numShakes; i++)
    {
      float r = sqrtf(~(shark[i].spos - shark[i].pos));
      if(r > maxRad) maxRad = r;
      if(ib)
      {
        float h = -1000.0f;
        ib->GetDepth(shark[i].spos.x, shark[i].spos.z, &h);
        rs->Print(10, s, "Height = %f", h);
        s += 20;
      }
    }
    rs->Print(10, 10, "MaxRad = %f", maxRad);
    */
}
