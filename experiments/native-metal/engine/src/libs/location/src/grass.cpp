//============================================================================================
//    Spirenkov Maxim aka Sp-Max Shaman, 2001
//--------------------------------------------------------------------------------------------
//
//--------------------------------------------------------------------------------------------
//    Grass
//--------------------------------------------------------------------------------------------
//
//============================================================================================

#include "grass.h"

#include "core.h"

#include "character.h"
#include "entity.h"
#include "island_base.h"
#include "metal_producer_depth_bridge.h"
#ifdef STORM_METAL_GRASS_BRIDGE
#include "model.h"
#include "island_forest.hpp"
#endif

#ifdef STORM_METAL_GRASS_BRIDGE
// `instances` and `shaderConstants` are borrowed only for this synchronous call;
// the backend must copy them into its frame-owned native buffers before return.
extern "C" bool StormMetalDrawGrass(void *device, const void *instances, size_t instanceCount,
                                      size_t instanceStride, const float *shaderConstants,
                                      size_t shaderConstantCount, bool lit, float dataScale,
                                      float maxWidth, float maxHeight, bool alphaTestEnable,
                                      unsigned alphaRef, bool alphaBlendEnable, unsigned srcBlend,
                                      unsigned dstBlend);
#endif
// ============================================================================================

#define GRASS_BLK_LOD 0.8f   // Degree at kLod - the less, the closer LODs switch
#define GRASS_MAX_DIST 50.0f // Maximum visibility distance
#define GRASS_MIN_DIST 10.0f // Minimum Lod Switching Distance
#define GRASS_MAX_W 1.0f     // Greatest width
#define GRASS_MAX_H 0.2f     // Highest height
#define GRASS_VEIW ((int32_t)(m_fMaxVisibleDist / GRASS_BLK_DST / GRASS_BLK_DST + 0.5f) + 1) // Visibility range in blocks
#define GRASS_FRM_W 4 // Number of frames in width M = 2^N
#define GRASS_FRM_H 4 // Number of frames in height M = 2^N
#define GRASS_TEX_W (1.0f / GRASS_FRM_W)
#define GRASS_TEX_H (1.0f / GRASS_FRM_H)
#define GRASS_TEX_DELTA (1.0f / 256.0f)
#define GRASS_MAX_POINTS 8192

#define GRASS_DEFTEXTURE "Grass\\grass.tga"

#ifdef STORM_METAL_GRASS_BRIDGE
struct IslandForestState
{
    using Instance=storm_island_forest::Instance;
    VDX9RENDER *renderer;
    entid_t modelId=0;
    storm_island_forest::Placement placement;
    std::array<std::array<storm_island_forest::Mesh,storm_island_forest::LodCount>,storm_island_forest::VariantCount> meshes;
    std::array<std::array<std::vector<Instance>,storm_island_forest::LodCount>,storm_island_forest::VariantCount> visible;
    unsigned node=0,object=0,triangle=0,meshCursor=0;
    std::vector<ISLAND_BASE::WorldSurface> surfaces;
    CMatrix primaryAuthored;
    unsigned surface=0;
    uint32_t identity=2166136261u;
    bool extracted=false;
    float seconds=0, revealAge=-1.f;
    int bark=-1,leaf=-1;
    struct Visible { float distance; unsigned index; };
    std::vector<Visible> candidates;
    IslandForestState(VDX9RENDER *rs,const char *path):renderer(rs) {
        for(const unsigned char *p=reinterpret_cast<const unsigned char*>(path);*p;++p){identity^=uint32_t(std::tolower(*p));identity*=16777619u;}
    }
    ~IslandForestState(){if(bark>=0)renderer->TextureRelease(bark);if(leaf>=0)renderer->TextureRelease(leaf);}
    // Only value data is retained. Every native entity/node is resolved again
    // on the consuming frame; no asynchronous model/renderer access exists.
    void prepare() {
        using namespace storm_island_forest;
        unsigned budget=4096;
        while(!extracted&&budget) {
            if(surface>=surfaces.size()){extracted=true;placement.seal(identity);break;}
            auto*receiver=dynamic_cast<MODEL*>(core.GetEntityPointer(surfaces[surface].model));
            NODE *part=receiver ? receiver->GetNode(int(node)) : nullptr;
            if(!part){++surface;node=object=triangle=0;continue;}
            if(!part->geo){++node;object=triangle=0;continue;}
            GEOS::INFO info{};part->geo->GetInfo(info);
            if(object>=unsigned(info.nobjects)){++node;object=triangle=0;continue;}
            GEOS::OBJECT ob{};part->geo->GetObj(int(object),ob);
            if(!(ob.flags&GEOS::VISIBLE)||ob.ntriangles<=0){++object;triangle=0;continue;}
            const unsigned format=renderer->GetVertexBufferFVF(ob.vertex_buff);
            const unsigned uv=(format&storm_render::vertexFormat::texCountMask)>>storm_render::vertexFormat::texCountShift;
            const unsigned stride=12u+((format&storm_render::vertexFormat::normal)?12u:0u)+((format&storm_render::vertexFormat::diffuse)?4u:0u)+((format&storm_render::vertexFormat::specular)?4u:0u)+uv*8u;
            if((format&storm_render::vertexFormat::positionMask)!=storm_render::vertexFormat::xyz||!(format&storm_render::vertexFormat::normal)||uv>4){++object;triangle=0;continue;}
            GEOS::MATERIAL material{};part->geo->GetMaterial(ob.material,material);std::string texture;
            for(int i=0;i<info.ntextures;i++)if(part->geo->GetTexture(i)==material.texture[0]){texture=part->geo->GetTextureName(i);break;}
            const bool primary=surfaces[surface].model==modelId;
            const float suitability=settlementMaterial(texture)?-1.f:(primary&&(ob.flags&GEOS::COLLISION_ENABLE)?groundSuitability(texture):0.f);const bool terrain=primary&&terrainMaterial(texture);
            CMatrix nodeAuthored=part->loc_mtx;
            for(auto*parent=part->parent;parent;parent=parent->parent)nodeAuthored=nodeAuthored*parent->loc_mtx;
            nodeAuthored=nodeAuthored*surfaces[surface].authored;
            const int ib=part->geo->GetIndexBuffer();
            auto*indices=static_cast<const uint16_t*>(renderer->LockIndexBuffer(ib));
            auto*vertices=static_cast<const uint8_t*>(renderer->LockVertexBuffer(ob.vertex_buff));
            if(!indices||!vertices){if(indices)renderer->UnLockIndexBuffer(ib);if(vertices)renderer->UnLockVertexBuffer(ob.vertex_buff);return;}
            const size_t vertexBytes=size_t(renderer->GetVertexBufferSize(ob.vertex_buff));
            const unsigned count=std::min(budget,unsigned(ob.ntriangles)-triangle);
            for(unsigned n=0;n<count;n++){
                Triangle face{};face.suitability=suitability;face.terrain=terrain;bool valid=true;float authoredY=0;
                for(unsigned j=0;j<3;j++){
                    const size_t index=size_t(indices[(size_t(ob.striangle)+triangle+n)*3+j])+ob.start_vertex;
                    if(index*stride+24>vertexBytes){valid=false;break;}
                    CVECTOR p,normal;std::memcpy(&p,vertices+index*stride,12);std::memcpy(&normal,vertices+index*stride+12,12);
                    CVECTOR local,localNormal;primaryAuthored.MulToInv(nodeAuthored*p,local);
                    primaryAuthored.MulToInvNorm(nodeAuthored*normal-nodeAuthored.Pos(),localNormal);
                    face.p[j]={local.x,local.y,local.z};authoredY+=localNormal.y;
                    valid&=std::isfinite(local.x)&&std::isfinite(local.y)&&std::isfinite(local.z);
                }
                if(valid){CVECTOR a(face.p[0][0],face.p[0][1],face.p[0][2]),b(face.p[1][0],face.p[1][1],face.p[1][2]),c(face.p[2][0],face.p[2][1],face.p[2][2]);const CVECTOR normal=(b-a)^(c-a);const float length=sqrtf(~normal);face.normalY=authoredY>0&&length>1.e-6f?fabsf(normal.y)/length:0.f;placement.add(face);}
            }
            renderer->UnLockVertexBuffer(ob.vertex_buff);renderer->UnLockIndexBuffer(ib);triangle+=count;budget-=count;
            if(triangle>=unsigned(ob.ntriangles)){++object;triangle=0;}
        }
        if(extracted&&!placement.ready())placement.advance(16384);
        // At most one small mesh variant is generated per frame.
        if(meshCursor<VariantCount*LodCount){const unsigned v=meshCursor/LodCount,l=meshCursor%LodCount;meshes[v][l]=makeMesh(v,l);++meshCursor;}
    }
    void render(ISLAND_BASE &island,uint32_t delta,float windX,float windZ,float force) {
        using namespace storm_island_forest;
        const entid_t current=island.GetModelEID();if(!current)return;
        auto*model=dynamic_cast<MODEL*>(core.GetEntityPointer(current));if(!model)return;
        auto frameSurfaces=island.GetWorldSurfaces();
        const auto primary=std::find_if(frameSurfaces.begin(),frameSurfaces.end(),[&](const auto&s){return s.model==current;});if(primary==frameSurfaces.end())return;
        if(modelId&&modelId!=current){placement=Placement{};node=object=triangle=surface=0;surfaces.clear();extracted=false;revealAge=-1.f;}
        if(surfaces.empty()){surfaces=frameSurfaces;primaryAuthored=primary->authored;}modelId=current;seconds+=float(delta)*.001f;
        prepare();if(!placement.ready()||meshCursor<VariantCount*LodCount)return;
        if(bark<0)bark=renderer->TextureCreate("WoodBark1.tga");if(leaf<0)leaf=renderer->TextureCreate("leafPalms.tga");if(bark<0||leaf<0)return;
        // Budgeted extraction can finish while the region is already in
        // view. Do not turn on the entire canopy on that single frame.
        // A first time-frozen redraw presents the already prepared stand.
        if(revealAge<0.f)revealAge=delta?0.f:1.2f;
        else revealAge=std::min(1.2f,revealAge+std::min(float(delta)*.001f,.1f));
        CVECTOR camera,angles;float perspective;renderer->GetCamera(camera,angles,perspective);PLANE*planes=renderer->GetPlanes();
        candidates.clear();
        const bool checkWorldCuts = island.HasWorldCuts();
        for(unsigned i=0;i<placement.roots.size();i++){
            const auto&r=placement.roots[i];CVECTOR world=model->mtx*CVECTOR(r.root[0],r.root[1],r.root[2]);
            const float dx=world.x-camera.x,dz=world.z-camera.z,distance=sqrtf(dx*dx+dz*dz);if(distance>VisibleRange+r.scale)continue;
            bool visible=true;for(unsigned j=0;j<4;j++)if(world.x*planes[j].Nx+(world.y+r.scale*.5f)*planes[j].Ny+world.z*planes[j].Nz<planes[j].D-r.scale){visible=false;break;}
            if(!visible)continue;
            if(checkWorldCuts){
                const CVECTOR support=primary->authored*CVECTOR(r.root[0],r.root[1],r.root[2]);
                if(!island.IsWorldPositionRetained(current,support))continue;
            }
            candidates.push_back({distance,i});
        }
        auto nearer=[](const Visible&a,const Visible&b){return a.distance<b.distance||(a.distance==b.distance&&a.index<b.index);};
        if(candidates.size()>MaximumVisible){std::nth_element(candidates.begin(),candidates.begin()+MaximumVisible,candidates.end(),nearer);candidates.resize(MaximumVisible);}
        std::sort(candidates.begin(),candidates.end(),nearer);
        for(auto&variant:visible)for(auto&group:variant)group.clear();
        for(const auto&c:candidates){
            const auto&r=placement.roots[c.index];
            const auto seed=hash(identity^c.index);
            // Fade against the actual draw budget too. Otherwise the
            // (N+1)th tree pops when the frustum crosses a dense grove.
            const float edge=candidates.size()==MaximumVisible ?
                std::min(VisibleRange,candidates.back().distance) : VisibleRange;
            float presence=1.f-smooth(edge*.75f,std::max(edge,1.f),c.distance);
            if(revealAge<1.2f){
                const float start=.55f*float(seed>>24)/255.f;
                presence*=smooth(start,start+.65f,revealAge);
            }
            // Resolve the cold start and outer thinning per root, not per
            // screen pixel. An admitted tree owns only its actual leaf mask.
            const float threshold=(float(seed&65535u)+.5f)/65536.f;
            if(presence<=threshold)continue;
            const float nearEnd=NearRange*(.85f+.30f*float((seed>>16)&255u)/255.f);
            const unsigned variant=seed%VariantCount,lod=c.distance<nearEnd?0u:1u;
            visible[variant][lod].push_back(r);
        }
        const float wind[]={windX,windZ,force};
        for(unsigned v=0;v<VariantCount;v++)for(unsigned l=0;l<LodCount;l++){
            const auto&instances=visible[v][l];if(instances.empty())continue;
            renderer->TextureSet(0,bark);if(!StormMetalDrawIslandForest(renderer->GetNativeDevice(),meshes[v][l].branches.data(),meshes[v][l].branches.size(),instances.data(),instances.size(),model->mtx,seconds,wind))throw std::runtime_error("Metal island branch batch rejected");
            renderer->TextureSet(0,leaf);if(!StormMetalDrawIslandForest(renderer->GetNativeDevice(),meshes[v][l].leaves.data(),meshes[v][l].leaves.size(),instances.data(),instances.size(),model->mtx,seconds,wind))throw std::runtime_error("Metal island leaf batch rejected");
        }
    }
};
#endif

