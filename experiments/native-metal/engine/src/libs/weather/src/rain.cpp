#include "rain.h"

#include "core.h"
#include "math_inlines.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#ifdef STORM_METAL_RENDERER_CONSUMERS
extern "C" void StormMetalDrawBillboards(void *device, const RS_RECT *rects, uint32_t count,
                                           const char *technique, uint32_t atlasX, uint32_t atlasY,
                                           float scaleX, float scaleY);
#endif

RAIN::RAIN()
{
    aRects.reserve(512);
    aDrops.reserve(512);
    aSeaDrops.reserve(512);
    aShips.reserve(16);

    pWeather = nullptr;
    pRainBlocks = nullptr;
    dwNumDrops = 0;
    iVertexBuffer = -1;
    iRainbowTex = -1;
    iRainDropsTexture = -1;
    bRainbowEnable = false;
    bShow = true;

    nearDropRemainder=farDropRemainder=0.;

    dwDropsNearNum = 0;
    dwDropsFarNum = 0;

    fDropsNearRadius = 25.0f;
    fDropsFarRadius = 75.0f;

    fDropsLifeTime = 0.5f;
    fDropsSize = 0.1f;
    dwDropsColor = 0x3FFFFFFF;

    iIBSeaDrops = -1;
    iVBSeaDrops = -1;
    iSeaDropTex = -1;

    sDropsTexture = "weather\\rain_drops.tga";
    sSeaDropsTexture = "weather\\sea_rain_drops.tga";
}

RAIN::~RAIN()
{
    Release();
}

void RAIN::Release()
{
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    fieldReady = false;
#endif
    aDrops.clear();
    aRects.clear();
    aSeaDrops.clear();
    aShips.clear();
    delete[] pRainBlocks;
    pRainBlocks = nullptr;
    if (iVertexBuffer >= 0)
        rs->ReleaseVertexBuffer(iVertexBuffer);
    if (iRainbowTex >= 0)
        rs->TextureRelease(iRainbowTex);
    if (iRainDropsTexture >= 0)
        rs->TextureRelease(iRainDropsTexture);
    if (iSeaDropTex >= 0)
        rs->TextureRelease(iSeaDropTex);
    iVertexBuffer = -1;
    iRainbowTex = -1;
    iRainDropsTexture = -1;
    iSeaDropTex = -1;

    if (iIBSeaDrops >= 0)
        rs->ReleaseIndexBuffer(iIBSeaDrops);
    if (iVBSeaDrops >= 0)
        rs->ReleaseVertexBuffer(iVBSeaDrops);

    iIBSeaDrops = -1;
    iVBSeaDrops = -1;
}

void RAIN::GenerateRandomDrop(CVECTOR *vPos) const
{
    const auto fDist = 1.5f + FRAND(fRainRadius);
    const auto fAngle = FRAND(PIm2);
    vPos->x = fDist * cosf(fAngle);
    vPos->z = fDist * sinf(fAngle);
    vPos->y = fRainHeight - FRAND(fRainHeight * 2.0f);
}

void RAIN::SetDevice()
{
}

bool RAIN::PrepareLegacyStreaks()
{
    uint32_t i;
    pRainBlocks = new rainblock_t[dwNumRainBlocks];

    pRainBlocks[0].vPos = CVECTOR(0.0f, 0.0f, 0.0f);
    pRainBlocks[1].vPos = CVECTOR(0.0f, fRainHeight, 0.0f);
    pRainBlocks[2].vPos = CVECTOR(0.0f, fRainHeight / 2.0f, 0.0f);
    pRainBlocks[3].vPos = CVECTOR(0.0f, fRainHeight + fRainHeight / 2.0f, 0.0f);

    for (i = 0; i < dwNumRainBlocks; i++)
    {
        InitialSomeBlockParameters(i);

        pRainBlocks[i].dwTime = dwRainTimeBlend;
        pRainBlocks[i].vAng.y = FRAND(PIm2);

        const auto jitter = fRainWindSpeedJitter; // Weather->GetFloat(whf_rain_wind_speed_jitter);
        pRainBlocks[i].fWindSpeedJitter = FRAND(jitter) - jitter / 2.0f;
    }

    iVertexBuffer =
        rs->CreateVertexBuffer(D3DRAINVERTEX_FORMAT,
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
                               50000u * 2 * sizeof(RAINVERTEX), storm_render::usage::writeOnly);
#else
                               dwNumDrops * 2 * sizeof(RAINVERTEX), storm_render::usage::writeOnly);
