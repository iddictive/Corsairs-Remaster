#include "seafoam.h"
#include "shared/messages.h"
#include "shared/sea_ai/script_defines.h"
#include "island_base.h"

#include "entity.h"
#include "core.h"
#include "math_inlines.h"
#include "string_compare.hpp"

#ifdef STORM_METAL_RENDERER_CONSUMERS
#include "ship_deck_catalog.hpp"
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
#include "weather_base.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
extern "C" void StormMetalDrawBillboards(void *device, const RS_RECT *rects, uint32_t count,
                                         const char *technique, uint32_t atlasX, uint32_t atlasY,
                                         float scaleX, float scaleY);
#endif

CREATE_CLASS(SEAFOAM)

// entid_t arrowModel;

#define U_SPEED_K 24e-4f
#define V_SPEED_K 10e-5f
#define START_FADE_SPEED 5.f

//--------------------------------------------------------------------
SEAFOAM::SEAFOAM()
    : seaID(0), sea(nullptr), shipsCount(0), carcassTexture(0), isStorm(false), soundService(nullptr)
{
    psIni = nullptr;
    renderer = nullptr;
}

//--------------------------------------------------------------------
SEAFOAM::~SEAFOAM()
{
    // GUARD(SEAFOAM::~SEAFOAM)

    ReleaseShipFoam();
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (renderer && rippleTexture >= 0) renderer->TextureRelease(rippleTexture);
    for (int texture : bowTextures)
        if (renderer && texture >= 0) renderer->TextureRelease(texture);
#endif
    ResetTsunamiShore();
    if (renderer && (carcassTexture >= 0))
        renderer->TextureRelease(carcassTexture);
    // UNGUARD
}

//--------------------------------------------------------------------
bool SEAFOAM::Init()
{
    // GUARD(SEAFOAM::Init)

    /*if (core.IsNetActive())
    {
      NetFindClass(false, &seaID, "NetSea");
      sea = (SEA_BASE*) core.GetEntityPointer(seaID);
    }
    else*/
    {
        seaID = core.GetEntityId("sea");
        sea = static_cast<SEA_BASE *>(core.GetEntityPointer(seaID));
    }

    renderer = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    soundService = static_cast<VSoundService *>(core.GetService("SoundService"));

    psIni = fio->OpenIniFile("resource\\ini\\particles.ini");

#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (sea) rippleTexture = renderer->TextureCreate("ring.tga");
    const char *effects = std::getenv("STORM_METAL_MODERN_EFFECTS");
    if (effects && std::strcmp(effects, "1") == 0)
    {
        // Reuse the shipped alpha water face and detached droplet textures.
        bowTextures[0] = renderer->TextureCreate("water1.tga");
        bowTextures[1] = renderer->TextureCreate("Sparcle2.tga");
        modernBowSpray = bowTextures[0] >= 0 && bowTextures[1] >= 0;
    }
#endif
    InitializeShipFoam();

    // core.CreateEntity(&arrowModel,"MODELR");
    // core.Send_Message(arrowModel,"ls",MSG_MODEL_LOAD_GEO, "fish01");

    carcassTexture = renderer->TextureCreate("seafoam_2.tga");
    return true;
    // UNGUARD
}

//--------------------------------------------------------------------
void SEAFOAM::InitializeShipFoam()
{
    auto &&entities = core.GetEntityIds("ship");
    for (auto ent : entities)
    {
        AddShip(ent);
    }
}

void SEAFOAM::AddShip(entid_t pShipEID)
{
    for (int ship = 0; ship < shipsCount; ++ship)
        if (shipFoamInfo[ship].shipID == pShipEID) return;
    if (shipsCount >= MAX_SHIPS)
        return;

    auto *ship = static_cast<SHIP_BASE *>(core.GetEntityPointer(pShipEID));
    if (!ship || !ship->GetModel() || !ship->GetModel()->GetNode(0) || !ship->GetModel()->GetNode(0)->geo)
        return;

    auto *foamInfo = &shipFoamInfo[shipsCount++];

    foamInfo->shipID = pShipEID;
    foamInfo->ship = ship;
    foamInfo->shipModel = foamInfo->ship->GetModel();
    foamInfo->shipModel->GetNode(0)->geo->GetInfo(foamInfo->hullInfo);
    foamInfo->enabled = true;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    foamInfo->bowSpray.rng = uint32_t(pShipEID) * 2654435761u + 7u;
    if (!modernBowSpray)
#endif
    {
        foamInfo->frontEmitter[0] = new SEAFOAM_PS();
        foamInfo->frontEmitter[0]->Init(psIni.get(), "seafoam");
        foamInfo->frontEmitter[1] = new SEAFOAM_PS();
        foamInfo->frontEmitter[1]->Init(psIni.get(), "seafoam2");
    }
    foamInfo->frontEmitter[2] = new SEAFOAM_PS();
    foamInfo->frontEmitter[2]->Init(psIni.get(), "seafoam_front");

    CreateTracePoints(foamInfo);
#ifdef STORM_METAL_RENDERER_CONSUMERS
    const char *rootName=foamInfo->shipModel->GetNode(0)->GetName();
    foamInfo->deckSurface=storm_metal::shipDeckSurfaceEnabled() && rootName &&
        !storm_metal::shipDeckTextureForModel(rootName).empty();
    // Unknown hull atlases stay on their authored material, but a crewman
    // standing on one still has a real roof/exposure query.
    if (storm_metal::shipDeckSurfaceEnabled() && rootName) TraceDeckWetness(*foamInfo);
    ship->SetDeckWetPatches(foamInfo->deckWetPatches);
#endif
    const auto wideK = sqrtf(foamInfo->hullInfo.boxsize.y / 17.f);
    foamInfo->carcass[0] = new TCarcass(TRACE_STEPS_Z, MEASURE_POINTS, renderer, true);
    foamInfo->carcass[0]->Initialize();
    foamInfo->carcass[0]->InitCircleMeasure(wideK * 1.4f, wideK * -1.f, .55f);

    foamInfo->carcass[1] = new TCarcass(TRACE_STEPS_Z, MEASURE_POINTS, renderer, false);
    foamInfo->carcass[1]->Initialize();
    foamInfo->carcass[1]->InitCircleMeasure(wideK * 1.4f, wideK * 1.f, .55f);

    foamInfo->firstSoundPlay = true;
    foamInfo->doSplash = false;
    foamInfo->sound = 0;
    foamInfo->previousBowY = 0.f;
    foamInfo->previousBowValid = false;
    foamInfo->tsunamiSerial = 0;
    foamInfo->whirlpoolSerial = 0;
    foamInfo->emergenceGeneration = 0;
    foamInfo->emergenceSplashOwned = false;
    foamInfo->waterImpactGeneration = 0;
    foamInfo->waterImpactOwned = false;
}

//--------------------------------------------------------------------
void SEAFOAM::ReleaseShipFoam()
{
    for (auto ship = 0; ship < shipsCount; ship++) ReleaseShipFoam(shipFoamInfo[ship]);
    shipsCount = 0;
}

