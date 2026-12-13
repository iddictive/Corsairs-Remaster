#include "ship_lights.h"

#include <algorithm>
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
extern "C" bool StormMetalSceneLight(void*, uint64_t, const storm_render::Light*);
extern "C" void StormMetalSetLightIdentity(void*, unsigned, uint64_t);
extern "C" bool StormMetalSceneLantern(void*, uint64_t, const storm_render::Light*);
extern "C" bool StormMetalModernLighting(void*);
#endif

#include "math3d.h"
#include "shared/messages.h"
#include "ship.h"

VDX9RENDER *ShipLights::pRS = nullptr;
COLLIDE *ShipLights::pCollide = nullptr;

ShipLights::ShipLights()
    : fSunRoadFlareSize(0), dwCoronaSubTexX(0), dwCoronaSubTexY(0)
    , nextMetalLightId(1)
{
    bLoadLights = false;
    bReflection = false;

    dwMaxD3DLights = 6;

    iFlareSunRoadTex = -1;
    iCoronaTex = -1;

    iMinLight = 1000;
    iMaxLight = -1;

    pSea = nullptr;
}

ShipLights::~ShipLights()
{
    if (iCoronaTex >= 0)
        pRS->TextureRelease(iCoronaTex);
    if (iFlareSunRoadTex >= 0)
        pRS->TextureRelease(iFlareSunRoadTex);

    aLights.clear();
    aSelectedLights.clear();
    aLightTypes.clear();

    bLoadLights = false;
}

bool ShipLights::Init()
{
    pRS = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    Assert(pRS);
    pCollide = static_cast<COLLIDE *>(core.GetService("coll"));
    Assert(pCollide);
    pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
    return true;
}

void ShipLights::Release(VAI_OBJBASE *pObject)
{
    aSelectedLights.clear();
    std::erase_if(aLights, [pObject](const auto &light) { return light.pObject == pObject; });
}

float ShipLights::GetAttributeAsFloat(ATTRIBUTES *pA, const char *pName, float fDefault)
{
    if (!pName)
        return fDefault;
    auto *pAF = pA->FindAClass(pA, (char *)pName);
    return pAF ? pAF->GetAttributeAsFloat() : fDefault;
}

bool ShipLights::LoadLights()
{
    aLightTypes.clear();

    bLoadLights = false;

    auto *pA = this->AttributesPointer;
    auto *pALights = pA->FindAClass(pA, "LightTypes");
    if (!pALights)
        return false;

    for (uint32_t i = 0; i < pALights->GetAttributesNum(); i++)
    {
        auto *const pAL = pALights->GetAttributeClass(i);

        LightType lightType;
        lightType.sLightType = pAL->GetThisName();
        lightType.cLightColor.r = GetAttributeAsFloat(pAL, "light.r", 1.0f);
        lightType.cLightColor.g = GetAttributeAsFloat(pAL, "light.g", 1.0f);
        lightType.cLightColor.b = GetAttributeAsFloat(pAL, "light.b", 1.0f);
        lightType.cLightColor.a = 1.0f;
        lightType.cCoronaColor.r = GetAttributeAsFloat(pAL, "corona.r", 1.0f);
        lightType.cCoronaColor.g = GetAttributeAsFloat(pAL, "corona.g", 1.0f);
        lightType.cCoronaColor.b = GetAttributeAsFloat(pAL, "corona.b", 1.0f);
        lightType.cCoronaColor.a = 1.0f;
        lightType.fCoronaRange = GetAttributeAsFloat(pAL, "corona.Range", 20.0f);
        lightType.fCoronaSize = GetAttributeAsFloat(pAL, "corona.Size", 1.0f);
        lightType.fRange = GetAttributeAsFloat(pAL, "light.range", 10.0f);
        lightType.fAttenuation0 = GetAttributeAsFloat(pAL, "light.Attenuation0", 1.0f);
        lightType.fAttenuation1 = GetAttributeAsFloat(pAL, "light.Attenuation1", 0.0f);
        lightType.fAttenuation2 = GetAttributeAsFloat(pAL, "light.Attenuation2", 0.0f);
        lightType.fFlicker = GetAttributeAsFloat(pAL, "Oscillator1.Flicker", 0.1f);
        lightType.fFreq = GetAttributeAsFloat(pAL, "Oscillator1.Freq", 15.0f);
        lightType.fFlickerSlow = GetAttributeAsFloat(pAL, "Oscillator2.Flicker", 0.5f);
        lightType.fFreqSlow = GetAttributeAsFloat(pAL, "Oscillator2.Freq", 1.0f);
        lightType.fLifeTime = GetAttributeAsFloat(pAL, "LifeTime", 0.5f);
        lightType.fUpTime = GetAttributeAsFloat(pAL, "UpTime", 0.2f);
        lightType.fSunRoadFlareFadeDistance = GetAttributeAsFloat(pAL, "SunRoadFlareFadeDistance", 100.0f);
        aLightTypes.push_back(lightType);
    }

    dwMaxD3DLights = Min(static_cast<uint32_t>(7), pA->GetAttributeAsDword("MaxD3DLights", 7));

    sCoronaTechnique = (pA->GetAttribute("CoronaTechnique")) ? pA->GetAttribute("CoronaTechnique") : "";
    iCoronaTex = (pA->GetAttribute("CoronaTexture")) ? pRS->TextureCreate(pA->GetAttribute("CoronaTexture")) : -1;
    iFlareSunRoadTex =
        (pA->GetAttribute("FlareSunRoadTexture")) ? pRS->TextureCreate(pA->GetAttribute("FlareSunRoadTexture")) : -1;
    dwCoronaSubTexX = pA->GetAttributeAsDword("CoronaTextureX", 1);
    dwCoronaSubTexY = pA->GetAttributeAsDword("CoronaTextureY", 1);
    fSunRoadFlareSize = pA->GetAttributeAsFloat("SunRoadFlareSize", 4.0);

    bLoadLights = true;
    return true;
}