namespace
{
// Fade only the authored blades in the outer block-width band. This keeps the
// original .grs biome mask (including roads, water and buildings) authoritative
// while preventing a whole minimap block from appearing or disappearing at once.
float GrassVisibilityAlpha(float distance, float maximumDistance, float blockWorldSize)
{
    if (maximumDistance <= 0.0f || distance >= maximumDistance)
        return 0.0f;
    const float fadeWidth = std::max(blockWorldSize * 1.41421356f, maximumDistance * 0.125f);
    const float fadeStart = std::max(0.0f, maximumDistance - fadeWidth);
    if (distance <= fadeStart || maximumDistance <= fadeStart)
        return 1.0f;
    const float t = (maximumDistance - distance) / (maximumDistance - fadeStart);
    return t * t * (3.0f - 2.0f * t);
}
} // namespace

// ============================================================================================
// Construction, destruction
// ============================================================================================

Grass::Grass()
{
    miniMap = nullptr;
    block = nullptr;
    numElements = 0;
    texture = -1;
    phase[0] = 0.1f;
    phase[1] = 0.51f;
    phase[2] = 0.01f;
    phase[3] = -0.2f;
    phase[4] = 0.03f;
    phase[5] = 0.04f;
    phase[6] = 0.08f;

    lodSelect = GRASS_BLK_LOD;
    winForce = 0.3f;
    winDir = !CVECTOR(0.0f, 0.0f, 1.0f);

    strcpy_s(textureName, GRASS_DEFTEXTURE);

    vb = ib = -1;
    vbuffer = nullptr;

    quality = rq_full;
    windAng = 0.0f;
    initForce = 0;

    m_fDataScale = 1.0f;
    m_fMaxWidth = GRASS_MAX_W;
    m_fMaxHeight = GRASS_MAX_H;
    m_fMinVisibleDist = GRASS_MIN_DIST;
    m_fMaxVisibleDist = GRASS_MAX_DIST;
    m_fMinGrassLod = 0.f;
    m_fFrameVisibleDist = m_fMaxVisibleDist;
}

Grass::~Grass()
{
    delete miniMap;
    delete block;
    if (rs)
    {
        if (texture >= 0)
            rs->TextureRelease(texture);
        if (vb >= 0)
        {
            if (vbuffer)
                rs->UnLockVertexBuffer(vb);
            vbuffer = nullptr;
            rs->ReleaseVertexBuffer(vb);
        }
        if (ib >= 0)
            rs->ReleaseIndexBuffer(ib);
    }
}

// Initialization
bool Grass::Init()
{
    // Layers
    // core.LayerCreate("execute", true, false);
    core.SetLayerType(EXECUTE, layer_type_t::execute);
    core.AddToLayer(EXECUTE, GetId(), 1000);
    // core.LayerCreate("realize", true, false);
    core.SetLayerType(REALIZE, layer_type_t::realize);
    core.AddToLayer(REALIZE, GetId(), 1000);

    // boal shader selection -->
    isGrassLightsOn = 1;
    if (auto *param = core.Event("GOpt_isGrassLightsOn"))
    {
        param->Get(isGrassLightsOn);
    }
    // boal shader select <--

    // DX9 render
    rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    if (!rs)
        throw std::runtime_error("No service: dx9render");
    // Vertex declaration
    CreateVertexDeclaration();
    // Buffer for dynamic data
#ifndef STORM_METAL_GRASS_BRIDGE
    vb = rs->CreateVertexBuffer(0, GRASS_MAX_POINTS * 4 * sizeof(Vertex), storm_render::usage::dynamic);
    if (vb < 0)
        return false;
    // Vertex Addressing Indexes
    ib = rs->CreateIndexBuffer(GRASS_MAX_POINTS * 6 * sizeof(uint16_t));
    if (ib < 0)
        return false;
    auto *index = static_cast<uint16_t *>(rs->LockIndexBuffer(ib));
    if (!index)
        return false;
    for (int32_t i = 0, point = 0; i < GRASS_MAX_POINTS; i++, index += 6, point += 4)
    {
        index[0] = static_cast<uint16_t>(point + 0);
        index[1] = static_cast<uint16_t>(point + 1);
        index[2] = static_cast<uint16_t>(point + 2);
        index[3] = static_cast<uint16_t>(point + 2);
        index[4] = static_cast<uint16_t>(point + 1);
        index[5] = static_cast<uint16_t>(point + 3);
    }
    rs->UnLockIndexBuffer(ib);
#else
    metalInstances.reserve(GRASS_MAX_POINTS);
#endif

    // Constants
    static const auto pi2 = 2.0f * 3.141592653f;
#ifdef _WIN32 // Effects
    for (size_t i = 0; i < 16; i++)
    {
        // Angle table
        aAngles[i] = {sinf(i * pi2 / 16.0f), cosf(i * pi2 / 16.0f), 0.0f};

        // Uv table
        aUV[i] = {static_cast<float>(i & 3) * (1.0f / 4.0f), static_cast<float>((i >> 2) & 3) * (1.0f / 4.0f)};
    }
#else
    for (size_t i = 0; i < 16; i++)
    {
        // Angle table
        consts[i].x = sinf(i * pi2 / 16.0f);
        consts[i].y = cosf(i * pi2 / 16.0f);
        consts[i].z = 0.0f;
        consts[i].w = 1.0f;

        // Uv table
        consts[i + 16].x = (i & 3) * (1.0f / 4.0f);
        consts[i + 16].y = ((i >> 2) & 3) * (1.0f / 4.0f);
        consts[i + 16].z = 0.0f;
        consts[i + 16].w = 1.0f;
    }
    consts[36].w = 0.0f;
    consts[39] = VSConstant(0.9f, 1.0f, 0.245f, -0.245f);
    consts[40] = VSConstant(15.0f, -0.5f, 1.0f, 0.8f);
    consts[41] = VSConstant(0.3f * m_fMaxWidth, 0.4f * m_fMaxHeight, 0.7f * m_fMaxWidth, 0.6f * m_fMaxHeight);
#endif

    return true;
}

