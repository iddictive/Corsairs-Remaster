// sailone.cpp: implementation of the SAILONE class.
//
//////////////////////////////////////////////////////////////////////

#include "sailone.h"
#include "ship_sail_damage.hpp"
#include "entity.h"
#include "vai_objbase.h"
#include "core.h"
#include "math_inlines.h"
#include "sail.h"
#include "v_data.h"
#include "texture_material_compat.hpp"
#include "rigging_lighting.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

extern int32_t g_iBallOwnerIdx;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
SAILONE::SAILONE()
    : rollType(0), m_vMastTrace{}, m_fMaxAngle(0), m_fMinAngle(0)
{
    // World-map snapshots can construct cloth off-thread; live list slots may be reused.
    static std::atomic<uint64_t> nextIncarnation{0};
    laserIncarnation = nextIncarnation.fetch_add(1, std::memory_order_relaxed)+1;
    RenderService = nullptr;

    WindUp = false;
    wind_incr = 1; // increment in the array after each sail calculation
    VertIdx = 0;
    SumWind = 0;
    sroll = nullptr;
    sailWidth = 0;
    sailHeight = 0;
    pMatWorld = nullptr;
    pp = nullptr;
    oldWindAngl = 0;
    MaxSumWind = 0;
    maxSpeed = 0;
    mastNum = 0;
    m_dwRow = 0;
    m_dwCol = 0;
    HostNum = 0;
    hostNode = nullptr;
    HorzIdx = 0;
    groupNum = 0;
    curSpeed = 0;
    bRolling = false;
    bFreeSail = false;
    bDeleted = false;

    surfaceTex = -1;

    ss.bYesLimitPoint = false;

    m_bIsGerald = false;
    m_nGeraldTex = -1;
    m_pGeraldTex = nullptr;

    m_fHorzGeraldScale = 1.f;
    m_fVertGeraldScale = 1.f;

}

SAILONE::~SAILONE()
{
    ROPE_BASE *prb = nullptr;
    const auto eid = core.GetEntityId("rope");
    if (eid)
        prb = static_cast<ROPE_BASE *>(core.GetEntityPointer(eid));
    if (prb != nullptr && (sailtrope.pnttie[0] || sailtrope.pnttie[1] || sailtrope.pnttie[2] || sailtrope.pnttie[3]))
        prb->DoDeleteUntie(pp->gdata[HostNum].modelEI, hostNode, groupNum);

    STORM_DELETE(sroll);
    STORM_DELETE(sailtrope.rrs[0]);
    STORM_DELETE(sailtrope.rrs[1]);
    TEXTURE_RELEASE(pp->RenderService, surfaceTex);
    TEXTURE_RELEASE(pp->RenderService, m_nGeraldTex);
    if (punctureTex != -1 && pp && pp->RenderService)
        TEXTURE_RELEASE(pp->RenderService, punctureTex);
    RELEASE(m_pGeraldTex);
}

float SAILONE::WindSample(int spatialOffset) const
{
    const int count = pp->WINDVECTOR_QUANTITY;
    const int here = (HorzIdx + spatialOffset) % count;
    const int next = here + 1 == count ? 0 : here + 1;
    return pp->WindVect[here] + (pp->WindVect[next] - pp->WindVect[here]) * (float(windRemainder) / 50.f);
}

void SAILONE::goWave(SAILVERTEX *pv, uint32_t Delta_Time)
{
    // The INI authors phase in entries per 50 ms, not entries per rendered
    // frame. At 120 Hz truncating each frame separately can nearly stop a jib.
    const bool triangle = ss.eSailType == SAIL_TREANGLE;
    const int count = pp->WINDVECTOR_QUANTITY;
    const int advance = triangle ? pp->WINDVECTOR_TADD : pp->WINDVECTOR_SADD;
    const uint64_t ticks = windRemainder + uint64_t(Delta_Time) * std::max(0, advance);
    HorzIdx = (HorzIdx + int((ticks / 50u) % count)) % count;
    windRemainder = unsigned(ticks % 50u);
    VertIdx = HorzIdx;
    wind_incr = std::max(0, triangle ? pp->WINDVECTOR_TINCR : pp->WINDVECTOR_SINCR) % count;
    if (ss.eSailType == SAIL_TREANGLE)
    {
        // triangular sails rolled on the yard
        if (bRolling)
            DoTRollSail(pv);
        // free-hanging sails
        else if (bFreeSail)
            DoTFreeSail(pv, Delta_Time);
        else
            GoTWave(pv);
    }
    else
    {
        // rectangular sails rolled on the yard
        if (bRolling)
            DoSRollSail(pv);

        // free-hanging sails
        else if (bFreeSail)
            DoSFreeSail(pv, Delta_Time);

        // fluttering rectangular sails
        else
        {
            // sway sails
            GoVWave(pv);

            if (!sroll)
            {
                const auto delta = static_cast<float>(Delta_Time) * pp->FLEXSPEED;
                if (WindUp)
                {
                    SumWind -= delta;
                    if (SumWind < -MaxSumWind)
                    {
                        SumWind = -MaxSumWind;
                        WindUp = false;
                    }
                }
                else
                {
                    SumWind += delta;
                    if (SumWind > MaxSumWind)
                    {
                        SumWind = MaxSumWind;
                        WindUp = true;
                    }
                }
            }
        }
    }

    // box calculation
    auto pn = 20;
    if (ss.eSailType == SAIL_TREANGLE)
        pn = 15;
    ss.boxCenter = ss.boxSize = SailPnt[0];
    for (auto i = 1; i < pn; i++)
    {
        if (SailPnt[i].x < ss.boxCenter.x)
            ss.boxCenter.x = SailPnt[i].x;
        if (SailPnt[i].y < ss.boxCenter.y)
            ss.boxCenter.y = SailPnt[i].y;
        if (SailPnt[i].z < ss.boxCenter.z)
            ss.boxCenter.z = SailPnt[i].z;
        if (SailPnt[i].x > ss.boxSize.x)
            ss.boxSize.x = SailPnt[i].x;
        if (SailPnt[i].y > ss.boxSize.y)
            ss.boxSize.y = SailPnt[i].y;
        if (SailPnt[i].z > ss.boxSize.z)
            ss.boxSize.z = SailPnt[i].z;
    }
    ss.boxCenter = (ss.boxCenter + ss.boxSize) * .5f;
    ss.boxSize -= ss.boxCenter;
}

