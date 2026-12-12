#include "track.h"
#include "ship_track_surface.hpp"
#include "shared/sea_spray_light.hpp"
#include "entity.h"
#include "core.h"
#include "math3d.h"
#include "math_inlines.h"

#include <algorithm>
#include <limits>

namespace
{
constexpr uint32_t maxTrackRows(uint32_t columns)
{
    return (uint32_t(std::numeric_limits<uint16_t>::max()) + 1u) / columns;
}

void fillTrackIndices(uint16_t *indices, uint32_t rows, uint32_t columns)
{
    for (uint32_t y = 0; y + 1 < rows; ++y)
        for (uint32_t x = 0; x + 1 < columns; ++x)
        {
            *indices++ = static_cast<uint16_t>(y * columns + x);
            *indices++ = static_cast<uint16_t>((y + 1) * columns + x);
            *indices++ = static_cast<uint16_t>(y * columns + x + 1);
            *indices++ = static_cast<uint16_t>((y + 1) * columns + x);
            *indices++ = static_cast<uint16_t>((y + 1) * columns + x + 1);
            *indices++ = static_cast<uint16_t>(y * columns + x + 1);
        }
}
}

VDX9RENDER *ShipTracks::ShipTrack::pRS = nullptr;
SEA_BASE *ShipTracks::ShipTrack::pSea = nullptr;
int32_t ShipTracks::ShipTrack::iRefCount = 0;
uint32_t ShipTracks::ShipTrack::dwMaxBufferSize1 = 0, ShipTracks::ShipTrack::dwMaxBufferSize2 = 0;
int32_t ShipTracks::ShipTrack::iVTmpBuffer1 = -1, ShipTracks::ShipTrack::iVTmpBuffer2 = -1;
int32_t ShipTracks::ShipTrack::iITmpBuffer1 = -1, ShipTracks::ShipTrack::iITmpBuffer2 = -1;

ShipTracks::~ShipTracks()
{
    for (const auto &ship : aShips)
        delete ship;
    // aShips.DelAllWithPointers();
}

bool ShipTracks::Init()
{
    entid_t sea_id;

    ShipTrack::pRS = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    Assert(ShipTrack::pRS);
    if (sea_id = core.GetEntityId("sea"))
        ShipTrack::pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(sea_id));
    return true;
}

void ShipTracks::ResetTrack(SHIP_BASE *pShip)
{
    for (int32_t i = 0; i < aShips.size(); i++)
        if (aShips[i]->pShip == pShip)
        {
            aShips[i]->Reset();
            break;
        }
}

void ShipTracks::AddShip(SHIP_BASE *pShip)
{
    auto *pST = new ShipTrack;

    if (pST->Update(pShip))
        aShips.push_back(pST);
    else
        delete pST;
}

void ShipTracks::DelShip(SHIP_BASE *pShip)
{
    for (int32_t i = 0; i < aShips.size(); i++)
        if (aShips[i]->pShip == pShip)
        {
            STORM_DELETE(aShips[i]);
            aShips.erase(aShips.begin() + i);
            break;
        }
}

void ShipTracks::Execute(uint32_t dwDeltaTime)
{
}

void ShipTracks::Realize(uint32_t dwDeltaTime)
{
    for (int32_t i = 0; i < aShips.size(); i++)
    {
        aShips[i]->Execute(static_cast<float>(dwDeltaTime) * 0.001f);
        aShips[i]->Realize(static_cast<float>(dwDeltaTime) * 0.001f);
    }
}

ShipTracks::ShipTrack::ShipTrack()
{
    bFirstExecute = true;
    iTrackTexture1 = -1;
    iTrackTexture2 = -1;
    iRefCount++;
}

ShipTracks::ShipTrack::~ShipTrack()
{
    iRefCount--;
    if (iRefCount <= 0)
    {
        iRefCount = 0;

        pRS->ReleaseVertexBuffer(iVTmpBuffer1);
        iVTmpBuffer1 = -1;
        pRS->ReleaseVertexBuffer(iVTmpBuffer2);
        iVTmpBuffer2 = -1;

        pRS->ReleaseIndexBuffer(iITmpBuffer1);
        iITmpBuffer1 = -1;
        pRS->ReleaseIndexBuffer(iITmpBuffer2);
        iITmpBuffer2 = -1;

        dwMaxBufferSize1 = 0;
        dwMaxBufferSize2 = 0;
    }

    pRS->TextureRelease(iTrackTexture1);
    iTrackTexture1 = -1;
    pRS->TextureRelease(iTrackTexture2);
    iTrackTexture2 = -1;
}