void SEAFOAM::ReleaseShipFoam(tShipFoamInfo &foam)
{
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (foam.ship && core.GetEntityPointer(foam.shipID) == foam.ship) {
        foam.ship->SetDeckWetPatches({});
        foam.ship->DeckRain() = {};
    }
#endif
    foam.carcass[0]->Uninitialize();
    delete foam.carcass[0];
    foam.carcass[1]->Uninitialize();
    delete foam.carcass[1];
    for (auto *emitter : foam.frontEmitter) delete emitter;
    foam = {};
}

void SEAFOAM::RemoveShip(entid_t shipID)
{
    for (int ship = 0; ship < shipsCount; ++ship)
        if (shipFoamInfo[ship].shipID == shipID)
        {
            ReleaseShipFoam(shipFoamInfo[ship]);
            --shipsCount;
            if (ship != shipsCount) shipFoamInfo[ship] = std::move(shipFoamInfo[shipsCount]);
            shipFoamInfo[shipsCount] = {};
            return;
        }
}

//--------------------------------------------------------------------
void SEAFOAM::CreateTracePoints(tShipFoamInfo *_shipFoamInfo)
{
    const auto yStep = 0.9f * _shipFoamInfo->hullInfo.boxsize.y / (TRACE_STEPS_Y - 1);
    const auto zStep = .15f * _shipFoamInfo->hullInfo.boxsize.z / TRACE_STEPS_Z;
    float curY, curZ;
    GEOS::VERTEX startSrcV, startDestV{};
    float startZ[TRACE_STEPS_Y];

    // <find_startZ>
    curY = _shipFoamInfo->hullInfo.boxcenter.y + (_shipFoamInfo->hullInfo.boxsize.y / 2.0f);

    startSrcV.x = _shipFoamInfo->hullInfo.boxcenter.x;
    startSrcV.z = _shipFoamInfo->hullInfo.boxcenter.z + _shipFoamInfo->hullInfo.boxsize.z / 2.0f;

    startDestV.x = _shipFoamInfo->hullInfo.boxcenter.x;
    startDestV.z = _shipFoamInfo->hullInfo.boxcenter.z - _shipFoamInfo->hullInfo.boxsize.z / 2.0f;
    int y;
    for (y = 0; y < TRACE_STEPS_Y; y++, curY -= yStep)
    {
        startSrcV.y = curY;
        startDestV.y = curY;
        const auto d = _shipFoamInfo->shipModel->GetNode(0)->geo->Trace(startSrcV, startDestV);
        if (d <= 1.0f)
        {
            startZ[y] = d * _shipFoamInfo->hullInfo.boxsize.z
                /*(startSrcV.z - 2.0f * _shipFoamInfo->hullInfo.boxcenter.z) + _shipFoamInfo->hullInfo.boxcenter.z*/;
            if (startZ[y] > (_shipFoamInfo->hullInfo.boxsize.z / 4.0f))
                startZ[y] = 0.0f;
        }
        else
            startZ[y] = 0.0f;
    }

    // <trace_from_sides>
    const auto halfZ = (_shipFoamInfo->hullInfo.boxsize.z / 2.0f);
    curZ = _shipFoamInfo->hullInfo.boxcenter.z + halfZ;
    for (auto z = 0; z < TRACE_STEPS_Z;
         z++, curZ -= zStep * (1 + 8 * sinf(PId2 * (_shipFoamInfo->hullInfo.boxcenter.z + halfZ - curZ) / halfZ)))
    {
        curY = _shipFoamInfo->hullInfo.boxcenter.y + (_shipFoamInfo->hullInfo.boxsize.y / 2.0f);
        CVECTOR meanPointSum(0.0f, 0.0f, 0.0f);
        auto meanCount = 0;
        auto firstEnabledY = 0;
        float deltaZ;
        auto kSum = 0.0f;

        for (y = 0; y < TRACE_STEPS_Y; y++, curY -= yStep)
        {
            deltaZ = startZ[y];
            const CVECTOR srcLeft(_shipFoamInfo->hullInfo.boxcenter.x - _shipFoamInfo->hullInfo.boxsize.x / 2.0f, curY,
                                  curZ - deltaZ);
            const CVECTOR srcRight(_shipFoamInfo->hullInfo.boxcenter.x + _shipFoamInfo->hullInfo.boxsize.x / 2.0f, curY,
                                   curZ - deltaZ);
            const CVECTOR dst(_shipFoamInfo->hullInfo.boxcenter.x, curY, curZ - deltaZ);
            GEOS::VERTEX srcLeftV, srcRightV, dstV;
            srcLeftV.x = srcLeft.x;
            srcLeftV.y = srcLeft.y;
            srcLeftV.z = srcLeft.z;
            srcRightV.x = srcRight.x;
            srcRightV.y = srcRight.y;
            srcRightV.z = srcRight.z;
            dstV.x = dst.x;
            dstV.y = dst.y;
            dstV.z = dst.z;

            _shipFoamInfo->hull[0][z].center[y].y = curY;
            _shipFoamInfo->hull[0][z].center[y].z = curZ - deltaZ;
            _shipFoamInfo->hull[1][z].center[y].y = curY;
            _shipFoamInfo->hull[1][z].center[y].z = curZ - deltaZ;
            // <from_left>
            auto d = _shipFoamInfo->shipModel->GetNode(0)->geo->Trace(srcLeftV, dstV);
            if (d > 1.0f)
                _shipFoamInfo->hull[0][z].center[y].x = _shipFoamInfo->hullInfo.boxcenter.x;
            else
                _shipFoamInfo->hull[0][z].center[y].x = -0.0f +
                                                        (1.0f - d) * (srcLeft.x - _shipFoamInfo->hullInfo.boxcenter.x) +
                                                        _shipFoamInfo->hullInfo.boxcenter.x;

            // <from_right>
            d = _shipFoamInfo->shipModel->GetNode(0)->geo->Trace(srcRightV, dstV);
            if (d > 1.0f)
                _shipFoamInfo->hull[1][z].center[y].x = _shipFoamInfo->hullInfo.boxcenter.x;
            else
                _shipFoamInfo->hull[1][z].center[y].x =
                    0.0f + (1.0f - d) * (srcRight.x - _shipFoamInfo->hullInfo.boxcenter.x) +
                    _shipFoamInfo->hullInfo.boxcenter.x;
        }
    }
}