#endif
    if (iVertexBuffer < 0)
        return false;

    auto *const pVertBuf = static_cast<RAINVERTEX *>(rs->LockVertexBuffer(iVertexBuffer));
    if (!pVertBuf)
        return false;

    for (i = 0; i <
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
                    50000u;
#else
                    dwNumDrops;
#endif
         i++)
    {
        GenerateRandomDrop(&pVertBuf[i * 2 + 0].vPos);
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
        // Five metres is the authored ceiling, not every drop's exposure length.
        const float streak = 0.18f + FRAND(0.32f);
        const uint32_t headAlpha = 100u + static_cast<uint32_t>(FRAND(100.f));
        pVertBuf[i * 2 + 0].dwColor = (headAlpha << 24) | 0x00FFFFFFu;
#else
        pVertBuf[i * 2 + 0].dwColor = 0xFFFFFFFF;
#endif

        pVertBuf[i * 2 + 1].vPos = pVertBuf[i * 2 + 0].vPos;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
        pVertBuf[i * 2 + 1].vPos.y += fDropLength * streak;
#else
        pVertBuf[i * 2 + 1].vPos.y += fDropLength;
#endif
        pVertBuf[i * 2 + 1].dwColor = 0xFFFFFF;
    }
    rs->UnLockVertexBuffer(iVertexBuffer);
    return true;
}

void RAIN::GenerateRain()
{
    entid_t ent;
    if (!(ent = core.GetEntityId("weather")))
        throw std::runtime_error("No found WEATHER entity!");
    pWeather = static_cast<WEATHER_BASE *>(core.GetEntityPointer(ent));
    Assert(pWeather);

    Release();

#ifndef STORM_METAL_WEATHER_VISUAL_STATE
    if (dwNumDrops == 0)
        return;
#endif

    dwNumRainBlocks = 4;

    dwRainR = (dwRainColor >> 0x10) & 0xFF;
    dwRainG = (dwRainColor >> 0x8) & 0xFF;
    dwRainB = (dwRainColor)&0xFF;

    fWindPower = pWeather->GetFloat(whf_wind_speed) / 18.0f;
    fWindAngle = pWeather->GetFloat(whf_wind_angle);
    fRainWindSpeed = fWindPower * 0.2f;

#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    const bool needLegacy=!useField;
#else
    const bool needLegacy=true;
#endif
    if (needLegacy && !PrepareLegacyStreaks()) return;

    iIBSeaDrops =
        rs->CreateIndexBuffer(NUM_SEA_DROPS * 2 * 3 * sizeof(uint16_t), storm_render::usage::dynamic | storm_render::usage::writeOnly);
    iVBSeaDrops = rs->CreateVertexBuffer(D3DSEADROPVERTEX_FORMAT, NUM_SEA_DROPS * 4 * sizeof(SEADROPVERTEX),
                                         storm_render::usage::dynamic | storm_render::usage::writeOnly);

    auto *pI = iIBSeaDrops<0 ? nullptr : static_cast<uint16_t *>(rs->LockIndexBuffer(iIBSeaDrops));
    if (pI)
    {
        for (int32_t i = 0; i < NUM_SEA_DROPS; i++)
        {
            *pI++ = static_cast<uint16_t>(i * 4 + 0);
            *pI++ = static_cast<uint16_t>(i * 4 + 3);
            *pI++ = static_cast<uint16_t>(i * 4 + 2);

            *pI++ = static_cast<uint16_t>(i * 4 + 0);
            *pI++ = static_cast<uint16_t>(i * 4 + 2);
            *pI++ = static_cast<uint16_t>(i * 4 + 1);
        }
        rs->UnLockIndexBuffer(iIBSeaDrops);
    }
    else if (iIBSeaDrops>=0) {
        rs->ReleaseIndexBuffer(iIBSeaDrops);
        iIBSeaDrops=-1;
    }

    // rainbow
    if (bRainbowEnable)
    {
        iRainbowTex = rs->TextureCreate(sRainbowTexture.c_str());
    }

    iRainDropsTexture = rs->TextureCreate(sDropsTexture.c_str());

    iSeaDropTex = rs->TextureCreate(sSeaDropsTexture.c_str());
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    fieldReady = useField;
#endif

    nearDropRemainder=farDropRemainder=0.;
}