// Load data for grass from prepared file
bool Grass::LoadData(const char *patchName)
{
#ifdef STORM_METAL_GRASS_BRIDGE
    islandForest.reset();
    if(storm_island_forest::islandForestConsumer(patchName,textureName)){
        islandForest=std::make_unique<IslandForestState>(rs,patchName);
        return true; // Island terrain now owns placement; .grs is only the consumer identity.
    }
#endif
    // Grass texture
    texture = rs->TextureCreate(textureName);
    // Delete old
    delete miniMap;
    miniMap = nullptr;
    delete block;
    block = nullptr;
    // Load the data file
    uint8_t *load = nullptr;
    uint32_t size = 0;
    if (!fio->LoadFile(patchName, (char **)&load, &size))
        return false;
    try
    {
        // Check the data
        if (size < sizeof(GRSHeader))
            throw std::runtime_error("invalide file size");
        auto &hdr = *(GRSHeader *)load;
        if (hdr.id != GRASS_ID)
            throw std::runtime_error("invalide file id");
        if (hdr.ver != GRASS_VER)
            throw std::runtime_error("invalide file version");
        const auto minisize = hdr.miniX * hdr.miniZ;
        const auto elements = hdr.numElements;
        if (size != sizeof(GRSHeader) + minisize * sizeof(GRSMiniMapElement) + elements * sizeof(GRSMapElement))
            throw std::runtime_error("incorrect file data -> file size");
        if (hdr.miniX <= 0 || hdr.miniX > 100000 || hdr.miniZ <= 0 || hdr.miniZ > 100000)
            throw std::runtime_error("incorrect file data -> miniX, miniZ");
        // Create a minimap
        miniMap = new GRSMiniMapElement[minisize];
        memcpy(miniMap, load + sizeof(GRSHeader), minisize * sizeof(GRSMiniMapElement));
        miniX = hdr.miniX;
        miniZ = hdr.miniZ;
        // Last check
        for (int32_t i = 0, pnt = 0; i < minisize; i++)
        {
            if (pnt != miniMap[i].start)
                throw std::runtime_error("incorrect file data -> minimap");
            pnt += miniMap[i].num[0];
        }
        // Create blocks
        uint8_t translate[16];
        for (int32_t i = 0; i < 16; i++)
        {
            translate[i] = static_cast<uint8_t>((i * 255) / 15);
        }
        block = new GRSMapElementEx[elements];
        auto *const src = (GRSMapElement *)(load + sizeof(GRSHeader) + minisize * sizeof(GRSMiniMapElement));
        for (int32_t i = 0; i < elements; i++)
        {
            auto &sb = src[i];
            GRSMapElementEx &b = block[i];
            b.x = sb.x * GRASS_STEP;
            b.y = sb.y;
            b.z = sb.z * GRASS_STEP;
            b.frame = translate[sb.frame];
            b.h = translate[sb.h];
            b.w = translate[sb.w];
            b.ang = translate[sb.ang];
        }
        startX = hdr.startX;
        startZ = hdr.startZ;
        numElements = elements;

        cachedMiniMap.clear();
        cachedMiniMap.reserve(miniX * miniZ);

        // Correcting the position of the blades of grass from local to world
        for (int32_t z = 0; z < miniZ; z++)
        {
            GRSMiniMapElement *line = &miniMap[z * miniX];
            const float cz = startZ + z * GRASS_BLK_DST;
            for (int32_t x = 0; x < miniX; x++)
            {
                const float cx = startX + x * GRASS_BLK_DST;
                GRSMapElementEx *el = block + line[x].start;
                const int32_t count = line[x].num[0];
                for (int32_t i = 0; i < count; i++)
                {
                    el[i].x += cx;
                    el[i].z += cz;
                }
            }

            // cache non-empty blocks
            for (int32_t x = 0; x < miniX; x++)
            {
                if (miniMap[z * miniX + x].num[0] != 0)
                {
                    cachedMiniMap.emplace_back(x, z);
                }
            }
        }
    }
    catch (const std::exception &e)
    {
        core.Trace("Grass: incorrect grs file %s (%s)", patchName, e.what());
        delete miniMap;
        miniMap = nullptr;
        delete block;
        block = nullptr;
    }
    delete load;
    return true;
}

// Set texture
void Grass::SetTexture(const char *texName)
{
    if (!texName || !texName[0] || strlen(texName) > 63)
    {
        strcpy_s(textureName, GRASS_DEFTEXTURE);
    }
    else
    {
        strcpy_s(textureName, texName);
    }
}

// Work
void Grass::Execute(uint32_t delta_time)
{
    if (initForce < 20)
    {
        initForce++;
    }

    VDATA *param = core.Event("GOpt_GetGrassQuality");
    int32_t res = rq_full;
    if (param && param->Get(res))
    {
        if (res < rq_full)
            res = rq_full;
        if (res > rq_off)
            res = rq_off;
        quality = static_cast<RenderQuality>(res);
    }
    else
    {
        quality = rq_full;
    }
    if (quality == rq_off)
        return;
    // Wind parameters
    param = core.Event("EWhr_GetWindAngle");
    if (param)
    {
        float ang;
        if (!param->Get(ang))
            ang = 0.0f;
        if (initForce < 20)
        {
            windAng = ang;
        }
        else
        {
            float k = delta_time * 0.001f * 0.001f;
            if (k > 1.0f)
                k = 1.0f;
            windAng += (ang - windAng) * k;
        }
        winDir.x = sinf(ang);
        winDir.z = cosf(ang);
    }
    param = core.Event("EWhr_GetWindSpeed");
    if (param)
    {
        float spd;
        if (!param->Get(spd))
            spd = 0.0f;
        if (spd < 0.0f)
            spd = 0.0f;
        if (spd > 30.0f)
            spd = 30.0f;
        const float wf = powf(spd * (1.0f / 30.0f), 0.5f);
        if (initForce < 20)
        {
            initForce++;
            winForce = wf;
        }
        else
        {
            float k = delta_time * 0.001f * 0.001f;
            if (k > 1.0f)
                k = 1.0f;
            winForce += (wf - winForce) * k;
        }
        if (winForce < 0.0f)
            winForce = 0.0f;
        if (winForce > 1.0f)
            winForce = 1.0f;
    }
    // Phases
    float dltTime = delta_time * 0.001f;
    if (dltTime > 0.05f)
        dltTime = 0.05f;
    phase[0] += dltTime * (0.3f + powf(winForce, 10.0f) * 0.0f);
    phase[1] += dltTime * 0.21f;
    phase[2] += dltTime * 0.01f;
    phase[3] += winDir.x * dltTime * (0.52f + powf(winForce, 3.0f) * 0.0f);
    phase[4] += winDir.z * dltTime * (0.55f + powf(winForce, 2.5f) * 0.0f);
    phase[5] += dltTime * 0.019f;
    phase[6] += dltTime * 0.057f;
    const float pi2 = 2.0f * 3.141592653f;
    for (int32_t i = 0; i < sizeof(phase) / sizeof(phase[0]); i++)
        if (phase[i] > pi2 * 256.0f)
            phase[i] -= pi2 * 256.0f;
    // Coefficients for calculating deviations
    cosPh1 = 0.4f + 0.15f * cosf(phase[1]);
    sinPh2 = 0.51f + 0.09f * sinf(phase[2]);
    sinPh5 = 0.1f * sinf(phase[5]);
    sinPh6 = 0.01f * sinf(phase[6]);
    winPow = 5.0f - powf(winForce, 4.0f) * 4.5f;
    winF10 = powf(winForce, 10.0f) * 0.5f;
    kAmpWF = powf(winForce, 2.0f) * 0.8f;
    kDirWF = 0.8f * (1.0f - powf(winForce, 10.0f) * 0.999f);
    kLitWF = 0.7f * (1.0f - powf(winForce, 4.0f) * 0.7f);
}