ShipLights::LightType *ShipLights::FindLightType(std::string sLightType)
{
    for (uint32_t i = 0; i < aLightTypes.size(); i++)
        if (aLightTypes[i].sLightType == sLightType)
            return &aLightTypes[i];

    return nullptr;
}

uint64_t ShipLights::AllocateMetalLightId()
{
    constexpr uint64_t domain = uint64_t(1) << 63;
    if (!nextMetalLightId || nextMetalLightId >= domain)
        nextMetalLightId = 1;
    return domain | nextMetalLightId++;
}

void ShipLights::AddDynamicLights(VAI_OBJBASE *pObject, const CVECTOR &vPos)
{
    if (!bLoadLights && !LoadLights())
        return;

    uint32_t dwNum = 0;
    for (uint32_t i = 0; i < aLights.size(); i++)
        if (aLights[i].pObject == pObject && aLights[i].bDynamicLight)
            dwNum++;
    if (dwNum >= 4)
        return;

    std::string sLightType = "cannondefault";
    auto *pLT = FindLightType(sLightType);
    if (!pLT)
    {
        core.Trace("Can find ship light \"%s\"", sLightType.c_str());
        return;
    }

    auto light = ShipLight{};
    light.bDynamicLight = true;
    light.metalId = AllocateMetalLightId();
    light.pObject = pObject;
    light.vPos = vPos;
    light.bOff = false;
    light.bLightOff = false;
    light.bBrokenTimeOff = false;
    light.fCurTime = 0.0;
    light.fTotalTime = pLT->fLifeTime;
    light.fUpTime = pLT->fUpTime;
    light.vCurPos = vPos;
    light.bCoronaOnly = false;
    light.fFlareAlpha = 0.0f;
    light.fFlareAlphaMax = 1.0f;
    light.bVisible = false;
    light.fBrokenTime = 0.0f;
    light.bDead = false;
    light.fTotalBrokenTime = 0.0f;
    light.Light = {};
    light.Light.Type = storm_render::LightKind::Point;
    // Warm blackpowder amber-orange flash with smooth quadratic attenuation instead of
    // sterile white 2.0/2.0/2.0 light clipping radially on fort masonry.
    light.Light.Diffuse.r = 1.55f;
    light.Light.Diffuse.g = .72f;
    light.Light.Diffuse.b = .24f;
    light.Light.Diffuse.a = 1.0f;
    light.Light.Range = std::max(18.0f, pLT->fRange);
    light.Light.Attenuation0 = 1.0f;
    light.Light.Attenuation1 = .28f;
    light.Light.Attenuation2 = .045f;
    light.pLT = pLT;
    light.baseLightColor = {light.Light.Diffuse.r, light.Light.Diffuse.g, light.Light.Diffuse.b, 1.0f};
    aLights.push_back(light);
}

