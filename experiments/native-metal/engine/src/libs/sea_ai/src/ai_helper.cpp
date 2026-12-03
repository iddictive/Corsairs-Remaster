#include "ai_helper.h"
#include "ai_fort.h"
#include "shared/events.h"

AIHelper Helper;

VDX9RENDER *AIHelper::pRS = nullptr;
ISLAND_BASE *AIHelper::pIsland = nullptr;
COLLIDE *AIHelper::pCollide = nullptr;
ATTRIBUTES *AIHelper::pASeaCameras = nullptr;

float AIHelper::fGravity = 9.81f;

AIHelper::AIHelper()
    : dwRelationSize(0)
{
    pRelations = nullptr;
}

AIHelper::~AIHelper()
{
    Uninit();
}

bool AIHelper::Uninit()
{
    // pRS = null;
    pIsland = nullptr;
    // pCollide = null;
    pASeaCameras = nullptr;
    aCharacters.clear();
    aMainCharacters.clear();
    playerCharacter = nullptr;
    dwRelationSize = 0;
    STORM_DELETE(pRelations);
    return true;
}

bool AIHelper::SetDevice()
{
    pRS = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    Assert(pRS);
    pCollide = static_cast<COLLIDE *>(core.GetService("COLL"));
    Assert(pCollide);

    return true;
}

bool AIHelper::Init() const
{
    pIsland = static_cast<ISLAND_BASE *>(core.GetEntityPointer(core.GetEntityId("island")));

    return true;
}

ATTRIBUTES *AIHelper::GetMainCharacter(ATTRIBUTES *pACharacter)
{
    /*uint32_t dwIdx = aCharacters.Find(pACharacter);
    if (dwIdx != INVALID_ARRAY_INDEX)
      return aMainCharacters[dwIdx];
    return null;*/
    const auto it = std::find(aCharacters.begin(), aCharacters.end(), pACharacter); //~!~
    return it != aCharacters.end() ? aMainCharacters[it - aCharacters.begin()] : nullptr;
}

void AIHelper::AddCharacter(ATTRIBUTES *pACharacter, ATTRIBUTES *pAMainCharacter)
{
    if (pACharacter && pACharacter->GetAttributeAsDword("MainCharacter", 0)) playerCharacter = pACharacter;
    // uint32_t dwIdx = aCharacters.Find(pACharacter);
    // if (dwIdx != INVALID_ARRAY_INDEX)
    //{
    //    aMainCharacters[dwIdx] = pAMainCharacter;
    //    return;
    //}
    const auto it = std::find(aCharacters.begin(), aCharacters.end(), pACharacter); //~!~
    if (it != aCharacters.end())
    {
        auto &commander = aMainCharacters[it - aCharacters.begin()];
        if (commander != pAMainCharacter)
        {
            commander = pAMainCharacter;
            if (pRelations)
                CalculateRelations();
        }
        return;
    }
    aCharacters.push_back(pACharacter);
    aMainCharacters.push_back(pAMainCharacter);
    // First entry remains batched by SEA_AI::bFirstInit. Once published,
    // relations must include this ship before any immediate query can see it.
    if (pRelations)
        CalculateRelations();
}

void AIHelper::CalculateRelations()
{
    uint32_t x, y;

    STORM_DELETE(pRelations);
    dwRelationSize = aCharacters.size();
    pRelations = new uint32_t[SQR(dwRelationSize)];
    // A convoy shares commanders. Query each directed commander pair once in
    // this snapshot, retaining immediate refresh on the next calculation.
    std::vector<ATTRIBUTES *> commanders;
    std::vector<size_t> commanderOf;
    for (auto *commander : aMainCharacters)
    {
        auto it = std::find(commanders.begin(), commanders.end(), commander);
        commanderOf.push_back(it - commanders.begin());
        if (it == commanders.end()) commanders.push_back(commander);
    }
    const size_t count = commanders.size();
    std::vector<uint32_t> relations(count * count);
    std::vector<unsigned char> ready(count * count, 0);
    for (y = 0; y < dwRelationSize; y++)
        for (x = 0; x < dwRelationSize; x++)
            if (x != y)
            {
                const size_t pair = commanderOf[y] * count + commanderOf[x];
                if (!ready[pair])
                {
                    auto *pData = core.Event(GET_RELATION_EVENT, "ll",
                        GetIndex(aMainCharacters[y]), GetIndex(aMainCharacters[x]));
                    Assert(pData);
                    relations[pair] = static_cast<uint32_t>(pData->GetInt());
                    ready[pair] = 1;
                }
                *GetRelation(y, x) = relations[pair];
            }
            else
            {
                *GetRelation(y, x) = RELATION_FRIEND;
            }
}