//--------------------------------------------------------------------
void SEAFOAM::InterpolateLeftParticle(tShipFoamInfo &_shipFoamInfo, int z, uint32_t dTime)
{
    CVECTOR testPoint{};
    float seaY, interpK;
    int curY;
    CVECTOR lowPoint, highPoint, lastTestPoint;
    int testY, lastTestY;
    float lowSeaY, highSeaY;

    lowPoint = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.hull[0][z].center[TRACE_STEPS_Y - 1]);
    highPoint = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.hull[0][z].center[0]);
    lowSeaY = sea->WaveXZ(lowPoint.x, lowPoint.z);
    highSeaY = sea->WaveXZ(highPoint.x, highPoint.z);

    if ((lowSeaY > lowPoint.y) && (highSeaY > highPoint.y))
    {
        // above sea
        _shipFoamInfo.levelStarts[0][z] = _shipFoamInfo.hull[0][z].center[0];
        CVECTOR tempVector{};
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(highPoint.x, (lowSeaY + highSeaY) * 0.5f, highPoint.z),
                                              tempVector);
        _shipFoamInfo.levelStarts[0][z].y = tempVector.y;
        return;
    }

    if ((lowSeaY < lowPoint.y) && (highSeaY < highPoint.y))
    {
        // under sea
        _shipFoamInfo.levelStarts[0][z] = _shipFoamInfo.hull[0][z].center[TRACE_STEPS_Y - 1];
        CVECTOR tempVector{};
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(lowPoint.x, (lowSeaY + highSeaY) * 0.5f, lowPoint.z), tempVector);
        _shipFoamInfo.levelStarts[0][z].y = tempVector.y;
        return;
    }

    curY = 0;
    testPoint = _shipFoamInfo.hull[0][z].center[curY];
    lastTestPoint = testPoint;
    testY = curY;
    lastTestY = testY;

    seaY = /*__max(lowSeaY, highSeaY)*/ (lowSeaY + highSeaY) / 2.0f;
    for (curY = 0; curY < TRACE_STEPS_Y; ++curY)
    {
        testPoint = _shipFoamInfo.shipModel->mtx * _shipFoamInfo.hull[0][z].center[curY];

        if (testPoint.y < seaY)
            break;
        lastTestPoint = testPoint;
        lastTestY = testY;
        testY = curY;
    }

    if (curY == 0)
    {
        // The averaged wave can already cross above the first station.
        // Use the same upper-end projection as the fully covered case.
        CVECTOR upper{};
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(testPoint.x, seaY, testPoint.z), upper);
        _shipFoamInfo.levelStarts[0][z] = _shipFoamInfo.hull[0][z].center[0];
        _shipFoamInfo.levelStarts[0][z].y = upper.y;
    }
    else if (curY < TRACE_STEPS_Y)
    {
        // successful search
        interpK = (seaY - lastTestPoint.y) / (testPoint.y - lastTestPoint.y);
        testPoint = _shipFoamInfo.hull[0][z].center[curY];
        lastTestPoint = _shipFoamInfo.hull[0][z].center[curY - 1];
        _shipFoamInfo.levelStarts[0][z] = lastTestPoint + interpK * (testPoint - lastTestPoint);
        // interpK*(testPoint - lastTestPoint);
    }
    else
    {
        _shipFoamInfo.levelStarts[0][z] = _shipFoamInfo.hull[0][z].center[TRACE_STEPS_Y - 1];
    }
}

//--------------------------------------------------------------------
void SEAFOAM::InterpolateRightParticle(tShipFoamInfo &_shipFoamInfo, int z, uint32_t dTime)
{
    float interpK;
    CVECTOR lowPoint, highPoint;
    float lowSeaY, highSeaY;

    lowPoint = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.hull[1][z].center[TRACE_STEPS_Y - 1]);
    highPoint = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.hull[1][z].center[0]);
    lowSeaY = sea->WaveXZ(lowPoint.x, lowPoint.z);
    highSeaY = sea->WaveXZ(highPoint.x, highPoint.z);

    if ((lowSeaY > lowPoint.y) && (highSeaY > highPoint.y))
    {
        // above sea
        _shipFoamInfo.levelStarts[1][z] = _shipFoamInfo.hull[1][z].center[0];
        CVECTOR tempVector;
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(highPoint.x, (lowSeaY + highSeaY) * 0.5f, highPoint.z),
                                              tempVector);
        _shipFoamInfo.levelStarts[1][z].y = tempVector.y;
        return;
    }

    if ((lowSeaY < lowPoint.y) && (highSeaY < highPoint.y))
    {
        // under sea
        _shipFoamInfo.levelStarts[1][z] = _shipFoamInfo.hull[1][z].center[TRACE_STEPS_Y - 1];
        CVECTOR tempVector;
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(lowPoint.x, (lowSeaY + highSeaY) * 0.5f, lowPoint.z), tempVector);
        _shipFoamInfo.levelStarts[1][z].y = tempVector.y;
        return;
    }

    auto curY = 0;
    auto testPoint = _shipFoamInfo.hull[1][z].center[curY];
    auto lastTestPoint = testPoint;
    auto testY = curY;
    auto lastTestY = testY;

    const auto seaY = /*__max(lowSeaY, highSeaY)*/ (lowSeaY + highSeaY) / 2.0f;
    for (curY = 0; curY < TRACE_STEPS_Y; ++curY)
    {
        testPoint = _shipFoamInfo.shipModel->mtx * _shipFoamInfo.hull[1][z].center[curY];

        if (testPoint.y < seaY)
            break;
        lastTestPoint = testPoint;
        lastTestY = testY;
        testY = curY;
    }

    if (curY == 0)
    {
        CVECTOR upper{};
        _shipFoamInfo.shipModel->mtx.MulToInv(CVECTOR(testPoint.x, seaY, testPoint.z), upper);
        _shipFoamInfo.levelStarts[1][z] = _shipFoamInfo.hull[1][z].center[0];
        _shipFoamInfo.levelStarts[1][z].y = upper.y;
    }
    else if (curY < TRACE_STEPS_Y)
    {
        // successful search
        interpK = (seaY - lastTestPoint.y) / (testPoint.y - lastTestPoint.y);
        testPoint = _shipFoamInfo.hull[1][z].center[curY];
        lastTestPoint = _shipFoamInfo.hull[1][z].center[curY - 1];
        _shipFoamInfo.levelStarts[1][z] = lastTestPoint + interpK * (testPoint - lastTestPoint);
        // interpK*(testPoint - lastTestPoint);
    }
    else
    {
        _shipFoamInfo.levelStarts[1][z] = _shipFoamInfo.hull[1][z].center[TRACE_STEPS_Y - 1];
    }
}