void Grass::Realize(uint32_t delta_time)
{
#ifdef _WIN32 // Effects
    if (quality == rq_off || fx_ == nullptr)
        return;
#else
    if (quality == rq_off)
        return;
#endif

#ifdef STORM_METAL_GRASS_BRIDGE
    if(islandForest){
        auto*island=dynamic_cast<ISLAND_BASE*>(core.GetEntityPointer(regionIsland ? regionIsland : core.GetEntityId("ISLAND")));
        if(island){
            CVECTOR camera, angles; float perspective;rs->GetCamera(camera,angles,perspective);
            if (!island->IsWithinRange(camera, storm_island_forest::VisibleRange)) return;
            uint32_t density;rs->GetRenderState(storm_render::RenderFogDensity,&density);
            auto*attributes=island->AttributesPointer;
            if(attributes && !core.GetEntityId("Weather"))
                rs->SetRenderState(storm_render::RenderFogDensity,F2DW(attributes->GetAttributeAsFloat("FogDensity",0.f)));
            islandForest->render(*island,delta_time,winDir.x,winDir.z,winForce);
            rs->SetRenderState(storm_render::RenderFogDensity,density);
        }
        return;
    }
#endif
    rs->SetTransform(storm_render::TransformWorld, CMatrix());
    // Remove textures
    rs->TextureSet(0, -1);
    rs->TextureSet(1, -1);
    // States
    rs->SetRenderState(storm_render::RenderDepthTest, storm_render::DepthEnabled);
    rs->SetRenderState(storm_render::RenderDepthWrite, FALSE);
    rs->SetRenderState(storm_render::RenderAlphaTest, FALSE);
    rs->SetRenderState(storm_render::RenderBlend, TRUE);
    rs->SetRenderState(storm_render::RenderSourceBlend, storm_render::BlendSourceAlpha);
    rs->SetRenderState(storm_render::RenderDestinationBlend, storm_render::BlendInverseSourceAlpha);
    // Fog
    uint32_t dwOldFogDensity;
    rs->GetRenderState(storm_render::RenderFogDensity, &dwOldFogDensity);
    entid_t eidIsland = regionIsland ? regionIsland : core.GetEntityId("ISLAND");
    auto *island = dynamic_cast<ISLAND_BASE *>(core.GetEntityPointer(eidIsland));
    // Sea islands use the same authored .grs distribution as nearby shores.
    // The historical 1000-unit range hid it before an island filled the sea
    // view. Extend only the compact GPU-instanced sea consumer; locations keep
    // their authored near range and density.
    constexpr float kSeaIslandVegetationDistance = 1500.0f;
    m_fFrameVisibleDist = eidIsland ? std::max(m_fMaxVisibleDist, kSeaIslandVegetationDistance) : m_fMaxVisibleDist;
    if (eidIsland
#ifdef STORM_METAL_GRASS_BRIDGE
        && !(core.GetEntityId("SEA_CAMERAS") && core.GetEntityId("Weather"))
#endif
       )
    {
        ATTRIBUTES *pA = core.Entity_GetAttributePointer(eidIsland);
        if (pA)
            rs->SetRenderState(storm_render::RenderFogDensity, F2DW(pA->GetAttributeAsFloat("FogDensity", 0.0f)));
    }
    // Set up the stages
    uint32_t cop, carg1, cop1, aop, aarg1;
    rs->GetTextureStageState(0, storm_render::StageColorOp, &cop);
    rs->GetTextureStageState(1, storm_render::StageColorOp, &cop1);
    rs->GetTextureStageState(0, storm_render::StageColorArg1, &carg1);
    rs->GetTextureStageState(0, storm_render::StageAlphaOp, &aop);
    rs->GetTextureStageState(0, storm_render::StageAlphaArg1, &aarg1);

    rs->SetTextureStageState(0, storm_render::StageColorOp, storm_render::TextureOpSelectArg1);
    rs->SetTextureStageState(0, storm_render::StageColorArg1, storm_render::textureArg::diffuse);
    rs->SetTextureStageState(1, storm_render::StageColorOp, storm_render::TextureOpDisable);
    rs->SetTextureStageState(0, storm_render::StageAlphaOp, storm_render::TextureOpSelectArg1);
    rs->SetTextureStageState(0, storm_render::StageAlphaArg1, storm_render::textureArg::diffuse);

    struct SphVertex
    {
        CVECTOR v;
        uint32_t c;
    };

    SphVertex lineVertex[2];
    lineVertex[0].c = 0xff009f00;
    lineVertex[1].c = 0xff00ffff;

    // Restore the stages
    rs->SetTextureStageState(0, storm_render::StageColorOp, cop);
    rs->SetTextureStageState(0, storm_render::StageColorArg1, carg1);
    rs->SetTextureStageState(1, storm_render::StageColorOp, cop1);
    rs->SetTextureStageState(0, storm_render::StageAlphaOp, aop);
    rs->SetTextureStageState(0, storm_render::StageAlphaArg1, aarg1);
    // restore the states
    rs->SetRenderState(storm_render::RenderAlphaTest, TRUE);
    rs->SetRenderState(storm_render::RenderDepthWrite, TRUE);
    rs->SetRenderState(storm_render::RenderDepthTest, TRUE);

    // if(core.Controls->GetDebugAsyncKeyState('H') < 0) return;

    // If there is no map, then there is no drawing
    if (!block)
        return;
    // Light source parameters
    BOOL isLight = FALSE;
    rs->GetLightEnable(0, &isLight);
    storm_render::Light light;
    if (isLight && rs->GetLight(0, &light))
    {
        // Installed source
        // Direction
        lDir.x = light.Direction.x;
        lDir.y = 0.0f;
        lDir.z = light.Direction.z;
        float len = ~lDir;
        if (len > 0.0f)
            lDir *= 1.0f / sqrtf(len);
        else
            lDir = !CVECTOR(0.9f, 0.0f, 0.5f);
        // Direction color
        lColor.z = light.Diffuse.r;
        lColor.y = light.Diffuse.g;
        lColor.x = light.Diffuse.b;
        if (lColor.x < 0.0f)
            lColor.x = 0.0f;
        if (lColor.x > 1.0f)
            lColor.x = 1.0f;
        if (lColor.y < 0.0f)
            lColor.y = 0.0f;
        if (lColor.y > 1.0f)
            lColor.y = 1.0f;
        if (lColor.z < 0.0f)
            lColor.z = 0.0f;
        if (lColor.z > 1.0f)
            lColor.z = 1.0f;
        lColor.x = powf(lColor.x, 0.2f);
        lColor.y = powf(lColor.y, 0.2f);
        lColor.z = powf(lColor.z, 0.2f);
        // Diffused light
        uint32_t aclr;
        if (rs->GetRenderState(storm_render::RenderAmbient, &aclr) != storm_render::result::ok)
            aclr = 0xffffffff;
        aColor.z = static_cast<uint8_t>(aclr >> 16) * 1.0f / 255.0f;
        aColor.y = static_cast<uint8_t>(aclr >> 8) * 1.0f / 255.0f;
        aColor.x = static_cast<uint8_t>(aclr >> 0) * 1.0f / 255.0f;
        if (aColor.x > 1.0f)
            aColor.x = 1.0f;
        if (aColor.y > 1.0f)
            aColor.y = 1.0f;
        if (aColor.z > 1.0f)
            aColor.z = 1.0f;
        float y = aColor.z * 0.299f + aColor.y * 0.587f + aColor.x * 0.114f;
        aColor = y * 0.7f + aColor * 0.3f;
        aColor *= 0.8f;
    }
    else
    {
        // Default source
        // Diffused light
        uint32_t aclr;
        if (rs->GetRenderState(storm_render::RenderAmbient, &aclr) != storm_render::result::ok)
            aclr = 0xffffffff;
        aColor.z = static_cast<uint8_t>(aclr >> 16) * 1.0f / 255.0f;
        aColor.y = static_cast<uint8_t>(aclr >> 8) * 1.0f / 255.0f;
        aColor.x = static_cast<uint8_t>(aclr >> 0) * 1.0f / 255.0f;
        if (aColor.x > 1.0f)
            aColor.x = 1.0f;
        if (aColor.y > 1.0f)
            aColor.y = 1.0f;
        if (aColor.z > 1.0f)
            aColor.z = 1.0f;
        // Direction
        lDir = !CVECTOR(0.9f, 0.0f, 0.5f);
        // Direction color
        lColor = 0.3f;
    }

    // recalculate the parameters of the angles
    for (int32_t i = 0; i < 16; i++)
    {
#ifdef _WIN32 // Effects
        aAngles[i].z = fabsf(-aAngles[i].y * lDir.x + aAngles[i].x * lDir.z);
        if (aAngles[i].z < 0.0f)
            aAngles[i].z = 0.0f;
        if (aAngles[i].z > 1.0f)
            aAngles[i].z = 1.0f;
#else
        consts[i].z = fabsf(-consts[i].y * lDir.x + consts[i].x * lDir.z);
        if (consts[i].z < 0.0f)
            consts[i].z = 0.0f;
        if (consts[i].z > 1.0f)
            consts[i].z = 1.0f;
#endif
    }

    // matrix
    CMatrix view, prj;
    rs->GetTransform(storm_render::TransformView, view);
    rs->GetTransform(storm_render::TransformProjection, prj);
#ifdef _WIN32 // Effects
    CMatrix cmtx;
    cmtx.EqMultiply(view, prj);
#else
    auto &cmtx = (CMatrix &)consts[32];
    cmtx.EqMultiply(view, prj);
    // Source Options
    consts[36].x = lDir.x;
    consts[36].y = lDir.z;
    consts[37].x = aColor.x;
    consts[37].y = aColor.y;
    consts[37].z = aColor.z;
    consts[37].w = 1.0f;
    consts[38].x = lColor.x;
    consts[38].y = lColor.y;
    consts[38].z = lColor.z;
    consts[38].w = m_fDataScale; // 1.f;
    consts[39].y = kLitWF;
#endif

    // Camera position
    CVECTOR pos, ang;
    float prs;
    rs->GetCamera(pos, ang, prs);
    // Clipping planes
    PLANE *pln = rs->GetPlanes();
    PLANE plane[5];
    plane[0].Nx = plane[0].Ny = plane[0].Nz = 0.0f;
    for (int32_t i = 0; i < 4; i++)
    {
        plane[i + 1] = pln[i];
        plane[0].Nx += pln[i].Nx;
        plane[0].Ny += pln[i].Ny;
        plane[0].Nz += pln[i].Nz;
    }
    plane[0].Nx *= 0.25f;
    plane[0].Ny *= 0.25f;
    plane[0].Nz *= 0.25f;
    plane[0].D = pos.x * plane[0].Nx + pos.y * plane[0].Ny + pos.z * plane[0].Nz;
    int32_t numPlanes = 5;
    // set texture
    rs->TextureSet(0, texture);
    rs->TextureSet(1, texture);
    // set constants
#ifdef _WIN32 // Effects
    fx_->SetMatrix(hgVP_, cmtx);
    fx_->SetValue(haAngles_, &aAngles[0], sizeof(D3DXVECTOR3) * 16);
    fx_->SetValue(haUV_, &aUV[0], sizeof(D3DXVECTOR2) * 16);
    fx_->SetValue(hlDir_, D3DXVECTOR2(lDir.x, lDir.z), sizeof(D3DXVECTOR2));
    fx_->SetValue(haColor_, D3DXVECTOR3(aColor.x, aColor.y, aColor.z), sizeof(D3DXVECTOR3));
    fx_->SetValue(hlColor_, D3DXVECTOR3(lColor.x, lColor.y, lColor.z), sizeof(D3DXVECTOR3));
    fx_->SetFloat(hkLitWF_, kLitWF);
    fx_->SetFloat(hfDataScale_, m_fDataScale);
    fx_->SetValue(haSize_, D3DXVECTOR2(m_fMaxWidth, m_fMaxHeight), sizeof(D3DXVECTOR2));
#else
    rs->SetVertexShaderConstantF(0, (const float *)consts, sizeof(consts) / sizeof(VSConstant));
#endif

    // Camera position on the map (transform world camera into local .grs space when posed)
    float localCamX = pos.x, localCamZ = pos.z;
    if (hasRegionPose)
    {
        const float dx = pos.x - poseTx, dz = pos.z - poseTz;
        const float det = poseA * poseD - poseB * poseC;
        const float invDet = (fabsf(det) > 1e-6f) ? (1.0f / det) : 1.0f;
        localCamX = (poseD * dx - poseB * dz) * invDet;
        localCamZ = (-poseC * dx + poseA * dz) * invDet;
    }
    int32_t camx = static_cast<int32_t>((localCamX / m_fDataScale - startX) / GRASS_BLK_DST);
    int32_t camz = static_cast<int32_t>((localCamZ / m_fDataScale - startZ) / GRASS_BLK_DST);
    // The square that covers the area of view on the map
    const float blockWorldSize = GRASS_BLK_DST * m_fDataScale;
    const int32_t frameView = std::max(1, static_cast<int32_t>(std::ceil(m_fFrameVisibleDist / blockWorldSize)) + 2);
    int32_t left = camx - frameView, right = camx + frameView;
    int32_t top = camz - frameView, bottom = camz + frameView;
    // Clip by the size of the map
    if (right < 0 || left >= miniX)
        return;
    if (bottom < 0 || top >= miniZ)
        return;
    if (left < 0)
        left = 0;
    if (right >= miniX)
        right = miniX - 1;
    if (top < 0)
        top = 0;
    if (bottom >= miniZ)
        bottom = miniZ - 1;

    if (camx < 0)
        camx = 0;
    if (camx >= miniX)
        camx = miniX - 1;
    if (camz < 0)
        camz = 0;
    if (camz >= miniZ)
        camz = miniZ - 1;
    // Preparing blocks for rendering
    numPoints = 0;
    rs->SetTransform(storm_render::TransformWorld, CMatrix());
    
    if (right != miniX - 1 || bottom != miniZ - 1)
    {
        for (auto mx = left; mx <= right; mx++)
        {
            for (auto mz = top; mz <= bottom; mz++)
            {
                GRSMiniMapElement &mm = miniMap[mz * miniX + mx];

                // Checking for the block
                if (mm.num[0] != 0)
                {
                    RenderBlock(pos, plane, numPlanes, mx, mz, island);
                }
            }
        }
    } else
    {
        for (const auto& [mx, mz] : cachedMiniMap)
        {
            RenderBlock(pos, plane, numPlanes, mx, mz, island);
        }
    }

    // Draw a buffer
    DrawBuffer();

    rs->SetRenderState(storm_render::RenderFogDensity, dwOldFogDensity);

    for (size_t i = 0; i < characters.size(); i++)
    {
        if (characters[i].useCounter > 2)
        {
            characters[i].chr->SetGrassSound();
        }
    }
}