bool RAIN::Init()
{
    rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    cs = static_cast<COLLIDE *>(core.GetService("coll"));

#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    const char *effects = std::getenv("STORM_METAL_MODERN_EFFECTS");
    const char *setting = std::getenv("STORM_METAL_RAIN_FIELD");
    useField = effects && std::strcmp(effects,"1")==0 && (!setting || std::strcmp(setting,"0")!=0);
#endif
    SetDevice();

    return true;
}

bool RAIN::CreateState(ENTITY_STATE_GEN *state_gen)
{
    return true;
}

bool RAIN::LoadState(ENTITY_STATE *state)
{
    return true;
}

void RAIN::Execute(uint32_t Delta_Time)
{
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    // Dry/hidden transitions must not resurrect old impacts at the next shower.
    if (!bShow || !pWeather || pWeather->GetVisualRainDrops() < 1.f)
    {
        aDrops.clear(); aSeaDrops.clear(); aShips.clear(); nearDropRemainder=farDropRemainder=0.;
    }
#ifdef STORM_METAL_RENDERER_CONSUMERS
    else if (useField && fieldReady && Delta_Time) {
        const float speed = storm_metal::rain::Field::wind(pWeather->GetVisualFloat(whf_wind_speed));
        const float angle = pWeather->GetVisualFloat(whf_wind_angle);
        if (std::isfinite(angle)) field.advance(Delta_Time, speed*std::sin(angle), speed*std::cos(angle));
        fieldAdvanced = true;
    }
#endif
#endif
}

void RAIN::InitialSomeBlockParameters(int32_t iIdx) const
{
    const auto fDist = 6.0f * 5.4f * fWindPower;
    pRainBlocks[iIdx].vPos.x = -fDist * sinf(fWindAngle);
    pRainBlocks[iIdx].vPos.z = -fDist * cosf(fWindAngle);
    pRainBlocks[iIdx].fWindFlaw = 0.0f;
}