//--------------------------------------------------------------------
void SEAFOAM::RealizeShipFoam_Particles(tShipFoamInfo &_shipFoamInfo, uint32_t _dTime)
{
    if (!_shipFoamInfo.ship->HasWaterContact())
    {
        if (soundService && soundService->SoundIsPlaying(_shipFoamInfo.sound))
        {
            soundService->SoundStop(_shipFoamInfo.sound, 140);
            _shipFoamInfo.sound = 0;
        }
#ifdef STORM_METAL_RENDERER_CONSUMERS
        _shipFoamInfo.bowSpray.reset();
        AdvanceDeckWetness(_shipFoamInfo, _dTime, 0.f, 0.f, false);
#endif
        for (auto *emitter : _shipFoamInfo.frontEmitter)
        {
            if (!emitter) continue;
            emitter->EnableEmit(false);
            emitter->ProcessParticles(_dTime); // age old particles without a water draw
        }
        _shipFoamInfo.previousBowValid = false;
        _shipFoamInfo.doSplash = false;
        return;
    }
    // MODEL *arrow = (MODEL*)core.GetEntityPointer(arrowModel);

    for (auto z = 0; z < TRACE_STEPS_Z; ++z)
    {
        /*
        for (int y=0; y<TRACE_STEPS_Y; ++y)
        {
          CVECTOR fPos = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.hull[0][z].center[y]);
          arrow->mtx.BuildMatrix(CVECTOR(1.0f, 0.0f, 0.0f), fPos);
          arrow->Realize(_dTime);

          fPos = _shipFoamInfo.shipModel->mtx * (_shipFoamInfo.levelStarts[0][z]);
          arrow->mtx.BuildMatrix(CVECTOR(0.0f, 0.0f, 0.0f), fPos);
          arrow->Realize(_dTime);
          arrow->mtx.BuildMatrix(CVECTOR(0.0f, PId2, 0.0f), fPos);
          arrow->Realize(_dTime);
          arrow->mtx.BuildMatrix(CVECTOR(PId2, 0.0f, 0.0f), fPos);
          arrow->Realize(_dTime);

        }
        */
        InterpolateLeftParticle(_shipFoamInfo, z, _dTime);
        InterpolateRightParticle(_shipFoamInfo, z, _dTime);
    }

    uint64_t ticks = 0;
    RDTSC_B(ticks)

    auto frontEmitterPos = 0.5f * (_shipFoamInfo.levelStarts[0][0] + _shipFoamInfo.levelStarts[1][0]);
    const auto shipSpeed = _shipFoamInfo.ship->GetCurrentSpeed();
    auto speedDeltaY = 0.f;
    if (shipSpeed < START_FADE_SPEED)
        speedDeltaY = 1.f * (1.f - shipSpeed / START_FADE_SPEED);
    const auto *shipCharacter = _shipFoamInfo.ship->GetACharacter();
    auto *seaAttributes = sea ? sea->AttributesPointer : nullptr;
    const auto *phonkMode = seaAttributes ? seaAttributes->FindAClass(seaAttributes, "Phonk.Active") : nullptr;
    const bool phonkShip = !_shipFoamInfo.ship->isDead() && shipCharacter &&
        shipCharacter->GetAttributeAsDword("MainCharacter", 0) != 0 &&
        phonkMode && phonkMode->GetAttributeAsDword() != 0;
    frontEmitterPos.z += FOAM_SHIFT_Z + (phonkShip ?
        std::min(.25f * shipSpeed, .08f * _shipFoamInfo.hullInfo.boxsize.z) : .25f * shipSpeed);
    frontEmitterPos.y -= speedDeltaY;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (modernBowSpray)
        CollectBowSpray(_shipFoamInfo, _dTime);
    else
#endif
    {
        _shipFoamInfo.frontEmitter[0]->EnableEmit(true);
        _shipFoamInfo.frontEmitter[1]->EnableEmit(true);
        frontEmitterPos.x -= FOAM_SHIFT_X;
        _shipFoamInfo.frontEmitter[0]->SetEmitter(_shipFoamInfo.shipModel->mtx * frontEmitterPos, CVECTOR(0.f, 1.f, 0.f));
        _shipFoamInfo.frontEmitter[0]->Realize(_dTime);

        frontEmitterPos.x += 2 * FOAM_SHIFT_X;
        _shipFoamInfo.frontEmitter[1]->SetEmitter(_shipFoamInfo.shipModel->mtx * frontEmitterPos, CVECTOR(0.f, 1.f, 0.f));
        _shipFoamInfo.frontEmitter[1]->Realize(_dTime);

        frontEmitterPos.x -= FOAM_SHIFT_X;
    }

    const auto bow = _shipFoamInfo.shipModel->mtx * frontEmitterPos;
    const auto wave = sea->GetTsunamiSample(bow.x, bow.z);
    const auto vortex = sea->GetWhirlpoolSample(bow.x, bow.z);
    auto *character = _shipFoamInfo.ship->GetACharacter();
    auto *emergence = character ? character->FindAClass(character, "Ship.SeaEmergence") : nullptr;
    const bool emerging = emergence && emergence->GetAttributeAsDword("Active", 0) != 0;
    const float entrySplash = emerging ? std::clamp(emergence->GetAttributeAsFloat("Splash"), 0.f, 1.f) : 0.f;
    const unsigned generation = emergence ? emergence->GetAttributeAsDword("Generation", 0) : 0;
    if (generation != _shipFoamInfo.emergenceGeneration ||
        (vortex.serial == 0 && _shipFoamInfo.whirlpoolSerial != 0)) {
        if (_shipFoamInfo.emergenceSplashOwned && wave.serial == 0)
            _shipFoamInfo.frontEmitter[2]->ClearParticles();
        _shipFoamInfo.emergenceSplashOwned = false;
    }
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (generation != _shipFoamInfo.emergenceGeneration || !emerging)
        _shipFoamInfo.emergenceRippleEmitted = false;
    // Use the authored emergence splash, not a physics impulse or a weapon cue.
    if (_dTime && entrySplash > .14f && !_shipFoamInfo.emergenceRippleEmitted)
    {
        const auto hullCenter = _shipFoamInfo.shipModel->mtx.Pos();
        AddSurfaceRipple(hullCenter.x, hullCenter.z, _shipFoamInfo.hullInfo.boxsize.x);
        _shipFoamInfo.emergenceRippleEmitted = true;
    }
#endif
    _shipFoamInfo.emergenceGeneration = generation;
    _shipFoamInfo.whirlpoolSerial = vortex.serial;
    if (wave.serial != _shipFoamInfo.tsunamiSerial)
    {
        _shipFoamInfo.tsunamiSerial = wave.serial;
        _shipFoamInfo.previousBowValid = false;
        if (_shipFoamInfo.tsunamiSplashOwned)
            _shipFoamInfo.frontEmitter[2]->ClearParticles();
        _shipFoamInfo.tsunamiSplashOwned = false;
    }
    const bool stormSplash = isStorm && _dTime > 0 && _shipFoamInfo.previousBowValid &&
        (frontEmitterPos.y - _shipFoamInfo.previousBowY) / static_cast<float>(_dTime) >= 5e-4f;
    const bool waveSplash = _dTime > 0 && wave.foam > .18f;
    _shipFoamInfo.previousBowY = frontEmitterPos.y;
    _shipFoamInfo.previousBowValid = true;
    const bool emergenceSplash = _dTime > 0 && entrySplash > 0.f;
    if (emergenceSplash) _shipFoamInfo.emergenceSplashOwned = true;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    // Only wave and ordinary crest wetness. Do not infer deck flooding from
    // an unrelated water-impact particle emitter elsewhere around the hull.
    const float splash = std::max({stormSplash ? .25f : 0.f,
        waveSplash ? std::clamp(wave.foam, 0.f, 1.f) : 0.f,
        emergenceSplash ? entrySplash : 0.f});
    AdvanceDeckWetness(_shipFoamInfo, _dTime, shipSpeed, splash, true);
#endif
    const auto impact = _shipFoamInfo.ship->GetWaterImpact();
    const bool impactSplash = _dTime > 0 && impact.strength > 0.f;
    const bool newImpact = impactSplash && impact.generation != _shipFoamInfo.waterImpactGeneration;
    if (newImpact)
    {
        _shipFoamInfo.frontEmitter[2]->ClearParticles();
        _shipFoamInfo.waterImpactOwned = true;
#ifdef STORM_METAL_RENDERER_CONSUMERS
        // A landing already publishes a world-space water-entry witness.
        // Reuse the bounded, wave-following ring pool exactly once per event.
        if (impact.strength > .14f)
            AddSurfaceRipple(impact.position.x, impact.position.z,
                _shipFoamInfo.hullInfo.boxsize.x * (.65f + .35f * std::clamp(impact.strength, 0.f, 1.f)));
#endif
    }
    if (_dTime) _shipFoamInfo.waterImpactGeneration = impact.generation;
    if (!impactSplash && _shipFoamInfo.waterImpactOwned &&
        !_shipFoamInfo.frontEmitter[2]->HasLivingParticles())
        _shipFoamInfo.waterImpactOwned = false;
    const bool specialSplash = waveSplash || emergenceSplash || impactSplash;
    _shipFoamInfo.doSplash = stormSplash || specialSplash; // sound keeps the original crest
    bool stockWaveSpray = waveSplash;
    bool stockWeatherSpray = isStorm;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    // Modern water already sheds spray from both *actual* hull intersections.
    // Do not stack the 4.5 m stock cloud at the forward offset on each crest.
    stockWeatherSpray = stockWeatherSpray && !modernBowSpray;
    // The stock wave storm cloud is the same large, tiled forward sprite
    // that was already rejected for ordinary storms. Keep the wave sound,
    // but let the traced modern port/starboard edge supply its visual spray.
    stockWaveSpray = stockWaveSpray && !modernBowSpray;
#endif
    if (stockWaveSpray) _shipFoamInfo.tsunamiSplashOwned = true;
    _shipFoamInfo.frontEmitter[2]->SetSplashScale(impactSplash ? 1.f + 2.f * impact.strength :
        emergenceSplash ? 1.f + 2.f * entrySplash : 1.f);
    _shipFoamInfo.frontEmitter[2]->EnableEmit((stockWeatherSpray && stormSplash) ||
        stockWaveSpray || emergenceSplash || impactSplash);
    if (stockWeatherSpray || wave.serial != 0 || _shipFoamInfo.emergenceSplashOwned ||
        impactSplash || _shipFoamInfo.waterImpactOwned)
    {
        auto mtx2 = _shipFoamInfo.shipModel->mtx;
        mtx2.Pos() = 0.f;
        const auto impactWave = impactSplash ? sea->GetTsunamiSample(impact.position.x, impact.position.z) : wave;
        const auto a = impactSplash ? !CVECTOR(-impactWave.slopeX, 1.f, -impactWave.slopeZ) :
                      waveSplash ? !CVECTOR(-wave.slopeX, 1.f, -wave.slopeZ) :
                                   mtx2 * CVECTOR(0.f, 1.0f, -.15f);
        auto emitter = bow;
        if (emergenceSplash) emitter.y = sea->WaveXZ(emitter.x, emitter.z) + .5f;
        if (impactSplash)
        {
            emitter = impact.position;
            emitter.y = sea->WaveXZ(emitter.x, emitter.z) + .5f;
        }
        _shipFoamInfo.frontEmitter[2]->SetEmitter(emitter, a);
        _shipFoamInfo.frontEmitter[2]->Realize(_dTime);
    }

    // A hard entry has its own one-shot at the contact point, not one
    // of the repeating bow voices that follow the hull.
    if (soundService && newImpact)
    {
        auto pos = impact.position;
        pos.y = sea->WaveXZ(pos.x, pos.z) + .5f;
        soundService->SoundPlay("ship_water_entry", PCM_3D, VOLUME_FX, false, false, false, 0, &pos);
    }
    else if (soundService && !impactSplash && _shipFoamInfo.doSplash && vortex.serial == 0 && !emerging)
    {
        auto pos = _shipFoamInfo.shipModel->mtx * CVECTOR(0.f, 0.f, _shipFoamInfo.hullInfo.boxsize.z / 2.f);
        pos.y = sea->WaveXZ(pos.x, pos.z);
        if (!soundService->SoundIsPlaying(_shipFoamInfo.sound))
            _shipFoamInfo.sound = soundService->SoundPlay("ship_bow", PCM_3D, VOLUME_FX, false, false, true, 0, &pos);
        else
            soundService->SoundSet3DParam(_shipFoamInfo.sound, SM_POSITION, &pos);
    }

    RDTSC_E(ticks)
    // core.Trace("Seafoam realize(carcass->Execute) = %d", ticks);
}