bool ShipLights::SetLabel(ShipLight *pL, MODEL *pModel, const char *pStr)
{
    pL->pNode = pModel->FindNode(pStr);
    if (!pL->pNode)
        return false;

    CMatrix mNode = pL->pNode->glob_mtx;
    mNode.Transposition();
    pL->vPos = mNode * pL->vPos;
    return true;
}

void ShipLights::ConfigureIllumination(ShipLight &light, const LightType &type, bool physical)
{
    light.baseLightColor = type.cLightColor;
    light.bCoronaOnly = !physical;
    light.Light = {};
    if (!physical)
        return;
    light.Light.Type = storm_render::LightKind::Point;
    light.Light.Diffuse = {type.cLightColor.r, type.cLightColor.g, type.cLightColor.b, 1.0f};
    light.Light.Range = type.fRange;
    light.Light.Attenuation0 = type.fAttenuation0;
    light.Light.Attenuation1 = type.fAttenuation1;
    light.Light.Attenuation2 = type.fAttenuation2;
    if (modernLightingMode)
    {
        // The stock yellow recipe has a singular 1/d falloff at the wick.
        // Keep the oscillator, with a finite core and an inverse-square tail.
        const float power = 2.2f * type.cLightColor.r;
        light.Light.Range = type.fRange * 1.6f;
        light.baseLightColor = {power, .59f * power, .24f * power, 1.f};
        light.Light.Diffuse = {power, .59f * power, .24f * power, 1.f};
        light.Light.Attenuation0 = 1.f;
        light.Light.Attenuation1 = 0.f;
        light.Light.Attenuation2 = .12f;
    }
}

void ShipLights::ReconcileLightingMode()
{
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
    const bool modern = StormMetalModernLighting(pRS->GetNativeDevice());
    if (modern == modernLightingMode)
        return;
    modernLightingMode = modern;
    const auto *ordinary = modern ? FindLightType("default") : nullptr;
    for (auto &light : aLights)
    {
        if (light.bDynamicLight)
            continue;
        const auto *type = modern && light.bFlareSource ? ordinary : light.pLT;
        if (type)
            ConfigureIllumination(light, *type, modern || !light.bFlareSource);
    }
#endif
}