void AIHelper::RemoveCharacter(ATTRIBUTES *character)
{
    if (character == playerCharacter) playerCharacter = nullptr;
    for (size_t i = aCharacters.size(); i-- > 0;)
        if (aCharacters[i] == character) {
            aCharacters.erase(aCharacters.begin() + i);
            aMainCharacters.erase(aMainCharacters.begin() + i);
        }
}

uint32_t AIHelper::FindIndex(ATTRIBUTES *pACharacter) const
{
    const auto it = std::find(aCharacters.begin(), aCharacters.end(), pACharacter);
    return it != aCharacters.end() ? it - aCharacters.begin() : -1;
}

uint32_t *AIHelper::GetRelation(uint32_t x, uint32_t y) const
{
    Assert(x < dwRelationSize && y < dwRelationSize);
    return &pRelations[x + y * dwRelationSize];
}

// SeaSurrender is the captor commander's character index. Apply it per ship,
// not to the commander's cached fleet relation: wingmen can surrender separately.
uint32_t AIHelper::GetEffectiveRelation(uint32_t x, uint32_t y) const
{
    if (x != y)
    {
        // Debug relations are transient; leave the persistent commander snapshot intact.
        auto *target = aCharacters[y];
        auto *actor = aCharacters[x];
        if (target && target == playerCharacter && actor && actor != playerCharacter)
        {
            if (target->GetAttributeAsDword("DebugInvisibleAI", 0)) return RELATION_NEUTRAL;
            if (target->GetAttributeAsDword("DebugEnemyAll", 0)) return RELATION_ENEMY;
        }
        if (actor && actor == playerCharacter && target && target != playerCharacter &&
            actor->GetAttributeAsDword("DebugEnemyAll", 0)) return RELATION_ENEMY;
        const auto surrenderedTo = [](ATTRIBUTES *ship, ATTRIBUTES *commander) {
            if (!ship || !commander)
                return false;
            auto &codec = ship->GetStringCodec();
            static const void *cachedCodec = nullptr;
            static uint32_t surrenderCode = INVALID_ARRAY_INDEX;
            if (cachedCodec != &codec) {
                cachedCodec = &codec;
                surrenderCode = codec.Convert("SeaSurrender");
            }
            auto *surrender = ship->GetAttributeClassByCode(surrenderCode);
            return surrender &&
                   (surrender->HasValue() ? surrender->GetAttributeAsDword() : INVALID_ARRAY_INDEX) ==
                       static_cast<uint32_t>(GetIndex(commander));
        };
        if (surrenderedTo(aCharacters[x], aMainCharacters[y]) ||
            surrenderedTo(aCharacters[y], aMainCharacters[x]))
            return RELATION_NEUTRAL;
    }
    return *GetRelation(x, y);
}

uint32_t AIHelper::GetRelationSafe(ATTRIBUTES *pA1, ATTRIBUTES *pA2) const
{
    Assert(pA1 && pA2);
    if (dwRelationSize == 0)
        return RELATION_NEUTRAL;
    const auto dw1 = FindIndex(pA1);
    if (dw1 == INVALID_ARRAY_INDEX)
        return RELATION_NEUTRAL;
    const auto dw2 = FindIndex(pA2);
    if (dw2 == INVALID_ARRAY_INDEX)
        return RELATION_NEUTRAL;
    return GetEffectiveRelation(dw1, dw2);
}

uint32_t AIHelper::GetRelation(ATTRIBUTES *pA1, ATTRIBUTES *pA2) const
{
    Assert(pA1 && pA2);
    const auto dw1 = FindIndex(pA1);
    Assert(dw1 != INVALID_ARRAY_INDEX);
    const auto dw2 = FindIndex(pA2);
    Assert(dw2 != INVALID_ARRAY_INDEX);
    return GetEffectiveRelation(dw1, dw2);
}