// fill in indices
void SAILONE::FillIndex(uint16_t *pt)
{
    int xIdxNum, yIdxNum;
    int idx, iy, ix, jx, jy, cix, ciy, dix;
    int holeI;
    int holeStart, noholeStart;
    uint64_t rtm;
    bool ishole;
    int xIdx[5], yIdx[5];
    int tmpx, tmpy;

    RDTSC_B(rtm);
    switch (m_dwCol)
    {
    case 13:
        xIdx[0] = 0;
        xIdx[1] = SAIL_ROW_MAX;
        xIdx[2] = SAIL_ROW_MAX * 2;
        xIdx[3] = SAIL_ROW_MAX * 3;
        xIdx[4] = SAIL_ROW_MAX * 4;
        xIdxNum = 4;
        break;
    case 10:
        xIdx[0] = 0;
        xIdx[1] = SAIL_ROW_MAX;
        xIdx[2] = SAIL_ROW_MAX * 3;
        xIdx[3] = SAIL_ROW_MAX * 4;
        xIdxNum = 3;
        break;
    case 7:
        xIdx[0] = 0;
        xIdx[1] = SAIL_ROW_MAX * 2;
        xIdx[2] = SAIL_ROW_MAX * 4;
        xIdxNum = 2;
        break;
    case 4:
        xIdx[0] = 0;
        xIdx[1] = SAIL_ROW_MAX * 4;
        xIdxNum = 1;
        break;
    }
    switch (m_dwRow)
    {
    case 17:
        yIdx[0] = 0;
        yIdx[1] = 1;
        yIdx[2] = 2;
        yIdx[3] = 3;
        yIdx[4] = 4;
        yIdxNum = 4;
        break;
    case 13:
        yIdx[0] = 0;
        yIdx[1] = 1;
        yIdx[2] = 3;
        yIdx[3] = 4;
        yIdxNum = 3;
        break;
    case 9:
        yIdx[0] = 0;
        yIdx[1] = 2;
        yIdx[2] = 4;
        yIdxNum = 2;
        break;
    case 5:
        yIdx[0] = 0;
        yIdx[1] = 4;
        yIdxNum = 1;
        break;
    }

    holeI = idx = 0;
    noholeStart = ss.sIndx;
    holeStart = ss.sIndx + ss.nIndx;

    if (pt)
    {
        if (bRolling && (ss.eSailType == SAIL_TREANGLE))
        {
            auto v1 = idx + 6;
            auto v2 = idx + 10;

            pt[noholeStart++] = v1;
            pt[noholeStart++] = v2++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1;
            pt[noholeStart++] = v1;
            pt[noholeStart++] = v2++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1;
            pt[noholeStart++] = v1;
            pt[noholeStart++] = v2++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1;
            pt[noholeStart++] = v2++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1++;
            pt[noholeStart++] = v2;
            pt[noholeStart++] = v1;
            v1++;
            v2 += 22;
            auto vd1 = 1;
            auto vd2 = 2;

            for (ix = 1; ix < 4; ix++)
            {
                for (iy = 0; iy < 4; iy++)
                {
                    pt[noholeStart++] = v1;
                    pt[noholeStart++] = v2;
                    pt[noholeStart++] = v2 + vd2;

                    pt[noholeStart++] = v1;
                    pt[noholeStart++] = v2 + vd2;
                    pt[noholeStart++] = v1 + vd1;

                    v1 += vd1;
                    v2 += vd2;
                }

                vd1++;
                vd2++;
                v1 += ix * 12 + 10;
                v2 += ix * 12 + 22;
            }
        }
        // Fill indexes for triangle sail
        else if (ss.eSailType == SAIL_TREANGLE)
        {
            // Fill 2x2
            if (m_dwRow == 3)
            {
                pt[noholeStart] = idx;
                pt[noholeStart + 7] = pt[noholeStart + 3] = pt[noholeStart + 1] =
                    idx + SAIL_ROW_MAX / 2 * (SAIL_ROW_MAX / 2 + 1) / 2;
                pt[noholeStart + 9] = pt[noholeStart + 6] = pt[noholeStart + 2] =
                    idx + SAIL_ROW_MAX / 2 * (SAIL_ROW_MAX / 2 + 3) / 2;
                pt[noholeStart + 4] = idx + SAIL_ROW_MAX * (SAIL_ROW_MAX - 1) / 2;
                pt[noholeStart + 10] = pt[noholeStart + 8] = pt[noholeStart + 5] =
                    idx + SAIL_ROW_MAX * (SAIL_ROW_MAX - 1) / 2 + SAIL_ROW_MAX / 2;
                pt[noholeStart + 11] = idx + (SAIL_ROW_MAX - 1) * (SAIL_ROW_MAX + 2) / 2;

                noholeStart += 12;
            }
            // Fill from 4x4
            else
            {
                for (ix = 0; ix < 4; ix++)
                {
                    cix = ix * (SAIL_ROW_MAX / 4);
                    for (iy = 0; iy <= ix; iy++)
                    {
                        ishole = ss.hole[holeI];
                        holeI++;
                        ciy = (iy - 1) * (SAIL_ROW_MAX / 4);
                        idx = (cix * (cix + 1)) / 2 + ciy;

                        for (jx = 1; jx <= yIdxNum; jx++)
                        {
                            dix = cix * yIdx[jx] + (yIdx[jx] * (yIdx[jx] + 3)) / 2;
                            tmpx = cix * yIdx[jx - 1] + (yIdx[jx - 1] * (yIdx[jx - 1] + 3)) / 2;
                            for (jy = 1; jy <= yIdxNum; jy++)
                            {
                                tmpy = ciy + yIdx[jy] + yIdx[jx - 1];
                                if (tmpy > 0)
                                {
                                    if (ishole)
                                    {
                                        pt[holeStart - 6] = pt[holeStart - 3] = idx + yIdx[jy] + tmpx;
                                        pt[holeStart - 2] = idx + yIdx[jy - 1] + tmpx;
                                        pt[holeStart - 5] = pt[holeStart - 1] = idx + yIdx[jy - 1] + dix;
                                        pt[holeStart - 4] = idx + yIdx[jy] + dix;

                                        holeStart -= 6;
                                    }
                                    else
                                    {
                                        pt[noholeStart + 3] = pt[noholeStart] = idx + yIdx[jy] + tmpx;
                                        pt[noholeStart + 1] = idx + yIdx[jy - 1] + tmpx;
                                        pt[noholeStart + 4] = pt[noholeStart + 2] = idx + yIdx[jy - 1] + dix;
                                        pt[noholeStart + 5] = idx + yIdx[jy] + dix;

                                        noholeStart += 6;
                                    }
                                }
                                else if (tmpy == 0)
                                {
                                    if (ishole)
                                    {
                                        pt[holeStart - 3] = idx + yIdx[jy] + tmpx;
                                        pt[holeStart - 2] = idx + yIdx[jy - 1] + dix;
                                        pt[holeStart - 1] = idx + yIdx[jy] + dix;

                                        holeStart -= 3;
                                    }
                                    else
                                    {
                                        pt[noholeStart] = idx + yIdx[jy] + tmpx;
                                        pt[noholeStart + 1] = idx + yIdx[jy - 1] + dix;
                                        pt[noholeStart + 2] = idx + yIdx[jy] + dix;

                                        noholeStart += 3;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        // Fill indexes for square sail
        else
        {
            // Fill ?x2
            if (m_dwRow == 3)
            {
                for (ix = 0; ix < static_cast<int>(m_dwCol - 1); ix++)
                {
                    pt[noholeStart] = idx;
                    pt[noholeStart + 3] = pt[noholeStart + 1] = idx + SAIL_ROW_MAX * (SAIL_COL_MAX / 3);
                    pt[noholeStart + 6] = pt[noholeStart + 5] = pt[noholeStart + 2] = idx + SAIL_ROW_MAX / 2;
                    pt[noholeStart + 9] = pt[noholeStart + 7] = pt[noholeStart + 4] =
                        idx + SAIL_ROW_MAX * (SAIL_COL_MAX / 3) + SAIL_ROW_MAX / 2;
                    pt[noholeStart + 11] = pt[noholeStart + 8] = idx + SAIL_ROW_MAX - 1;
                    pt[noholeStart + 10] = idx + SAIL_ROW_MAX * (SAIL_COL_MAX / 3) + SAIL_ROW_MAX - 1;

                    idx += SAIL_ROW_MAX * (SAIL_COL_MAX / 3);
                    noholeStart += 12;
                }
            }
            // Fill from 3x4
            else
            {
                for (ix = 0; ix < 3; ix++)
                    for (iy = 0; iy < 4; iy++)
                    {
                        ishole = ss.hole[holeI];
                        holeI++;
                        idx = ix * ((SAIL_COL_MAX / 3) * SAIL_ROW_MAX) + iy * (SAIL_ROW_MAX / 4);

                        for (jx = 0; jx < xIdxNum; jx++)
                            for (jy = 0; jy < yIdxNum; jy++)
                                if (ishole)
                                {
                                    pt[holeStart - 6] = idx + xIdx[jx] + yIdx[jy];
                                    pt[holeStart - 3] = pt[holeStart - 5] = idx + xIdx[jx + 1] + yIdx[jy];
                                    pt[holeStart - 1] = pt[holeStart - 4] = idx + xIdx[jx] + yIdx[jy + 1];
                                    pt[holeStart - 2] = idx + xIdx[jx + 1] + yIdx[jy + 1];

                                    holeStart -= 6;
                                }
                                else
                                {
                                    pt[noholeStart] = idx + xIdx[jx] + yIdx[jy];
                                    pt[noholeStart + 3] = pt[noholeStart + 1] = idx + xIdx[jx + 1] + yIdx[jy];
                                    pt[noholeStart + 5] = pt[noholeStart + 2] = idx + xIdx[jx] + yIdx[jy + 1];
                                    pt[noholeStart + 4] = idx + xIdx[jx + 1] + yIdx[jy + 1];

                                    noholeStart += 6;
                                }
                    }
            }
        }
        // set quantity of the holling and normal triangles
        ss.sholeIndx = holeStart;
        ss.nholeIndx = (ss.sIndx + ss.nIndx - holeStart) / 3;
        ss.nnormIndx = (noholeStart - ss.sIndx) / 3;
    }

    //_asm rdtsc    _asm sub eax,rtm    _asm mov rtm,eax
    RDTSC_E(rtm);
    tm.idx = rtm;
}

// fill the vertices for the sail
void SAILONE::FillVertex(SAILVERTEX *pv)
{
    uint16_t ix, iy, idx;
    CVECTOR pcur, dV, ddV, dddV;
    CVECTOR dnorm;
    CVECTOR dStart;

    auto tmpCol = 1.f / static_cast<float>((SAIL_COL_MAX - 1));
    auto tmpRow = 1.f / static_cast<float>((SAIL_ROW_MAX - 1));

    auto pStart = ss.hardPoints[0];
    auto dVStart = sgeo.cv.dVv;
    auto dVhStart = sgeo.cv.dVh;

    if (ss.eSailType == SAIL_TREANGLE)
    {
        dStart = (ss.hardPoints[1] - pStart) * tmpRow;
        // define the center of divergence of normals
        dnorm = ss.boundSphere.c - sgeo.cv.normL * ss.boundSphere.r;
        // enumeration of sections along the sail and looping through them
        // ===============================================================
        for (idx = ix = 0; ix < SAIL_ROW_MAX; ix++)
        {
            // set the coordinates of the starting point and their increments at each step
            pcur = pStart;
            dV = dVStart;

            // sail calculation along the section line
            // |||||||||||||||||||||||||||||||||||
            for (iy = 0; iy <= ix; iy++, idx++)
            {
                // Writing coordinates to the vertex buffer
                pv[idx].pos = pcur;
                pv[idx].norm = !(pcur - dnorm);
                // Calculation of the next
                pcur += dV;
            }
            pStart += dStart;
            dVhStart += sgeo.cv.ddVh;
            dVStart += dVhStart;
        }

        // set the sail attachment points
        pv[idx - SAIL_ROW_MAX].pos = ss.hardPoints[1];
        pv[idx - 1].pos = ss.hardPoints[2];
    }
    else
    {
        dStart = (ss.hardPoints[1] - pStart) * tmpCol;
        dnorm = ss.boundSphere.c - sgeo.cv.dnormL * ss.boundSphere.r;
        if (ss.eSailType == SAIL_TRAPECIDAL)
            dnorm = ss.boundSphere.c - sgeo.cv.normL * ss.boundSphere.r;
        // enumeration of sections along the sail and looping through them
        // ===============================================================
        for (idx = ix = 0; ix < SAIL_COL_MAX; ix++)
        {
            // set the coordinates of the starting point and their increments at each step
            pcur = pStart;
            dV = dVStart;
            ddV = sgeo.cv.ddVv;
            dddV = sgeo.cv.dddVv;
            // sail calculation along the section line
            // |||||||||||||||||||||||||||||||||||
            for (iy = 0; iy < SAIL_ROW_MAX; iy++, idx++)
            {
                // Writing coordinates to the vertex buffer
                pv[idx].pos = pcur;
                pv[idx].norm = !(pcur - dnorm);
                // Calculation of the next
                ddV += dddV;
                dV += ddV;
                pcur += dV;
            }
            pStart += dStart;
            dVhStart += sgeo.cv.ddVh;
            dVStart += dVhStart;
        }

        // set the sail attachment points
        pv[idx - SAIL_ROW_MAX].pos = ss.hardPoints[1];
        pv[SAIL_ROW_MAX - 1].pos = ss.hardPoints[2];
        pv[idx - 1].pos = ss.hardPoints[3];
    }
}

void SAILONE::SetTexGrid(SAILVERTEX *pv) const
{
    uint32_t ix, iy, idx;
    float kx1, ky1, kx2, ky2, tvbeg1, tvbeg2;
    float tu1, tu2;

    /*ky=1.f/(float)(pp->texQuantity*(SAIL_ROW_MAX-1));
    switch(ss.eSailType)
    {
    case SAIL_TREANGLE:
        tvbeg=pp->texNumTreangle;
        break;
    case SAIL_SQUARE:
    case SAIL_TRAPECIDAL:
        tvbeg=pp->texNumCommon;
        break;
    case SAIL_GERBED:
        tvbeg=pp->texNumEnglish;
        break;
    }*/

    // set texture coordinates for triangular sail
    if (ss.eSailType == SAIL_TREANGLE)
    {
        kx1 = 1.f / static_cast<float>((SAIL_ROW_MAX - 1));
        ky1 = 1.f / static_cast<float>((SAIL_ROW_MAX - 1));
        kx2 = .5f / static_cast<float>((SAIL_ROW_MAX - 1));
        ky2 = .5f / static_cast<float>((SAIL_ROW_MAX - 1));
        tvbeg1 = 0.f;
        tvbeg2 = .5f;
        for (ix = idx = 0; ix < SAIL_ROW_MAX; ix++)
        {
            tu1 = static_cast<float>(ix) * kx1;
            tu2 = static_cast<float>(ix) * kx2 + 1.f;
            for (iy = SAIL_ROW_MAX - ix - 1; iy < SAIL_ROW_MAX; iy++, idx++)
            {
                pv[idx].tu1 = tu1;
                pv[idx].tv1 = tvbeg1 + static_cast<float>(iy) * ky1;
                pv[idx].tu2 = (tu1 - .75f) * m_fHorzGeraldScale + 0.5f;
                pv[idx].tv2 = (tvbeg1 + static_cast<float>(iy) * ky1 - .75f) * m_fVertGeraldScale + 0.5f;
                pv[idx].tu3 = tu2;
                pv[idx].tv3 = tvbeg2 + static_cast<float>(iy) * ky2;
            }
        }
    }
    // rig for rectangular sail
    else
    {
        kx1 = 1.f / static_cast<float>((SAIL_COL_MAX - 1));
        ky1 = 1.f / static_cast<float>((SAIL_ROW_MAX - 1));
        kx2 = .5f / static_cast<float>((SAIL_COL_MAX - 1));
        ky2 = .5f / static_cast<float>((SAIL_ROW_MAX - 1));
        tvbeg1 = 0.f;
        tvbeg2 = 0.f;
        for (ix = idx = 0; ix < SAIL_COL_MAX; ix++)
        {
            tu1 = static_cast<float>(ix) * kx1;
            tu2 = static_cast<float>(ix) * kx2 + 1.f;
            for (iy = 0; iy < SAIL_ROW_MAX; iy++, idx++)
            {
                pv[idx].tu1 = tu1;
                pv[idx].tv1 = tvbeg1 + static_cast<float>(iy) * ky1;
                pv[idx].tu2 = (tu1 - .5f) * m_fHorzGeraldScale + 0.5f;
                pv[idx].tv2 = (tvbeg1 + static_cast<float>(iy) * ky1 - .5f) * m_fVertGeraldScale + 0.5f;
                pv[idx].tu3 = tu2;
                pv[idx].tv3 = tvbeg2 + static_cast<float>(iy) * ky2;
            }
        }
    }
}

void SAILONE::ClearVertex(SAILVERTEX *pv, uint32_t maxIdx)
{
    uint32_t idx;

    // Fill triangle buffer
    if (pv)
    {
        for (idx = 0; idx < maxIdx; idx++)
        {
            pv[idx].norm = CVECTOR(0.f, 0.f, 1.f);
            pv[idx].tu1 = 0;
            pv[idx].tv1 = 0;
            pv[idx].tu2 = 0;
            pv[idx].tv2 = 0;
            pv[idx].tu3 = 0;
            pv[idx].tv3 = 0;
            pv[idx].pos = CVECTOR(0.f, 0.f, 0.f);
        }
    }
}

bool SAILONE::SetSail()
{
    int hpq;

    // there is no rope tension on the sail by default
    sgeo.cv.dopV = CVECTOR(0.f, 0.f, 0.f);

    // Set sail turn and roll resolution
    ss.maxAngle = PI / 6.f; // the maximum sail turn angle is 30 degrees.

    // Set sail dimensions
    m_dwRow = SAIL_ROW_MAX;

    if (ss.eSailType == SAIL_TREANGLE)
    {
        hpq = 10;
        m_dwCol = SAIL_ROW_MAX;
    }
    else
    {
        hpq = 12;
        m_dwCol = SAIL_COL_MAX;
    }

    // set random values for wind
    VertIdx = pp->worldMapVisualOnly ? 0 : rand() % pp->WINDVECTOR_QUANTITY;
    HorzIdx = pp->worldMapVisualOnly ? 0 : rand() % pp->WINDVECTOR_QUANTITY;

    // calculation of sail width and height
    if (ss.eSailType == SAIL_TREANGLE)
    {
        sailWidth = sqrtf(~(ss.hardPoints[2] - ss.hardPoints[0]));
        sailHeight = sqrtf(~(ss.hardPoints[1] - ss.hardPoints[2]));

        maxSpeed = sailWidth * sailHeight * .5f;
    }
    else
    {
        sailWidth = .5f * sqrtf(~(ss.hardPoints[0] + ss.hardPoints[2] - ss.hardPoints[1] - ss.hardPoints[3]));
        sailHeight = .5f * sqrtf(~(ss.hardPoints[0] + ss.hardPoints[1] - ss.hardPoints[2] - ss.hardPoints[3]));

        maxSpeed = sailWidth * sailHeight;
    }
    if (sailWidth < .1f || sailHeight < .1f)
        return false;

    // Set the deflection at the bottom of the sail and the bulge of the sail
    switch (ss.eSailType)
    {
    case SAIL_TREANGLE:
        if (ss.bYesLimitPoint)
            ss.fDeepZ = 0.5f * GetDistanceFromPointTo3Point(ss.LimitPoint, ss.hardPoints[0], ss.hardPoints[1],
                                                            ss.hardPoints[2]);
        else
            ss.fDeepZ = .04f + .01f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX)) * sailHeight;
        ss.fDeepH = ss.fDeepZ;
        if (!ss.turningSail)
            ss.fDeepVh = .005f + .005f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX)) * sailWidth;
        else
            ss.fDeepVh = .0f;
        break;
    case SAIL_TRAPECIDAL:
        if (ss.bYesLimitPoint)
        {
            ss.fDeepZ =
                GetDistanceFromPointTo3Point(ss.LimitPoint, ss.hardPoints[0], ss.hardPoints[1], ss.hardPoints[2]);
            ss.fDeepH = sailWidth / (sailWidth + sailHeight + 0.01f) * ss.fDeepZ;
            ss.fDeepZ *= sailHeight / (sailWidth + sailHeight + 0.01f);
        }
        else
        {
            ss.fDeepZ = 0.01f + .01f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX)) * sailHeight;
            ss.fDeepH = 0.01f + .01f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX)) * sailWidth;
        }
        ss.fDeepVh = 0.f;
        ss.fDeepVz = 0.f;
        break;
    default:
        if (ss.bYesLimitPoint)
        {
            ss.fDeepZ =
                GetDistanceFromPointTo3Point(ss.LimitPoint, ss.hardPoints[0], ss.hardPoints[1], ss.hardPoints[2]);
            ss.fDeepH = sailWidth / (sailWidth + sailHeight + 0.01f) * ss.fDeepZ;
            ss.fDeepZ *= sailHeight / (sailWidth + sailHeight + 0.01f);
        }
        else
        {
            ss.fDeepZ = (.06f + .02f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX))) * sailHeight;
            ss.fDeepH = (.06f + .02f * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX))) * sailWidth * .6f;
        }
        ss.fDeepVh = ss.fDeepZ * .1f;
        ss.fDeepVz = ss.fDeepZ * .1f;
    }

    // Setting the index and vertex buffer sizes
    if (ss.eSailType == SAIL_TREANGLE)
    {
        ss.nVert = (SAIL_ROW_MAX * (SAIL_ROW_MAX + 1)) / 2;
        ss.nIndx = SQR(SAIL_ROW_MAX - 1) * 3;
    }
    else
    {
        ss.nVert = SAIL_ROW_MAX * SAIL_COL_MAX;
        ss.nIndx = 2 * (SAIL_ROW_MAX - 1) * (SAIL_COL_MAX - 1) * 3;
    }

    // setting the hole properties of the sail
    ss.holeCount = 0;
    for (auto i = 0; i < hpq; i++)
    {
        ss.hole[i] = false;
        if (ss.hole[i])
            ss.holeCount++;
    }
    CalculateMirrorSailIndex();

    // Setting wind parameters
    WindUp = !pp->worldMapVisualOnly && (rand() & 1) == 1;
    MaxSumWind = sailHeight * pp->MAXSUMWIND;
    SumWind = MaxSumWind * (pp->worldMapVisualOnly ? .5f : static_cast<float>(rand()) / static_cast<float>(RAND_MAX));

    oldWindAngl = 0.f;

    // set sail rotation limit
    m_fMaxAngle = pp->MAXTURNANGL;
    m_fMinAngle = pp->MAXTURNANGL;

    return true;
}