bool Grass::GetWorldBounds(float &minX, float &minZ, float &maxX, float &maxZ) const
{
    if (!miniMap || miniX <= 0 || miniZ <= 0 || m_fDataScale <= 0.f)
        return false;
    const float lx0 = startX * m_fDataScale;
    const float lz0 = startZ * m_fDataScale;
    const float lx1 = (startX + miniX * GRASS_BLK_DST) * m_fDataScale;
    const float lz1 = (startZ + miniZ * GRASS_BLK_DST) * m_fDataScale;
    if (!hasRegionPose)
    {
        minX = lx0; minZ = lz0; maxX = lx1; maxZ = lz1;
        return true;
    }
    const float corners[4][2] = {{lx0, lz0}, {lx1, lz0}, {lx0, lz1}, {lx1, lz1}};
    minX = minZ = 1e30f;
    maxX = maxZ = -1e30f;
    for (const auto &c : corners)
    {
        const float wx = poseA * c[0] + poseB * c[1] + poseTx;
        const float wz = poseC * c[0] + poseD * c[1] + poseTz;
        minX = std::min(minX, wx); maxX = std::max(maxX, wx);
        minZ = std::min(minZ, wz); maxZ = std::max(maxZ, wz);
    }
    return true;
}

bool Grass::ContainsWorldPoint(float wx, float wz) const
{
    if (!miniMap || miniX <= 0 || miniZ <= 0 || m_fDataScale <= 0.f)
        return false;
    float lx = wx, lz = wz;
    if (hasRegionPose)
    {
        const float dx = wx - poseTx, dz = wz - poseTz;
        const float det = poseA * poseD - poseB * poseC;
        const float invDet = (fabsf(det) > 1e-6f) ? (1.0f / det) : 1.0f;
        lx = (poseD * dx - poseB * dz) * invDet;
        lz = (-poseC * dx + poseA * dz) * invDet;
    }
    const int32_t bx = static_cast<int32_t>(std::floor((lx / m_fDataScale - startX) / GRASS_BLK_DST));
    const int32_t bz = static_cast<int32_t>(std::floor((lz / m_fDataScale - startZ) / GRASS_BLK_DST));
    if (bx < 0 || bx >= miniX || bz < 0 || bz >= miniZ)
        return false;
    // Check a small 3x3 neighborhood so gaps between sparse tree clumps inside an authored .grs
    // region are still recognized as owned by that authored .grs patch.
    for (int32_t dz = -2; dz <= 2; ++dz)
    {
        const int32_t zz = bz + dz;
        if (zz < 0 || zz >= miniZ) continue;
        for (int32_t dx = -2; dx <= 2; ++dx)
        {
            const int32_t xx = bx + dx;
            if (xx < 0 || xx >= miniX) continue;
            if (miniMap[zz * miniX + xx].num[0] > 0)
                return true;
        }
    }
    return false;
}