void RAIN::RealizeDrops(uint32_t Delta_Time)
{
    auto fDeltaTime = static_cast<float>(Delta_Time) * 0.001f;
    const float lifetimeDeltaTime = fDeltaTime;
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    const bool litImpacts=useField;
#else
    const bool litImpacts=false;
#endif

    static auto dwShipName = MakeHashValue("SHIP");

    CMatrix mView;
    rs->GetTransform(storm_render::TransformView, mView);
    mView.Transposition();

    float fFov;
    rs->GetCamera(vCamPos, vCamAng, fFov);

    vCamPos = mView.Pos();

    entid_t sea_id;
    SEA_BASE *pSea = nullptr;
    if (sea_id = core.GetEntityId("sea"))
        pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(sea_id));

    // Native intensity controls splash generation as well as falling drops.
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    fDeltaTime *= std::clamp(pWeather->GetVisualRainDrops()/5000.f,0.f,1.f);
#endif
    if ((!dwDropsNearNum && !dwDropsFarNum) || !(fDropsLifeTime>0.f)) return;
    // One common remainder let the high-rate far ring consume every near
    // fraction at normal frame rates. Round each rate only after accumulating
    // its own share. A long frame drops overflow, it never replays a backlog.
    auto countDrops=[fDeltaTime](double &remainder,uint32_t perSecond) {
        const double total=remainder+double(fDeltaTime)*perSecond;
        if(!std::isfinite(total) || total<0.){remainder=0.;return 0.;}
        const double whole=std::floor(total);
        remainder=total-whole;
        return whole;
    };
    double nearCount=countDrops(nearDropRemainder,dwDropsNearNum);
    double farCount=countDrops(farDropRemainder,dwDropsFarNum);
    if (nearCount+farCount>NUM_SEA_DROPS) {
        nearCount=std::round(NUM_SEA_DROPS*nearCount/(nearCount+farCount));
        farCount=NUM_SEA_DROPS-nearCount;
    }
    const auto iNumNewDrops1=static_cast<int32_t>(nearCount);
    const auto iNumNewDrops2=static_cast<int32_t>(farCount);

    // Open sea needs no collision receivers; roofs still win the existing trace.
    if (auto && entities = core.GetEntityIds(RAIN_DROPS); !entities.empty() || pSea)
    {
        const int32_t newDrops = std::min(iNumNewDrops1 + iNumNewDrops2, NUM_SEA_DROPS);
        for (int32_t i = 0; i < newDrops; i++)
        {
            SHIP_BASE *pShip = nullptr;
            float fA, fS, fR;
            CVECTOR vSrc, vDst;

            fS = 0.0f;
            fR = fDropsNearRadius;
            if (i >= iNumNewDrops1)
            {
                fS = fDropsNearRadius;
                fR = fDropsFarRadius;
            }

            fA = FRAND(PIm2);
            fR = fS + FRAND(fR);

            vSrc = CVECTOR(vCamPos.x + fR * sinf(fA), vCamPos.y + 75.0f, vCamPos.z + fR * cosf(fA));
            vDst = CVECTOR(vSrc.x, vCamPos.y - 75.0f, vSrc.z);

            auto fTest1 = entities.empty() ? 2.0f : cs->Trace(entities, vSrc, vDst, nullptr, 0);
            auto fTest2 = 2.0f;

            if (pSea)
            {
                float y = pSea->WaveXZ(vSrc.x, vSrc.z);
                if (y >= vDst.y && y <= vSrc.y)
                    fTest2 = (vSrc.y - y) / (vSrc.y - vDst.y);
            }
            float fTest = fTest2;
            if (fTest1 <= 1.0f && fTest1 < fTest2)
            {
                fTest = fTest1;

                // check - if it's a ship
                entid_t eid = cs->GetObjectID();
                if (core.GetClassCode(eid) == dwShipName)
                {
                    pShip = static_cast<SHIP_BASE *>(core.GetEntityPointer(eid));
                }
            }
            else if (fTest2 <= 1.0f)
            {
                // seadrop_t & sea_drop = aSeaDrops[aSeaDrops.Add()];
                // sea_drop.vPos = vSrc + fTest * (vDst - vSrc);
                // sea_drop.fTime = 1.0f;
                // sea_drop.fLifeTime = 1.0f;
                if (aSeaDrops.size() < NUM_SEA_DROPS)
                    aSeaDrops.push_back(seadrop_t{vSrc + fTest * (vDst - vSrc), 0.7f, 0.7f});
            }

            if (fTest <= 1.0f)
            {
                // Add a drop
                if (aDrops.size() >= NUM_SEA_DROPS) continue;
                aDrops.push_back(drop_t{});
                // drop_t & drop = aDrops[aDrops.Add()];
                drop_t &drop = aDrops.back();
                drop.vPos = vSrc + fTest * (vDst - vSrc);
                drop.iShip = -1;
                drop.solid = fTest1<=1.f && fTest1<fTest2;
                if (pShip)
                {
                    int32_t k;
                    for (k = 0; k < aShips.size(); k++)
                        if (aShips[k].pShip == pShip)
                            break;
                    if (k == aShips.size())
                    {
                        // ship_t & ship = aShips[aShips.Add()];
                        // ship.eid = pShip->GetId();
                        // ship.pShip = pShip;
                        aShips.push_back(ship_t{pShip->GetId(), pShip});
                    }
                    CMatrix mShip = *pShip->GetMatrix();
                    mShip.Transposition();
                    drop.iShip = k;
                    drop.vPos = mShip * drop.vPos;
                    // Reuse the two random spawn samples. No extra draws from
                    // the engine RNG, and the value survives camera/hull motion.
                    const uint32_t key=uint32_t(fA*32768.f) ^ uint32_t(fR*1024.f);
                    drop.crownSize=static_cast<uint8_t>(key ^ (key>>8));
                }
                drop.fLifeTime=drop.duration(fDropsLifeTime,litImpacts && drop.iShip>=0)+lifetimeDeltaTime;
            }
        }
    }

    aRects.clear();
    uint32_t ambient = 0;
    rs->GetRenderState(storm_render::RenderAmbient, &ambient);
    const float illumination = static_cast<float>(std::max({(ambient >> 16) & 255u,
                                                             (ambient >> 8) & 255u, ambient & 255u})) / 255.f;
    float crownLight=illumination;
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    if(litImpacts) {
        const auto haze=pWeather->GetVisualColor(whc_fog_color), sky=pWeather->GetVisualColor(whc_sun_ambient);
        auto brightest=[](uint32_t c){return float(std::max({(c>>16)&255u,(c>>8)&255u,c&255u}))/255.f;};
        const float daylight=.68f*brightest(sky)+.32f*brightest(haze);
        crownLight=std::sqrt(std::max(illumination,daylight));
    }