void SAILONE::releaseAll()
{
}

// Use only emitted grid lines: distant cloth skips columns/triangle bands.
// Reading yesterday's omitted vertices would make light flicker at an LOD
// transition. This is the existing normal stream, not another material pass.
template<bool Triangle>
static void ClothNormals(SAILVERTEX *vertices, const int *lines, int n, const CVECTOR &base)
{
    auto at = [&](int i, int j) -> SAILVERTEX & {
        if constexpr (Triangle) return vertices[i * (i + 1) / 2 + std::min(j, i)];
        return vertices[i * SAIL_ROW_MAX + j];
    };
    for (int k = 0; k < n; ++k)
    {
        const int i = lines[k], left = lines[std::max(0, k - 1)], right = lines[std::min(n - 1, k + 1)];
        const int end = Triangle ? i : SAIL_ROW_MAX - 1;
        if (!end) continue;
        for (int j = 0; j <= end; ++j)
        {
            const CVECTOR along = at(i, std::min(j + 1, end)).pos - at(i, std::max(0, j - 1)).pos;
            const CVECTOR across = at(right, j).pos - at(left, j).pos;
            at(i,j).norm = riggingUnitNormal(along ^ across, base);
        }
    }
    if constexpr (Triangle) { if (n > 1) vertices[0].norm = at(lines[1],0).norm; }
}

// sway a triangular sail
void SAILONE::GoTWave(SAILVERTEX *pv)
{
    int iy, ix, idx;

    auto k = (sailWind.x * sgeo.cv.normL.x + sailWind.y * sgeo.cv.normL.y + sailWind.z * sgeo.cv.normL.z);
    CVECTOR CenterFlex;
    if (k < 0.f)
        CenterFlex = k * sgeo.cv.normL * ss.fDeepH;
    else
        CenterFlex = k * sgeo.cv.normL * ss.fDeepZ;

    auto pStart = ss.hardPoints[0];
    auto pStartDelta = (ss.hardPoints[1] - ss.hardPoints[0]) / static_cast<float>((SAIL_ROW_MAX - 1));

    auto WindAmplitude = pp->TsailWindDepend * ss.boundSphere.r * (pp->globalWind.base + .3f) /
                         static_cast<float>((SAIL_ROW_MAX - 1)) / static_cast<float>((SAIL_ROW_MAX - 1));

    // take into account holes in the sail for the deflection of the sail
    WindAmplitude *= 1.f - static_cast<float>(ss.holeCount) * pp->fTHoleFlexDepend;
    CenterFlex *= 1.f - static_cast<float>(ss.holeCount) * pp->fTHoleFlexDepend;

    // Set rope point
    if (sailtrope.pnttie[0])
    {
        pStart += WindAmplitude * sgeo.cv.normL * WindSample() * static_cast<float>(SAIL_ROW_MAX);
        *sailtrope.pPos[0] = pStart;
    }

    auto svNum = 0;
    std::array<int, SAIL_ROW_MAX> lines;
    int lineCount = 0;

    CVECTOR WindAdd, pcur, dV, ddV;
    for (ix = 0; ix < SAIL_ROW_MAX;)
    {
        pcur = pStart;
        dV = sgeo.cv.dVv + static_cast<float>(ix) * (sgeo.cv.dVh + static_cast<float>(ix + 1) * 0.5f * sgeo.cv.ddVh);
        lines[lineCount++] = ix;
        WindAdd = (WindSample(ix * wind_incr) * WindAmplitude * static_cast<float>(ix)) * sgeo.cv.normL + CenterFlex;
        dV += WindAdd;
        if (sailtrope.pnttie[2])
            ddV = -WindAdd * 1.8f / static_cast<float>((SAIL_ROW_MAX));
        else
            ddV = -WindAdd * 2.f / static_cast<float>((SAIL_ROW_MAX));

        // Set rope point
        if (ix == SAIL_ROW_MAX - 1)
            if (sailtrope.pnttie[1])
                *sailtrope.pPos[1] = pcur;

        idx = (ix * (ix + 1)) / 2;
        // sail calculation along the section line
        // |||||||||||||||||||||||||||||||||||
        for (iy = 0; iy <= ix; iy++, idx++)
        {
            // Writing coordinates to the vertex buffer
            pv[idx].pos = pcur;

            // storing the current point in the sail coordinate array
            if (ix == 0 || ix == 4 || ix == 8 || ix == 12 || ix == 16)
                if (iy == 0 || iy == 4 || iy == 8 || iy == 12 || iy == 16)
                    SailPnt[svNum++] = pcur;

            // Calculation of the next
            dV += ddV;
            pcur += dV;
        }

        switch (m_dwRow)
        {
        case 17:
            ix++;
            pStart += pStartDelta;
            break;
        case 13:
            ix++;
            pStart += pStartDelta;
            if ((ix & 3) == 2)
            {
                ix++;
                pStart += pStartDelta;
            }
            break;
        case 9:
            ix += 2;
            pStart += pStartDelta + pStartDelta;
            break;
        case 5:
            ix += 4;
            pStart += 4.f * pStartDelta;
            break;
        case 3:
            ix += 8;
            pStart += 8.f * pStartDelta;
            break;
        }
    }

    // Set rope point
    if (sailtrope.pnttie[2])
        *sailtrope.pPos[2] = pcur - dV;

    ClothNormals<true>(pv, lines.data(), lineCount, sgeo.cv.normL);
}