bool ShipTracks::ShipTrack::Update(SHIP_BASE *pShip)
{
    auto *pAChar = pShip->GetACharacter();
    Assert(pAChar);
    auto *pATrack = pAChar->FindAClass(pAChar, "Ship.Track");
    auto *pATrack1 = pAChar->FindAClass(pAChar, "Ship.Track1");
    auto *pATrack2 = pAChar->FindAClass(pAChar, "Ship.Track2");

    if (!pATrack || !pATrack1 || !pATrack2)
        return false;
    if (!pATrack->GetAttributeAsDword("Enable", 0))
        return false;

    fTrackDistance = pATrack->GetAttributeAsFloat("TrackDistance");
    fTrackDistance = std::isfinite(fTrackDistance) ? std::clamp(fTrackDistance, .25f, 16.f) : 1.f;
    fUP1 = pATrack->GetAttributeAsFloat("WaveHeight1");
    fUP2 = pATrack->GetAttributeAsFloat("WaveHeight2");

    const std::string sTex1 = pATrack1->GetAttribute("Texture");
    fZStart1 = pATrack1->GetAttributeAsFloat("ZStart");
    fLifeTime1 = pATrack1->GetAttributeAsFloat("LifeTime");
    sscanf(pATrack1->GetAttribute("Width"), "%f, %f", &fWidth11, &fWidth12);
    sscanf(pATrack1->GetAttribute("Speed"), "%f, %f", &fSpeed11, &fSpeed12);
    fTrackStep1 = pATrack1->GetAttributeAsFloat("TrackWidthSteps");

    const std::string sTex2 = pATrack2->GetAttribute("Texture");
    fZStart2 = pATrack2->GetAttributeAsFloat("ZStart");
    fLifeTime2 = pATrack2->GetAttributeAsFloat("LifeTime");
    sscanf(pATrack2->GetAttribute("Width"), "%f, %f", &fWidth21, &fWidth22);
    sscanf(pATrack2->GetAttribute("Speed"), "%f, %f", &fSpeed21, &fSpeed22);
    fTrackStep2 = pATrack2->GetAttributeAsFloat("TrackWidthSteps");

    dwTrackStep1 = static_cast<int32_t>(fTrackStep1);
    dwTrackStep2 = static_cast<int32_t>(fTrackStep2);

    pRS->TextureRelease(iTrackTexture1);
    iTrackTexture1 = -1;
    pRS->TextureRelease(iTrackTexture2);
    iTrackTexture2 = -1;

    this->pShip = pShip;
    // TODO: check this
    //this->fTrackDistance = fTrackDistance; //~!~

    if (this->pShip)
    {
        iTrackTexture1 = pRS->TextureCreate(sTex1.c_str());
        iTrackTexture2 = pRS->TextureCreate(sTex2.c_str());

        this->vLastPos = pShip->GetPos();
        remainder = trailDistance = 0.;
    }

    aTrack1.clear();
    aTrack2.clear();

    return true;
}

bool ShipTracks::ShipTrack::Reserve1(uint32_t dwSize)
{
    const auto dwNewSize = (dwSize / (100) + 1) * (100);

    if (dwMaxBufferSize1 >= dwNewSize)
        return iVTmpBuffer1 != -1 && iITmpBuffer1 != -1;

    dwMaxBufferSize1 = dwNewSize;

    pRS->ReleaseVertexBuffer(iVTmpBuffer1);
    iVTmpBuffer1 = -1;
    pRS->ReleaseIndexBuffer(iITmpBuffer1);
    iITmpBuffer1 = -1;

    iVTmpBuffer1 = pRS->CreateVertexBuffer(storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
                                           dwMaxBufferSize1 * dwTrackStep1 * sizeof(TrackVertex),
                                           storm_render::usage::writeOnly | storm_render::usage::dynamic);
    const auto indexRows = std::min(dwNewSize, maxTrackRows(dwTrackStep1));
    iITmpBuffer1 = pRS->CreateIndexBuffer((indexRows - 1) * (dwTrackStep1 - 1) * 6 * sizeof(uint16_t),
                                          storm_render::usage::writeOnly | storm_render::usage::dynamic);

    if (iVTmpBuffer1 == -1 || iITmpBuffer1 == -1)
    {
        dwMaxBufferSize1 = 0;
        pRS->ReleaseVertexBuffer(iVTmpBuffer1);
        iVTmpBuffer1 = -1;
        pRS->ReleaseIndexBuffer(iITmpBuffer1);
        iITmpBuffer1 = -1;
        return false;
    }

    auto *pI = static_cast<uint16_t *>(pRS->LockIndexBuffer(iITmpBuffer1));
    fillTrackIndices(pI, indexRows, dwTrackStep1);
    pRS->UnLockIndexBuffer(iITmpBuffer1);

    return true;
}