void ShipLights::AddFlare(VAI_OBJBASE *pObject, bool bLight, MODEL *pModel, const GEOS::LABEL &label)
{
    CMatrix m;
    char str[256]{}, str2[256];
    if (!label.name)
        return;
    strcpy_s(str, label.name);
    std::ranges::for_each(str, [](char &c) { c = std::tolower(c); });

    ShipLight lamp{};
    ShipLight *pL = &lamp;
    memcpy(m, label.m, sizeof(m));

    pL->pNode = nullptr;
    pL->vPos = m.Pos();
    if (!std::isfinite(pL->vPos.x) || !std::isfinite(pL->vPos.y) || !std::isfinite(pL->vPos.z))
        return;

    if (str[0] != 'f' && !bLight)
        return;
    if (str[0] != 'l' && bLight)
        return;

    // mast found
    if (str[1] == 'm' || str[1] == 'r')
    {
        if (str[1] == 'm')
        {
            str2[0] = str[2];
            str2[1] = '\0';
        }
        else
        {
            str2[0] = str[2];
            str2[1] = str[3];
            str2[2] = str[4];
            str2[3] = '\0';
        }
        int iMastIndex = atoi(str2);

        sprintf_s(str2, "mast%d", iMastIndex);
        // rey found
        if (str[1] == 'm')
        {
            if (str[3] >= 'a' && str[3] <= 'z')
            {
                sprintf_s(str2, "rey_%c%d", str[3], iMastIndex);
            }
        }
        else
        {
            if (str[5] >= 'a' && str[5] <= 'z')
            {
                sprintf_s(str2, "rey_%c%d", str[5], iMastIndex);
            }
        }

        if (!SetLabel(pL, pModel, str2))
            return;
    }

    LightType *pLT = FindLightType((bLight) ? "default" : "flare");

    if (!pLT)
        return;

    // Parse f/l labels with their original role; only then add physical emission.
    // Preserve the corona recipe and cache the ordinary lamp's illumination recipe.
    pL->bFlareSource = !bLight;
    LightType *illumination = pLT;
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
    if (!bLight && modernLightingMode)
    {
        illumination = FindLightType("default");
        if (!illumination) return;
        bLight = true;
    }
#endif
    pL->bDynamicLight = false;
    pL->pObject = pObject;
    pL->fFlareAlpha = 0.0f;
    pL->fFlareAlphaMax = 1.0f;
    pL->bVisible = true;
    pL->fBrokenTime = 0.0f;
    pL->fTotalBrokenTime = 0.0f;
    pL->bOff = false;
    pL->bLightOff = true;
    pL->bBrokenTimeOff = false;
    pL->bDead = false;

    ConfigureIllumination(*pL, *illumination, bLight);

    pL->Osc[0].fStep = pLT->fFreq;
    pL->Osc[0].fAmp = pLT->fFlicker;
    pL->Osc[0].fOneDivAmp = 1.0f / pL->Osc[0].fAmp;
    pL->Osc[0].fK = 0.0f;
    pL->Osc[0].fOldValue = RRnd(-pL->Osc[0].fAmp, pL->Osc[0].fAmp);
    pL->Osc[0].fNewValue = RRnd(-pL->Osc[0].fAmp, pL->Osc[0].fAmp);

    pL->Osc[1].fStep = pLT->fFreqSlow;
    pL->Osc[1].fAmp = pLT->fFlickerSlow;
    pL->Osc[1].fOneDivAmp = 1.0f / pL->Osc[1].fAmp;
    pL->Osc[1].fK = 0.0f;
    pL->Osc[1].fOldValue = RRnd(-pL->Osc[1].fAmp, pL->Osc[1].fAmp);
    pL->Osc[1].fNewValue = RRnd(-pL->Osc[1].fAmp, pL->Osc[1].fAmp);

    pL->pLT = pLT;
    pL->metalId = AllocateMetalLightId();
    aLights.push_back(lamp);
}

static void SetLanternModels(MODEL *model, bool lit)
{
    if (!model) return;
    auto show = [model](const char *name, int flag, bool visible) {
        if (auto *node = model->FindNode(name))
            node->flags = visible ? node->flags | flag : node->flags & ~flag;
    };
    show("fd", NODE::VISIBLE_TREE, !lit);
    show("fn", NODE::VISIBLE_TREE, lit);
    show("fonar_day", NODE::VISIBLE, !lit);
    show("fonar_night", NODE::VISIBLE, lit);
}

void ShipLights::SetLightsOff(VAI_OBJBASE *pObject, float fTime, bool bLights, bool bFlares, bool bNow)
{
    if (bLights && bFlares) SetLanternModels(pObject->GetModel(), false);
    for (uint32_t i = 0; i < aLights.size(); i++)
        if (aLights[i].pObject == pObject && !aLights[i].bOff)
        {
            if (aLights[i].bFlareSource)
            {
                if (aLights[i].bOff == bFlares ||
                    (aLights[i].fTotalBrokenTime > 0.0f && aLights[i].bBrokenTimeOff == bFlares))
                    continue;
                aLights[i].bBrokenTimeOff = bFlares;
            }
            else
            {
                if (aLights[i].bOff == bLights ||
                    (aLights[i].fTotalBrokenTime > 0.0f && aLights[i].bBrokenTimeOff == bLights))
                    continue;
                aLights[i].bBrokenTimeOff = bLights;
            }

            aLights[i].fBrokenTime = 0.0f;
            aLights[i].fTotalBrokenTime = Rnd(fTime);

            if (bNow)
            {
                aLights[i].fTotalBrokenTime = 0.0f;
                aLights[i].bOff = aLights[i].bBrokenTimeOff;
            }
        }
}