bool Grass::BuildProceduralInland(entid_t islandId)
{
    regionIsland = islandId;
    hasRegionPose = false;
    if (texture < 0)
        texture = rs->TextureCreate(textureName);
    delete[] miniMap; miniMap = nullptr;
    delete[] block; block = nullptr;
    numElements = 0;
    cachedMiniMap.clear();

#ifdef STORM_METAL_GRASS_BRIDGE
    auto *island = dynamic_cast<ISLAND_BASE *>(core.GetEntityPointer(islandId));
    if (!island) return false;
    const auto surfaces = island->GetWorldSurfaces();
    const entid_t primaryModelId = island->GetModelEID();
    auto *primaryModel = dynamic_cast<MODEL *>(core.GetEntityPointer(primaryModelId));
    if (!primaryModel) return false;

    struct TempTree
    {
        int32_t bx, bz;
        GRSMapElementEx el;
    };
    std::vector<TempTree> spawned;
    spawned.reserve(180000);

    const float scale = (m_fDataScale > 1.f) ? m_fDataScale : 50.f;
    m_fDataScale = scale;
    const float cellMeters = GRASS_BLK_DST * scale;
    float minWX = 1e30f, minWZ = 1e30f, maxWX = -1e30f, maxWZ = -1e30f;

    auto hash32 = [](uint32_t x) -> uint32_t {
        x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16);
    };
    auto unit01 = [&](uint32_t x) -> float { return float(hash32(x) >> 8) / 16777216.f; };

    uint32_t globalTriIdx = 1u;
    for (unsigned n = 0;; ++n)
    {
        NODE *part = primaryModel->GetNode(int(n));
        if (!part) break;
        if (!part->geo) continue;
        GEOS::INFO info{};
        part->geo->GetInfo(info);
        CMatrix nodeWorld = part->loc_mtx;
        for (auto *p = part->parent; p; p = p->parent)
            nodeWorld = nodeWorld * p->loc_mtx;
        nodeWorld = nodeWorld * primaryModel->mtx;

        const int ibId = part->geo->GetIndexBuffer();
        const auto *indices = static_cast<const uint16_t *>(rs->LockIndexBuffer(ibId));
        if (!indices) continue;

        for (int oi = 0; oi < info.nobjects; ++oi)
        {
            GEOS::OBJECT ob{};
            part->geo->GetObj(oi, ob);
            if (!(ob.flags & GEOS::VISIBLE) || ob.ntriangles <= 0) continue;
            GEOS::MATERIAL mat{};
            part->geo->GetMaterial(ob.material, mat);
            std::string tex;
            for (int ti = 0; ti < info.ntextures; ++ti)
                if (part->geo->GetTexture(ti) == mat.texture[0]) { tex = part->geo->GetTextureName(ti); break; }
            if (storm_island_forest::groundSuitability(tex) <= 0.f) continue;

            const unsigned fmt = rs->GetVertexBufferFVF(ob.vertex_buff);
            const unsigned uvCnt = (fmt & storm_render::vertexFormat::texCountMask) >> storm_render::vertexFormat::texCountShift;
            const unsigned stride = 12u + ((fmt & storm_render::vertexFormat::normal) ? 12u : 0u) +
                ((fmt & storm_render::vertexFormat::diffuse) ? 4u : 0u) +
                ((fmt & storm_render::vertexFormat::specular) ? 4u : 0u) + uvCnt * 8u;
            if ((fmt & storm_render::vertexFormat::positionMask) != storm_render::vertexFormat::xyz || stride < 24u) continue;

            const auto *verts = static_cast<const uint8_t *>(rs->LockVertexBuffer(ob.vertex_buff));
            if (!verts) continue;
            const size_t vbBytes = static_cast<size_t>(rs->GetVertexBufferSize(ob.vertex_buff));

            for (int t = 0; t < ob.ntriangles; ++t, ++globalTriIdx)
            {
                CVECTOR wp[3];
                bool ok = true;
                for (int k = 0; k < 3; ++k)
                {
                    const size_t vIdx = static_cast<size_t>(indices[(static_cast<size_t>(ob.striangle) + t) * 3 + k]) + ob.start_vertex;
                    if (vIdx * stride + 12 > vbBytes) { ok = false; break; }
                    CVECTOR lp;
                    std::memcpy(&lp, verts + vIdx * stride, 12);
                    wp[k] = nodeWorld * lp;
                }
                if (!ok) continue;
                const float cy = (wp[0].y + wp[1].y + wp[2].y) * (1.f / 3.f);
                if (cy < 6.5f || cy > 290.f) continue;
                const CVECTOR e1 = wp[1] - wp[0], e2 = wp[2] - wp[0];
                const CVECTOR fn = e1 ^ e2;
                const float dblArea = sqrtf(~fn);
                if (dblArea < 40.f) continue;
                const float ny = fabsf(fn.y) / dblArea;
                if (ny < 0.72f) continue;

                const float cx = (wp[0].x + wp[1].x + wp[2].x) * (1.f / 3.f);
                const float cz = (wp[0].z + wp[1].z + wp[2].z) * (1.f / 3.f);
                bool coveredByAuthored = false;
                for (const auto &pr : peerRegions)
                {
                    if (cx >= pr.minX && cx <= pr.maxX && cz >= pr.minZ && cz <= pr.maxZ)
                    {
                        auto *peerGrass = dynamic_cast<Grass *>(core.GetEntityPointer(pr.entity));
                        if (peerGrass && peerGrass->ContainsWorldPoint(cx, cz))
                        {
                            coveredByAuthored = true;
                            break;
                        }
                    }
                }
                if (coveredByAuthored) continue;

                // ~1 tree per 750 m^2 on coastal jungle slopes, capped at 18 per triangle
                const float expected = (0.5f * dblArea) * (1.f / 750.f) * std::min(1.f, (ny - 0.70f) * 4.5f);
                uint32_t seed = hash32(globalTriIdx * 2654435761u);
                int count = static_cast<int>(expected) + (unit01(seed) < (expected - std::floor(expected)) ? 1 : 0);
                if (count > 18) count = 18;
                for (int s = 0; s < count && spawned.size() < 260000; ++s)
                {
                    seed = hash32(seed + static_cast<uint32_t>(s) * 977u + 17u);
                    float r1 = sqrtf(unit01(seed));
                    float r2 = unit01(seed ^ 0x5bd1e995u);
                    const float w0 = 1.f - r1, w1 = r1 * (1.f - r2), w2 = r1 * r2;
                    const float px = w0 * wp[0].x + w1 * wp[1].x + w2 * wp[2].x;
                    const float py = w0 * wp[0].y + w1 * wp[1].y + w2 * wp[2].y;
                    const float pz = w0 * wp[0].z + w1 * wp[1].z + w2 * wp[2].z;
                    if (py < 6.0f || py > 285.f) continue;
                    minWX = std::min(minWX, px); maxWX = std::max(maxWX, px);
                    minWZ = std::min(minWZ, pz); maxWZ = std::max(maxWZ, pz);
                    GRSMapElementEx el{};
                    el.x = px / scale;
                    el.y = py / scale;
                    el.z = pz / scale;
                    el.frame = static_cast<uint8_t>(((seed >> 4) & 15u) * 255u / 15u);
                    el.h = static_cast<uint8_t>((7u + ((seed >> 8) & 8u)) * 255u / 15u);
                    el.w = static_cast<uint8_t>((7u + ((seed >> 12) & 8u)) * 255u / 15u);
                    el.ang = static_cast<uint8_t>(((seed >> 16) & 15u) * 255u / 15u);
                    spawned.push_back({0, 0, el});
                }
            }
            rs->UnLockVertexBuffer(ob.vertex_buff);
        }
        rs->UnLockIndexBuffer(ibId);
    }

    if (spawned.empty() || minWX > maxWX)
        return false;

    startX = std::floor(minWX / cellMeters) * GRASS_BLK_DST;
    startZ = std::floor(minWZ / cellMeters) * GRASS_BLK_DST;
    miniX = std::max(1, static_cast<int32_t>(std::ceil((maxWX / scale - startX) / GRASS_BLK_DST)) + 1);
    miniZ = std::max(1, static_cast<int32_t>(std::ceil((maxWZ / scale - startZ) / GRASS_BLK_DST)) + 1);
    if (static_cast<uint64_t>(miniX) * static_cast<uint64_t>(miniZ) > 8000000ull)
        return false;

    const int32_t minisize = miniX * miniZ;
    std::vector<uint8_t> counts(minisize, 0);
    for (auto &item : spawned)
    {
        item.bx = std::clamp(static_cast<int32_t>((item.el.x - startX) / GRASS_BLK_DST), 0, miniX - 1);
        item.bz = std::clamp(static_cast<int32_t>((item.el.z - startZ) / GRASS_BLK_DST), 0, miniZ - 1);
        const int32_t cell = item.bz * miniX + item.bx;
        if (counts[cell] < 18)
            counts[cell]++;
        else
            item.bx = -1;
    }

    miniMap = new GRSMiniMapElement[minisize];
    int32_t running = 0;
    for (int32_t cell = 0; cell < minisize; ++cell)
    {
        const int32_t c = counts[cell];
        miniMap[cell].start = running;
        miniMap[cell].num[0] = c;
        miniMap[cell].num[1] = (c * 3 + 3) / 4;
        miniMap[cell].num[2] = (c + 1) / 2;
        miniMap[cell].num[3] = (c + 3) / 4;
        miniMap[cell].minHeight = 1e30f;
        miniMap[cell].maxHeight = -1e30f;
        if (c == 0)
        {
            miniMap[cell].minHeight = 0.f;
            miniMap[cell].maxHeight = 0.f;
        }
        else
        {
            cachedMiniMap.emplace_back(cell % miniX, cell / miniX);
        }
        running += c;
    }
    numElements = running;
    block = new GRSMapElementEx[std::max(1, numElements)];
    std::vector<int32_t> writeCursor(minisize, 0);
    for (const auto &item : spawned)
    {
        if (item.bx < 0) continue;
        const int32_t cell = item.bz * miniX + item.bx;
        const int32_t dst = miniMap[cell].start + writeCursor[cell]++;
        block[dst] = item.el;
        miniMap[cell].minHeight = std::min(miniMap[cell].minHeight, item.el.y);
        miniMap[cell].maxHeight = std::max(miniMap[cell].maxHeight, item.el.y);
    }
    // Discard peer references once baked so procedural inland renders independently.
    peerRegions.clear();
    return numElements > 0;
#else
    return false;
#endif
}