bool ShipTracks::ShipTrack::Reserve2(uint32_t dwSize)
{
    const auto dwNewSize = (dwSize / (20) + 1) * (20);

    if (dwMaxBufferSize2 >= dwNewSize)
        return iVTmpBuffer2 != -1 && iITmpBuffer2 != -1;

    dwMaxBufferSize2 = dwNewSize;

    pRS->ReleaseVertexBuffer(iVTmpBuffer2);
    iVTmpBuffer2 = -1;
    pRS->ReleaseIndexBuffer(iITmpBuffer2);
    iITmpBuffer2 = -1;

    iVTmpBuffer2 = pRS->CreateVertexBuffer(storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
                                           dwMaxBufferSize2 * dwTrackStep2 * sizeof(TrackVertex),
                                           storm_render::usage::writeOnly | storm_render::usage::dynamic);
    const auto indexRows = std::min(dwNewSize, maxTrackRows(dwTrackStep2));
    iITmpBuffer2 = pRS->CreateIndexBuffer((indexRows - 1) * (dwTrackStep2 - 1) * 6 * sizeof(uint16_t), storm_render::usage::writeOnly);

    if (iVTmpBuffer2 == -1 || iITmpBuffer2 == -1)
    {
        dwMaxBufferSize2 = 0;
        pRS->ReleaseVertexBuffer(iVTmpBuffer2);
        iVTmpBuffer2 = -1;
        pRS->ReleaseIndexBuffer(iITmpBuffer2);
        iITmpBuffer2 = -1;
        return false;
    }

    auto *pI = static_cast<uint16_t *>(pRS->LockIndexBuffer(iITmpBuffer2));
    fillTrackIndices(pI, indexRows, dwTrackStep2);
    pRS->UnLockIndexBuffer(iITmpBuffer2);

    return true;
}