void ShipLights::KillMast(VAI_OBJBASE *pObject, NODE *pNode, bool bNow)
{
    for (uint32_t i = 0; i < aLights.size(); i++)
        if (aLights[i].pObject == pObject && aLights[i].pNode)
        {
            if (aLights[i].bOff)
                continue;
            if (aLights[i].pNode->parent != pNode && aLights[i].pNode != pNode)
                continue;
            if (bNow)
            {
                aLights[i].pNode = nullptr;
                aLights[i].bOff = true;
                aLights[i].bBrokenTimeOff = true;
            }
            else
            {
                // slow
                aLights[i].fTotalBrokenTime = 0.1f + FRAND(3.0f);
                aLights[i].fBrokenTime = 0.0f;
                aLights[i].bBrokenTimeOff = true;
            }
        }
}

void ShipLights::AddLights(VAI_OBJBASE *pObject, MODEL *pModel, bool bLights, bool bFlares)
{
    if (!bLoadLights && !LoadLights())
        return;

    const std::string sLightType = "default";

    LightType *pLT = FindLightType(sLightType);
    if (!pLT)
    {
        core.Trace("Can't find ship light \"%s\"", sLightType.c_str());
        return;
    }

    ReconcileLightingMode();
    const auto first = aLights.size();
    const bool ship = dynamic_cast<SHIP_BASE *>(pObject) != nullptr;
    GEOS::LABEL label, aft{};
    bool hasAft = false;
    GEOS::INFO info;
    NODE *pNode;

    NODE *pRoot = pModel->GetNode(0);

    const std::string sFlares = "flares";
    const std::string sLights = "lights";
    uint32_t dwIdx = 0;
    while (pNode = pModel->GetNode(dwIdx))
    {
        dwIdx++;
        if (!pNode->geo) continue;
        pNode->geo->GetInfo(info);

        for (uint32_t i = 0; i < static_cast<uint32_t>(info.nlabels); i++)
        {
            pNode->geo->GetLabel(i, label);
            if (!label.group_name) continue;
            // Open boats without lamp fittings still have authored deck
            // positions. Keep the aft-most one for a single hanging lantern.
            if (ship && pNode == pRoot && std::string_view(label.group_name) == "fireplace" &&
                (!hasAft || label.m[3][2] < aft.m[3][2]))
            {
                aft = label;
                hasAft = true;
            }

            if (sFlares == label.group_name)
            {
                AddFlare(pObject, false, pModel, label);
                continue;
            }

            if (sLights == label.group_name)	
            {
                AddFlare(pObject, true, pModel, label);
            }
        }
    }
    if (aLights.size() == first && hasAft)
    {
        char name[] = "l001";
        aft.name = name;
        aft.m[3][1] += .65f;
        AddFlare(pObject, true, pModel, aft);
    }
    if (!ship) return;

    // A loaded ship mounts after the current sea weather has been created.
    // Equal flags are the previous weather snapshot. Lights=0/Flares=1 is
    // the persisted blackout from Ship_SetLightsOff, not a daytime snapshot.
    auto *character = pObject->GetACharacter();
    auto *state = character ? character->GetAttributeClass("Ship") : nullptr;
    const bool manualLanterns = state && state->GetAttribute("LanternOverride");
    if (!manualLanterns && bLights == bFlares && pSea && pSea->AttributesPointer)
    {
        const bool enabled = pSea->AttributesPointer->GetAttributeAsDword("Lights", bLights) != 0;
        if (enabled != bLights)
        {
            bLights = bFlares = enabled;
            if (state)
            {
                state->SetAttributeUseDword("Lights", enabled);
                state->SetAttributeUseDword("Flares", enabled);
            }
        }
    }
    for (auto i = first; i < aLights.size(); ++i)
        aLights[i].bLightOff = !(bLights && bFlares);
    SetLanternModels(pModel, bLights && bFlares);
}