void SAILONE::GoVWave(SAILVERTEX *pv)
{
    uint16_t iy, ix, idx;
    CVECTOR pcur, dV, ddV, dddV;
    float k;

    auto fWindBase = pp->globalWind.base;
    if (fWindBase > 1.f)
        fWindBase = 1.f;

    CVECTOR wind;
    wind.y = 0;
    if (ss.eSailType == SAIL_TRAPECIDAL)
    {
        wind.x = fWindBase * .5f + 0.1f;
        wind.z = wind.x * .2f;
    }
    else
    {
        wind.z = fWindBase * .5f + 0.1f;
        wind.x = wind.z * .2f;
    }

    // the amplitude of the movement of the sail from the wind
    auto WindAmplitude = pp->SsailWindDepend * sailHeight * (fWindBase + pp->fWindAdding) / (pp->fWindAdding + 1.f) /
                         static_cast<float>((SAIL_COL_MAX / 2 + 2));
    if (ss.bYesLimitPoint)
    {
        WindAmplitude = (ss.fDeepH + ss.fDeepZ) * 0.15f;
    }

    // deflection of the sail with a lack of wind
    float windFlex;
    if (ss.eSailType == SAIL_TRAPECIDAL)
        windFlex = .2f * (1.f - fWindBase * (1.f + sailWind.z) * .5f);
    else
        windFlex = .2f * (1.f - fWindBase * (1.f + sailWind.x) * .5f);
    if (sroll)
        windFlex *= sroll->delta;
    CVECTOR SailDownVect;
    SailDownVect.x = 0.f;
    SailDownVect.y = -windFlex;
    SailDownVect.z = -windFlex * (ss.fDeepZ + ss.fDeepH);

    auto dVH = (ss.hardPoints[1] - ss.hardPoints[3]) / static_cast<float>((SAIL_ROW_MAX + 1)) * ss.fDeepVh;
    //*(1.f-fWindBase);
    auto ddVH = sgeo.cv.ddVh + dVH * 2.f / static_cast<float>((SAIL_COL_MAX - 1));
    dVH = sgeo.cv.dVh - dVH;
    auto StartPoint = ss.hardPoints[0];
    auto StartDelta = (ss.hardPoints[1] - ss.hardPoints[0]) / static_cast<float>((SAIL_COL_MAX - 1));
    if (m_dwCol == 7)
        StartDelta *= 2.f;
    else if (m_dwCol == 4)
        StartDelta *= 4.f;
    dddV = sgeo.cv.dddVv;

    if (sroll)
        SailDownVect.y -= SumWind * sroll->delta;
    else
        SailDownVect.y -= SumWind;

    // Set the anchor point of the rope
    if (sailtrope.pnttie[0])
        *sailtrope.pPos[0] = StartPoint;

    auto svNum = 0;
    std::array<int, SAIL_COL_MAX> lines;
    int lineCount = 0;
    const float exposure = std::clamp(sailWind | sgeo.cv.normL, -1.f, 1.f);
    // Wind loads the middle of the bolted cloth; the limit locator, where
    // present, remains the maximum envelope rather than being pushed through.
    const float span = std::min(sailHeight, sailWidth);
    const float billow = ss.bYesLimitPoint ? 0.f : span * fWindBase *
        std::max(0.f, 1.f - ss.holeCount * pp->fSHoleFlexDepend) * (4.f / float(SAIL_ROW_MAX - 1));

    for (ix = 0; ix < SAIL_COL_MAX;)
    {
        if (ix <= SAIL_COL_MAX / 2)
            k = static_cast<float>(ix) / static_cast<float>(SAIL_COL_MAX);
        else
            k = static_cast<float>((SAIL_COL_MAX - ix - 1)) / static_cast<float>(SAIL_COL_MAX);
        if (sailtrope.pnttie[2])
            k += .2f;

        lines[lineCount++] = ix;
        const float gust = WindSample(ix * wind_incr / 2);
        const float u = float(ix) / float(SAIL_COL_MAX - 1);
        const float centre = 4.f * u * (1.f - u);
        auto WindAdd = (gust * WindAmplitude * (k + 1.f / static_cast<float>(SAIL_COL_MAX))) * wind;
        WindAdd += sgeo.cv.normL * (billow * centre *
            (.09f * exposure + (.025f + .03f * (1.f - std::abs(exposure))) * gust));

        // set the coordinates of the starting point and their increments at each step
        pcur = StartPoint;
        dV = sgeo.cv.dVv + static_cast<float>(ix) * (dVH + static_cast<float>(ix) * 0.5f * ddVH) + WindAdd + SailDownVect;
        ddV = sgeo.cv.ddVv - WindAdd * (2.f - k) / static_cast<float>(SAIL_ROW_MAX) -
              SailDownVect * 2.f / static_cast<float>(SAIL_ROW_MAX);

        idx = ix * SAIL_ROW_MAX;

        // sail calculation along the section line
        // |||||||||||||||||||||||||||||||||||
        for (iy = 0; iy < SAIL_ROW_MAX; iy++, idx++)
        {
            // Writing coordinates to the vertex buffer
            pv[idx].pos = pcur;

            // Writing the current point to an array of sail points
            if (ix == 0 || ix == 4 || ix == 8 || ix == 12)
                if (iy == 0 || iy == 4 || iy == 8 || iy == 12 || iy == 16)
                {
                    SailPnt[svNum++] = pcur;
                }

            // Calculation of the next
            dV += ddV;
            pcur += dV;
        }
        // Set the anchor point of the rope
        if (ix == 0 && sailtrope.pnttie[2])
            *sailtrope.pPos[2] = pcur - dV;

        StartPoint += StartDelta;

        switch (m_dwCol)
        {
        case 13:
            ix++;
            break;
        case 10:
            ix++;
            if ((ix & 3) == 2)
            {
                ix++;
                StartPoint += StartDelta;
            }
            break;
        case 7:
            ix += 2;
            break;
        case 4:
            ix += 4;
            break;
        }
    }

    // Set the anchor point of the rope
    if (sailtrope.pnttie[3])
        *sailtrope.pPos[3] = pcur - dV;
    ClothNormals<false>(pv, lines.data(), lineCount, sgeo.cv.normL);
}

void SAILONE::SetGeometry()
{
    CVECTOR p02, p13, p01, p23;
    CVECTOR normLD;

    SAILGEOMETRY *pG;
    if (sroll != nullptr)
        pG = &sroll->oldgeo;
    else
        pG = &sgeo;

    const auto tmpCol = 1.f / static_cast<float>((SAIL_COL_MAX - 1));
    const auto tmpRow = 1.f / static_cast<float>((SAIL_ROW_MAX - 1));

    if (ss.eSailType == SAIL_TREANGLE)
    {
        // Calculate sphere
        ss.boundSphere.c = (ss.hardPoints[0] + ss.hardPoints[1] + ss.hardPoints[2]) / 3.f;

        p01 = ss.hardPoints[1] - ss.hardPoints[0];
        p13 = ss.hardPoints[2] - ss.hardPoints[1];

        pG->cv.normL = !(p13 ^ p01);
        pG->cv.dVv = p13 * tmpRow;

        pG->cv.dVh = p13 * (-ss.fDeepVh * tmpRow);
        pG->cv.ddVh = pG->cv.dVh * (-2.f / static_cast<float>(SAIL_ROW_MAX));
    }
    else
    {
        // Calculate sphere
        ss.boundSphere.c = (ss.hardPoints[0] + ss.hardPoints[1] + ss.hardPoints[2] + ss.hardPoints[3]) * .25f;

        p02 = ss.hardPoints[2] - ss.hardPoints[0];
        p13 = ss.hardPoints[3] - ss.hardPoints[1];
        p01 = ss.hardPoints[1] - ss.hardPoints[0];
        p23 = ss.hardPoints[3] - ss.hardPoints[2];

        pG->cv.normL = !(p02 ^ p01);
        pG->cv.normR = !(p13 ^ p01);
        normLD = !(p02 ^ p23);
        pG->cv.dnormL = (normLD - pG->cv.normL) * tmpRow;
        pG->cv.dnormR = (!(p13 ^ p23) - pG->cv.normR) * tmpRow;

        pG->cv.dddVv = CVECTOR(0.f, 0.f, 0.f);
        pG->cv.dVv = pG->cv.normL * ss.fDeepZ * (1.f - ss.holeCount * pp->fSHoleFlexDepend) + pG->cv.dopV;
        pG->cv.ddVv = pG->cv.dVv * (-2.f / static_cast<float>(SAIL_ROW_MAX));
        pG->cv.dVv += p02 * tmpRow;

        pG->cv.dVh = (normLD * ss.fDeepH - p13 * ss.fDeepVh + pG->cv.normR * ss.fDeepVz) * tmpRow *
                  (1.f - ss.holeCount * pp->fSHoleFlexDepend);
        pG->cv.ddVh = pG->cv.dVh * (-2.f * tmpCol);
        pG->cv.dVh += (p13 - p02) * tmpCol * tmpRow;
    }
    // Calculate sphere radius
    ss.boundSphere.r = sqrtf(~(ss.hardPoints[0] - ss.boundSphere.c));

    if (sroll != nullptr)
        sgeo.cv.dopV = sroll->oldgeo.cv.dopV;
}

void SAILONE::SetRolling(bool bRoll)
{
    if (sroll)
    {
        if (sroll->rollup == bRoll)
            return; // do not re-do
    }
    else if (bRoll == bRolling)
        return; // do not re-do

    bRolling = false;
    if (!bRoll) // make a forced turn of the sail in the wind
    {
        const auto locPos = hostNode->loc_mtx.Pos();
        hostNode->loc_mtx.SetPosition(0.f, 0.f, 0.f);
        if (oldWindAngl < 0.f)
        {
            oldWindAngl += pp->TURNSTEPANGL;
            if (ss.eSailType == SAIL_TRAPECIDAL || ss.eSailType == SAIL_TREANGLE || ss.eSailType == SAIL_SPECIAL)
            {
                hostNode->loc_mtx.RotateY(pp->TURNSTEPANGL);
            }
            else
                hostNode->loc_mtx.RotateY(-pp->TURNSTEPANGL);
            // hostNode->loc_mtx.RotateY(-pp->TURNSTEPANGL);
        }
        else
        {
            oldWindAngl -= pp->TURNSTEPANGL;
            if (ss.eSailType == SAIL_TRAPECIDAL || ss.eSailType == SAIL_TREANGLE || ss.eSailType == SAIL_SPECIAL)
            {
                hostNode->loc_mtx.RotateY(-pp->TURNSTEPANGL);
            }
            else
                hostNode->loc_mtx.RotateY(pp->TURNSTEPANGL);
            // hostNode->loc_mtx.RotateY(pp->TURNSTEPANGL);
        }
        hostNode->loc_mtx.SetPosition(locPos);
    }

    // create a new sail folding block
    if (!sroll)
    {
        sroll = new SAILROLLING;
        memcpy(&sroll->oldgeo, &sgeo, sizeof(SAILGEOMETRY));
        if (bRoll)
            sroll->delta = 1.f;
        else
            sroll->delta = 0.f;
    }
    sroll->rollup = bRoll;
}

void SAILONE::DoRollingStep(uint32_t Delta_Time)
{
    if (!sroll)
        return; // no sail folding

    auto delta = sroll->delta;

    // fold sail
    if (sroll->rollup)
    {
        delta -= static_cast<float>(Delta_Time) * pp->gdata[HostNum].fRollingSpeed;
        if (delta < 0.f)
        {
            bRolling = true;                                     // now the sail is considered to be folded to the end
            memcpy(&sgeo, &sroll->oldgeo, sizeof(SAILGEOMETRY)); // return normal geometry parameters
            delete sroll;
            sroll = nullptr;
            return; // no more sail folding
        }
    }
    // unfold sail
    else
    {
        delta += static_cast<float>(Delta_Time) * pp->gdata[HostNum].fRollingSpeed;
        if (sroll->delta > 1.f)
        {
            bRolling = false;
            memcpy(&sgeo, &sroll->oldgeo, sizeof(SAILGEOMETRY));
            delete sroll;
            sroll = nullptr;
            return;
        }
    }

    sgeo.cv.dddVv = sroll->oldgeo.cv.dddVv * delta;
    sgeo.cv.ddVh = sroll->oldgeo.cv.ddVh * delta;
    sgeo.cv.ddVv = sroll->oldgeo.cv.ddVv * delta;
    sgeo.cv.dVh = sroll->oldgeo.cv.dVh * delta;
    sgeo.cv.dVv = sroll->oldgeo.cv.dVv * delta;
    sgeo.cv.normL = sroll->oldgeo.cv.normL * delta;
    sgeo.cv.normR = sroll->oldgeo.cv.normR * delta;
    sgeo.cv.dnormL = sroll->oldgeo.cv.dnormL * delta;
    sgeo.cv.dnormR = sroll->oldgeo.cv.dnormR * delta;

    sroll->delta = delta;
}

void SAILONE::TurnSail(float fTurnStep)
{
    auto mtx = hostNode->parent->glob_mtx;
    auto tmtx = hostNode->loc_mtx;
    // Get new local matrix
    auto windAng = -sailWind.x;
    // windAng*=pp->MAXTURNANGL;
    if (windAng < 0)
        windAng *= m_fMinAngle;
    else
        windAng *= m_fMaxAngle;
    entid_t ropeEI;
    windAng -= oldWindAngl;

    // if the angle is large enough to rotate
    if (windAng < -pp->WINDANGL_DISCRETE || windAng > pp->WINDANGL_DISCRETE)
    {
        if (windAng > fTurnStep)
            windAng = fTurnStep;
        if (windAng < -fTurnStep)
            windAng = -fTurnStep;
        oldWindAngl += windAng;
        auto locPos = hostNode->loc_mtx.Pos();
        hostNode->loc_mtx.SetPosition(0.f, 0.f, 0.f);
        // --> ugeen 26.11.10
        if (ss.eSailType == SAIL_TRAPECIDAL || ss.eSailType == SAIL_TREANGLE || ss.eSailType == SAIL_SPECIAL)
        {
            hostNode->loc_mtx.RotateY(windAng);
        }
        else
            hostNode->loc_mtx.RotateY(-windAng);
        // <-- ugeen
        hostNode->loc_mtx.SetPosition(locPos);

        // Get new global matrix
        hostNode->glob_mtx.EqMultiply(hostNode->loc_mtx, mtx);

        if (bRolling)
        {
            if (sailtrope.pnttie[2])
                *sailtrope.pPos[2] = ss.hardPoints[0];
            if (sailtrope.pnttie[3])
                *sailtrope.pPos[3] = ss.hardPoints[1];
        }
        else if (ropeEI = core.GetEntityId("rope"))
        {
            auto bChange = false;
            for (auto i = 0; i < 2; i++)
                if (sailtrope.rrs[i])
                {
                    auto tieNum = sailtrope.rrs[i]->tiePoint;
                    CVECTOR endVect;
                    static_cast<ROPE_BASE *>(core.GetEntityPointer(ropeEI))
                        ->GetEndPoint(&endVect, sailtrope.rrs[i]->ropenum, pp->gdata[HostNum].modelEI);
                    CVECTOR medVect;
                    medVect = ss.hardPoints[tieNum];
                    CVECTOR begVect;
                    switch (tieNum)
                    {
                    case 1:
                        begVect = ss.hardPoints[0];
                        break;
                    case 2:
                        begVect = ss.hardPoints[0];
                        break;
                    case 3:
                        begVect = ss.hardPoints[1];
                        break;
                    }

                    float r1;
                    r1 = sailtrope.rrs[i]->r1;
                    float r2;
                    r2 = sailtrope.rrs[i]->r2;

                    if (ss.eSailType != SAIL_TREANGLE)
                    {
                        medVect = (endVect * r1 + sailtrope.rrs[i]->b * r2) / (r1 + r2);
                    }
                    else
                    {
                        medVect.x = (endVect.x * r1 + begVect.x * r2) / (r1 + r2);
                        medVect.z = (endVect.z * r1 + begVect.z * r2) / (r1 + r2);
                    }
                    *sailtrope.pPos[tieNum] = ss.hardPoints[tieNum] = medVect;

                    bChange = true;
                }
            if (bChange)
                SetGeometry();
        }
    }
}