#endif

    for (int32_t i = 0; i < aShips.size(); i++)
    {
        if (!core.GetEntityPointer(aShips[i].eid))
        {
            aShips[i].pShip = nullptr;
        }
    }

    for (int32_t i = 0; i < aDrops.size(); i++)
    {
        drop_t &drop = aDrops[i];

        drop.fLifeTime -= lifetimeDeltaTime;
        if (drop.fLifeTime <= 0.0f || (drop.iShip >= 0 && !aShips[drop.iShip].pShip))
        {
            // aDrops.ExtractNoShift(i);
            aDrops[i] = aDrops.back();
            aDrops.pop_back();
            i--;
            continue;
        }

        // RS_RECT & r = aRects[aRects.Add()];
        RS_RECT r;
        if (drop.iShip >= 0)
            r.vPos = (*aShips[drop.iShip].pShip->GetMatrix()) * drop.vPos;
        else
            r.vPos = drop.vPos;

        float fDistance = sqrtf(SQR(r.vPos.x - vCamPos.x) + SQR(r.vPos.z - vCamPos.z));
        float fK = Bring2Range(0.4f, 2.0f, 0.0f, 30.0f, fDistance);

        r.fAngle = 0.0f;
        // Authored 6 cm base splashes used to shrink to 2.4 cm close to the
        // camera. On a confirmed solid hit show the crown grounded at the
        // contact, not an additive billboard hovering over a railing.
        r.fSize = (litImpacts && drop.solid ? std::clamp(fK+.50f,.9f,1.8f) : fK)*fDropsSize;
        const bool shipCrown=litImpacts && drop.iShip>=0;
        const float life=std::clamp(drop.fLifeTime/drop.duration(fDropsLifeTime,shipCrown),0.f,1.f);
        const float energy=shipCrown ? drop.crownEnergy() : 1.f;
        if (shipCrown) r.fSize*=.40f+.68f*energy;
        r.vPos.y += r.fSize;
        // Most hits on timber are pinpricks. A rare large drop has enough
        // energy for the full crown; its spray collapses before frame zero.
        const float release=std::min(life*4.f,1.f);
        const float light=(drop.solid ? crownLight : illumination)*
            (shipCrown ? (.36f+.64f*energy)*release : 1.f);
        const uint32_t litAlpha=static_cast<uint32_t>(float(dwDropsColor>>24)*light);
        r.dwColor=litImpacts ? (dwDropsColor & 0x00ffffffu) | (litAlpha<<24) : dwDropsColor;
        // youngest visible frame is 7, not out-of-range atlas cell 8
        r.dwSubTexture = std::min(7u,static_cast<uint32_t>(8.f*life));

        aRects.push_back(r);
    }

    rs->TextureSet(0, iRainDropsTexture);
    // rs->SetTexture(0, null);
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (rs->TechniqueExecuteStart("rain_drops"))
        do
        {
            StormMetalDrawBillboards(rs->GetNativeDevice(), aRects.data(), aRects.size(), "rain_drops", 8, 1,
                                     1.0f, rs->GetHeightDeformator());
        } while (rs->TechniqueExecuteNext());
#else
    rs->DrawRects(aRects.data(), aRects.size(), "rain_drops", 8, 1);
