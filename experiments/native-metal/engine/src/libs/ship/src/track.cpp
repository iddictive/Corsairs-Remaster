#include "track.h"
#include "ship_track_mesh.hpp"
#include "shared/sea_spray_light.hpp"
#include "entity.h"
#include "core.h"
#include "math3d.h"
#include "math_inlines.h"

#include <algorithm>
#include <limits>
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#endif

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
    const float dt = static_cast<float>(dwDeltaTime) * 0.001f;
    const size_t count = aShips.size();
    if (!count) return;
    const auto *mesh = ShipTrack::pSea ? ShipTrack::pSea->GetFoamMesh() : nullptr;
#ifdef __APPLE__
    if (mesh && count > 1 && ShipTrack::pRS)
    {
        CVECTOR camPos, camAng;
        float camPersp = 0.f;
        ShipTrack::pRS->GetCamera(camPos, camAng, camPersp);
        static thread_local std::vector<uint32_t> tints;
        tints.resize(count);
        for (size_t i = 0; i < count; ++i)
        {
            const CVECTOR shipPos = aShips[i]->pShip ? aShips[i]->pShip->GetPos() : CVECTOR(0.f);
            tints[i] = sea_spray::current(*ShipTrack::pRS, camPos - shipPos).water;
        }
        auto **ships = aShips.data();
        const uint32_t *tintData = tints.data();
        dispatch_apply(count, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^(size_t i) {
            ships[i]->ExecutePrepared(dt, camPos, tintData[i]);
        });
        for (size_t i = 0; i < count; ++i)
            aShips[i]->Realize(dt);
        return;
    }
#endif
    for (size_t i = 0; i < count; ++i)
    {
        aShips[i]->Execute(dt);
        aShips[i]->Realize(dt);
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
    // Leave room for a centre sample and both spreading shoulders.
    dwTrackStep1 = std::max(17u, static_cast<uint32_t>(pATrack1->GetAttributeAsFloat("TrackWidthSteps")));

    const std::string sTex2 = pATrack2->GetAttribute("Texture");
    fZStart2 = pATrack2->GetAttributeAsFloat("ZStart");
    fLifeTime2 = pATrack2->GetAttributeAsFloat("LifeTime");
    sscanf(pATrack2->GetAttribute("Width"), "%f, %f", &fWidth21, &fWidth22);
    sscanf(pATrack2->GetAttribute("Speed"), "%f, %f", &fSpeed21, &fSpeed22);
    dwTrackStep2 = std::max(9u, static_cast<uint32_t>(pATrack2->GetAttributeAsFloat("TrackWidthSteps")));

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
    CVECTOR camPos, camAng;
    float camPersp = 0.f;
    pRS->GetCamera(camPos, camAng, camPersp);
    const CVECTOR vCurPos = pShip ? pShip->GetPos() : CVECTOR(0.f);
    const auto tint = sea_spray::current(*pRS, camPos - vCurPos).water;
    ExecutePrepared(fDeltaTime, camPos, tint);
}