uint64_t Grass::ProcessMessage(MESSAGE &message)
{
    switch (message.Long())
    {
    case MSG_GRASS_SET_REGION: {
        regionIsland = message.EntityID();
        const float x = message.Float(), z = message.Float();
        const CVECTOR offset(x, 0.f, z), delta = offset - regionOffset;
        if (block && m_fDataScale != 0.f)
        {
            startX += delta.x / m_fDataScale; startZ += delta.z / m_fDataScale;
            for (int32_t i = 0; i < numElements; ++i) { block[i].x += delta.x / m_fDataScale; block[i].z += delta.z / m_fDataScale; }
        }
        regionOffset = offset;
        return 1;
    }
    case MSG_GRASS_SET_POSE: {
        regionIsland = message.EntityID();
        poseA = message.Float();
        poseB = message.Float();
        poseC = message.Float();
        poseD = message.Float();
        poseTx = message.Float();
        poseTz = message.Float();
        hasRegionPose = true;
        return 1;
    }
    case MSG_GRASS_ADD_PEER: {
        const entid_t peerId = message.EntityID();
        if (peerId && peerId != GetId())
        {
            if (const auto *peer = dynamic_cast<const Grass *>(core.GetEntityPointer(peerId)))
            {
                PeerRegion pr{};
                if (peer->GetWorldBounds(pr.minX, pr.minZ, pr.maxX, pr.maxZ))
                {
                    peer->GetPoseOrigin(pr.originX, pr.originZ);
                    pr.entity = peerId;
                    peerRegions.push_back(pr);
                    return 1;
                }
            }
        }
        return 0;
    }
    case MSG_GRASS_BUILD_INLAND: {
        const entid_t targetId = message.EntityID();
        return BuildProceduralInland(targetId) ? 1 : 0;
    }
    case MSG_GRASS_LOAD_DATA: {
        const std::string &ctmp = message.String();
        return LoadData(ctmp.c_str());
        break;
    }
    case MSG_GRASS_SET_TEXTURE: {
        const std::string &ctmp = message.String();
        SetTexture(ctmp.c_str());
        break;
    }
    case MSG_GRASS_SET_PARAM:
        m_fDataScale = message.Float();

        m_fMaxWidth = message.Float();
        m_fMaxHeight = message.Float();
#ifndef _WIN32 // Effects
        consts[41] = VSConstant(0.3f * m_fMaxWidth, 0.4f * m_fMaxHeight, 0.7f * m_fMaxWidth, 0.6f * m_fMaxHeight);
#endif

        m_fMinVisibleDist = message.Float();
        m_fMaxVisibleDist = message.Float();

        m_fMinGrassLod = message.Float();
        return 0;
        break;
    }
    return 0;
}

void Grass::RestoreRender()
{
#ifndef STORM_METAL_GRASS_BRIDGE
    CreateVertexDeclaration();
#endif
}

// Draw a block with coordinates on the minimap
void Grass::RenderBlock(const CVECTOR &camPos, const PLANE *plane, int32_t numPlanes, int32_t mx, int32_t mz,
                        ISLAND_BASE *island)
{
    // Draw a buffer if overflowed
    if (numPoints >= GRASS_MAX_POINTS - (GRASS_CNT_MIN + GRASS_CNT_DLT) * 3)
    {
        DrawBuffer();
    }
    CVECTOR min, max;
    // The block we draw
    GRSMiniMapElement &mm = miniMap[mz * miniX + mx];
    // Distance from the center of the cluster (box) to the camera in 2D
    const float lx = m_fDataScale * (startX + (mx + 0.5f) * GRASS_BLK_DST);
    const float lz = m_fDataScale * (startZ + (mz + 0.5f) * GRASS_BLK_DST);
    const float cx = hasRegionPose ? (poseA * lx + poseB * lz + poseTx) : lx;
    const float cz = hasRegionPose ? (poseC * lx + poseD * lz + poseTz) : lz;
    if (!peerRegions.empty())
    {
        const float ownD2 = (cx - poseTx) * (cx - poseTx) + (cz - poseTz) * (cz - poseTz);
        for (const auto &pr : peerRegions)
        {
            if (cx < pr.minX || cx > pr.maxX || cz < pr.minZ || cz > pr.maxZ) continue;
            const float pD2 = (cx - pr.originX) * (cx - pr.originX) + (cz - pr.originZ) * (cz - pr.originZ);
            if (pD2 + 1.f < ownD2)
            {
                if (const auto *peer = dynamic_cast<const Grass *>(core.GetEntityPointer(pr.entity)))
                {
                    if (peer->ContainsWorldPoint(cx, cz))
                        return;
                }
            }
        }
    }
    const float dist = (cx - camPos.x) * (cx - camPos.x) + (cz - camPos.z) * (cz - camPos.z);
    const float linearDistance = sqrtf(dist);
    // Preserve the far-field 1/4 budget. Thin the other blocks BEFORE
    // the cutoff instead of dropping three quarters of the grass at once.
    const bool sparse = ((static_cast<uint32_t>(mx)*73856093u ^
                          static_cast<uint32_t>(mz)*19349663u) & 3u) == 0u;
    const float end = sparse ? m_fFrameVisibleDist : m_fMaxVisibleDist;
    const float visibilityAlpha = GrassVisibilityAlpha(linearDistance, end, GRASS_BLK_DST * m_fDataScale);
    if (visibilityAlpha <= 0.0f)
        return;
    // Defining visibility
    min.x = cx - 0.5f * GRASS_BLK_DST * m_fDataScale - 2.0f * m_fMaxWidth;
    min.y = mm.minHeight * m_fDataScale;
    min.z = cz - 0.5f * GRASS_BLK_DST * m_fDataScale - 2.0f * m_fMaxWidth;
    max.x = cx + 0.5f * GRASS_BLK_DST * m_fDataScale + 2.0f * m_fMaxWidth;
    max.y = mm.maxHeight * m_fDataScale;
    max.z = cz + 0.5f * GRASS_BLK_DST * m_fDataScale + 2.0f * m_fMaxWidth;
    if (!VisibleTest(plane, numPlanes, min, max))
        return;
    // Lod definition
    float kLod = m_fFrameVisibleDist > m_fMinVisibleDist ? (linearDistance - m_fMinVisibleDist) / (m_fFrameVisibleDist - m_fMinVisibleDist) : 1.0f;
    // if(kLod < 0.0f) kLod = 0.0f;
    if (kLod < m_fMinGrassLod)
        kLod = m_fMinGrassLod;
    if (m_fFrameVisibleDist > m_fMaxVisibleDist && m_fMaxVisibleDist > 0.f) {
        const float t=std::clamp((linearDistance/m_fMaxVisibleDist-.68f)/.32f,0.f,1.f);
        kLod=std::max(kLod,.7501f*t*t*(3.f-2.f*t));
    }
    if (kLod > 1.0f)
        kLod = 1.0f;
    // Determine the characters that fall into the current block
    blockChrs.clear();
    for (size_t i = 0; i < characters.size(); i++)
    {
        // skip falling out characters
        if (characters[i].pos.x + 0.9f < min.x)
            continue;
        if (characters[i].pos.x - 0.9f > max.x)
            continue;
        if (characters[i].pos.y + 0.9f < min.y)
            continue;
        if (characters[i].pos.y - 0.9f > max.y)
            continue;
        if (characters[i].pos.z + 0.9f < min.z)
            continue;
        if (characters[i].pos.z - 0.9f > max.z)
            continue;
        // Add an index
        blockChrs.push_back(i);
    }
    // Render block
    RenderBlock(mm, kLod, visibilityAlpha, island);
}

// Box visibility check
inline bool Grass::VisibleTest(const PLANE *plane, int32_t numPlanes, const CVECTOR &min, const CVECTOR &max)
{
    for (int32_t i = 0; i < numPlanes; i++)
    {
        const float d = plane[i].D;
        const float minX = min.x * plane[i].Nx;
        const float minY = min.y * plane[i].Ny;
        const float minZ = min.z * plane[i].Nz;
        const float maxX = max.x * plane[i].Nx;
        const float maxY = max.y * plane[i].Ny;
        const float maxZ = max.z * plane[i].Nz;
        if (minX + minY + minZ >= d)
            continue;
        if (minX + maxY + minZ >= d)
            continue;
        if (maxX + maxY + minZ >= d)
            continue;
        if (maxX + minY + minZ >= d)
            continue;
        if (minX + minY + maxZ >= d)
            continue;
        if (minX + maxY + maxZ >= d)
            continue;
        if (maxX + maxY + maxZ >= d)
            continue;
        if (maxX + minY + maxZ >= d)
            continue;
        return false;
    }
    return true;
}