void SAILONE::CalculateMirrorSailIndex()
{
    auto num = 0;

    if (ss.eSailType == SAIL_TREANGLE)
    {
        if (ss.hole[1] || ss.hole[2])
            num |= 1;
        if (ss.hole[3] || ss.hole[7])
            num |= 2;
        if (ss.hole[4])
            num |= 4;
        if (ss.hole[9])
            num |= 8;
    }
    else
    {
        if (ss.hole[0] || ss.hole[4])
            num |= 1;
        if (ss.hole[5] || ss.hole[9])
            num |= 2;
        if (ss.hole[2] || ss.hole[6])
            num |= 4;
        if (ss.hole[7] || ss.hole[11])
            num |= 8;
    }

    switch (num)
    {
    case 0:
        ss.sni = 0;
        ss.Nn = 4;
        ss.Nh = 0;
        break;
    case 1:
        ss.sni = 0;
        ss.Nn = 3;
        ss.shi = 9;
        ss.Nh = 1;
        break;
    case 2:
        ss.sni = 9;
        ss.Nn = 3;
        ss.shi = 6;
        ss.Nh = 1;
        break;
    case 3:
        ss.sni = 0;
        ss.Nn = 2;
        ss.shi = 6;
        ss.Nh = 2;
        break;
    case 4:
        ss.sni = 15;
        ss.Nn = 3;
        ss.shi = 3;
        ss.Nh = 1;
        break;
    case 5:
        ss.sni = 21;
        ss.Nn = 2;
        ss.shi = 9;
        ss.Nh = 2;
        break;
    case 6:
        ss.sni = 15;
        ss.Nn = 2;
        ss.shi = 3;
        ss.Nh = 2;
        break;
    case 7:
        ss.sni = 0;
        ss.Nn = 1;
        ss.shi = 3;
        ss.Nh = 3;
        break;
    case 8:
        ss.sni = 3;
        ss.Nn = 3;
        ss.shi = 0;
        ss.Nh = 1;
        break;
    case 9:
        ss.sni = 3;
        ss.Nn = 2;
        ss.shi = 15;
        ss.Nh = 2;
        break;
    case 10:
        ss.sni = 9;
        ss.Nn = 2;
        ss.shi = 21;
        ss.Nh = 2;
        break;
    case 11:
        ss.sni = 3;
        ss.Nn = 1;
        ss.shi = 15;
        ss.Nh = 3;
        break;
    case 12:
        ss.sni = 6;
        ss.Nn = 2;
        ss.shi = 0;
        ss.Nh = 2;
        break;
    case 13:
        ss.sni = 6;
        ss.Nn = 1;
        ss.shi = 9;
        ss.Nh = 3;
        break;
    case 14:
        ss.sni = 9;
        ss.Nn = 1;
        ss.shi = 0;
        ss.Nh = 3;
        break;
    case 15:
        ss.Nn = 0;
        ss.shi = 0;
        ss.Nh = 4;
        break;
    }

    if (ss.eSailType != SAIL_TREANGLE)
    {
        ss.shi += 27;
        ss.sni += 27;
    }
}

bool SAILONE::GetGrid(CVECTOR &cam, float perspect)
{
    CVECTOR pos;
    float distance;
    uint32_t dwCol, dwRow;

    if (bRolling)
    {
        dwCol = 13;
        dwRow = 5;
    }
    else if (bFreeSail)
    {
        dwCol = 4;
        dwRow = 5;
    }
    else
    {
        pos = *pMatWorld * ss.boundSphere.c;
        ss.boundSphere.rc = pos;
        pos -= cam;

        distance = sqrtf(pos.x * pos.x + pos.y * pos.y + pos.z * pos.z) * tanf(perspect * .5f); // with perspective

        for (auto i = 0; i < SAIL_FAR_IDX; i++)
        {
            dwCol = farGrid[i].col;
            dwRow = farGrid[i].row;
            if (distance < farGrid[i].len)
                break;
        }
    }

    if ((dwRow == m_dwRow) && (dwCol == m_dwCol))
        return false;
    m_dwRow = dwRow;
    m_dwCol = dwCol;
    return true;
}

void SAILONE::DoSRollSail(SAILVERTEX *pv)
{
    int i;

    auto pcur = ss.hardPoints[0];
    const auto dp = (ss.hardPoints[1] - ss.hardPoints[0]) / static_cast<float>(m_dwCol - 1);

    const auto p1 = (SAIL_ROW_MAX - 1) / 4;
    const auto p2 = p1 * 2;
    const auto p3 = p1 * 3;
    const auto p4 = p1 * 4;

    auto windVal = pp->WindVect[VertIdx]; // sinf((float)VertIdx/(float)WINDVECTOR_QUANTITY*2.f*PI);
    const auto dz = pp->ROLL_Z_VAL * sailHeight;
    const auto dy = pp->ROLL_Y_VAL * sailHeight;

    auto idx = 0;
    CVECTOR dv1, dv2, dv3, dv4;
    dv1 = sgeo.cv.normL * (.5f * dz);
    dv1.y -= dy;
    dv2 = CVECTOR(0.f, -dy * 1.2f, 0.f);
    dv3 = sgeo.cv.normL * (-1.f * dz);
    dv3.y -= dy;
    dv4 = sgeo.cv.normL * (-.5f * dz);
    for (i = 0; i < static_cast<int>(m_dwCol); i++)
    {
        windVal = 1.f - pp->WindVect[VertIdx] * pp->ROLL_Z_DELTA;
        pv[idx].pos = pcur;
        pv[idx + p1].pos = pcur + dv1 * (pp->SSailRollForm[i] * windVal);
        pv[idx + p2].pos = pcur + dv2 * (pp->SSailRollForm[i] * windVal);
        pv[idx + p3].pos = pcur + dv3 * (pp->SSailRollForm[i] * windVal);
        pv[idx + p4].pos = pcur + dv4 * (pp->SSailRollForm[i] * windVal);

        if ((VertIdx += wind_incr) >= pp->WINDVECTOR_QUANTITY)
            VertIdx -= pp->WINDVECTOR_QUANTITY;
        pcur += dp;
        idx += SAIL_ROW_MAX;
    }

    if (sailtrope.pnttie[2])
        *sailtrope.pPos[2] = ss.hardPoints[0];
    if (sailtrope.pnttie[3])
        *sailtrope.pPos[3] = ss.hardPoints[1];
}

void SAILONE::DoTRollSail(SAILVERTEX *pv)
{
    int i;

    auto pcur = ss.hardPoints[0];
    const auto dp = (ss.hardPoints[1] - ss.hardPoints[0]) * .25f;

    auto windVal = pp->WindVect[VertIdx];
    auto dx = pp->ROLL_Z_VAL * sailHeight;
    auto dy = pp->ROLL_Y_VAL * sailHeight;
    if (ss.turningSail)
    {
        dx *= pp->TR_FORM_MUL;
        dy *= pp->TR_FORM_MUL;
    }

    CVECTOR dv1, dv2, dv3, dv4;
    dv1 = sgeo.cv.normL * (.5f * dx);
    dv1.y -= dy;
    dv2 = CVECTOR(0.f, -dy * 1.2f, 0.f);
    dv3 = sgeo.cv.normL * (-1.f * dx);
    dv3.y -= dy;
    dv4 = sgeo.cv.normL * (-.5f * dx);

    auto idx = 6;
    pv[idx++].pos = pcur;
    pv[idx++].pos = pcur + dv1 * pp->TSailRollForm[0];
    pv[idx++].pos = pcur + dv3 * pp->TSailRollForm[0];
    pv[idx++].pos = pcur + dv4 * pp->TSailRollForm[0];

    pcur += dp;
    auto pd = 1;
    for (i = 1; i < 5; i++)
    {
        windVal = 1.f - pp->WindVect[VertIdx] * pp->ROLL_Z_DELTA;
        pv[idx].pos = pcur;
        idx += pd;
        pv[idx].pos = pcur + dv1 * (pp->TSailRollForm[i] * windVal);
        idx += pd;
        pv[idx].pos = pcur + dv2 * (pp->TSailRollForm[i] * windVal);
        idx += pd;
        pv[idx].pos = pcur + dv3 * (pp->TSailRollForm[i] * windVal);
        idx += pd;
        pv[idx].pos = pcur + dv4 * (pp->TSailRollForm[i] * windVal);

        if ((VertIdx += wind_incr) >= pp->WINDVECTOR_QUANTITY)
            VertIdx -= pp->WINDVECTOR_QUANTITY;
        pcur += dp;
        pd++;
        idx += i * 12 + 10;
    }

    if (sailtrope.pnttie[2])
        *sailtrope.pPos[2] = ss.hardPoints[1];
}

storm::ship::laser_cloth::Hit SAILONE::TraceLaserCloth(const CVECTOR &src, const CVECTOR &dst) const
{
    storm::ship::laser_cloth::Hit hit;
    if (bDeleted || bFreeSail || bRolling || !pMatWorld || !hostNode) return hit;
    CVECTOR from, to;
    pMatWorld->MulToInv(src, from);
    pMatWorld->MulToInv(dst, to);
    const CVECTOR direction = to - from;
    const auto triangle = [&](int cell, const CVECTOR &a, const CVECTOR &b, const CVECTOR &c) {
        if (ss.hole[cell]) return;
        const CVECTOR e1 = b-a, e2 = c-a, p = direction ^ e2;
        const float determinant = e1 | p;
        if (!std::isfinite(determinant) || fabsf(determinant) < 1.e-8f) return;
        const CVECTOR t = from-a, q = t ^ e1;
        const float u = (t | p)/determinant, v = (direction | q)/determinant;
        const float fraction = (e2 | q)/determinant;
        if (!std::isfinite(fraction) || u < 0.f || v < 0.f || u+v > 1.f ||
            fraction < 0.f || fraction > 1.f || fraction >= hit.fraction) return;
        // Transform vertices, rather than the normal, to retain nonuniform host scale.
        CVECTOR normal = ((*pMatWorld * b)-(*pMatWorld * a)) ^ ((*pMatWorld * c)-(*pMatWorld * a));
        const float length = sqrtf(~normal);
        if (!std::isfinite(length) || length <= 1.e-8f) return;
        normal *= 1.f/length;
        if ((normal | (dst-src)) > 0.f) normal = -normal;
        hit.incarnation = laserIncarnation;
        hit.node = hostNode->GetName(); hit.group = groupNum; hit.cell = cell;
        hit.fraction = fraction; hit.point = src+(dst-src)*fraction; hit.normal = normal;
    };
    if (ss.eSailType == SAIL_TREANGLE) {
        for (int i=0, x=0; x<4; ++x)
            for (int y=0; y<=x; ++y, ++i) {
                triangle(i, SailPnt[i], SailPnt[i+x+1], SailPnt[i+x+2]);
                if (y>0) triangle(i, SailPnt[i], SailPnt[i-1], SailPnt[i+x+1]);
            }
    } else {
        for (int x=0, i=0, cell=0; x<3; ++x, ++i)
            for (int y=0; y<4; ++y, ++i, ++cell) {
                triangle(cell, SailPnt[i], SailPnt[i+5], SailPnt[i+1]);
                triangle(cell, SailPnt[i+1], SailPnt[i+5], SailPnt[i+6]);
            }
    }
    return hit;
}