void SEAFOAM::RealizeShipFoam_Mesh(tShipFoamInfo &_shipFoamInfo, uint32_t _dTime)
{
    if (!_shipFoamInfo.ship->HasWaterContact()) return;
    _shipFoamInfo.carcass[0]->Execute(_dTime, _shipFoamInfo.shipModel->mtx, _shipFoamInfo.levelStarts[0]);
    _shipFoamInfo.carcass[1]->Execute(_dTime, _shipFoamInfo.shipModel->mtx, _shipFoamInfo.levelStarts[1]);

    _shipFoamInfo.carcass[0]->Realize(nullptr);
    _shipFoamInfo.carcass[1]->Realize(nullptr);
}

//--------------------------------------------------------------------
uint64_t SEAFOAM::ProcessMessage(MESSAGE &message)
{
    // GUARD(SEAFOAM::ProcessMessage)

    const auto code = message.Long();
    const uint32_t outValue = 0;

    switch (code)
    {
#ifdef STORM_METAL_RENDERER_CONSUMERS
    case MSG_SEAFOAM_HULL_CONTACT_RIPPLE: {
        const float x = message.Float(), z = message.Float(), beam = message.Float();
        if (!sea || !std::isfinite(x) || !std::isfinite(z) || !std::isfinite(beam) || beam <= 0.f)
            return 0;
        // Consecutive solver updates can report the same slow-sliding contact.
        // Leave its existing ring alone, including mounted-ship landing rings.
        const float repeatDistance = std::clamp(.32f * beam, 2.f, 6.f);
        for (const auto &ring : surfaceRipples) {
            if (!ring.active || ring.age >= 450u) continue;
            const float dx = x-ring.x, dz = z-ring.z;
            if (dx*dx+dz*dz < repeatDistance*repeatDistance) return 0;
        }
        AddSurfaceRipple(x, z, beam);
        return 0;
    }
#endif
    case MSG_SEA_TSUNAMI_SHORE_SPLASH: {
        const auto serial = static_cast<unsigned>(message.Long());
        if (serial == 0) { ResetTsunamiShore(); return 0; }
        CVECTOR hit, seaward;
        hit.x = message.Float(); hit.y = message.Float(); hit.z = message.Float();
        seaward.x = message.Float(); seaward.y = message.Float(); seaward.z = message.Float();
        const float strength = message.Float();
        if (!sea || !psIni || !std::isfinite(hit.x) || !std::isfinite(hit.y) || !std::isfinite(hit.z) ||
            !std::isfinite(seaward.x) || !std::isfinite(seaward.y) || !std::isfinite(seaward.z) ||
            !std::isfinite(strength) || strength <= 0.f) return 0;
        const auto sample = sea->GetTsunamiSample(hit.x, hit.z);
        if (sample.serial != serial || sample.height <= 0.f) return 0;
        for (auto &splash : tsunamiShoreSplashes)
            if (splash.serial == 0)
            {
                if (!splash.particles)
                {
                    splash.particles = std::make_unique<SEAFOAM_PS>();
                    splash.particles->Init(psIni.get(), "seafoam_front");
                }
                splash.particles->ClearParticles();
                splash.particles->SetSplashScale((.8f + 1.6f * sample.severity) * (.5f + .5f * std::clamp(strength, 0.f, 1.f)));
                splash.hit = hit;
                splash.direction = !CVECTOR(seaward.x * .4f, 1.f, seaward.z * .4f);
                hit.y = std::max(hit.y, sea->WaveXZ(hit.x, hit.z)) + .75f;
                splash.particles->SetEmitter(hit, splash.direction);
                splash.serial = serial;
                splash.age = 0;
                splash.emissionTime = static_cast<uint32_t>(300.f + 700.f * sample.severity);
                splash.lifeTime = splash.emissionTime + 1500;
                return 1;
            }
        return 0;
    }
    case MSG_SHIP_CREATE:
        AddShip(message.EntityID());
        return outValue;
    case MSG_SHIP_RELEASE:
        RemoveShip(message.EntityID());
        return outValue;
    case MSG_SHIP_DELETE: {
        auto *const attrs = message.AttributePointer();
        tShipFoamInfo *foamInfo = nullptr;
        if (attrs)
            for (auto ship = 0; ship < shipsCount; ship++)
            {
                if (attrs == shipFoamInfo[ship].ship->GetACharacter())
                {
                    shipFoamInfo[ship].enabled = false;

                    // shipFoamInfo[ship].carcass[0]->Uninitialize();
                    // delete shipFoamInfo[ship].carcass[0];
                    // shipFoamInfo[ship].carcass[1]->Uninitialize();
                    // delete shipFoamInfo[ship].carcass[1];

                    return outValue;
                }
            }
    }
    break;
    }

    return outValue;
    // UNGUARD
}