#endif

    if (!pSea || iVBSeaDrops<0 || iIBSeaDrops<0 || iSeaDropTex<0) { aSeaDrops.clear(); return; }
    if (aSeaDrops.empty()) return;

    // draw circles on the water
    CMatrix IMatrix;
    IMatrix.SetIdentity();
    rs->SetWorld(IMatrix);
    rs->TextureSet(0, iSeaDropTex);

    auto pVSeaDropBuffer = static_cast<SEADROPVERTEX *>(rs->LockVertexBuffer(iVBSeaDrops, storm_render::lock::discard));
    int32_t n = 0;
    if (pVSeaDropBuffer)
        for (int32_t i = 0; i < aSeaDrops.size(); i++)
        {
            seadrop_t &drop = aSeaDrops[i];

            drop.fTime -= lifetimeDeltaTime;
            if (drop.fTime <= 0.0f)
            {
                // aSeaDrops.ExtractNoShift(i);
                aSeaDrops[i] = aSeaDrops.back();
                aSeaDrops.pop_back();
                i--;
                continue;
            }

            CVECTOR v = drop.vPos;
            CVECTOR normal{0.f,1.f,0.f};
            v.y = pSea->WaveXZ(v.x,v.z,litImpacts ? &normal : nullptr) + .015f;
            const float up=std::max(.25f,normal.y);
            const float slopeX=std::clamp(-normal.x/up,-1.6f,1.6f);
            const float slopeZ=std::clamp(-normal.z/up,-1.6f,1.6f);

            SEADROPVERTEX *pV = &pVSeaDropBuffer[n * 4];

            const float age = std::clamp(1.0f - drop.fTime / drop.fLifeTime, 0.f, 1.f);
            float fSize = 0.035f + 0.18f * age;
            const uint32_t alpha = static_cast<uint32_t>(70.f * illumination * (1.f - age));
            const uint32_t rippleColor = ARGB(alpha, dwRainR, dwRainG, dwRainB);
            int32_t frame = std::min(7, static_cast<int32_t>(age * 8.0f));
            float du = 1.0f / 8.0f;
            float u = static_cast<float>(frame) * du;

            pV[0].vPos = v + CVECTOR(-fSize, fSize*(-slopeX-slopeZ), -fSize);
            pV[0].dwColor = rippleColor;
            pV[0].tu = u;
            pV[0].tv = 0.0f;

            pV[1].vPos = v + CVECTOR(fSize, fSize*(slopeX-slopeZ), -fSize);
            pV[1].dwColor = rippleColor;
            pV[1].tu = u + du;
            pV[1].tv = 0.0f;

            pV[2].vPos = v + CVECTOR(fSize, fSize*(slopeX+slopeZ), fSize);
            pV[2].dwColor = rippleColor;
            pV[2].tu = u + du;
            pV[2].tv = 1.0f;

            pV[3].vPos = v + CVECTOR(-fSize, fSize*(-slopeX+slopeZ), fSize);
            pV[3].dwColor = rippleColor;
            pV[3].tu = u;
            pV[3].tv = 1.0f;

            n++;

            if (n >= NUM_SEA_DROPS)
            {
                rs->UnLockVertexBuffer(iVBSeaDrops);
                rs->DrawBuffer(iVBSeaDrops, sizeof(SEADROPVERTEX), iIBSeaDrops, 0, n * 4, 0, n * 2, "sea_rain_drops");

                n = 0;
                pVSeaDropBuffer = static_cast<SEADROPVERTEX *>(rs->LockVertexBuffer(iVBSeaDrops, storm_render::lock::discard));
            }
        }

    if (pVSeaDropBuffer) rs->UnLockVertexBuffer(iVBSeaDrops);
    if (n > 0)
    {
        rs->DrawBuffer(iVBSeaDrops, sizeof(SEADROPVERTEX), iIBSeaDrops, 0, n * 4, 0, n * 2, "sea_rain_drops");
    }
}

#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
void RAIN::DrawRainField()
{
    CMatrix view;
    rs->GetTransform(storm_render::TransformView,view);
    view.Transposition();
    const CVECTOR eye=view.Pos();
    const float speed=storm_metal::rain::Field::wind(pWeather->GetVisualFloat(whf_wind_speed));
    const float angle=pWeather->GetVisualFloat(whf_wind_angle);
    if (!std::isfinite(eye.x)||!std::isfinite(eye.y)||!std::isfinite(eye.z)||!std::isfinite(angle)) return;
    auto draw=field.draw(eye.x,eye.y,eye.z,speed*std::sin(angle),speed*std::cos(angle));
    // The active weather supplies actual sky and directional light; no
    // emissive white rain when both are dark.
    const auto ambient=pWeather->GetVisualColor(whc_sun_ambient);
    const auto haze=pWeather->GetVisualColor(whc_fog_color);
    draw.sky[3]=std::clamp(pWeather->GetVisualFloat(whf_fog_density),0.f,.5f);
    for (unsigned i=0;i<3;++i) {
        const unsigned shift=16-8*i;
        draw.sky[i]=(.64f*float((ambient>>shift)&255u)+.36f*float((haze>>shift)&255u))/255.f;
    }
    BOOL enabled=FALSE;
    rs->GetLightEnable(0,&enabled);
    storm_render::Light sun{};
    if (enabled && rs->GetLight(0,&sun) && sun.Type==storm_render::LightKind::Directional) {
        draw.sun[0]=sun.Diffuse.r; draw.sun[1]=sun.Diffuse.g; draw.sun[2]=sun.Diffuse.b;
        draw.towardSun[0]=-sun.Direction.x; draw.towardSun[1]=-sun.Direction.y; draw.towardSun[2]=-sun.Direction.z;
    }
    if (rs->TechniqueExecuteStart("rain")) do {
        StormMetalDrawRainField(rs->GetNativeDevice(),&draw,pWeather->GetVisualRainDrops());
    } while (rs->TechniqueExecuteNext());
}
#endif