// Draw block
inline void Grass::RenderBlock(GRSMiniMapElement &mme, float kLod, float visibilityAlpha, ISLAND_BASE *island)
{
#ifndef STORM_METAL_GRASS_BRIDGE
    // Protect from yourself
    if (!vbuffer)
    {
        vbuffer = static_cast<Vertex *>(rs->LockVertexBuffer(vb));
        if (!vbuffer)
            return;
    }
    Vertex *v = vbuffer + numPoints * 4;
#endif
    // Blocks
    GRSMapElementEx *b = block + mme.start;
    // Determine the parameters of the lod
    kLod = kLod * 3.9999f;
    int32_t lod = static_cast<int32_t>(kLod);
    if (lod < quality)
        lod = quality;
    Assert(lod >= 0 && lod < 4);
    float kBlend = 1.0f - (kLod - lod);
    if (kBlend > 1.0f)
        kBlend = 1.0f;
    if (kBlend < 0.0f)
        kBlend = 0.0f;
    // The number of blades of grass in total
    const int32_t num = mme.num[lod];
    Assert(num <= GRASS_CNT_MIN + GRASS_CNT_DLT);
    // Quantity drawn without LODs
    const int32_t lodNum = lod < 3 ? mme.num[lod + 1] : 0;
    // Wind addition
    float wAddX, wAddZ, kwDirX, kwDirZ;
    if (quality <= rq_middle)
    {
        wAddX = winDir.x * winForce * (1.0f + cosf(phase[1] + sinPh5)) * 0.25f;
        wAddZ = winDir.z * winForce * (1.0f + cosf(phase[1] + sinPh5)) * 0.25f;
        kwDirX = winDir.x * kDirWF;
        kwDirZ = winDir.z * kDirWF;
    }
    else
    {
        wAddX = 0.01f * winForce + 0.1f * winForce * winForce + 2.0f * winF10;
        if (wAddX > 1.0f)
            wAddX = 1.0f;
    }
    // Cycle through Blades
    float alpha;
    const bool checkWorldCuts = island && island->HasWorldCuts();
    for (int32_t i = 0; i < num; i++)
    {
        GRSMapElementEx &el = b[i];
        float drawX = el.x;
        float drawZ = el.z;
        if (hasRegionPose && m_fDataScale > 0.f)
        {
            const float lx = el.x * m_fDataScale;
            const float lz = el.z * m_fDataScale;
            drawX = (poseA * lx + poseB * lz + poseTx) / m_fDataScale;
            drawZ = (poseC * lx + poseD * lz + poseTz) / m_fDataScale;
        }
        // The authored root shares the committed island cutter; canopy overlap
        // alone must not remove a tree whose ground remains intact.
        if (checkWorldCuts && !island->IsWorldPositionRetained(island->GetModelEID(),
            CVECTOR(drawX * m_fDataScale, el.y * m_fDataScale, drawZ * m_fDataScale)))
            continue;
        // Alpha
        if (i < lodNum)
        {
            alpha = 1.0f;
        }
        else
        {
            alpha = kBlend;
        }
        alpha *= visibilityAlpha;
        // Swaying grass
        float winx = sinf(drawX * cosPh1 + drawZ * 0.06f + phase[0]);
        float winz = cosf(drawX * 0.11f + drawZ * sinPh2 + phase[0]);
        if (quality <= rq_middle)
        {
            // Position
            const float x = drawX;
            const float y = el.y;
            const float z = drawZ;
            // Wind waves
            const float dx = winDir.x * x * 0.5f + phase[3];
            const float dz = winDir.z * z * 0.5f + phase[4];
            const float k1 = sinf(dx + dz);
            const float a1 = (0.001f + sinPh5 * sinf((dx + dz) * 0.5f));
            const float k2 = cosf(winDir.z * x * (a1 + sinPh6) - winDir.x * z * a1);
            float kamp = powf(k1 * k2 * 0.5f + 0.5f, winPow) + winF10 + winForce * 0.7f;
            if (kamp > 1.0f)
                kamp = 1.0f;
            // Resulting displacement vector
            kamp *= kAmpWF;
            winx = (0.9f * winx + kwDirX) * kamp + wAddX;
            winz = (0.9f * winz + kwDirZ) * kamp + wAddZ;
            // take into account the characters
            for (size_t chr = 0; chr < blockChrs.size(); chr++)
            {
                CharacterPos &cp = characters[blockChrs[chr]];
                if (fabsf(cp.pos.y - y) < 0.7f)
                {
                    float pldx = ((x - cp.pos.x) + (x - cp.lastPos.x)) * 0.5f;
                    float pldz = ((z - cp.pos.z) + (z - cp.lastPos.z)) * 0.5f;
                    float dst = pldx * pldx + pldz * pldz;
                    if (dst < 0.8f * 0.8f && dst > 0.0f)
                    {
                        // work
                        if (dst > 0.0f)
                        {
                            dst = sqrtf(dst);
                            const float k = 0.5f / dst;
                            pldx *= k;
                            pldz *= k;
                        }
                        dst *= 1.0f / 0.8f;
                        dst = 1.0f - dst;
                        dst *= dst;
                        winx += (pldx - winx) * dst;
                        winz += (pldz - winz) * dst;
                        cp.useCounter++;
                    }
                }
            }
            float wLen = sqrtf(winx * winx + winz * winz);
            if (wLen > 1.2f)
            {
                wLen = 1.2f / wLen;
                winx *= wLen;
                winz *= wLen;
            }
            winx *= 0.4f;
            winz *= 0.4f;
        }
        else
        {
            winx *= wAddX;
            winz *= wAddX;
        }
#ifndef STORM_METAL_GRASS_BRIDGE
        // Coordinates
        v[0].x = drawX;
        v[0].y = el.y;
        v[0].z = drawZ;
        v[0].data = el.data;
        v[0].offset = 0x00000000;
        v[0].wx = winx;
        v[0].wz = winz;
        v[0].alpha = alpha;

        v[1].x = drawX;
        v[1].y = el.y;
        v[1].z = drawZ;
        v[1].data = el.data;
        v[1].offset = 0x00ff0000;
        v[1].wx = winx;
        v[1].wz = winz;
        v[1].alpha = alpha;

        v[2].x = drawX;
        v[2].y = el.y;
        v[2].z = drawZ;
        v[2].data = el.data;
        v[2].offset = 0x0000ff00;
        v[2].wx = winx;
        v[2].wz = winz;
        v[2].alpha = alpha;

        v[3].x = drawX;
        v[3].y = el.y;
        v[3].z = drawZ;
        v[3].data = el.data;
        v[3].offset = 0x00ffff00;
        v[3].wx = winx;
        v[3].wz = winz;
        v[3].alpha = alpha;

        v += 4;
#else
        metalInstances.push_back({drawX, el.y, drawZ, el.data, winx, winz, alpha});
#endif
        numPoints++;
    }
}

// Draw the contents of the buffer
void Grass::DrawBuffer()
{
#ifndef STORM_METAL_GRASS_BRIDGE
    if (vbuffer)
    {
        rs->UnLockVertexBuffer(vb);
        vbuffer = nullptr;
    }
    // boal shader selection -->
    if (numPoints > 0)
    {
        rs->SetVertexDeclaration(vertexDecl_);
        if (isGrassLightsOn == 1)
        {
            rs->DrawBuffer(vb, sizeof(Vertex), ib, 0, numPoints * 4, 0, numPoints * 2, "Grass");
        }
        else
        {
            rs->DrawBuffer(vb, sizeof(Vertex), ib, 0, numPoints * 4, 0, numPoints * 2, "GrassDark");
        }
        // boal shader selection <--
        numPoints = 0;
    }
#else
    if (numPoints > 0)
    {
#ifdef STORM_METAL_RENDERER_CONSUMERS
        CMatrix physicalProjection;
        void *device = rs->GetNativeDevice();
        if (StormMetalGetProducerPhysicalProjection(device, (float *)&physicalProjection))
        {
            CMatrix view, physical, logical;
            rs->GetTransform(storm_render::TransformView, view);
            physical.EqMultiply(view, physicalProjection);
            logical = (CMatrix &)consts[32];
            StormMetalSetProducerDrawMatrices(device, StormMetalDepthGrass,
                                               (const float *)&physical, (const float *)&logical);
        }
#endif
        // The native shader derives corner coordinates and atlas UVs from
        // vertex_id while retaining the authored per-blade wind and LOD alpha.
        // These are the exact Grass.fx cutout/blend values.
        const bool accepted = StormMetalDrawGrass(
            rs->GetNativeDevice(), metalInstances.data(), metalInstances.size(), sizeof(MetalInstance),
            // One float4 per VSConstant register: the same 42 registers the
            // Windows path uploads, in the float unit the bridge validates.
            reinterpret_cast<const float *>(consts), sizeof(consts) / sizeof(VSConstant) * 4u,
            isGrassLightsOn == 1, m_fDataScale, m_fMaxWidth, m_fMaxHeight,
            true, 80u, true, static_cast<unsigned>(storm_render::BlendSourceAlpha),
            static_cast<unsigned>(storm_render::BlendInverseSourceAlpha));
        if (!accepted)
            throw std::runtime_error("Metal grass bridge rejected a classified native batch");
        metalInstances.clear();
        numPoints = 0;
    }
#endif
}

int32_t Grass::GetColor(CVECTOR color)
{
    if (color.x > 1.0f)
        color.x = 1.0f;
    if (color.x < 0.0f)
        color.x = 0.0f;
    if (color.y > 1.0f)
        color.y = 1.0f;
    if (color.y < 0.0f)
        color.y = 0.0f;
    if (color.z > 1.0f)
        color.z = 1.0f;
    if (color.z < 0.0f)
        color.z = 0.0f;
    const int32_t r = static_cast<int32_t>(color.z * 255.0f);
    const int32_t g = static_cast<int32_t>(color.y * 255.0f);
    const int32_t b = static_cast<int32_t>(color.x * 255.0f);
    return (r << 16) | (g << 8) | b;
}

void Grass::CreateVertexDeclaration() const
{
#ifndef STORM_METAL_GRASS_BRIDGE
    if (vertexDecl_ == nullptr)
    {
        constexpr storm_render::VertexElement VertexElements[] = {
            {0, 0, storm_render::VertexComponent::Float3, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Position, 0},
            {0, 12, storm_render::VertexComponent::Color, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Color, 0},
            {0, 16, storm_render::VertexComponent::Color, storm_render::VertexMethod::Default, storm_render::VertexSemantic::Color, 1},
            {0, 20, storm_render::VertexComponent::Float3, storm_render::VertexMethod::Default, storm_render::VertexSemantic::TexCoord, 0},
            storm_render::vertexLayoutTerminator()};

        rs->CreateVertexDeclaration(VertexElements, &vertexDecl_);
    }
#endif

#ifdef _WIN32 // Effects
    fx_ = rs->GetEffectPointer("Grass");
    if (fx_ != nullptr)
    {
        hgVP_ = fx_->GetParameterByName(nullptr, "gVP");
        haAngles_ = fx_->GetParameterByName(nullptr, "aAngles");
        haUV_ = fx_->GetParameterByName(nullptr, "aUV");
        hlDir_ = fx_->GetParameterByName(nullptr, "lDir");
        hkLitWF_ = fx_->GetParameterByName(nullptr, "kLitWF");
        haColor_ = fx_->GetParameterByName(nullptr, "aColor");
        hlColor_ = fx_->GetParameterByName(nullptr, "lColor");
        hfDataScale_ = fx_->GetParameterByName(nullptr, "fDataScale");
        haSize_ = fx_->GetParameterByName(nullptr, "aSize");
    }
#endif
}