bool AIHelper::isFriend(ATTRIBUTES *pA1, ATTRIBUTES *pA2) const
{
    return GetRelationSafe(pA1, pA2) == RELATION_FRIEND;
}

bool AIHelper::isEnemy(ATTRIBUTES *pA1, ATTRIBUTES *pA2) const
{
    return GetRelationSafe(pA1, pA2) == RELATION_ENEMY;
}

bool AIHelper::isNeutral(ATTRIBUTES *pA1, ATTRIBUTES *pA2) const
{
    return GetRelationSafe(pA1, pA2) == RELATION_NEUTRAL;
}

VAI_INNEROBJ *AIHelper::FindAIInnerObj(ATTRIBUTES *pACharacter)
{
    VAI_INNEROBJ *pObj = nullptr;
    if (AIFort::pAIFort)
        pObj = AIFort::pAIFort->FindFort(pACharacter);
    if (!pObj)
        pObj = AIShip::FindShip(pACharacter);
    return pObj;
}

void AIHelper::Print(float x, float y, float fScale, const char *pFormat, ...)
{
    char cBuffer[2048];

    va_list args;
    va_start(args, pFormat);
    vsnprintf(cBuffer, sizeof(cBuffer), pFormat, args);
    va_end(args);

    pRS->ExtPrint(FONT_DEFAULT, 0xFFFFFFFF, 0x00000000, PR_ALIGN_CENTER, false, fScale, 0, 0, static_cast<int32_t>(x),
                  static_cast<int32_t>(y), cBuffer);
}

void AIHelper::Print3D(CVECTOR vPos, float dy, float fScale, const char *pFormat, ...)
{
    CMatrix mtx, view, prj;
    char Buff_4k[2048];
    storm_render::Viewport vp;
    MTX_PRJ_VECTOR vrt;

    pRS->GetTransform(storm_render::TransformView, view);
    pRS->GetTransform(storm_render::TransformProjection, prj);
    mtx.EqMultiply(view, prj);
    view.Transposition();

    pRS->GetViewport(&vp);
    auto fWidth = vp.Width * 0.5f;
    auto fHeight = vp.Height * 0.5f;

    mtx.Projection(&vPos, &vrt, 1, fWidth, fHeight, sizeof(CVECTOR), sizeof(MTX_PRJ_VECTOR));
    vPos = CVECTOR(vrt.x, vrt.y, vrt.z);

    va_list args;
    va_start(args, pFormat);
    vsnprintf(Buff_4k, sizeof(Buff_4k), pFormat, args);
    va_end(args);

    pRS->ExtPrint(FONT_DEFAULT, 0xFFFFFFFF, 0x00000000, PR_ALIGN_CENTER, false, fScale, 0, 0, static_cast<int32_t>(vPos.x),
                  static_cast<int32_t>(vPos.y + dy), Buff_4k);
}

void AIHelper::Save(CSaveLoad *pSL)
{
    pSL->SaveFloat(fGravity);
    pSL->SaveDword(dwRelationSize);
    pSL->SaveBuffer((const char *)pRelations, dwRelationSize * dwRelationSize * sizeof(uint32_t));

    pSL->SaveAPointer("seacameras", pASeaCameras);

    pSL->SaveDword(aCharacters.size());
    for (auto &aCharacter : aCharacters)
        pSL->SaveAPointer("character", aCharacter);

    pSL->SaveDword(aMainCharacters.size());
    for (auto &aMainCharacter : aMainCharacters)
        pSL->SaveAPointer("character", aMainCharacter);
}

void AIHelper::Load(CSaveLoad *pSL)
{
    fGravity = pSL->LoadFloat();
    dwRelationSize = pSL->LoadDword();
    pSL->LoadBuffer((char **)&pRelations);

    pASeaCameras = pSL->LoadAPointer("seacameras");

    auto dwNum = pSL->LoadDword();
    playerCharacter = nullptr;
    for (uint32_t i = 0; i < dwNum; i++) {
        auto *character = pSL->LoadAPointer("character");
        aCharacters.push_back(character);
        if (character && character->GetAttributeAsDword("MainCharacter", 0)) playerCharacter = character;
    }

    dwNum = pSL->LoadDword();
    for (uint32_t i = 0; i < dwNum; i++)
        aMainCharacters.push_back(pSL->LoadAPointer("character"));
}