void RAIN::Realize(uint32_t Delta_Time)
{
    if (!bShow)
        return;
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    if (!pWeather || pWeather->GetVisualRainDrops() < 1.f) return;
#endif

    uint32_t i;
    float fFov;

#ifdef STORM_METAL_WEATHER_VISUAL_STATE
    if (pWeather) {
        fWindPower = pWeather->GetVisualFloat(whf_wind_speed) / 18.0f;
        fWindAngle = pWeather->GetVisualFloat(whf_wind_angle);
        fRainWindSpeed = fWindPower * .2f;
    }
#endif

    rs->GetCamera(vCamPos, vCamAng, fFov);

#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
    if (useField) {
        if (fieldReady) {
            if (!fieldAdvanced && Delta_Time) {
                const float speed = storm_metal::rain::Field::wind(pWeather->GetVisualFloat(whf_wind_speed));
                const float angle = pWeather->GetVisualFloat(whf_wind_angle);
                if (std::isfinite(angle)) field.advance(Delta_Time, speed*std::sin(angle), speed*std::cos(angle));
            }
            fieldAdvanced = false;
            DrawRainField();
            RealizeDrops(Delta_Time);
        }
    } else
#endif
    if (iVertexBuffer >= 0)
    {
        bool bDraw = rs->TechniqueExecuteStart("rain");

        if (bDraw)
            for (i = 0; i < dwNumRainBlocks; i++)
            {
                auto dwAlpha = static_cast<uint32_t>(255.0f * static_cast<float>(pRainBlocks[i].dwTime) /
                                                     static_cast<float>(dwRainTimeBlend));
                if (dwAlpha > dwRainMaxBlend)
                    dwAlpha = dwRainMaxBlend;
                dwAlpha = std::min(dwAlpha, 255u); // ARGB packs an 8-bit alpha.
                uint32_t dwColor = ARGB(dwAlpha, dwRainR, dwRainG, dwRainB);
                rs->SetRenderState(storm_render::RenderTextureFactor, dwColor);

                CMatrix mY1, mX, mY2, mWorld;

                mWorld.BuildPosition(vCamPos.x + pRainBlocks[i].vPos.x, pRainBlocks[i].vPos.y,
                                     vCamPos.z + pRainBlocks[i].vPos.z);

                mY1.BuildRotateY(pRainBlocks[i].vAng.y);
                mX.BuildRotateX(fWindPower + pRainBlocks[i].fWindSpeedJitter);
                mY2.BuildRotateY(PI + fWindAngle);

                mWorld = mY1 * mX * mY2 * mWorld;

                pRainBlocks[i].vPos.y -= fRainSpeed * 0.2f * static_cast<float>(Delta_Time) / 60.0f;
                pRainBlocks[i].fWindFlaw += FRAND(fRainJitter) - fRainJitter / 2.0f;
                float f = 0.0f; // pRainBlocks[i].fWindFlaw * float(Delta_Time) / 50.0f;
                pRainBlocks[i].vPos.x +=
                    (fRainSpeed * fRainWindSpeed + f) * static_cast<float>(Delta_Time) / 60.0f * sinf(fWindAngle);
                pRainBlocks[i].vPos.z +=
                    (fRainSpeed * fRainWindSpeed + f) * static_cast<float>(Delta_Time) / 60.0f * cosf(fWindAngle);
                pRainBlocks[i].dwTime += Delta_Time;
                if (pRainBlocks[i].vPos.y < vCamPos.y - fRainHeight)
                {
                    InitialSomeBlockParameters(i);
                    pRainBlocks[i].vPos.y += fRainHeight * 2.0f - 1.0f;
                    pRainBlocks[i].vAng.y = FRAND(PIm2);
                    pRainBlocks[i].dwTime = 0;
                }

                rs->SetTransform(storm_render::TransformWorld, mWorld);

                rs->DrawPrimitive(storm_render::PrimitiveLineList, iVertexBuffer, sizeof(RAINVERTEX), 0,
#ifdef STORM_METAL_WEATHER_VISUAL_STATE
                                  static_cast<uint32_t>(std::clamp(pWeather->GetVisualRainDrops(), 0.f, 50000.f)));
#else
                                  dwNumDrops);
#endif
            }
        if (bDraw)
            while (rs->TechniqueExecuteNext())
            {
            }

        RealizeDrops(Delta_Time);
    }
    // draw rainbow
    if (bRainbowEnable)
    {
        RS_RECT rs_rect;
        CVECTOR vPos = vCamPos + CVECTOR(0.32f, 0.0f, 0.72f) * 1900.0f;
        vPos.y = 350.0f;
        rs_rect.dwColor = 0x0F0F0F;
        rs_rect.vPos = vPos;
        rs_rect.fSize = 1600.0f;
        rs_rect.fAngle = 0.0f;

        rs->TextureSet(0, iRainbowTex);
#ifdef STORM_METAL_RENDERER_CONSUMERS
        if (rs->TechniqueExecuteStart("rainbow"))
            do
            {
                StormMetalDrawBillboards(rs->GetNativeDevice(), &rs_rect, 1, "rainbow", 1, 1, 1.0f,
                                         rs->GetHeightDeformator());
            } while (rs->TechniqueExecuteNext());
#else
        rs->DrawRects(&rs_rect, 1, "rainbow");
#endif
    }
}