//--------------------------------------------------------------------
void SEAFOAM::ResetTsunamiShore()
{
    for (auto &splash : tsunamiShoreSplashes)
    {
        if (splash.particles && splash.serial != 0) splash.particles->ClearParticles();
        splash.serial = 0;
        splash.age = splash.emissionTime = splash.lifeTime = 0;
    }
}

void SEAFOAM::RealizeTsunamiShore(uint32_t delta)
{
    const auto event = sea ? sea->GetTsunamiSample(0.f, 0.f) : SeaTsunamiSample{};
    const auto islandID = core.GetEntityId("island");
    auto *island = static_cast<ISLAND_BASE *>(core.GetEntityPointer(islandID));
    if (event.serial == 0 || !island || island->GetCurrentImmersion() != 0.f)
    {
        ResetTsunamiShore();
        return;
    }
    for (auto &splash : tsunamiShoreSplashes)
    {
        if (splash.serial == 0) continue;
        if (splash.serial != event.serial || delta >= splash.lifeTime - splash.age)
        {
            splash.particles->ClearParticles();
            splash.serial = 0;
            splash.age = splash.emissionTime = splash.lifeTime = 0;
            continue;
        }
        splash.age += delta;
        if (splash.age < splash.emissionTime)
        {
            auto hit = splash.hit;
            hit.y = std::max(hit.y, sea->WaveXZ(hit.x, hit.z)) + .75f;
            splash.particles->SetEmitter(hit, splash.direction);
        }
        splash.particles->EnableEmit(delta > 0 && splash.age < splash.emissionTime);
        splash.particles->Realize(delta);
    }
}

#ifdef STORM_METAL_RENDERER_CONSUMERS
namespace
{
// Same hull/water intersection stations as bow spray: stem and shoulder.
constexpr std::array<int, 2> wetStations{1, 5};
}

void SEAFOAM::TraceDeckWetness(tShipFoamInfo &ship)
{
    auto *geo = ship.shipModel->GetNode(0)->geo;
    const auto &bounds = ship.hullInfo;
    const float radius = std::clamp(bounds.boxsize.x * .15f, .65f, 3.6f);
    const float upper = bounds.boxcenter.y + bounds.boxsize.y * .5f + .02f;
    const float lower = bounds.boxcenter.y + bounds.boxsize.y * .04f;
    if (!(upper > lower)) return;
    // Trace the first solid roof from above. Store heights rather than a
    // uniform wet flag: a cabin over a lower deck shields the latter.
    // Smaller child rigging/sails are not represented by this root-hull map.
    auto &rain = ship.ship->DeckRain();
    rain.sampleRoof(bounds.boxcenter.x,bounds.boxcenter.z,bounds.boxsize.x,bounds.boxsize.z,upper,
        bounds.boxcenter.y-bounds.boxsize.y*.5f-.02f,
        [geo](float x,float z,float top,float bottom){GEOS::VERTEX a{x,top,z},b{x,bottom,z};return geo->Trace(a,b);});
    if (!ship.deckSurface) return;
    for (unsigned row = 0; row < wetStations.size(); ++row)
    {
        const int station = wetStations[row];
        for (unsigned side = 0; side < 2; ++side)
        {
            const auto *section = ship.hull[side][station].center;
            const float x = bounds.boxcenter.x + .73f * (section[1].x - bounds.boxcenter.x);
            const float z = section[1].z - .06f * bounds.boxsize.z;
            GEOS::VERTEX from{x, upper, z}, to{x, lower, z};
            const float hit = geo->Trace(from, to);
            if (hit >= 0.f && hit <= 1.f)
                ship.deckWetPatches[row * 2 + side] = {x, upper + (lower - upper) * hit, z, 0.f, radius};
        }
    }
}