void ShipLights::SetLights(VAI_OBJBASE *pObject)
{
    if(!bLoadLights) return;

    uint32_t i;
    aSelectedLights.clear();

    for (i = 0; i < aLights.size(); i++)
    {
        if (aLights[i].bOff || aLights[i].bLightOff )
            continue;
        if (!aLights[i].bDynamicLight)
        {
            if (aLights[i].pNode)
            {
                CVECTOR vPos = aLights[i].vPos;
                aLights[i].vCurPos = aLights[i].pNode->glob_mtx * vPos;
            }
            else
                aLights[i].vCurPos = *(aLights[i].pObject->GetMatrix()) * aLights[i].vPos;
        }
        // Dynamic flashes already have world positions, but still need a
        // receiver-relative distance before competing for limited light slots.
        aLights[i].fCurDistance = sqrtf(~(pObject->GetPos() - aLights[i].vCurPos));
        aLights[i].Light.Position.x = aLights[i].vCurPos.x;
        aLights[i].Light.Position.y = aLights[i].vCurPos.y;
        aLights[i].Light.Position.z = aLights[i].vCurPos.z;
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        // Publish physical sources independently of the receiver and corona.
        // The renderer updates repeated source IDs within this frame.
        if (!aLights[i].bCoronaOnly &&
            aLights[i].Light.Type == storm_render::LightKind::Point && aLights[i].Light.Range > 0.1f)
        {
            const auto publish = modernLightingMode && !aLights[i].bDynamicLight
                ? StormMetalSceneLantern : StormMetalSceneLight;
            publish(pRS->GetNativeDevice(), aLights[i].metalId, &aLights[i].Light);
        }
#endif

        if (pObject == aLights[i].pObject || aLights[i].bCoronaOnly)
            continue;

        aSelectedLights.push_back(SelectedLight{aLights[i].fCurDistance, i});
    }

    // aSelectedLights.Sort();
    std::sort(aSelectedLights.begin(), aSelectedLights.end());

    for (i = 0; i < aLights.size(); i++)
        if (!aLights[i].bOff && !aLights[i].bLightOff && aLights[i].pObject == pObject && !aLights[i].bCoronaOnly)
        {
            aSelectedLights.insert(aSelectedLights.begin(), SelectedLight{aLights[i].fCurDistance, i});
        }

    for (i = 0; i < dwMaxD3DLights; i++)
    {
        if (i >= aSelectedLights.size())
            break;

        ShipLight *pL = &aLights[aSelectedLights[i].dwIndex];

        pRS->SetLight(i + 1, &pL->Light);
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        // The deferred sea shadow pass consumes the exact D3D slot snapshot
        // captured with this draw; do not derive identity from aLights index.
        StormMetalSetLightIdentity(pRS->GetNativeDevice(), i + 1, pL->metalId);
#endif
        pRS->LightEnable(i + 1, true);

        iMinLight = Min(iMinLight, static_cast<int32_t>(i + 1));
        iMaxLight = Max(iMaxLight, static_cast<int32_t>(i + 1));
    }
}