float SAILONE::Trace(const CVECTOR &src, const CVECTOR &dst, bool bCannonTrace)
{
    cannonContactHoles=0;
    cannonContactCallback=false;
    if (bRolling)
        return 2.f;

    CVECTOR sv;
    pMatWorld->MulToInv(src, sv);
    CVECTOR dv;
    pMatWorld->MulToInv(dst, dv);

    const auto minp = ss.boxCenter - ss.boxSize;
    const auto maxp = ss.boxCenter + ss.boxSize;

    if (!(sv.x <= maxp.x && sv.x >= minp.x && sv.y <= maxp.y && sv.y >= minp.y && sv.z <= maxp.z && sv.z >= minp.z) &&
        !(dv.x <= maxp.x && dv.x >= minp.x && dv.y <= maxp.y && dv.y >= minp.y && dv.z <= maxp.z && dv.z >= minp.z))
    {
        auto bYesTrace = false;
        CVECTOR vmed;
        // section by X:
        if (sv.x < minp.x)
        {
            if (dv.x < minp.x)
                return 2.f;
            vmed = sv + (dv - sv) * (minp.x - sv.x) / (dv.x - sv.x);
            if (vmed.y >= minp.y && vmed.y <= maxp.y && vmed.z >= minp.z && vmed.z <= maxp.z)
                bYesTrace = true;
        }
        if (!bYesTrace && sv.x > maxp.x)
        {
            if (dv.x > maxp.x)
                return 2.f;
            vmed = sv + (dv - sv) * (maxp.x - sv.x) / (dv.x - sv.x);
            if (vmed.y >= minp.y && vmed.y <= maxp.y && vmed.z >= minp.z && vmed.z <= maxp.z)
                bYesTrace = true;
        }
        // section by Z:
        if (!bYesTrace && sv.z < minp.z)
        {
            if (dv.z < minp.z)
                return 2.f;
            vmed = sv + (dv - sv) * (minp.z - sv.z) / (dv.z - sv.z);
            if (vmed.y >= minp.y && vmed.y <= maxp.y && vmed.x >= minp.x && vmed.x <= maxp.x)
                bYesTrace = true;
        }
        if (!bYesTrace && sv.z > maxp.z)
        {
            if (dv.z > maxp.z)
                return 2.f;
            vmed = sv + (dv - sv) * (maxp.z - sv.z) / (dv.z - sv.z);
            if (vmed.y >= minp.y && vmed.y <= maxp.y && vmed.x >= minp.x && vmed.x <= maxp.x)
                bYesTrace = true;
        }
        // section by Y:
        if (!bYesTrace && sv.y < minp.y)
        {
            if (dv.y < minp.y)
                return 2.f;
            vmed = sv + (dv - sv) * (minp.y - sv.y) / (dv.y - sv.y);
            if (vmed.z >= minp.z && vmed.z <= maxp.z && vmed.x >= minp.x && vmed.x <= maxp.x)
                bYesTrace = true;
        }
        if (!bYesTrace && sv.y > maxp.y)
        {
            if (dv.y > maxp.y)
                return 2.f;
            vmed = sv + (dv - sv) * (maxp.y - sv.y) / (dv.y - sv.y);
            if (vmed.z >= minp.z && vmed.z <= maxp.z && vmed.x >= minp.x && vmed.x <= maxp.x)
                bYesTrace = true;
        }

        if (!bYesTrace)
            return 2.f;
    }

    if (ss.eSailType == SAIL_TREANGLE)
        return TSailTrace(sv, dv, bCannonTrace);
    return SSailTrace(sv, dv, bCannonTrace);
}

#define XQUANT 3
#define YQUANT 4
// Ray tracing through a rectangular sail
float SAILONE::SSailTrace(CVECTOR &src, CVECTOR &dst, bool bCannonTrace)
{
    auto retVal = 2.f;
    float tmpVal;
    auto DoHole = false;

    auto i = 0;
    auto idx = 0;
    for (auto ix = 0; ix < 3; ix++, i++)
    {
        for (auto iy = 0; iy < 4; iy++, i++, idx++)
        {
            auto vA = SailPnt[i];
            auto vB = SailPnt[i + 5];
            auto vC = SailPnt[i + 1];
            auto vD = SailPnt[i + 6];

            if ((tmpVal = CheckSailSquar(idx, vA, vB, vC, src, dst, bCannonTrace)) <= 1.f)
            {
                if (bCannonTrace)
                    DoHole = true;
                if (retVal > tmpVal) {
                    retVal = tmpVal;
                    nearestHitU = (ix + lastBaryU) / 3.f;
                    nearestHitV = (iy + lastBaryV) / 4.f;
                }
            }
            else if ((tmpVal = CheckSailSquar(idx, vC, vB, vD, src, dst, bCannonTrace)) <= 1.f)
            {
                if (bCannonTrace)
                    DoHole = true;
                if (retVal > tmpVal) {
                    retVal = tmpVal;
                    nearestHitU = (ix + lastBaryU + lastBaryV) / 3.f;
                    nearestHitV = (iy + 1.f - lastBaryU) / 4.f;
                }
            }
        }
    }

    if (DoHole)
    {
        if (pp->gdata[HostNum].bDeleted != true && pp->gdata[HostNum].bYesShip)
        {
            auto *pVai = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(pp->gdata[HostNum].shipEI));
            auto charIdx = -1;
            if (pVai != nullptr && pVai->GetACharacter() != nullptr)
                charIdx = pVai->GetACharacter()->GetAttributeAsDword("index");
            if (charIdx != -1)
            {
                const CVECTOR hit = *pMatWorld * (src + (dst-src)*retVal);
                core.Event("Ball_AirburstSailDistance", "f", sqrtf(~(hit - (*pMatWorld * src))));
                cannonContactCallback=true;
                core.Event("DoSailHole", "llssllllf", g_iBallOwnerIdx, charIdx, "*", hostNode->GetName(), groupNum,
                           ss.holeCount, GetHoleDword(), 12, static_cast<float>(maxSpeed) / pp->gdata[HostNum].speed_m);
                cannonContactCallback=false;
                RecordPuncture(nearestHitU, nearestHitV, pVai);
            }
        }
    }

    cannonContactHoles=0;
    return retVal;
}

// Ray tracing through a triangular sail
float SAILONE::TSailTrace(CVECTOR &src, CVECTOR &dst, bool bCannonTrace)
{
    auto retVal = 2.f;
    float tmpVal;

    auto DoHole = false;
    int i, ix, iy;

    // ================================================
    // go over the rectangles of the sail (10 pcs.)
    // ================================================
    for (i = 0, ix = 0; ix < 4; ix++)
    {
        for (iy = 0; iy <= ix; iy++, i++)
        {
            auto vA = SailPnt[i];
            auto vB = SailPnt[i + ix + 1];
            auto vC = SailPnt[i + ix + 2];
            CVECTOR vD;
            if (iy > 0)
                vD = SailPnt[i - 1];

            if ((tmpVal = CheckSailSquar(i, vA, vB, vC, src, dst, bCannonTrace)) <= 1.f)
            {
                if (bCannonTrace)
                    DoHole = true;
                if (retVal > tmpVal) {
                    retVal = tmpVal;
                    nearestHitU = (ix + lastBaryU + lastBaryV) / 4.f;
                    nearestHitV = (4.f - ix + iy - lastBaryU) / 4.f;
                }
            }
            else if (iy > 0)
                if ((tmpVal = CheckSailSquar(i, vA, vD, vB, src, dst, bCannonTrace)) <= 1.f)
                {
                    if (bCannonTrace)
                        DoHole = true;
                    if (retVal > tmpVal) {
                        retVal = tmpVal;
                        nearestHitU = (ix + lastBaryV) / 4.f;
                        nearestHitV = (4.f - ix + iy - lastBaryU - lastBaryV) / 4.f;
                    }
                }
        }
    }

    if (DoHole)
    {
        if (pp->gdata[HostNum].bDeleted != true && pp->gdata[HostNum].bYesShip)
        {
            auto *pVai = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(pp->gdata[HostNum].shipEI));
            auto charIdx = -1;
            if (pVai != nullptr && pVai->GetACharacter() != nullptr)
                charIdx = pVai->GetACharacter()->GetAttributeAsDword("index");
            if (charIdx != -1)
            {
                const CVECTOR hit = *pMatWorld * (src + (dst-src)*retVal);
                core.Event("Ball_AirburstSailDistance", "f", sqrtf(~(hit - (*pMatWorld * src))));
                cannonContactCallback=true;
                core.Event("DoSailHole", "llssllllf", g_iBallOwnerIdx, charIdx, "*", hostNode->GetName(), groupNum,
                           ss.holeCount, GetHoleDword(), 10, static_cast<float>(maxSpeed) / pp->gdata[HostNum].speed_m);
                cannonContactCallback=false;
                RecordPuncture(nearestHitU, nearestHitV, pVai);
            }
        }
    }

    cannonContactHoles=0;
    return retVal;
}

uint32_t SAILONE::TakeCannonContactHoles(uint32_t mask, int maximum, int &requested) const
{
    return storm_sail_damage::preferredHoles(mask,
        cannonContactCallback ? cannonContactHoles : 0,maximum,requested);
}

void SAILONE::ClearPunctures(ATTRIBUTES *entry)
{
    memset(punctureGrid, 0, sizeof(punctureGrid));
    hasPunctures = punctureDirty = false;
    TEXTURE_RELEASE(RenderService, punctureTex);
    if (entry) {
        entry->DeleteAttributeClassX(entry->GetAttributeClass("punc"));
        entry->DeleteAttributeClassX(entry->GetAttributeClass("puncDamage"));
    }
}

void SAILONE::SavePunctures(ATTRIBUTES *entry)
{
    if (!entry) return;
    constexpr char hex[] = "0123456789abcdef";
    // Fixed 128x128 coverage, independent of how many shots have hit the sail.
    std::string encoded; encoded.reserve(4096);
    for (const auto &row : punctureGrid) for (uint32_t word : row)
        for (int shift = 28; shift >= 0; shift -= 4) encoded += hex[(word >> shift) & 15];
    entry->SetAttribute("punc", std::string_view(encoded));
    entry->SetAttributeUseFloat("puncDamage", lastDmg);
}

void SAILONE::HealPunctures(float retained)
{
    // A stable spatial hash distributes stitches across the sail. Cost occurs
    // only on repair, never in the unchanged frame path.
    unsigned count = 0;
    for (const auto &row : punctureGrid) for (uint32_t word : row) count += __builtin_popcount(word);
    unsigned remove = count - unsigned(std::floor(count * storm_sail_damage::unit(retained)));
    for (unsigned n = 0; n < 16384 && remove; ++n) {
        const unsigned pixel = (n * 4051u) & 16383u;
        auto &word = punctureGrid[pixel / 128][(pixel % 128) / 32];
        const uint32_t bit = uint32_t(1) << (pixel % 32);
        if (word & bit) { word &= ~bit; --remove; }
    }
    hasPunctures = false;
    for (const auto &row : punctureGrid) for (uint32_t word : row) hasPunctures |= word != 0;
    punctureDirty = hasPunctures;
    if (!hasPunctures) TEXTURE_RELEASE(RenderService, punctureTex);
}

void SAILONE::LoadPunctures(ATTRIBUTES *entry)
{
    puncturesLoaded = true;
    lastDmg = entry ? entry->GetAttributeAsFloat("dmg") : 0.f;
    const auto *saved = entry ? entry->GetAttributeClass("punc") : nullptr;
    if (!saved || saved->GetValue().size() != 4096 || lastDmg <= 0.f) return;
    const auto &encoded = saved->GetValue();
    size_t index = 0;
    for (auto &row : punctureGrid) for (auto &word : row) {
        word = 0;
        for (unsigned nibble = 0; nibble < 8; ++nibble) {
            const char c = encoded[index++];
            const unsigned digit = c >= '0' && c <= '9' ? c-'0' : c >= 'a' && c <= 'f' ? c-'a'+10 : 16;
            if (digit > 15) { ClearPunctures(nullptr); return; }
            word = (word << 4) | digit;
        }
        hasPunctures |= word != 0;
    }
    punctureDirty = hasPunctures;
    const float previous = entry->GetAttributeAsFloat("puncDamage", lastDmg);
    if (previous > lastDmg) {
        HealPunctures(lastDmg / previous);
        if (hasPunctures) SavePunctures(entry); else ClearPunctures(entry);
    }
}