void ShipTracks::ShipTrack::Execute(float fDeltaTime)
{
    if (!pShip || !pSea || !std::isfinite(fDeltaTime) || fDeltaTime < 0.f)
        return;

    if (bFirstExecute)
    {
        vLastPos = pShip->GetPos();
        remainder = trailDistance = 0.;
        bFirstExecute = false;
    }

    const auto vCurPos = pShip->GetPos();
    const auto vCurAng = pShip->GetAng();
    if (!std::isfinite(vCurPos.x) || !std::isfinite(vCurPos.y) || !std::isfinite(vCurPos.z) || !std::isfinite(vCurAng.y))
        return;

    const auto vBoxSize = pShip->GetBoxsize();

    auto vDist = vCurPos - vLastPos;
    vDist.y = 0.0;
    auto fCurrentDistance = sqrtf(~vDist);
    const bool waterContact = pShip->HasWaterContact();
    if (!waterContact || !hadWaterContact)
    {
        if (hadWaterContact) ++segment;
        // Rebase through flight and the first contact frame; old rows keep
        // aging below, but no wake is interpolated across the airborne path.
        fCurrentDistance = 0.f;
        remainder = 0.;
    }
    hadWaterContact = waterContact;
    if (!std::isfinite(fCurrentDistance) || fCurrentDistance > 100.f)
    {
        fCurrentDistance = 0.f;
        remainder = trailDistance = 0.;

        aTrack1.clear();
        aTrack2.clear();
    }
    const uint64_t shipId = pShip->GetId();
    const auto seed = static_cast<uint32_t>(shipId ^ (shipId >> 32));
    const auto rows = ship_track_surface::stations(remainder, fCurrentDistance, fTrackDistance);
    if (rows.count)
    {
        // Rows must span perpendicular to the actual trail. Using the hull's
        // yaw here collapses every triangle to a line during a broadside slide.
        const CVECTOR vDir = vDist / fCurrentDistance;
        const CVECTOR heading(sinf(vCurAng.y), 0.f, cosf(vCurAng.y));
        const float headingAlignment = (vDir | heading);
        const float crossAlignment = vDir.x * heading.z - vDir.z * heading.x;
        // Retain the authored fore/aft offset when sailing straight; project
        // the hull dimensions onto the flow so broadside release uses the beam.
        const float trailHull = std::hypot(vBoxSize.z * headingAlignment, vBoxSize.x * crossAlignment);
        const float cross = std::abs(crossAlignment);
        const auto smooth = [](float x) {
            x = std::clamp(x, 0.f, 1.f);
            return x*x*(3.f-2.f*x);
        };
        // Once the hull slides across its course, emit behind the actual
        // cross-flow footprint rather than carrying a bow offset sideways.
        const float slip = smooth((cross-.08f)/.17f);
        const float aperture = smooth((cross-.18f)/.62f);
        const float across = headingAlignment < 0.f ? 1.f : slip;
        const auto releaseOffset = [&](float authored) {
            const float straight = trailHull * authored;
            const float aft = -std::max(trailHull*std::abs(authored), .28f*trailHull*aperture);
            return std::lerp(straight, aft, across);
        };
        const float beamGain = std::hypot(headingAlignment, crossAlignment *
            std::clamp(vBoxSize.z / std::max(vBoxSize.x, .1f), 1.f, 2.5f));
        const float lateralSpan = std::hypot(vBoxSize.x*headingAlignment, vBoxSize.z*crossAlignment);
        const float keelAlpha = 1.f - aperture;
        const float previousSpeed = std::abs(pShip->GetCurrentSpeed());
        const float measuredSpeed = fDeltaTime > .0001f ? fCurrentDistance / fDeltaTime : previousSpeed;
        const auto fSpeed = std::clamp(std::lerp(measuredSpeed, previousSpeed,
            std::clamp(std::abs(headingAlignment),0.f,1.f)) / 20.0f, 0.f, 1.f);
        if (!aTrack1.empty() && aTrack1.front().segment==segment &&
            vDir.z*aTrack1.front().fCos+vDir.x*aTrack1.front().fSin<.25f)
            ++segment; // never connect crossed strips after a sharp reversal
        const float persistence = ship_track_surface::lifetimeScale(measuredSpeed);
        const auto reserveNewRows = [count=rows.count](auto &strip) {
            const auto oldSize = strip.size();
            strip.resize(oldSize + count);
            std::move_backward(strip.begin(), strip.begin() + oldSize, strip.end());
        };
        reserveNewRows(aTrack1);
        reserveNewRows(aTrack2);
        for (unsigned i = 0; i < rows.count; ++i)
        {
            const auto fDistance = static_cast<float>(rows.first + i * double(fTrackDistance));
            const float birth = fDeltaTime * std::clamp(fDistance / fCurrentDistance, 0.f, 1.f);
            trailDistance += fTrackDistance;

            const auto j = rows.count - 1 - i;
            const auto noiseSeed = seed ^ (0x96277f09u * (segment + 1u));
            const auto range = [&](float lower, float upper, uint32_t salt) {
                return std::lerp(lower, upper, ship_track_surface::coherent(trailDistance / 9., noiseSeed ^ salt));
            };
            auto &outer = aTrack1[j];
            outer.vPos = vLastPos + vDir * (fDistance + releaseOffset(fZStart1));
            outer.fCos = vDir.z;
            outer.fSin = vDir.x;
            outer.fTime = -birth;
            outer.distance = trailDistance;
            outer.lifetime = std::max(.1f, fLifeTime1 * persistence);
            const float foamWidth = range(fWidth11, fWidth12, 0x52551b0du) * beamGain;
            outer.fWidth = std::lerp(foamWidth, std::max(foamWidth, lateralSpan*.66f), aperture);
            outer.fSpeed = fSpeed * range(fSpeed11, fSpeed12, 0xfc812f47u);
            outer.fInitialAlpha = fSpeed;
            outer.segment = segment;

            auto &keel = aTrack2[j];
            keel.vPos = vLastPos + vDir * (fDistance + releaseOffset(fZStart2));
            keel.fCos = vDir.z;
            keel.fSin = vDir.x;
            keel.fTime = -birth;
            keel.distance = trailDistance;
            keel.lifetime = std::max(.1f, fLifeTime2 * persistence);
            keel.fWidth = range(fWidth21, fWidth22, 0xae9a713fu) * beamGain;
            keel.fSpeed = fSpeed * range(fSpeed21, fSpeed22, 0x535c8d27u);
            keel.fInitialAlpha = fSpeed * keelAlpha;
            keel.segment = segment;
        }
    }
    remainder = rows.remainder;
    vLastPos = vCurPos;
    constexpr double outerPeriod = 20., keelPeriod = 10./3.;

    const auto ageRows = [fDeltaTime](auto &strip) {
        for (auto &T : strip)
        {
            T.fTime += fDeltaTime;
            T.fAlpha = T.fInitialAlpha * Clamp(1.f - T.fTime / T.lifetime);
        }
        std::erase_if(strip, [](const Track &T) { return T.fTime >= T.lifetime; });
    };
    ageRows(aTrack1);
    ageRows(aTrack2);

    CVECTOR camPos, camAng;
    float camPersp = 0.f;
    pRS->GetCamera(camPos, camAng, camPersp);
    const float camDx = vCurPos.x - camPos.x, camDz = vCurPos.z - camPos.z;
    const float camDistSq = camDx * camDx + camDz * camDz;
    if (camDistSq > 1200.f * 1200.f)
        return;

    // Use the same displaced sample as the sea. Crossfade to a single
    // sample per row, not a camera-distance jump between two wave heights.
    const auto tint = sea_spray::current(*pRS, camPos - vCurPos).water;
    const float range = std::sqrt(camDistSq);
    const float detail = std::clamp((340.f - range) / 120.f, 0.f, 1.f);
    const float lift = std::clamp(std::lerp(fUP1, fUP2, range / 1200.f) * .45f, .025f, .12f);
    auto sampleRow = [&](const Track &row) {
        auto center = pSea->SampleFoamPoint(row.vPos.x, row.vPos.z);
        center.position.x -= row.vPos.x;
        center.position.z -= row.vPos.z;
        return center;
    };
    auto samplePoint = [&](float x, float z, const SEA_BASE::FoamPoint &center) {
        auto point = center;
        point.position.x += x;
        point.position.z += z;
        if (detail > 0.f) {
            const auto exact = pSea->SampleFoamPoint(x,z);
            if (detail == 1.f) point = exact;
            else point.position += (exact.position - point.position) * detail;
            point.turbulence = std::lerp(point.turbulence, exact.turbulence, detail);
        }
        point.position.y += lift;
        // Turbulent water already draws the fresh foam in the sea pass.
        // The authored tracks take over as the aeration disperses.
        const float air = std::clamp((point.turbulence - .03f) / .49f, 0.f, 1.f);
        return std::pair{point.position - vCurPos, 1.f - .9f * air * air * (3.f - 2.f * air)};
    };

    if (Reserve1(aTrack1.size()))
        if (aTrack1.size() > 1)
        {
            auto *pV = static_cast<TrackVertex *>(pRS->LockVertexBuffer(iVTmpBuffer1, storm_render::lock::discard));
            const double wrapOrigin = std::floor(aTrack1.front().distance / outerPeriod);
            for (int32_t i = 0; i < aTrack1.size(); i++)
            {
                auto &T = aTrack1[i];
                const float width = ship_track_surface::evolveWidth(T.fWidth, T.fSpeed, T.fTime, T.lifetime);
                const auto foam = ship_track_surface::foam(T.distance, outerPeriod, wrapOrigin, T.fTime / T.lifetime,
                    seed ^ (0x9e3779b9u * (T.segment + 1u)));
                const auto center = detail < 1.f ? sampleRow(T) : SEA_BASE::FoamPoint{CVECTOR(0.f),0.f};
                int32_t xxx = 0;
                for (float xx = 0; xx < fTrackStep1; xx++)
                {
                    const auto k = xx / (fTrackStep1 - 1.0f);
                    auto x = width * (k - 0.5f);
                    auto z = 0.0f;
                    RotateAroundY(x, z, T.fCos, T.fSin);
                    x += T.vPos.x;
                    z += T.vPos.z;
                    const auto [position, coverage] = samplePoint(x, z, center);
                    pV[i * dwTrackStep1 + xxx].vPos = position;
                    const auto sample = foam.at(k);
                    pV[i * dwTrackStep1 + xxx].tu = sample.u;
                    pV[i * dwTrackStep1 + xxx].tv = sample.v;
                    pV[i * dwTrackStep1 + xxx].dwColor = ARGB(std::clamp(T.fAlpha * coverage * sample.coverage * 0.58f * 255.0f, 0.f, 255.f), 0, 0, 0) | tint;
                    xxx++;
                }
            }
            pRS->UnLockVertexBuffer(iVTmpBuffer1);
        }

    if (Reserve2(aTrack2.size()))
        if (aTrack2.size() > 1)
        {
            auto *pV = static_cast<TrackVertex *>(pRS->LockVertexBuffer(iVTmpBuffer2, storm_render::lock::discard));
            const double wrapOrigin = std::floor(aTrack2.front().distance / keelPeriod);
            for (int32_t i = 0; i < aTrack2.size(); i++)
            {
                auto &T = aTrack2[i];
                const float width = ship_track_surface::evolveWidth(T.fWidth, -T.fSpeed, T.fTime, T.lifetime);
                const auto foam = ship_track_surface::foam(T.distance, keelPeriod, wrapOrigin, T.fTime / T.lifetime,
                    seed ^ (0x723137e9u * (T.segment + 1u)));
                const auto center = detail < 1.f ? sampleRow(T) : SEA_BASE::FoamPoint{CVECTOR(0.f),0.f};
                int32_t xxx = 0;
                for (float xx = 0; xx < fTrackStep2; xx++)
                {
                    const auto k = xx / (fTrackStep2 - 1.0f);
                    auto x = width * (k - 0.5f);
                    auto z = 0.0f;
                    RotateAroundY(x, z, T.fCos, T.fSin);
                    x += T.vPos.x;
                    z += T.vPos.z;
                    const auto [position, coverage] = samplePoint(x, z, center);
                    pV[i * dwTrackStep2 + xxx].vPos = position;
                    const auto sample = foam.at(k);
                    pV[i * dwTrackStep2 + xxx].tu = sample.u;
                    pV[i * dwTrackStep2 + xxx].tv = sample.v;
                    pV[i * dwTrackStep2 + xxx].dwColor = ARGB(std::clamp(T.fAlpha * coverage * sample.coverage * 0.62f * 255.0f, 0.f, 255.f), 0, 0, 0) | tint;
                    xxx++;
                }
            }
            pRS->UnLockVertexBuffer(iVTmpBuffer2);
        }
}