// update lights/flares parameters
void ShipLights::Execute(uint32_t dwDeltaTime)
{
    // One mode read per frame; the lamp traversal is added only on transitions.
    // Existing updates below retain the current flicker and broken-light gain.
    ReconcileLightingMode();
    const float fDeltaTime = static_cast<float>(dwDeltaTime) * 0.001f;

    float fFov;
    CVECTOR vCamPos, vCamAng;
    pRS->GetCamera(vCamPos, vCamAng, fFov);

    for (uint32_t i = 0; i < aLights.size(); i++)
    {
        ShipLight &L = aLights[i];

        if (L.bOff || L.bLightOff)
            continue;

        if (!L.bDynamicLight)
        {
            if (L.pNode)
                L.vCurPos = L.pNode->glob_mtx * L.vPos;
            else
                L.vCurPos = *(L.pObject->GetMatrix()) * L.vPos;
        }

        if (!L.bOff && L.bDead && L.fTotalBrokenTime <= 0.0f && pSea &&
            pSea->WaveXZ(L.vCurPos.x, L.vCurPos.z) > L.vCurPos.y)
        {
            L.fTotalBrokenTime = RRnd(1.0f, 4.0f);
            L.fBrokenTime = 0.0f;
            L.bBrokenTimeOff = true;
        }

        float fBroken = 1.0f;
        if (L.fTotalBrokenTime > 0.0f)
        {
            L.fBrokenTime += fDeltaTime;
            if (L.fBrokenTime >= L.fTotalBrokenTime)
            {
                L.bOff = L.bBrokenTimeOff;
                L.fTotalBrokenTime = 0.0f;
                continue;
            }

            fBroken = 1.0f - L.fBrokenTime / L.fTotalBrokenTime;
        }

        if (pCollide)
        {
            const float fLightDistSq = ~(vCamPos - L.vCurPos);
            if (fLightDistSq > 22500.0f)
            {
                L.bVisible = false;
                L.fFlareAlpha = 0.0f;
            }
            else
            {
            L.bVisible = true;

            float fDistance =
                pCollide->Trace(core.GetEntityIds(SAILS_TRACE), L.vCurPos, vCamPos, nullptr, 0);
            L.fFlareAlphaMax = (fDistance >= 1.0f) ? 1.0f : 0.2f;

            const auto its = core.GetEntityIds(SUN_TRACE);
            fDistance = pCollide->Trace(its, L.vCurPos, vCamPos, nullptr, 0);
            const float fLen = fDistance * sqrtf(~(vCamPos - L.vCurPos));
            L.bVisible = fDistance >= 1.0f || (fLen < 0.6f);

            if (!L.bOff && !L.bLightOff && L.bVisible)
            {
                const float fDistance = pCollide->Trace(its, vCamPos, L.vCurPos, nullptr, 0);
                const float fLen = (1.0f - fDistance) * sqrtf(~(vCamPos - L.vCurPos));

                L.bVisible = fLen < 0.6f;
            }
        }

        }

        L.fFlareAlpha = Min(Clamp(L.fFlareAlpha + 5.0f * fDeltaTime * ((L.bVisible) ? 1.0f : -1.0f)), L.fFlareAlphaMax);

        if (!L.bDynamicLight)
        {
            float fIntensity = 0.0f;
            float fKAmp = 1.0f;
            for (uint32_t j = 0; j < 2; j++)
            {
                Oscillator &o = L.Osc[j];
                o.fK += o.fStep * fDeltaTime;
                if (o.fK >= 1.0f)
                {
                    if (o.fK < 2.0f)
                    {
                        o.fK -= 1.0f;
                        o.fOldValue = o.fNewValue;
                        o.fNewValue = RRnd(-o.fAmp, o.fAmp);
                    }
                    else
                    {
                        o.fK = 0.0f;
                        o.fOldValue = RRnd(-o.fAmp, o.fAmp);
                        o.fNewValue = RRnd(-o.fAmp, o.fAmp);
                    }
                }
                const float fIns = o.fOldValue + (o.fNewValue - o.fOldValue) * o.fK;
                fIntensity += fIns * fKAmp;
                fKAmp -= fIns * o.fOneDivAmp;
                if (fKAmp < 0.0f)
                    break;
            }

            fIntensity = 1.0f + Clampf(fIntensity, -1.0f, 1.0f);
            L.Light.Diffuse.r = L.baseLightColor.r * fIntensity * fBroken;
            L.Light.Diffuse.g = L.baseLightColor.g * fIntensity * fBroken;
            L.Light.Diffuse.b = L.baseLightColor.b * fIntensity * fBroken;

            L.fCoronaIntensity = fBroken * (0.5f + fIntensity * 0.5f);
        }
        else
        {
            L.fCurTime += fDeltaTime;
            if (L.fCurTime >= L.fTotalTime)
            {
                aLights[i] = aLights.back();
                aLights.pop_back();
                i--;
                continue;
            }

            float fIntensity = (L.fCurTime < L.fUpTime)
                                   ? (L.fCurTime / std::max(.001f, L.fUpTime))
                                   : std::max(0.0f, 1.0f - (L.fCurTime - L.fUpTime) / std::max(.001f, L.fTotalTime - L.fUpTime));
            fIntensity *= fIntensity;
            L.fCoronaIntensity = fIntensity;
            L.Light.Diffuse.r = L.baseLightColor.r * fIntensity;
            L.Light.Diffuse.g = L.baseLightColor.g * fIntensity;
            L.Light.Diffuse.b = L.baseLightColor.b * fIntensity;
        }
    }
}