void SAILONE::SyncPunctures(ATTRIBUTES *entry)
{
    if (!puncturesLoaded) LoadPunctures(entry);
    const float damage = entry ? entry->GetAttributeAsFloat("dmg") : 0.f;
    if (hasPunctures && damage < lastDmg) {
        if (damage <= 0.f) ClearPunctures(entry);
        else {
            HealPunctures(damage / lastDmg);
            lastDmg = damage;
            if (hasPunctures) SavePunctures(entry); else ClearPunctures(entry);
        }
    }
    lastDmg = damage;
}

void SAILONE::RecordPuncture(float clothU, float clothV, VAI_OBJBASE *ship)
{
    auto *character = ship ? ship->GetACharacter() : nullptr;
    if (!character || !std::isfinite(clothU) || !std::isfinite(clothV)) return;
    auto *ai = character->GetAttributeClass("chr_ai");
    if (ai && ai->GetAttributeAsDword("immortal")) return;
    auto *sails = character->FindAClass(character, "Ship.Sails");
    auto *node = sails ? sails->GetAttributeClass(hostNode->GetName()) : nullptr;
    char key[24]; snprintf(key, sizeof(key), "%d", groupNum);
    auto *entry = node ? node->GetAttributeClass(key) : nullptr;
    if (!entry || entry->GetAttributeAsFloat("dmg") <= 0.f) return;
    SyncPunctures(entry);

    auto *balls = static_cast<VDATA *>(core.GetScriptVariable("AIBalls"));
    auto *ballState = balls ? balls->GetAClass() : nullptr;
    auto *goods = static_cast<VDATA *>(core.GetScriptVariable("Goods"));
    const unsigned goodIndex = ballState ? ballState->GetAttributeAsDword("CurrentBallType", UINT32_MAX) : UINT32_MAX;
    auto *good = goods && goods->IsArray() && goodIndex < goods->GetElementsNum() ? goods->GetAClass(goodIndex) : nullptr;
    const auto *name = good ? good->GetAttributeClass("Name") : nullptr;
    const bool dart = name && name->GetValue() == "Darts";
    const bool chain = name && name->GetValue() == "Knippels";
    // Tagged darts share the native Bombs trajectory; its collision envelope
    // must not become the dart's cloth tear diameter.
    const float radius = dart ? std::min(.04f, pp->fCannonRadius) : pp->fCannonRadius;
    const float rx = std::max(.75f, radius * 128.f / std::max(sailWidth, .1f));
    const float ry = std::max(.75f, radius * (chain ? .25f : 1.f) * 128.f / std::max(sailHeight, .1f));
    const float x = std::clamp(clothU, 0.f, 1.f) * 127.f;
    const float y = std::clamp(clothV, 0.f, 1.f) * 127.f;
    bool changed = false;
    for (int iy = std::max(0, int(std::floor(y-ry))); iy <= std::min(127, int(std::ceil(y+ry))); ++iy)
        for (int ix = std::max(0, int(std::floor(x-rx))); ix <= std::min(127, int(std::ceil(x+rx))); ++ix) {
            if (ss.eSailType == SAIL_TREANGLE && ix + iy < 127) continue;
            if ((ix-x)*(ix-x)/(rx*rx) + (iy-y)*(iy-y)/(ry*ry) > 1.f) continue;
            auto &word = punctureGrid[iy][ix/32];
            const auto bit = uint32_t(1) << (ix%32);
            changed |= !(word & bit); word |= bit;
        }
    if (changed) { hasPunctures = punctureDirty = true; SavePunctures(entry); }
}

void SAILONE::FlushPunctures()
{
    if (!punctureDirty || !hasPunctures || !RenderService) return;
    constexpr unsigned size = 256, half = size/2;
    if (pp->punctureStencil.empty()) {
        auto *base = RenderService->GetTextureFromID(pp->texl);
        if (!base || base->GetType() != storm_render::ResourceKind::Texture) return;
        auto *texture = static_cast<storm_render::Texture *>(base);
        storm_render::SurfaceDesc desc{}; storm_render::LockedRect lock{};
        if (storm_render::failed(texture->GetLevelDesc(0, &desc)) || !desc.Width || !desc.Height ||
            storm_render::failed(texture->LockRect(0, &lock, nullptr, storm_render::lock::readOnly))) return;
        const bool compressed = desc.Format == storm_render::AssetFormat::DXT1 || desc.Format == storm_render::AssetFormat::DXT3 || desc.Format == storm_render::AssetFormat::DXT5;
        std::vector<uint8_t> rgba;
        const bool decoded = storm_metal::compat::decodeToRgba(desc.Format, desc.Width, desc.Height,
            static_cast<uint8_t *>(lock.pBits), size_t(lock.Pitch)*(compressed ? (desc.Height+3)/4 : desc.Height), lock.Pitch, rgba);
        texture->UnlockRect(0);
        if (!decoded) return;
        pp->punctureStencil.assign(size*size, 255);
        // Right half retains the stock coarse-tear stencil; left half is
        // puncture-only cloth, selected with Wrap instead of Clamp.
        for (unsigned y=0; y<size; ++y) for (unsigned x=half; x<size; ++x)
            pp->punctureStencil[y*size+x] = rgba[(size_t(y*desc.Height/size)*desc.Width + x*desc.Width/size)*4+3];
    }
    if (punctureTex < 0)
        punctureTex = RenderService->TextureCreate(size, size, 0, 0, storm_render::AssetFormat::A8, storm_render::MemoryClass::Managed);
    if (punctureTex < 0) return;
    auto *texture = static_cast<storm_render::Texture *>(RenderService->GetTextureFromID(punctureTex));
    if (!texture) return;
    auto pixels = pp->punctureStencil;
    const unsigned offsetY = ss.eSailType == SAIL_TREANGLE ? half : 0;
    for (unsigned y=0; y<128; ++y) for (unsigned x=0; x<128; ++x)
        if (punctureGrid[y][x/32] & (uint32_t(1) << (x%32))) {
            pixels[(offsetY+y)*size+x] = 0;
            pixels[(offsetY+y)*size+(size-1-x)] = 0;
        }
    // Coalesce all contacts since the previous draw into one upload/mip chain.
    for (unsigned level=0, width=size; level<texture->GetLevelCount(); ++level, width=std::max(1u,width/2)) {
        storm_render::LockedRect lock{};
        if (storm_render::failed(texture->LockRect(level, &lock, nullptr, 0))) return;
        for (unsigned y=0; y<width; ++y)
            memcpy(static_cast<uint8_t *>(lock.pBits)+y*lock.Pitch, pixels.data()+y*width, width);
        if (storm_render::failed(texture->UnlockRect(level))) return;
        if (width>1) {
            const unsigned next=width/2;
            for (unsigned y=0; y<next; ++y) for (unsigned x=0; x<next; ++x)
                pixels[y*next+x] = (unsigned(pixels[(y*2)*width+x*2])+pixels[(y*2)*width+x*2+1]+
                    pixels[(y*2+1)*width+x*2]+pixels[(y*2+1)*width+x*2+1]+2)/4;
            pixels.resize(next*next);
        }
    }
    punctureDirty = false;
}

void SAILONE::CalculateSailWind()
{
    // translation of the wind vector into the sail coordinate system
    pMatWorld->MulToInvNorm(*(CVECTOR *)&pp->globalWind.ang, sailWind);

    // The committed mask is the visible floor; fractional saved .dmg must
    // survive Execute and affect propulsion before the next hole opens.
    float savedDamage=0.f;
    const auto &group=pp->gdata[HostNum];
    const float capacity=group.speed_m>0.f ? float(group.maxSP)*maxSpeed/group.speed_m : 0.f;
    if (group.bYesShip && !bFreeSail) {
        auto *ship=static_cast<VAI_OBJBASE *>(core.GetEntityPointer(group.shipEI));
        auto *character=ship ? ship->GetACharacter() : nullptr;
        auto *sails=character ? character->FindAClass(character,"Ship.Sails") : nullptr;
        auto *node=sails && hostNode ? sails->GetAttributeClass(hostNode->GetName()) : nullptr;
        char key[32]; snprintf(key,sizeof(key),"%d",groupNum);
        auto *entry=node ? node->GetAttributeClass(key) : nullptr;
        SyncPunctures(entry);
        if (entry) savedDamage=entry->GetAttributeAsFloat("dmg");
    }
    clothDamage=storm_sail_damage::loss(savedDamage,capacity,ss.holeCount,GetMaxHoleCount());
    curSpeed=storm_sail_damage::speed(maxSpeed,clothDamage,g_fSailHoleDepend);

    pp->gdata[HostNum].maxSpeed += curSpeed;

    // calculate the draft of the sail
    if (bRolling)
        curSpeed = 0.f;
    else
    {
        // Consider the strength of the wind
        // curSpeed*=pp->globalWind.base*1.2f;

        float xtmp, ztmp;
        // Consider wind direction
        ztmp = sailWind.z * .5f + .5f;
        if (ztmp > 1.f)
            ztmp = 1.f;
        if (sailWind.x < 0.f)
            xtmp = (ztmp - 1.f) * sailWind.x;
        else
            xtmp = (1.f - ztmp) * sailWind.x;
        switch (ss.eSailType)
        {
        case SAIL_TREANGLE:
            curSpeed *= pp->ts_min + xtmp * pp->ts_xdep + ztmp * pp->ts_zdep;
            break;
        case SAIL_TRAPECIDAL:
            curSpeed *= pp->fs_min + xtmp * pp->fs_xdep + ztmp * pp->fs_zdep;
            break;
        default:
            curSpeed *= pp->ss_min + xtmp * pp->ss_xdep + ztmp * pp->ss_zdep;
        }

        // take into account the folding of sails
        if (sroll)
            curSpeed *= sroll->delta;
    }
}

// Squared distance from point p to triangle (a, b, c), sail-local coords.
// Volumetric cannon balls: a ball whose center passes within its rigging radius
// of the cloth counts as a sail hit even when the zero-radius ray misses it.
static float BallClothDistSq(const CVECTOR &p, const CVECTOR &a, const CVECTOR &b, const CVECTOR &c)
{
    const CVECTOR ab = b - a;
    const CVECTOR ac = c - a;
    const CVECTOR n = ab ^ ac;
    const float fN2 = ~n;
    if (fN2 > 1e-12f)
    {
        const float fT = (n | (p - a)) / fN2;
        const CVECTOR q = p - n * fT;
        const CVECTOR aq = q - a;
        const float fD00 = ab | ab;
        const float fD01 = ab | ac;
        const float fD11 = ac | ac;
        const float fD20 = aq | ab;
        const float fD21 = aq | ac;
        const float fDen = fD00 * fD11 - fD01 * fD01;
        if (fabsf(fDen) > 1e-12f)
        {
            const float fV = (fD11 * fD20 - fD01 * fD21) / fDen;
            const float fW = (fD00 * fD21 - fD01 * fD20) / fDen;
            if (fV >= 0.0f && fW >= 0.0f && fV + fW <= 1.0f)
                return ~(p - q);
        }
    }
    float fBest = 1e30f;
    for (int k = 0; k < 3; k++)
    {
        const CVECTOR &e0 = (k == 0) ? a : ((k == 1) ? b : c);
        const CVECTOR &e1 = (k == 0) ? b : ((k == 1) ? c : a);
        const CVECTOR d = e1 - e0;
        const float fL2 = ~d;
        float fT = (fL2 > 1e-12f) ? ((p - e0) | d) / fL2 : 0.0f;
        fT = (fT < 0.0f) ? 0.0f : ((fT > 1.0f) ? 1.0f : fT);
        const float fD2 = ~(p - (e0 + d * fT));
        if (fD2 < fBest)
            fBest = fD2;
    }
    return fBest;
}