void SEAFOAM::AdvanceDeckWetness(tShipFoamInfo &ship, uint32_t delta, float speed,
                               float waveSplash, bool waterContact)
{
    // Reflections and other zero-delta replays read state, never advance it.
    if (!delta || (!ship.deckSurface && !(ship.ship->DeckRain().invX>0.f))) return;
    const auto &world = ship.shipModel->mtx;
    const float dt = float(delta) * .001f;
    const float resetDistance = std::max(25.f, ship.hullInfo.boxsize.z);
    const bool relocated = ship.wetSampleTracked && ~(world.Pos() - ship.lastWetSamplePos) >
                                                   resetDistance * resetDistance;
    ship.wetSampleTracked = true;
    ship.lastWetSamplePos = world.Pos();

    // Positive simulation time only. Weather is sampled once for the entire
    // sailing scene, independent of view distance, spray quota or wave hits.
    ship.ship->DeckRain().advance(dt, deckRainRate, world.Vx().y, world.Vz().y);
    if (!ship.deckSurface) return;

    for (unsigned row = 0; row < wetStations.size(); ++row)
        for (unsigned side = 0; side < 2; ++side)
        {
            const unsigned i = row * 2 + side;
            auto &cell = ship.deckWetCells[i];
            auto &patch = ship.deckWetPatches[i];
            if (!(patch.radius > 0.f)) continue;
            if (relocated) cell = {};
            if (!waterContact || dt > .30f) cell.sampled = false;
            const float flux = waterContact && !relocated && dt <= .30f
                ? storm::ship::deck_wetness::deposition(cell, dt, ship.levelStarts[side][wetStations[row]].y,
                    patch.y, speed, ship.hullInfo.boxsize.x, waveSplash) : 0.f;
            storm::ship::deck_wetness::advance(cell, patch, dt, flux, world.Vx().y, world.Vz().y);
        }
    ship.ship->SetDeckWetPatches(ship.deckWetPatches);
}

void SEAFOAM::PrepareBowSpray()
{
    for (auto &batch : sprayBatch) batch.clear();
    CVECTOR orientation; float fov;
    renderer->GetCamera(sprayCamera, orientation, fov);
    sprayAmbient=0;
    renderer->GetRenderState(storm_render::RenderAmbient, &sprayAmbient);
    BOOL enabled=FALSE;
    renderer->GetLightEnable(0, &enabled);
    spraySun={};
    if (enabled) renderer->GetLight(0, &spraySun);
}

void SEAFOAM::CollectBowSpray(tShipFoamInfo &ship, uint32_t dt)
{
    auto &m=ship.shipModel->mtx;
    const float beam=ship.hullInfo.boxsize.x;
    auto &state=ship.bowSpray;
    CVECTOR fore(m.Vz().x, 0.f, m.Vz().z);
    const float n=~fore;
    if (!(n >= .01f)) { state.reset(); return; }
    fore *= 1.f/std::sqrt(n);
    const CVECTOR right(fore.z,0.f,-fore.x);
    const CVECTOR position=m.Pos();
    CVECTOR velocity(0.f);
    if (dt && dt <= 300 && state.motionTracked)
    {
        CVECTOR motion=position-state.lastShipPosition;
        motion.y=0.f;
        const float limit=std::max(25.f,beam);
        if (~motion <= limit*limit) velocity=motion*(1000.f/float(dt));
    }

    // The exposed side can have strong wave-relative approach with almost
    // no ship translation. Read the visual crest at both traced shoulders.
    const auto port = m * ship.levelStarts[0][TRACE_STEPS_Z/2];
    const auto starboard = m * ship.levelStarts[1][TRACE_STEPS_Z/2];
    const auto pw=sea->GetTsunamiSample(port.x,port.z), sw=sea->GetTsunamiSample(starboard.x,starboard.z);
    const auto &crest=pw.foam>=sw.foam ? pw : sw;
    if (crest.serial && crest.foam > 0.f)
        velocity -= CVECTOR(crest.directionX, 0.f, crest.directionZ) *
            (std::min(crest.speed,14.f)*bow_spray::smooth(crest.foam/.8f));
    const float speed=std::sqrt(std::max(0.f,~velocity));
    const float longitudinal=(velocity | fore);
    const float crossFlow=speed>.05f ? std::clamp((velocity | right)/speed,-1.f,1.f) : 0.f;
    const float across=bow_spray::smooth((std::abs(crossFlow)-.24f)/.68f);
    const bool backwards=longitudinal<0.f;
    const unsigned stem=backwards ? TRACE_STEPS_Z-2 : 1;
    const unsigned shoulder=backwards ? TRACE_STEPS_Z-6 : 5;
    bow_spray::Edges edge;
    std::array<float,2> level{};
    // Blend from the existing stem/shoulder to a longer span on the beam.
    // Births stay on the traced wet hull, never extrapolate ahead from speed.
    for (unsigned k=0; k<2; ++k)
    {
        const CVECTOR a=ship.levelStarts[k][stem]+
            (ship.levelStarts[k][3]-ship.levelStarts[k][stem])*across;
        const CVECTOR b=ship.levelStarts[k][shoulder]+
            (ship.levelStarts[k][TRACE_STEPS_Z-4]-ship.levelStarts[k][shoulder])*across;
        edge[0][k]=m*a;
        edge[1][k]=m*b;
        level[k]=a.y*.6f+b.y*.4f;
    }
    const float maxRange=bow_spray::reach(beam);
    const CVECTOR waterToEye=sprayCamera-(edge[0][0]+edge[0][1])*.5f;
    const float dist2=~waterToEye;
    const float visibility=1.f-bow_spray::smooth((dist2/(maxRange*maxRange)-.36f)/.64f);
    bow_spray::simulate(state, dt, edge, level, right, fore,
        beam, speed, longitudinal, crossFlow, visibility, isStorm || crest.serial != 0);
    if (dt)
    {
        state.lastShipPosition=position;
        state.motionTracked=dt<=300 && std::isfinite(position.x) && std::isfinite(position.z);
    }
    if (!state.active.empty())
        bow_spray::append(state, visibility, sea_spray::lightTints(sprayAmbient,spraySun,waterToEye),
                         sprayBatch);
}

void SEAFOAM::DrawBowSpray()
{
    // The two shapes from every visible ship share at most TWO draws and GPU
    // quad expansion. The stock code uploads 800 full quads per ship whether
    // they contain live water or not. The appearance-off path is unchanged.
    for (unsigned i=0; i<2; ++i)
    {
        auto &batch=sprayBatch[i];
        if (batch.empty()) continue;
        renderer->TextureSet(0,bowTextures[i]);
        if (renderer->TechniqueExecuteStart("particles"))
            do {
                // The sprites contain a baked gray/green sky in RGB. Keep
                // their authored alpha but use the actual sky-lit spray tint
                // once; multiplying the two makes faded water read as dirt.
                uint32_t oldColorOp=storm_render::TextureOpModulate;
                renderer->GetTextureStageState(0,storm_render::StageColorOp,&oldColorOp);
                renderer->SetTextureStageState(0,storm_render::StageColorOp,storm_render::TextureOpSelectArg2);
                StormMetalDrawBillboards(renderer->GetNativeDevice(),batch.data(),uint32_t(batch.size()),
                                         "particles",1,1,1.f,i ? 1.f : .56f);
                renderer->SetTextureStageState(0,storm_render::StageColorOp,oldColorOp);
            } while (renderer->TechniqueExecuteNext());
    }
}

void SEAFOAM::AddSurfaceRipple(float x, float z, float hullWidth)
{
    if (rippleTexture < 0 || !std::isfinite(x) || !std::isfinite(z) || !std::isfinite(hullWidth))
        return;
    auto slot = std::find_if(surfaceRipples.begin(), surfaceRipples.end(),
        [](const SurfaceRipple &r) { return !r.active; });
    // Keep earlier rings coherent during bursts; never grow or churn the pool.
    if (slot != surfaceRipples.end())
        *slot = {x, z, std::clamp(hullWidth, 3.f, 22.f), 0u, true};
}