void ShipTracks::ShipTrack::Reset()
{
    bFirstExecute = true;
    hadWaterContact = true;
    segment = 0;
    remainder = trailDistance = 0.;

    aTrack1.clear();
    aTrack2.clear();
}

uint32_t ShipTracks::AttributeChanged(ATTRIBUTES *pA)
{
    if (*pA == "ResetTracks")
    {
        for (int32_t i = 0; i < aShips.size(); i++)
        {
            aShips[i]->Reset();
        }
    }
    return 0;
}

void ShipTracks::ShipTrack::Realize(float fDeltaTime)
{
    if (!pShip || !pSea)
        return;

    CVECTOR camPos, camAng;
    float camPersp = 0.f;
    pRS->GetCamera(camPos, camAng, camPersp);
    const CVECTOR shipPos = pShip->GetPos();
    const float camDx = shipPos.x - camPos.x, camDz = shipPos.z - camPos.z;
    if (camDx * camDx + camDz * camDz > 1200.f * 1200.f)
        return;

    // pRS->SetTransform(D3DTS_WORLD, CMatrix());
    const CMatrix m;
    m.Pos() = shipPos;
    pRS->SetTransform(storm_render::TransformWorld, m);

    // Keep the full wake, but reuse a bounded local-index grid. On long fast
    // tracks, global 16-bit indices wrap and join distant parts of the wake.
    // Adjacent batches share one row; separate water contacts never do.
    const auto draw = [&](const auto &rows, uint32_t step, int32_t vb, int32_t ib) {
        for (size_t first = 0; first < rows.size();)
        {
            size_t end = first + 1;
            // Fast foam can expire before older rows laid at sailing speed.
            // Don't bridge the resulting gap with a stretched texture quad.
            while (end < rows.size() && rows[end].segment == rows[first].segment &&
                   rows[end - 1].distance - rows[end].distance <= 1.5 * fTrackDistance)
                ++end;
            for (size_t row = first; row + 1 < end;)
            {
                const auto count = std::min(end - row, size_t(maxTrackRows(step)));
                pRS->DrawBuffer(vb, sizeof(TrackVertex), ib, int32_t(row * step), count * step,
                    0, (step - 1) * (count - 1) * 2, "ShipTrack");
                row += count - 1;
            }
            first = end;
        }
    };

    if (aTrack1.size() > 1)
    {
        pRS->TextureSet(0, iTrackTexture1);
        draw(aTrack1, dwTrackStep1, iVTmpBuffer1, iITmpBuffer1);
    }

    if (aTrack2.size() > 1)
    {
        pRS->TextureSet(0, iTrackTexture2);
        draw(aTrack2, dwTrackStep2, iVTmpBuffer2, iITmpBuffer2);
    }
}