uint64_t RAIN::ProcessMessage(MESSAGE &message)
{
    switch (message.Long())
    {
    case 1:
        bShow = (0 != message.Long());
        break;
    }
    return 0;
}

uint32_t RAIN::AttributeChanged(ATTRIBUTES *pAttribute)
{
    if (*pAttribute == "Clear")
    {
        Release();
        bRainbowEnable = false;
        dwNumDrops = 0;
        nearDropRemainder=farDropRemainder=0.;
        return 0;
    }

    if (*pAttribute == "isDone")
    {
        GenerateRain();
        return 0;
    }

    ATTRIBUTES *pParent = pAttribute->GetParent();
    if (*pParent == "RainDrops")
    {
        if (*pAttribute == "DropsNearNum")
        {
            dwDropsNearNum = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "DropsFarNum")
        {
            dwDropsFarNum = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "DropsNearRadius")
        {
            fDropsNearRadius = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "DropsFarRadius")
        {
            fDropsFarRadius = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "DropsLifeTime")
        {
            fDropsLifeTime = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "DropsSize")
        {
            fDropsSize = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "DropsColor")
        {
            dwDropsColor = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "DropsTexture")
        {
            sDropsTexture = to_string(pAttribute->GetThisAttr());
            return 0;
        }
    }
    else if (*pParent == "Rainbow")
    {
        if (*pAttribute == "Enable")
        {
            bRainbowEnable = pAttribute->GetAttributeAsDword() == 1;
            return 0;
        }
        if (*pAttribute == "Texture")
        {
            sRainbowTexture = to_string(pAttribute->GetThisAttr());
            return 0;
        }
    }
    else
    {
        if (*pAttribute == "color")
        {
            dwRainColor = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "NumDrops")
        {
            dwNumDrops = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "DropLength")
        {
            fDropLength = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "Height")
        {
            fRainHeight = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "Radius")
        {
            fRainRadius = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "Speed")
        {
            fRainSpeed = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "Jitter")
        {
            fRainJitter = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "WindSpeedJitter")
        {
            fRainWindSpeedJitter = pAttribute->GetAttributeAsFloat();
            return 0;
        }
        if (*pAttribute == "TimeBlend")
        {
            dwRainTimeBlend = pAttribute->GetAttributeAsDword();
            return 0;
        }
        if (*pAttribute == "MaxBlend")
        {
            dwRainMaxBlend = pAttribute->GetAttributeAsDword();
            return 0;
        }
    }

    return 0;
}