// draw flares
void ShipLights::Realize(uint32_t dwDeltaTime)
{
    float fDeltaTime = static_cast<float>(dwDeltaTime) * 0.001f;

    float fFov;
    CVECTOR vCamPos, vCamAng;
    pRS->GetCamera(vCamPos, vCamAng, fFov);

    static std::vector<RS_RECT> aRects;
    aRects.clear();

    const float fReflSize = (bReflection) ? fSunRoadFlareSize : 1.0f;

    for (uint32_t i = 0; i < aLights.size(); i++)
    {
        ShipLight &L = aLights[i];

        if (L.bOff || L.bLightOff)
            continue;

        float fDistanceFade = 1.0f;

        if (bReflection)
        {
            const float fDistance = sqrtf(~(L.vCurPos - vCamPos));
            fDistanceFade = 1.0f - Clamp(fDistance / L.pLT->fSunRoadFlareFadeDistance);
        }

        if (L.bDynamicLight)
        {
            // Cannon muzzle flashes use the 3D particle fire sprites and point light directly;
            // skip the white lantern starburst corona billboard in the main camera view.
            if (!bReflection || L.fCoronaIntensity <= .01f) continue;
            RS_RECT r;
            r.vPos = L.vCurPos;
            r.fAngle = 0.0f;
            r.dwSubTexture = 0;
            r.fSize = 3.5f * L.fCoronaIntensity;
            const auto alpha = uint8_t(std::clamp(160.f * L.fCoronaIntensity * fDistanceFade, 0.f, 255.f));
            r.dwColor = ARGB(alpha, 255, 165, 70);
            aRects.push_back(r);
            continue;
        }

        RS_RECT r;
        r.vPos = L.vCurPos;
        if (!bReflection)
        {
            // Nudge lantern corona slightly toward the camera so hardware Z-test hides
            // lanterns behind hulls, sailors, and waves without self-clipping the lamp housing.
            const CVECTOR toCam = vCamPos - L.vCurPos;
            const float camDist = sqrtf(~toCam);
            if (camDist > 0.6f)
                r.vPos += toCam * (std::min(0.42f, camDist * 0.15f) / camDist);
        }
        r.fSize = L.pLT->fCoronaSize * L.fCoronaIntensity * fReflSize;
        r.fAngle = 0.0f;
        r.dwSubTexture = 0;
        Color cColor = L.pLT->cCoronaColor * (L.fCoronaIntensity * fDistanceFade);
        cColor.Normalize();
        if (modernLightingMode)
        {
            cColor.g *= .72f;
            cColor.b *= .38f;
        }
        cColor = cColor * 255.0f * L.fFlareAlpha;
        cColor.a = 255.f * Clamp(L.fFlareAlpha * fReflSize);
        r.dwColor = ARGB(cColor.a, cColor.r, cColor.g, cColor.b);
        aRects.push_back(r);
    }

    if (aRects.size())
    {
        pRS->TextureSet(0, (bReflection) ? iFlareSunRoadTex : iCoronaTex);
        pRS->DrawRects(&aRects[0], aRects.size(), sCoronaTechnique.c_str(), dwCoronaSubTexX, dwCoronaSubTexY);
    }
}

void ShipLights::UnSetLights(VAI_OBJBASE *pObject)
{
	if(!bLoadLights) return;
    for (int32_t i = iMinLight; i <= iMaxLight; i++)
    {
        pRS->LightEnable(i, false);
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        // A disabled slot must not keep a removed/day-off lamp eligible for
        // the deferred boundary resolver.
        StormMetalSetLightIdentity(pRS->GetNativeDevice(), unsigned(i), 0);
#endif
    }

    iMinLight = 1000;
    iMaxLight = -1;
}

void ShipLights::ResetLights(VAI_OBJBASE *pObject, bool bLight)
{
    bool lit = false;
    for (auto &light : aLights)
    {
        if (!light.bOff && light.pObject == pObject && !light.bDynamicLight && !light.bDead)
        {
            light.bLightOff = !bLight;
            lit |= bLight && !light.bBrokenTimeOff;
        }
    }
    SetLanternModels(pObject->GetModel(), lit);
}

uint64_t ShipLights::ProcessMessage(MESSAGE &message)
{
    switch (message.Long())
    {
    case MSG_SEA_SUNROAD_DRAW:
        bReflection = true;
        Realize(0);
        bReflection = false;
        break;
    }

    return 0;
}

void ShipLights::SetDead(VAI_OBJBASE *pObject)
{
    for (uint32_t i = 0; i < aLights.size(); i++)
        if (aLights[i].pObject == pObject)
            aLights[i].bDead = true;
}