void ShipTracks::ShipTrack::ExecutePrepared(float fDeltaTime, const CVECTOR &camPos, uint32_t tint)
{
    clippedOuter.clear();
    clippedKeel.clear();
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
    if (!waterContact || !hadWaterContact || (fDeltaTime == 0.f && fCurrentDistance > 0.f))
    {
        if (hadWaterContact) ++segment;
        // A pose change while paused is not motion through water either.
        fCurrentDistance = 0.f;
        remainder = 0.;
    }
    hadWaterContact = waterContact;
    const float maxStepDistance = std::max(150.f, 450.f * std::min(fDeltaTime, 0.5f));
    if (!std::isfinite(fCurrentDistance) || fCurrentDistance > 1000.f)
    {
        fCurrentDistance = 0.f;
        remainder = trailDistance = 0.;

        aTrack1.clear();
        aTrack2.clear();
    }
    else if (fCurrentDistance > maxStepDistance)
    {
        ++segment;
        fCurrentDistance = 0.f;
        remainder = 0.;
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
        // Once the hull slides across its course, emit behind the actual
        // cross-flow footprint rather than carrying a bow offset sideways.
        const float slip = ship_track_surface::smooth((cross-.08f)/.17f);
        const float aperture = ship_track_surface::smooth((cross-.18f)/.62f);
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
        const float measuredSpeed = fCurrentDistance / fDeltaTime;
        const float speed = std::lerp(measuredSpeed, previousSpeed, std::clamp(std::abs(headingAlignment),0.f,1.f));
        const auto fSpeed = std::clamp(speed / ship_track_surface::sailingSpeed, 0.f, 1.f);
        const float start1 = releaseOffset(fZStart1), start2 = releaseOffset(fZStart2);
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
            outer.vPos = vLastPos + vDir * (fDistance + start1);
            outer.fCos = vDir.z;
            outer.fSin = vDir.x;
            outer.fTime = -birth;
            outer.distance = trailDistance;
            outer.lifetime = std::max(.1f, fLifeTime1 * persistence);
            const float foamWidth = range(fWidth11, fWidth12, 0x52551b0du) * beamGain;
            outer.fWidth = std::lerp(foamWidth, std::max(foamWidth, lateralSpan*.66f), aperture);
            outer.release = ship_track_surface::release(speed, .5f*trailHull+start1, outer.fWidth, lateralSpan*keelAlpha);
            outer.fSpeed = fSpeed * range(fSpeed11, fSpeed12, 0xfc812f47u);
            outer.fInitialAlpha = fSpeed;
            outer.segment = segment;

            auto &keel = aTrack2[j];
            keel.vPos = vLastPos + vDir * (fDistance + start2);
            keel.fCos = vDir.z;
            keel.fSin = vDir.x;
            keel.fTime = -birth;
            keel.distance = trailDistance;
            keel.lifetime = std::max(.1f, fLifeTime2 * persistence);
            keel.fWidth = range(fWidth21, fWidth22, 0xae9a713fu) * beamGain;
            keel.release = ship_track_surface::release(speed, .5f*trailHull+start2);
            keel.fSpeed = fSpeed * range(fSpeed21, fSpeed22, 0x535c8d27u);
            keel.fInitialAlpha = fSpeed * keelAlpha;
            keel.segment = segment;
        }
    }
    remainder = rows.remainder;
    vLastPos = vCurPos;

    const auto ageRows = [fDeltaTime](auto &strip) {
        for (auto &T : strip)
        {
            T.fTime += fDeltaTime;
            T.fAlpha = T.fInitialAlpha * T.release.onset(T.fTime) * Clamp(1.f - T.fTime / T.lifetime);
        }
        std::erase_if(strip, [](const Track &T) { return T.fTime >= T.lifetime; });
    };
    ageRows(aTrack1);
    ageRows(aTrack2);

    const float camDx = vCurPos.x - camPos.x, camDz = vCurPos.z - camPos.z;
    const float camDistSq = camDx * camDx + camDz * camDz;
    if (camDistSq > 1200.f * 1200.f)
        return;

    const auto *mesh = pSea->GetFoamMesh();
    const auto project = [&](const std::vector<Track> &strip, int32_t buffer, uint32_t columns,
                             double period, uint32_t salt, float drift, float opacity,
                             std::vector<TrackVertex> &clipped) {
        auto *vertices = mesh ? nullptr :
            static_cast<TrackVertex *>(pRS->LockVertexBuffer(buffer, storm_render::lock::discard));
        const double wrapOrigin = std::floor(strip.front().distance / period);
        ship_track_surface::Edge previousEdge{};
        ship_track_surface::FoamRow previousFoam{};
        const Track *previous = nullptr;
        for (const auto &row : strip)
        {
            const float width = ship_track_surface::evolveWidth(row.fWidth, drift*row.fSpeed, row.fTime, row.lifetime)
                              + row.release.widthGain(row.fTime);
            const auto foam = ship_track_surface::foam(row.distance, period, wrapOrigin, row.fTime / row.lifetime,
                seed ^ (salt * (row.segment + 1u)));

            // A fast ship can be hundreds of metres away from the row under
            // the camera. Crossfade the displaced samples at the row itself.
            const float dx = row.vPos.x - camPos.x, dz = row.vPos.z - camPos.z;
            const float range = std::sqrt(dx*dx + dz*dz);
            if (mesh)
            {
                const float x = row.vPos.x, z = row.vPos.z;
                const float rx = width*.5f*row.fCos, rz = -width*.5f*row.fSin;
                const ship_track_surface::Edge edge{{x-rx,z-rz},{x+rx,z+rz}};
                if (previous && connected(*previous,row) &&
                    (previous->fAlpha > 0.f || row.fAlpha > 0.f))
                {
                    const auto vertex = [&](const ship_track_surface::Contact &p) {
                        const auto a = previousFoam.at(p.u), b = foam.at(p.u);
                        const float alpha = std::lerp(previous->fAlpha*a.coverage,row.fAlpha*b.coverage,p.v)
                                          * ship_track_surface::ribbonCoverage(p.turbulence) * opacity;
                        const uint32_t color = ARGB(std::clamp(alpha*255.f,0.f,255.f),0,0,0) | tint;
                        const CVECTOR pos(p.x, p.y + ship_track_surface::contactLift(range), p.z);
                        return TrackVertex{pos,color,std::lerp(a.u,b.u,p.v),std::lerp(a.v,b.v,p.v)};
                    };
                    ship_track_surface::projectStrip(*mesh,previousEdge,edge,[&](const auto *points, unsigned n) {
                        const auto a = vertex(points[0]);
                        auto b = vertex(points[1]);
                        for (unsigned i = 2; i < n; ++i)
                        {
                            const auto c = vertex(points[i]);
                            clipped.push_back(a);
                            clipped.push_back(b);
                            clipped.push_back(c);
                            b = c;
                        }
                    });
                }
                previous = &row;
                previousFoam = foam;
                previousEdge = edge;
                continue;
            }
            const float lift = std::clamp(std::lerp(fUP1, fUP2, range / 1200.f) * .45f, .025f, .12f);
            const auto surface = [&](float across) {
                const float lateral = width * (across-.5f);
                const float x = row.vPos.x + lateral*row.fCos, z = row.vPos.z - lateral*row.fSin;
                return pSea->SampleFoamPoint(x,z);
            };
            const auto interpolate = [](SEA_BASE::FoamPoint a, const SEA_BASE::FoamPoint &b, float t) {
                a.position += (b.position - a.position) * t;
                a.turbulence = std::lerp(a.turbulence, b.turbulence, t);
                return a;
            };
            const auto emit = [&](unsigned column, float across, SEA_BASE::FoamPoint point) {
                point.position.y += lift;
                const auto sample = foam.at(across);
                const float alpha = row.fAlpha * ship_track_surface::ribbonCoverage(point.turbulence) * sample.coverage * opacity;
                vertices[column].vPos = point.position - vCurPos;
                vertices[column].tu = sample.u;
                vertices[column].tv = sample.v;
                vertices[column].dwColor = ARGB(std::clamp(alpha*255.f, 0.f, 255.f), 0, 0, 0) | tint;
            };
            ship_track_surface::projectRow(columns,width,range,surface,interpolate,emit);
            vertices += columns;
        }
        if (!mesh) pRS->UnLockVertexBuffer(buffer);
    };
    if (aTrack1.size() > 1 && (mesh || Reserve1(aTrack1.size())))
        project(aTrack1, iVTmpBuffer1, dwTrackStep1, 20., 0x9e3779b9u, 1.f, .58f, clippedOuter);
    if (aTrack2.size() > 1 && (mesh || Reserve2(aTrack2.size())))
        project(aTrack2, iVTmpBuffer2, dwTrackStep2, 10./3., 0x723137e9u, -1.f, .62f, clippedKeel);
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

    const auto *mesh = pSea->GetFoamMesh();
    const CMatrix m;
    m.Pos() = mesh ? CVECTOR(mesh->originX,0.f,mesh->originZ) : shipPos;
    pRS->SetTransform(storm_render::TransformWorld, m);

    if (mesh)
    {
        const auto drawMesh = [&](int32_t texture, const std::vector<TrackVertex> &vertices) {
            if (vertices.empty()) return;
            pRS->TextureSet(0, texture);
            pRS->DrawPrimitiveUP(storm_render::PrimitiveTriangleList,
                storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
                uint32_t(vertices.size()/3), vertices.data(), sizeof(TrackVertex), "ShipTrack");
        };
        drawMesh(iTrackTexture1,clippedOuter);
        drawMesh(iTrackTexture2,clippedKeel);
        return;
    }

    // Keep the full wake, but reuse a bounded local-index grid. On long fast
    // tracks, global 16-bit indices wrap and join distant parts of the wake.
    // Adjacent batches share one row; separate water contacts never do.
    const auto draw = [&](const auto &rows, uint32_t step, int32_t vb, int32_t ib) {
        for (size_t first = 0; first < rows.size();)
        {
            size_t end = first + 1;
            while (end < rows.size() && connected(rows[end-1],rows[end]))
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