void SEAFOAM::DrawSurfaceRipples(uint32_t delta)
{
    if (!sea || rippleTexture < 0 || std::none_of(surfaceRipples.begin(), surfaceRipples.end(),
        [](const SurfaceRipple &r) { return r.active; })) return;
    constexpr uint32_t lifetime = 1800;
    constexpr int side = 7;
    struct Vertex
    {
        CVECTOR pos;
        uint32_t color;
        float u, v;
    };
    std::array<Vertex, surfaceRippleCapacity * (side - 1) * (side - 1) * 6> vertices;
    uint32_t count = 0;
    const auto tint = sea_spray::current(*renderer).water;
    for (auto &ring : surfaceRipples)
    {
        if (!ring.active) continue;
        if (delta >= lifetime - ring.age)
        {
            ring.active = false;
            continue;
        }
        const float t = static_cast<float>(ring.age) / lifetime;
        ring.age += delta;
        const float r = ring.radius * (.58f + 1.7f * t);
        const float fade = std::min(1.f, t * 12.f) * (1.f - t) * (1.f - t);
        const auto color = (static_cast<uint32_t>(fade * 142.f) << 24) | tint;
        if (!(color >> 24)) continue;

        std::array<Vertex, side * side> grid;
        for (int z = 0; z < side; ++z)
            for (int x = 0; x < side; ++x)
            {
                const float u = static_cast<float>(x) / (side - 1);
                const float v = static_cast<float>(z) / (side - 1);
                const float wx = ring.x + (2.f * u - 1.f) * r;
                const float wz = ring.z + (2.f * v - 1.f) * r;
                grid[z * side + x] = {CVECTOR(wx, sea->WaveXZ(wx, wz) + .045f, wz),
                    color, .5f * u, v};
            }
        for (int z = 0; z + 1 < side; ++z)
            for (int x = 0; x + 1 < side; ++x)
            {
                const int a = z * side + x, b = a + side;
                vertices[count++] = grid[a];
                vertices[count++] = grid[b];
                vertices[count++] = grid[b + 1];
                vertices[count++] = grid[a];
                vertices[count++] = grid[b + 1];
                vertices[count++] = grid[a + 1];
            }
    }
    if (!count) return;

    renderer->TextureSet(0, rippleTexture);
    renderer->DrawPrimitiveUP(storm_render::PrimitiveTriangleList,
        storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse |
            storm_render::vertexFormat::tex1 | storm_render::vertexFormat::texCoord2,
        count / 3, vertices.data(), sizeof(Vertex), "waterring");
}

#endif

void SEAFOAM::Realize(uint32_t _dTime)
{
    // GUARD(SEAFOAM::Realize)

    uint64_t ticks = 0;
    RDTSC_B(ticks)
    RealizeTsunamiShore(_dTime);
#ifdef STORM_METAL_RENDERER_CONSUMERS
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    if (_dTime && shipsCount) {
        auto *weather=static_cast<WEATHER_BASE*>(core.GetEntityPointer(core.GetEntityId("weather")));
        const float drops=weather ? weather->GetVisualRainDrops() : 0.f;
        deckRainRate=drops>=1.f ? std::min(drops/5000.f,1.f) : 0.f;
    }
#endif
    if (modernBowSpray) PrepareBowSpray();
#endif

    tShipFoamInfo *foamInfo = nullptr;
    int ship;

    for (ship = 0; ship < shipsCount; ship++)
    {
        foamInfo = &shipFoamInfo[ship];
        if (!foamInfo->enabled)
            continue;
        RealizeShipFoam_Particles(*foamInfo, _dTime);
    }

#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (modernBowSpray) DrawBowSpray();
#endif

    static CMatrix wMatrix;
    renderer->SetTransform(storm_render::TransformWorld, static_cast<storm_render::Matrix *>(wMatrix));

#ifdef STORM_METAL_RENDERER_CONSUMERS
    DrawSurfaceRipples(_dTime);
#endif
    renderer->TextureSet(0, carcassTexture);
    const auto techniqueStarted = renderer->TechniqueExecuteStart("new_seafoam");
    for (ship = 0; ship < shipsCount; ship++)
    {
        foamInfo = &shipFoamInfo[ship];
        if (!foamInfo->enabled)
            continue;
        RealizeShipFoam_Mesh(*foamInfo, _dTime);
    }
    if (techniqueStarted)
        while (renderer->TechniqueExecuteNext())
            ;

    RDTSC_E(ticks)
    // core.Trace("Seafoam realize = %d", ticks);
    // UNGUARD
}

//--------------------------------------------------------------------
void SEAFOAM::Execute(uint32_t dTime)
{
    // GUARD(SEAFOAM::Execute);
    tShipFoamInfo *foamInfo = nullptr;
    float shipSpeed, speedA;

    for (auto ship = 0; ship < shipsCount; ship++)
    {
        foamInfo = &shipFoamInfo[ship];
        if (!foamInfo->enabled)
            continue;

        shipSpeed = foamInfo->ship->GetCurrentSpeed();
        if (shipSpeed < 0.f)
            shipSpeed = 0.f;
        if (shipSpeed > START_FADE_SPEED)
            speedA = 1.f;
        else
            speedA = shipSpeed / START_FADE_SPEED;

        foamInfo->carcass[0]->SetSpeed(U_SPEED_K * shipSpeed / shipFoamInfo->hullInfo.boxsize.z, V_SPEED_K * shipSpeed,
                                       speedA);
        foamInfo->carcass[1]->SetSpeed(U_SPEED_K * shipSpeed / shipFoamInfo->hullInfo.boxsize.z, V_SPEED_K * shipSpeed,
                                       speedA);
    }

    // UNGUARD
}

//--------------------------------------------------------------------
uint32_t SEAFOAM::AttributeChanged(ATTRIBUTES *pA)
{
    const auto *const nm = pA->GetThisName();
    if (storm::iEquals(nm, "Clear")) ResetTsunamiShore();

    if (storm::iEquals(nm, "storm"))
    {
        if (!strcmp(pA->GetThisAttr(), "true"))
            isStorm = true;
        else
            isStorm = false;
    }

    /*if (storm::iEquals(nm, "AddNetShip"))
    {
      entid_t shipID;
      uint32_t dwShipNetID = pA->GetAttributeAsDword();
      if (core.IsNetActive())
      {
        if (NetFindClass(false, &shipID, "NetShip")) do
        {
          Entity * pE = core.GetEntityPointer(shipID);
          if (pE->GetNetID() == dwShipNetID)
          {
            AddShip(&shipID);
            break;
          }
        } while (NetFindClassNext(false, &shipID));
      }
    }*/

    return 0;
}

//--------------------------------------------------------------------
//--------------------------------------------------------------------
//--------------------------------------------------------------------