float SAILONE::CheckSailSquar(int i, CVECTOR &va, CVECTOR &vb, CVECTOR &vc, CVECTOR &vsrc, CVECTOR &vdst,
                              bool bCannonTrace)
{
    auto retVal = 2.f;
    // Coarse tears remain damage-threshold owned. Fine punctures use this
    // triangle's actual contact coordinates, once per projectile and sail.
    const auto acceptHit = [&, this](float fraction)
    {
        if (!bCannonTrace) return fraction;
        const auto ab = vb-va, ac = vc-va, point = vsrc+(vdst-vsrc)*fraction-va;
        const float aa = ab|ab, bb = ab|ac, cc = ac|ac;
        const float denominator = aa*cc-bb*bb;
        if (!std::isfinite(denominator) || denominator <= 1.e-12f) return 2.f;
        lastBaryU = std::clamp(((ab|point)*cc-(ac|point)*bb)/denominator, 0.f, 1.f);
        lastBaryV = std::clamp(((ac|point)*aa-(ab|point)*bb)/denominator, 0.f, 1.f);
        const float sum = lastBaryU+lastBaryV;
        if (sum > 1.f) { lastBaryU /= sum; lastBaryV /= sum; }
        if (fraction <= 1.f && bCannonTrace && i>=0 && i<int(GetMaxHoleCount()))
            cannonContactHoles |= uint32_t(1)<<i;
        return fraction;
    };

    const auto d1 = vb - va;
    const auto d2 = vc - va;

    // coefficients in the plane equation
    const auto fA = d1.y * d2.z - d1.z * d2.y;
    const auto fB = d1.z * d2.x - d1.x * d2.z;
    const float fC = d1.x * d2.y - d1.y * d2.x;
    const float fD = fA * va.x + fB * va.y + fC * va.z;

    const float srcDist = fA * vsrc.x + fB * vsrc.y + fC * vsrc.z - fD;
    const float dstDist = fA * vdst.x + fB * vdst.y + fC * vdst.z - fD;

    if (srcDist == 0.f)
        return acceptHit(0.f);
    if (dstDist == 0.f)
        return acceptHit(1.f);

    if ((srcDist < 0.f) ^ (dstDist < 0.f))
        retVal = srcDist / (srcDist - dstDist);
    else if (bCannonTrace && pp->fCannonRadius > 0.0f)
    {
        // Grazing pass within the ball rigging radius: the plane is not crossed
        // inside the segment. Entry-only: a slow ball sits inside the radius for
        // several frames, and every frame must not be a new hit. Non-cannon
        // picks keep the exact ray below.
        const float fR2 = pp->fCannonRadius * pp->fCannonRadius;
        if (BallClothDistSq(vsrc, va, vb, vc) <= fR2)
            return 2.f;
        if (BallClothDistSq(vdst, va, vb, vc) <= fR2)
            return acceptHit(1.f);
        return 2.f;
    }
    else
        return 2.f;

    // checking if the intersection point is in the triangle
    if (retVal <= 1.f)
    {
        const CVECTOR cv = vsrc + (vdst - vsrc) * retVal;
        // Volumetric cannon balls: a center passing within the rigging radius of
        // the cloth counts as a hit even when the ray misses the quad. Exact hits
        // (distance zero) take this path too, so the edge tests below only run for
        // far misses and keep returning 2.f exactly as before.
        if (bCannonTrace && pp->fCannonRadius > 0.0f)
        {
            const float fR2 = pp->fCannonRadius * pp->fCannonRadius;
            if (BallClothDistSq(cv, va, vb, vc) <= fR2)
                return acceptHit(retVal);
        }
        const CVECTOR vab = vb - va;
        const CVECTOR vbc = vc - vb;
        const CVECTOR vca = va - vc;
        float kA, kB, kD; // coefficients in the line on the plane equation x * kA + y * kB = kD
        float d1, d2;
        // ----------------------------------------------
        // along the XY plane
        // for ab
        kA = -vab.y;
        kB = vab.x;
        kD = va.y * vab.x - va.x * vab.y;
        d1 = kA * cv.x + kB * cv.y;
        d2 = kA * vc.x + kB * vc.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for bc
        kA = -vbc.y;
        kB = vbc.x;
        kD = vb.y * vbc.x - vb.x * vbc.y;
        d1 = kA * cv.x + kB * cv.y;
        d2 = kA * va.x + kB * va.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for ca
        kA = -vca.y;
        kB = vca.x;
        kD = vc.y * vca.x - vc.x * vca.y;
        d1 = kA * cv.x + kB * cv.y;
        d2 = kA * vb.x + kB * vb.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // ----------------------------------------------
        // along the ZY plane
        // for ab
        kA = -vab.y;
        kB = vab.z;
        kD = va.y * vab.z - va.z * vab.y;
        d1 = kA * cv.z + kB * cv.y;
        d2 = kA * vc.z + kB * vc.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for bc
        kA = -vbc.y;
        kB = vbc.z;
        kD = vb.y * vbc.z - vb.z * vbc.y;
        d1 = kA * cv.z + kB * cv.y;
        d2 = kA * va.z + kB * va.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for ca
        kA = -vca.y;
        kB = vca.z;
        kD = va.y * vca.z - va.z * vca.y;
        d1 = kA * cv.z + kB * cv.y;
        d2 = kA * vb.z + kB * vb.y;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // ----------------------------------------------
        // along the XZ plane
        // for ab
        kA = -vab.z;
        kB = vab.x;
        kD = va.z * vab.x - va.x * vab.z;
        d1 = kA * cv.x + kB * cv.z;
        d2 = kA * vc.x + kB * vc.z;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for bc
        kA = -vbc.z;
        kB = vbc.x;
        kD = vb.z * vbc.x - vb.x * vbc.z;
        d1 = kA * cv.x + kB * cv.z;
        d2 = kA * va.x + kB * va.z;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        // for ca
        kA = -vca.z;
        kB = vca.x;
        kD = va.z * vca.x - va.x * vca.z;
        d1 = kA * cv.x + kB * cv.z;
        d2 = kA * vb.x + kB * vb.z;
        if ((d1 != kD) && (d2 != kD) && ((d1 > kD) ^ (d2 > kD)))
            return 2.f;
        //----------------------------------------------
    }

    return acceptHit(retVal);
}

static float FreeSailRelaxation(const CVECTOR &delta, float minimum, float random, uint32_t Delta_Time)
{
    // Rope, flag and normal sail wind use the same authored 50 ms rig step.
    // Bound the step at its target: settled cloth must not overshoot or divide by zero.
    const float step = (minimum + static_cast<float>(rand()) / static_cast<float>(RAND_MAX) * random) *
                       (static_cast<float>(Delta_Time) * .02f);
    return std::min(1.f, step / std::max(sqrtf(~delta), 1.e-6f));
}

void SAILONE::DoSFreeSail(SAILVERTEX *pv, uint32_t Delta_Time)
{
    CVECTOR dirV;
    const CVECTOR worldWind(pp->globalWind.ang.x, pp->globalWind.ang.y, pp->globalWind.ang.z);
    pMatWorld->MulToInvNorm(!(CVECTOR(0.f, -1.f, 0.f) + worldWind * pp->globalWind.base), dirV);
    const CVECTOR dv = dirV * (sailHeight * .25f);
    int gidx = 0;

    for (int ix = 0; ix < 4; ix++)
    {
        CVECTOR cpos = ss.hardPoints[0] + (ss.hardPoints[1] - ss.hardPoints[0]) * (static_cast<float>(ix) / 3.f);
        int idx = SAIL_ROW_MAX * ix * 4;
        for (int iy = 0; iy < 5; iy++)
        {
            CVECTOR dvec = cpos - SailPnt[gidx];

            float mul;
            if (iy)
                mul = FreeSailRelaxation(dvec, pp->FALL_SSAIL_ADD_MIN, pp->FALL_SSAIL_ADD_RAND, Delta_Time);
            else
                mul = 1.f;
            SailPnt[gidx] += dvec * mul;
            pv[idx].pos = SailPnt[gidx++];
            idx += 4;
            cpos += dv;
        }
    }
}

void SAILONE::DoTFreeSail(SAILVERTEX *pv, uint32_t Delta_Time)
{
    CVECTOR dirV;
    const CVECTOR worldWind(pp->globalWind.ang.x, pp->globalWind.ang.y, pp->globalWind.ang.z);
    pMatWorld->MulToInvNorm(!(CVECTOR(0.f, -1.f, 0.f) + worldWind * pp->globalWind.base), dirV);
    const CVECTOR dv = dirV * (sailHeight * .25f);
    int gidx = 0;

    for (int ix = 0; ix < 5; ix++)
    {
        CVECTOR cpos = ss.hardPoints[0] + (ss.hardPoints[1] - ss.hardPoints[0]) * (static_cast<float>(ix) * .25f);
        int idx = ix * (ix * 8 + 2);
        for (int iy = 0; iy <= ix; iy++)
        {
            CVECTOR dvec = cpos - SailPnt[gidx];

            float mul;
            if (iy)
                mul = FreeSailRelaxation(dvec, pp->FALL_TSAIL_ADD_MIN, pp->FALL_TSAIL_ADD_RAND, Delta_Time);
            else
                mul = 1.f;
            SailPnt[gidx] += dvec * mul;
            pv[idx].pos = SailPnt[gidx++];
            idx += 4;
            cpos += dv;
        }
    }
}

void SAILONE::SetAllHole(uint32_t holeData)
{
    const int maxHoleQ = GetMaxHoleCount();
    ss.holeCount = 0;
    for (int i = 0; i < maxHoleQ; i++, holeData >>= 1)
    {
        ss.hole[i] = holeData & 1;
        if (holeData & 1)
            ss.holeCount++;
    }
    SetGeometry();
}

void SAILONE::SetTurnLimits()
{
    if (ss.eSailType != SAIL_TREANGLE)
        return;
    if (!ss.turningSail)
        return;
    if (sailtrope.rrs[0] == nullptr)
        return;
    const auto ropeEI = core.GetEntityId("rope");
    if (!ropeEI)
        return;
    auto *prbase = static_cast<ROPE_BASE *>(core.GetEntityPointer(ropeEI));
    if (prbase == nullptr)
        return;

    CVECTOR cv1, cv0;

    GEOS::INFO inf;
    hostNode->parent->geo->GetInfo(inf);
    // cv0 = CVECTOR(inf.boxsize.x,0.f,0.f);
    cv0 = CVECTOR(0.f, 0.f, 0.f);

    prbase->GetEndPoint(&cv1, sailtrope.rrs[0]->ropenum, pp->gdata[HostNum].modelEI);

    const float kx = cv1.z - cv0.z;
    const float ky = cv1.x - cv0.x;
    const float kc = cv0.x * kx - cv0.z * ky;

    const float x0 = ss.hardPoints[0].x;
    const float y0 = ss.hardPoints[0].z;

    float minA = -1.f;
    float maxA = -1.f;
    const bool bV = (x0 * kx - y0 * ky + kc) >= 0.f;
    bool bVADD = bV ^ (kx >= 0.f);
    float nextV;

    const float fstep = 0.01f;
    const float fAdding = sqrtf(kx * kx + ky * ky) *
                          (pp->TsailWindDepend * ss.boundSphere.r * 1.3f + inf.boxsize.x + ss.fDeepH + ss.fDeepZ);

    for (float fA = pp->MAXTURNANGL; fA > 0.f; fA -= fstep)
    {
        const float ca = cosf(fA);
        const float sa = sinf(fA);

        float x, y;
        if (minA < 0.f)
        {
            x = x0 * ca + y0 * sa;
            y = -x0 * sa + y0 * ca;
            nextV = x * kx - y * ky + kc;
            if (bV)
            {
                if (nextV > fAdding)
                    minA = fA;
            }
            else
            {
                if (nextV < -fAdding)
                    minA = fA;
            }
        }
        if (maxA < 0.f)
        {
            x = x0 * ca - y0 * sa;
            y = x0 * sa + y0 * ca;
            nextV = x * kx - y * ky + kc;
            if (bV)
            {
                if (nextV > fAdding)
                    maxA = fA;
            }
            else
            {
                if (nextV < -fAdding)
                    maxA = fA;
            }
        }
    }

    if (minA >= 0.f)
        m_fMinAngle = minA;
    if (maxA >= 0.f)
        m_fMaxAngle = maxA;
}

float SAILONE::GetDistanceFromPointTo3Point(const CVECTOR &v, const CVECTOR &vB1, const CVECTOR &vB2,
                                            const CVECTOR &vB3)
{
    const CVECTOR vN = !((vB1 - vB2) ^ (vB3 - vB2));
    const float fD = -(vN | vB2);

    const float f = (v | vN) + fD;
    return f;
}
