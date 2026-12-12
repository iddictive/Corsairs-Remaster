/******************************************************************************
File:  geom_static.cpp

Author:   Nick Chirkov
Copyright (C) 2000, 2001 Nick Chirkov

Comments:
Import library main file
******************************************************************************/
#include "geom.h"
#include "geometry_work_parallel.hpp"
#include "static_mesh_ao.hpp"
#include <exception>
#ifdef STORM_METAL_ROCKK2
#include "rockk2_stochastic.hpp"
#endif
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
#include "island_geometry.hpp"
#include "weather_terrain.hpp"
#include <cstdlib>
#include <cctype>
#endif
#include <storm/config.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <fmt/format.h>
#include <vector>
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
#include <unordered_map>
#include <future>
#include <chrono>
#include "ship_wood_surface_profiles.hpp"
#include "geometry_work_budget.hpp"
#include "ship_damage_trace.hpp"
#include "ship_hull_material.hpp"
#include "ship_hull_material_repair.hpp"
#include "ship_hull_contact_geometry.hpp"
#endif

#include "../../util/include/string_compare.hpp"

#ifdef STORM_METAL_SHIP_HULL_DAMAGE
namespace storm_geom_hull
{
struct Input
{
    std::shared_ptr<const storm_ship_laser::Mesh> authored;
    std::vector<storm_ship_hull::Impact> cuts;
    std::vector<storm_ship_laser::Plane> planes;
    std::map<int,float> wood;
    uint64_t owner=0,generation=0,revision=0,epoch=0;
    bool enclosed=true,alreadyClipped=false;
    bool material=false,pristine=false,reset=false;
    double repairPercent=0.;
    std::shared_ptr<const storm_ship_laser::Surface> snapshot;
    std::shared_ptr<const storm_ship_structure::State> structure;
    std::string payload;
    std::vector<uint32_t> objectMaterials;
    std::vector<storm_ship_laser::Plane>tail;
    std::shared_ptr<const storm_ship_laser::MaterialCellSource> cells;
    std::shared_ptr<const storm_ship_laser::SurfaceBase> support;
    std::array<double,12>contactTransform=storm::ship::material::identityContactTransform();
    bool contactEnabled=false;
    uint64_t materialRevision=0;
    uint64_t contactFingerprint=0;
    double contactStructuralArea=0.;
    std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>contactDelta;
    std::shared_ptr<const storm::ship::contact::MaterialSnapshot>contactPrepared;
};
struct Output
{
    bool valid=false,deferred=false;
    std::shared_ptr<const storm_ship_laser::Surface> visual;
    storm_ship_laser::Mesh canonical,render;
    storm_ship_laser::FaceIndex collision,materialCollision,retainedSupport;
    std::vector<storm_ship_laser::FaceIndex> releasedSupport;
    std::vector<uint32_t> materialCandidates;
    std::vector<uint32_t>supportCandidates,supportNearby;
    std::vector<storm_ship_laser::Opening>openings;
    double volume=0;
    std::string payload;
    uint64_t fingerprint=0;
    double structuralArea=0.;
    std::vector<storm_ship_laser::Plane>tail;
    std::shared_ptr<const storm_ship_laser::MaterialCellSource> cells;
    std::shared_ptr<const storm_ship_laser::SurfaceBase> support;
    std::shared_ptr<const storm::ship::contact::MaterialSnapshot>contactPrepared;
    std::shared_ptr<storm_ship_laser::Projection>contactProjection;
};
struct Job
{
    std::shared_ptr<const Input> input;
    std::shared_ptr<std::atomic<bool>> cancel=std::make_shared<std::atomic<bool>>(false);
    std::future<Output> future;
    bool retired=false;
};
// Main-thread registry owns running futures after a GEOM is released. Only
// ready jobs are destroyed during play; process teardown may join the last two.
struct Retirement
{
    // Declared before jobs: futures join before cache/mutex destruction.
    std::mutex pristineMutex;
    std::map<uint64_t,std::weak_ptr<const storm_ship_laser::Surface>> pristineCache;
    std::vector<std::shared_ptr<Job>> jobs;
    using ContactDelta=storm::ship::material::convex::PhysicalDelta;
    std::vector<std::weak_ptr<const ContactDelta>> contacts;
    Retirement() { jobs.reserve(2); }
    void collect()
    {
        std::erase_if(jobs,[](const auto&job) {
            return !job->future.valid() || (job->retired &&
                job->future.wait_for(std::chrono::seconds(0))==std::future_status::ready);
        });
        std::erase_if(contacts,[](const auto&contact){return contact.expired();});
    }
    void forget(const std::shared_ptr<const ContactDelta>&contact){
        std::erase_if(contacts,[&](const auto&entry){const auto value=entry.lock();return !value||value==contact;});
    }
    void prioritize(const std::shared_ptr<const ContactDelta>&contact){
        if(contact&&std::none_of(contacts.begin(),contacts.end(),[&](const auto&entry){return entry.lock()==contact;}))contacts.push_back(contact);
    }
    bool contactSlot(){
        collect();if(jobs.size()<2)return true;
        // An already committed break must not sit behind another vessel's
        // cold cache. Retire one pure value rebuild; its desired state remains
        // with that GEOM and resumes after the pending contact publications.
        if(std::any_of(jobs.begin(),jobs.end(),[](const auto&job){return job->retired;}))return false;
        for(auto it=jobs.rbegin();it!=jobs.rend();++it)if((*it)->input->material&&!(*it)->input->contactDelta){
            (*it)->cancel->store(true,std::memory_order_relaxed);(*it)->retired=true;
            storm_ship_damage_trace::event("yield-background",(*it)->input->owner);break;
        }
        return false;
    }
    bool backgroundSlot(){collect();return jobs.size()<2&&contacts.empty();}
};
static Retirement& retirement() { static Retirement owner;return owner; }
static bool samePlanes(const std::vector<storm_ship_laser::Plane>&a,const std::vector<storm_ship_laser::Plane>&b)
{
    if(a.size()!=b.size())return false;
    const auto same=[](storm_ship_hull::Vec3 x,storm_ship_hull::Vec3 y){return x.x==y.x&&x.y==y.y&&x.z==y.z;};
    for(size_t n=0;n<a.size();++n){const auto&x=a[n];const auto&y=b[n];
        if(!same(x.normal,y.normal)||x.distance!=y.distance||x.charred!=y.charred||!same(x.grain,y.grain)||
            x.roughness!=y.roughness||x.spacing!=y.spacing||x.phase!=y.phase||x.beams.size()!=y.beams.size()||x.releaseEnclosed!=y.releaseEnclosed)return false;
        for(size_t i=0;i<x.beams.size();++i){const auto&p=x.beams[i];const auto&q=y.beams[i];
            if(p.start!=q.start||p.direction!=q.direction||p.tangent!=q.tangent||p.radius!=q.radius||p.depth!=q.depth||p.crossSection!=q.crossSection||p.backDepth!=q.backDepth||p.specificWork!=q.specificWork||p.contactStrength!=q.contactStrength)return false;}}
    return true;
}
// Identical authored hulls share immutable physical preparation. Entries own
// no ship state and expire with the last live surface; damaged SAVE is excluded.
static std::shared_ptr<const storm_ship_laser::Surface> pristineSurface(uint64_t fingerprint,
    std::shared_ptr<const storm_ship_laser::Surface> publish={})
{
    auto&owner=retirement();auto&cache=owner.pristineCache;
    std::lock_guard lock(owner.pristineMutex);
    std::erase_if(cache,[](const auto&entry){return entry.second.expired();});
    if(publish){cache[fingerprint]=publish;return publish;}
    const auto found=cache.find(fingerprint);return found==cache.end()?nullptr:found->second.lock();
}
static Output prepare(const Input&input,const std::atomic<bool>&cancel) try
{
    storm_ship_damage_trace::Phase timing(input.contactDelta?"contact-render":input.material?"material-restore":"legacy-rebuild",input.owner);
    using namespace storm_ship_laser;
    Output result;Mesh mesh;
    if(input.contactDelta){
        storm_ship_laser::Input physical;physical.surface=input.snapshot;physical.structure=input.contactDelta->before.strength;
        physical.wood=input.wood;physical.plane=input.contactDelta->field;physical.structuralArea=input.contactStructuralArea;
        physical.generation=input.generation;physical.revision=input.revision;physical.materialRevision=input.materialRevision;
        physical.fingerprint=input.contactFingerprint;
        physical.fragmentLimit=storm_hull_damage::MaxFragmentGroups;physical.enclosedFragments=input.enclosed;
        auto projection=std::make_shared<storm_ship_laser::Projection>();
        if(!storm::ship::material::convex::projectContactDelta(physical,*input.contactDelta,*projection))return {};
        if(input.contactPrepared){
            storm::ship::material::convex::ContactEdit edit;edit.complete=true;
            edit.next={projection->kept->cells,projection->structure,input.materialRevision};
            edit.changedCells=input.contactDelta->changedCells;
            auto publication=std::make_shared<storm::ship::material::convex::PhysicalDelta>();
            publication->before=input.contactDelta->after;edit.physicalDelta=std::move(publication);
            projection->contactPrepared=storm::ship::material::patchContactMaterial(input.contactPrepared,edit,input.contactTransform);
        }
        if(!projection->contactPrepared)storm::ship::material::prepareContactProjection(physical,*projection,input.contactTransform);
        projection->contactDelta=input.contactDelta;result.contactProjection=std::move(projection);
        result.valid=!cancel.load(std::memory_order_relaxed);return result;
    }
    if(input.material){
        result.fingerprint=storm::ship::material::fingerprint(*input.authored,input.wood);
        result.fingerprint=storm::ship::material::hashBytes(input.objectMaterials.data(),input.objectMaterials.size()*sizeof(uint32_t),result.fingerprint);
        const bool pristine=input.contactEnabled&&!input.reset&&!input.repairPercent&&input.tail.empty()&&input.cuts.empty()&&input.planes.empty()&&
            (input.pristine||input.payload==storm::ship::material::pristinePayload(result.fingerprint));
        const auto cached=pristine?pristineSurface(result.fingerprint):nullptr;
        storm_ship_damage_trace::event(pristine?(cached?"pristine-hit":"pristine-miss"):"pristine-ineligible",result.fingerprint,input.contactEnabled?int(input.pristine):-1);
        const auto authored=timberSurface(*input.authored,input.wood);
        result.support=cached?cached->supportOriginal:input.support?input.support:storm::ship::material::supportSource(*input.authored);
        result.cells=cached?cached->cells->source:input.cells?input.cells:storm::ship::material::cellSource(authored,input.wood);const auto support=result.support;Surface current;
        for(const auto&w:input.wood){const auto o=input.authored->find(w.first);if(o!=input.authored->end())for(const auto&t:o->second)result.structuralArea+=storm_ship_hull::area(t);}
        if(cached)current=*cached;
        else if(input.reset)current=storm::ship::material::rebase(timberSurface(*input.authored,input.wood));
        else if(!input.payload.empty()){
            if(input.payload==storm::ship::material::pristinePayload(result.fingerprint))current=storm::ship::material::rebase(timberSurface(*input.authored,input.wood));
            else if(!storm::ship::material::decode(input.payload,result.fingerprint,support,result.cells,current,input.wood))return {};
        }else if(input.snapshot)current=storm::ship::material::rebase(*input.snapshot);
        else if(input.cuts.empty()&&input.planes.empty())current=storm::ship::material::rebase(authored);
        else {
            // Import a legacy boundary under the existing worker allowance.
            // A cold restore must not build that boundary on the frame thread.
            Input legacy;legacy.authored=input.authored;legacy.cuts=input.cuts;legacy.planes=input.planes;
            legacy.wood=input.wood;legacy.enclosed=input.enclosed;
            auto imported=prepare(legacy,cancel);if(!imported.valid)return {};
            current=storm::ship::material::rebase(*imported.visual);
        }
        if(!current.cells){auto cells=std::make_shared<MaterialCells>();cells->source=result.cells;current.cells=std::move(cells);
            if(!input.reset&&input.payload.empty()){
                // Import old cannon/laser holes once, off the frame thread.
                for(const auto&impact:input.cuts){auto next=std::make_shared<MaterialCells>(*current.cells);const auto planes=storm_ship_hull::prism(impact);
                    for(uint32_t id=0;id<next->source->solids.size();++id){const auto&solid=materialCell(*next,id);if(!solid.count(impact.object))continue;Mesh kept;if(!storm::ship::material::clipCell(solid,planes,kept))return {};next->changed[id]=std::make_shared<const Mesh>(std::move(kept));}current.cells=std::move(next);}
                for(const auto&plane:input.planes)if(!storm::ship::material::clipCells(current,plane))return {};
            }
            if(!storm::ship::material::trimReleasedCells(current))return {};current=storm::ship::material::rebase(std::move(current));
        }
        current.supportOriginal=support;
        // Old checkpoint tails retain their original meaning: CHM1/P exact
        // cuts, CHM2 graph-health-only. Only CHM3 records physical thermal doses;
        // loading an old SAVE must not turn latent health into retroactive holes.
        auto structure=cached?cached->structure:!input.reset&&input.snapshot&&input.payload.empty()?input.structure:current.structure;
        const bool graphTail=bool(structure);
        const bool localTail=graphTail&&input.payload.starts_with("43484d33");
        const bool oldGraphTail=graphTail&&!input.payload.empty()&&!localTail;
        for(const auto&field:input.tail){storm_geometry_work::checkpoint(true);
            if(oldGraphTail){auto restored=storm_ship_structure::damage(*structure,field,result.structuralArea);if(!restored.brokenCells.empty()||!restored.releasedCells.empty())return {};structure=std::make_shared<const storm_ship_structure::State>(std::move(restored.state));continue;}
            storm_ship_laser::Input step;step.surface=std::make_shared<const Surface>(std::move(current));step.structure=structure;step.plane=field;step.wood=input.wood;step.fingerprint=result.fingerprint;step.fragmentLimit=storm_hull_damage::MaxFragmentGroups;step.enclosedFragments=field.releaseEnclosed;step.structuralArea=result.structuralArea;
            Projection projected;if(!storm::ship::material::prepare(step,projected,!graphTail))return {};current=projected.result.changed?*projected.kept:*step.surface;if(projected.structure)structure=std::move(projected.structure);}
        const bool legacyOwnership=!input.reset&&!localTail&&(oldGraphTail||(!structure&&(!input.payload.empty()||!input.cuts.empty()||!input.planes.empty()||!input.tail.empty())));
        if(storm_hull_damage::EnableHullSectionRelease&&legacyOwnership&&current.cells&&!current.cells->changed.empty()){
            // Once per old checkpoint/import, reconcile sections that were
            // already physically separate inside a coarse cell. No historical
            // debris, damage or crew events are replayed during SAVE restore.
            const auto retainedCells=current.cells;const auto retainedStructure=current.structure;
            const auto oldPieces=detachEnclosed(authored,current);current.cells=retainedCells;current.structure=retainedStructure;
            if(!oldPieces.empty()){
                if(!storm::ship::material::trimReleasedCells(current))return {};
                if(structure){auto retained=storm_ship_structure::seed(structure->layout,current,input.wood);
                    for(size_t n=0;n<retained.cellHealth.size();++n){retained.cellHealth[n]=std::min(retained.cellHealth[n],structure->cellHealth[n]);retained.alive[n]&=structure->alive[n];}
                    for(size_t n=0;n<retained.bondHealth.size();++n)retained.bondHealth[n]=std::min(retained.bondHealth[n],structure->bondHealth[n]);
                    structure=std::make_shared<const storm_ship_structure::State>(std::move(retained));}
            }
        }
        if(!structure){const auto layout=storm_ship_structure::build(authored,input.wood);structure=std::make_shared<const storm_ship_structure::State>(storm_ship_structure::seed(layout,current,input.wood));}
        current.structure=structure;
        storm::ship::material::convex::prepareDecorations(current,input.wood);
        if(input.repairPercent>0.){
            const double quota=result.structuralArea*input.repairPercent*.01;
            const Surface before=std::move(current);
            auto repaired=storm::ship::material::repair(before,authored,quota);
            if(!repaired.valid)return {};current=std::move(repaired.surface);
            // Material addition and latent strength restoration consume the
            // same paid quota. A repair cannot reset every damaged rail.
            current.structure=std::make_shared<const storm_ship_structure::State>(storm_ship_structure::repair(*structure,before,current,input.wood,std::max(0.,quota-repaired.restoredArea)));
            current=storm::ship::material::rebase(std::move(current));
        }
        {storm_ship_damage_trace::Phase cacheTiming("physical-cache",input.owner);
        if(input.contactEnabled&&storm::ship::material::preparePhysicalCache(current)){
            storm::ship::material::convex::ContactSnapshot physical{current.cells,current.structure,0};
            result.contactPrepared=storm::ship::material::prepareContactMaterial(physical,input.contactTransform);}}
        result.deferred=storm::ship::material::structure_geometry::hasDeferred(*current.structure);
        if(storm_hull_damage::EnableHullSectionRelease&&current.cells&&!current.cells->changed.empty()){auto preview=current;if(!detachEnclosed(authored,preview).empty())result.deferred=true;}
        for(const auto*role:{&current.outer,&current.canonicalCaps,&current.interior,&current.finiteWalls})for(const auto&o:*role)if(o.first<0||size_t(o.first)>=input.objectMaterials.size())return {};
        result.payload=localTail&&!input.reset&&!input.repairPercent?input.payload:storm::ship::material::encode(current,result.fingerprint);
        if(localTail&&!input.reset&&!input.repairPercent)result.tail=input.tail;result.tail.reserve(32);
        result.canonical=canonicalMesh(current);result.render=renderMesh(current);result.volume=closedVolume(result.canonical);
        result.collision=indexFaces(result.canonical);result.materialCollision=indexFaces(result.render);result.materialCandidates.reserve(result.materialCollision.references.size());
        result.retainedSupport=indexFaces(current.outer);for(const auto&piece:current.released)result.releasedSupport.push_back(indexFaces(*piece));
        result.supportCandidates.reserve(support->index.references.size());result.supportNearby.reserve(result.retainedSupport.references.size());
        if(!storm::ship::material::currentOpenings(current,input.wood,result.openings))return {};
        result.visual=std::make_shared<const Surface>(std::move(current));result.valid=!cancel.load(std::memory_order_relaxed);
        if(pristine&&result.valid&&result.visual->cells&&storm::ship::material::convex::compatible(*result.visual->cells))pristineSurface(result.fingerprint,result.visual);
        return result;
    }
    if(input.alreadyClipped)mesh=*input.authored;
    else for(const auto&o:*input.authored){auto&triangles=mesh[o.first];
        for(const auto&triangle:o.second){if(cancel.load(std::memory_order_relaxed))return {};storm_geometry_work::checkpoint();
            struct Rim {Triangle triangle;const storm_ship_hull::Impact*owner;};
            std::vector<Triangle>pieces{triangle};std::vector<Rim>rims;
            for(const auto&impact:input.cuts)if(impact.object==o.first){std::vector<Triangle>next;
                for(const auto&piece:pieces){auto cut=storm_ship_hull::subtract(piece,impact);next.insert(next.end(),cut.surface.begin(),cut.surface.end());for(const auto&rim:cut.rim)rims.push_back({rim,&impact});}pieces=std::move(next);}
            triangles.insert(triangles.end(),pieces.begin(),pieces.end());const auto receiver=storm_ship_hull::normalized(triangle[0].normal+triangle[1].normal+triangle[2].normal);
            for(const auto&rim:rims){std::vector<Triangle>pieces{rim.triangle};
                for(const auto&impact:input.cuts)if(impact.object==o.first && &impact!=rim.owner&&storm_ship_hull::dot(receiver,impact.normal)>=.30f){std::vector<Triangle>next;
                    for(const auto&piece:pieces){auto clipped=storm_ship_hull::clipRim(piece,impact,storm_ship_hull::prism(impact));next.insert(next.end(),clipped.begin(),clipped.end());}pieces=std::move(next);}
                triangles.insert(triangles.end(),pieces.begin(),pieces.end());}}
    }
    auto visual=std::make_shared<const Surface>(timberSurface(std::move(mesh),input.wood));
    mesh=canonicalMesh(*visual);double volume=closedVolume(mesh);
    for(const auto&plane:input.planes){if(cancel.load(std::memory_order_relaxed))return {};storm_geometry_work::checkpoint(true);
        storm_ship_laser::Input step;step.surface=visual;step.wood=input.wood;step.plane=plane;step.fragmentLimit=storm_hull_damage::MaxFragmentGroups;step.enclosedFragments=input.enclosed;step.closedVolume=volume;
        Projection projection;if(!storm_ship_laser::prepare(step,projection))return {};
        if(projection.result.changed){visual=std::move(projection.kept);mesh=std::move(projection.canonical);volume=projection.keptVolume;}storm_geometry_work::checkpoint(true);}
    if(cancel.load(std::memory_order_relaxed))return {};
    storm_geometry_work::checkpoint(true);result.render=renderMesh(*visual);result.materialCollision=indexFaces(result.render);result.materialCandidates.reserve(result.materialCollision.references.size());result.collision=indexFaces(mesh);storm_geometry_work::checkpoint(true);
    if(!visual->released.empty()){result.retainedSupport=indexFaces(visual->outer);for(const auto&piece:visual->released)result.releasedSupport.push_back(indexFaces(*piece));}
    result.visual=std::move(visual);result.canonical=std::move(mesh);result.volume=volume;result.valid=true;return result;
}
catch(...) { return {}; }
}
#endif

namespace
{
enum class ColStatus { Missing, Invalid, Valid };
std::vector<uint32_t> getColData(GEOM_SERVICE &srv, const std::string_view &file_name, ColStatus *status=nullptr)
{
    std::vector<uint32_t> result;
    if(status)*status=ColStatus::Missing;
    auto ltfl = srv.OpenFile(file_name.data());
    if (ltfl.is_open())
    {
        if(status)*status=ColStatus::Invalid;
        const auto file_size = srv.FileSize(file_name.data());
        if (file_size > 0 && file_size % sizeof(uint32_t) == 0)
        {
            result.resize(file_size / sizeof(uint32_t));
            if(srv.ReadFile(ltfl, result.data(), file_size)) {
                if(status)*status=ColStatus::Valid;
            } else result.clear();
        }
    }
    srv.CloseFile(ltfl);

    return result;
}
} // namespace

struct GEOM::ColourUpdate
{
    struct Write { int vb=-1,stride=0,count=0; size_t offset=0; void *locked=nullptr; };
    std::string file;
    std::vector<uint32_t> colours;
    std::vector<Write> writes;
    bool changed=false;
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    std::vector<std::vector<IslandDraw>> islands;
    bool replaceIslands=false;
#endif
};

static bool isLocationColPath(const char *raw)
{
    if (!raw || !*raw)
        return false;
    std::string p(raw);
    for (char &c : p)
        c = (c == '\\') ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    const auto at = p.find("locations/");
    return at != std::string::npos && (at == 0 || p[at - 1] == '/');
}

// create geometry func
GEOS *CreateGeometry(const char *fname, const char *lightname, GEOM_SERVICE &srv, int32_t flags)
{
    return new GEOM(fname, lightname, srv, flags);
}

// geometry constructor does all init
GEOM::GEOM(const char *fname, const char *lightname, GEOM_SERVICE &_srv, int32_t flags) : srv(_srv)
{
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    std::string islandPath = fname ? fname : "";
    for (char& c : islandPath) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    const char* islandMode = std::getenv("STORM_METAL_ISLAND_GEOMETRY");
    const bool captureIsland = island_geometry::islandModelPath(islandPath);
    const bool refineIsland = captureIsland && (!islandMode || std::strcmp(islandMode,"0")!=0);
    std::vector<RDF_TRIANGLE> islandTriangles;
    std::vector<std::vector<uint8_t>> islandVertices;
#endif
    std::vector<uint32_t> colData;
    static const bool dynamicNoCol = []() {
        const char *v = std::getenv("STORM_METAL_DYNAMIC_NO_COL");
        return !v || std::strcmp(v, "0") != 0;
    }();
    if (lightname != nullptr && !dynamicNoCol)
    {
        colData = getColData(srv, lightname);
    }

    auto file = srv.OpenFile(fname);
    // read header
    srv.ReadFile(file, &rhead, sizeof(RDF_HEAD));
    if (rhead.version != RDF_VERSION)
        throw std::runtime_error("invalid version");

    // read names
    globname = static_cast<char *>(srv.malloc(rhead.name_size));
    srv.ReadFile(file, globname, rhead.name_size);

    names = static_cast<int32_t *>(srv.malloc(rhead.names * sizeof(int32_t)));
    srv.ReadFile(file, names, rhead.names * sizeof(int32_t));

    // load textures
    tname = static_cast<int32_t *>(srv.malloc(rhead.ntextures * sizeof(int32_t)));
    tlookup = static_cast<int32_t *>(srv.malloc(rhead.ntextures * sizeof(int32_t)));
    srv.ReadFile(file, tname, rhead.ntextures * sizeof(int32_t));

    // read materials
    auto *rmat = static_cast<RDF_MATERIAL *>(srv.malloc(sizeof(RDF_MATERIAL) * rhead.nmaterials));
    srv.ReadFile(file, rmat, sizeof(RDF_MATERIAL) * rhead.nmaterials);
    material = static_cast<MATERIAL *>(srv.malloc(sizeof(MATERIAL) * rhead.nmaterials));

    // read lights
    auto *rlig = static_cast<RDF_LIGHT *>(srv.malloc(sizeof(RDF_LIGHT) * rhead.nlights));
    srv.ReadFile(file, rlig, sizeof(RDF_LIGHT) * rhead.nlights);
    light = static_cast<LIGHT *>(srv.malloc(sizeof(LIGHT) * rhead.nlights));
    for (int32_t l = 0; l < rhead.nlights; l++)
    {
        light[l].flags = rlig[l].flags;
        light[l].type = static_cast<LIGHT_TYPE>(rlig[l].type);
        light[l].name = &globname[rlig[l].name];
        light[l].r = rlig[l].r;
        light[l].g = rlig[l].g;
        light[l].b = rlig[l].b;
        light[l].range = rlig[l].range;
        light[l].pos.x = rlig[l].pos.x;
        light[l].pos.y = rlig[l].pos.y;
        light[l].pos.z = rlig[l].pos.z;
        light[l].atten[0] = rlig[l].atten[0];
        light[l].atten[1] = rlig[l].atten[1];
        light[l].atten[2] = rlig[l].atten[2];
        light[l].inner = rlig[l].inner;
        light[l].outer = rlig[l].outer;
        light[l].falloff = rlig[l].falloff;
        light[l].dir.x = rlig[l].dir.x;
        light[l].dir.y = rlig[l].dir.y;
        light[l].dir.z = rlig[l].dir.z;
        light[l].id = srv.CreateLight(light[l]);
        srv.ActivateLight(light[l].id);
    }
    srv.free(rlig);

    // read labels
    auto *lab = static_cast<RDF_LABEL *>(srv.malloc(sizeof(RDF_LABEL) * rhead.nlabels));
    srv.ReadFile(file, lab, sizeof(RDF_LABEL) * rhead.nlabels);
    label = static_cast<LABEL *>(srv.malloc(sizeof(LABEL) * rhead.nlabels));
    for (int32_t lb = 0; lb < rhead.nlabels; lb++)
    {
        label[lb].flags = lab[lb].flags;
        label[lb].name = &globname[lab[lb].name];
        label[lb].group_name = &globname[lab[lb].group_name];
        memcpy(&label[lb].m[0][0], &lab[lb].m[0][0], sizeof(lab[lb].m));
        memcpy(&label[lb].bones[0], &lab[lb].bones[0], sizeof(lab[lb].bones));
        memcpy(&label[lb].weight[0], &lab[lb].weight[0], sizeof(lab[lb].weight));
    }
    srv.free(lab);

    // read objects
    auto *obj = static_cast<RDF_OBJECT *>(srv.malloc(sizeof(RDF_OBJECT) * rhead.nobjects));
    atriangles = static_cast<int32_t *>(srv.malloc(sizeof(int32_t) * rhead.nobjects));
    srv.ReadFile(file, obj, sizeof(RDF_OBJECT) * rhead.nobjects);
    object = static_cast<OBJECT *>(srv.malloc(sizeof(OBJECT) * rhead.nobjects));
    // The stock tavern room includes a solid yellow checker utility box in
    // its furniture group. It is not a room material or a light source.
    const bool mainMenuRoom = fname &&
        (storm::iEquals(fname, "resource\\models\\MainMenu\\MainMenu.gm") ||
         storm::iEquals(fname, "resource/models/MainMenu/MainMenu.gm"));
    for (int32_t o = 0; o < rhead.nobjects; o++)
    {
        object[o].flags = obj[o].flags;
        object[o].center.x = obj[o].center.x;
        object[o].center.y = obj[o].center.y;
        object[o].center.z = obj[o].center.z;
        object[o].radius = obj[o].radius;
        object[o].material = obj[o].material;
        object[o].ntriangles = obj[o].ntriangles;
        object[o].striangle = obj[o].striangle;
        object[o].name = &globname[obj[o].name];
        object[o].group_name = &globname[obj[o].group_name];
        if (mainMenuRoom && storm::iEquals(object[o].group_name, "root") &&
            storm::iEquals(object[o].name, "furniture") && obj[o].material >= 0 &&
            obj[o].material < rhead.nmaterials)
        {
            const auto& surface = rmat[obj[o].material];
            const int32_t baseTexture = surface.texture[0];
            if (surface.texture_type[0] == RDF_TEXTURE_TYPE::TEXTURE_BASE &&
                baseTexture >= 0 && baseTexture < rhead.ntextures &&
                storm::iEquals(&globname[tname[baseTexture]], "checker.tga"))
                object[o].flags &= ~VISIBLE;
        }
        object[o].vertex_buff = obj[o].vertex_buff;
        object[o].start_vertex = obj[o].svertex;
        object[o].num_vertices = obj[o].nvertices;
        atriangles[o] = obj[o].atriangles;
    }
    srv.free(obj);

    idx_buff = -1;
    const auto abortLoad = [&](const std::string &reason) {
        if (vbuff)
        {
            for (int32_t v = 0; v < rhead.nvrtbuffs; v++)
                srv.ReleaseVertexBuffer(vbuff[v].dev_buff);
            srv.free(vbuff);
            vbuff = nullptr;
        }
        srv.ReleaseIndexBuffer(idx_buff);
        idx_buff = -1;

        srv.free(label);
        label = nullptr;
        srv.free(object);
        object = nullptr;
        srv.free(atriangles);
        atriangles = nullptr;
        srv.free(light);
        light = nullptr;
        srv.free(material);
        material = nullptr;
        srv.free(tlookup);
        tlookup = nullptr;
        srv.free(tname);
        tname = nullptr;
        srv.free(names);
        names = nullptr;
        srv.free(globname);
        globname = nullptr;
        srv.free(rmat);
        rmat = nullptr;

        throw std::runtime_error(fmt::format("{} while loading '{}'", reason, fname));
    };

    // read triangles
    idx_buff = srv.CreateIndexBuffer(rhead.ntriangles * sizeof(RDF_TRIANGLE));
    auto *trg = static_cast<RDF_TRIANGLE *>(srv.LockIndexBuffer(idx_buff));
    const auto triangleDataSize = sizeof(RDF_TRIANGLE) * rhead.ntriangles;
    std::vector<RDF_TRIANGLE> staticAoTriangles;
    const bool wantsStaticMeshAo = lightname != nullptr && lightname[0] && dynamicNoCol && colData.empty() &&
                                   rhead.ntriangles >= 8 && !isLocationColPath(fname) && !isLocationColPath(lightname);
    if (triangleDataSize > 0)
    {
        if (!trg)
            abortLoad(fmt::format("Failed to lock index buffer ({} bytes)", triangleDataSize));
        if (!srv.ReadFile(file, trg, triangleDataSize))
        {
            srv.UnlockIndexBuffer(idx_buff);
            abortLoad(fmt::format("Failed to read index buffer ({} bytes)", triangleDataSize));
        }
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        if (captureIsland) islandTriangles.assign(trg, trg + rhead.ntriangles);
#endif
        if (wantsStaticMeshAo) staticAoTriangles.assign(trg, trg + rhead.ntriangles);
        srv.UnlockIndexBuffer(idx_buff);
    }

    auto nvertices = 0;
    // read vertex buffers
    auto *rvb = static_cast<RDF_VERTEXBUFF *>(srv.malloc(rhead.nvrtbuffs * sizeof(RDF_VERTEXBUFF)));
    srv.ReadFile(file, rvb, rhead.nvrtbuffs * sizeof(RDF_VERTEXBUFF));
    vbuff = static_cast<VERTEX_BUFFER *>(srv.malloc(rhead.nvrtbuffs * sizeof(VERTEX_BUFFER)));
    int32_t v;
    for (v = 0; v < rhead.nvrtbuffs; v++)
    {
        vbuff[v].type = rvb[v].type;
        vbuff[v].stride = sizeof(RDF_VERTEX0) + (rvb[v].type & 3) * 8 + (rvb[v].type >> 2) * 8;
        vbuff[v].size = rvb[v].size;
        vbuff[v].nverts = vbuff[v].size / vbuff[v].stride;
        vbuff[v].dev_buff = vbuff[v].nverts > 0 ? srv.CreateVertexBuffer(rvb[v].type, rvb[v].size) : -1;
        nvertices += vbuff[v].nverts;
    }
    srv.free(rvb);
    colourOffsets.resize(size_t(rhead.nvrtbuffs)+1);
    bool staticColours=lightname&&lightname[0];
    for(int32_t n=0;n<rhead.nvrtbuffs;++n){
        colourOffsets[n+1]=colourOffsets[n]+size_t(vbuff[n].nverts);
        staticColours=staticColours&&!(vbuff[n].type>>2);
    }
    if(staticColours){intrinsicColours.resize(nvertices);physicalColours.resize(nvertices);}
    // read vertices
    auto itColData = colData.begin();
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    if (captureIsland) islandVertices.resize(rhead.nvrtbuffs);
#endif
    std::vector<RDF_VERTEX0 *> lockedVertexPtrs(size_t(rhead.nvrtbuffs), nullptr);
    for (v = 0; v < rhead.nvrtbuffs; v++)
    {
        if (vbuff[v].size == 0)
            continue;
        auto *vrt = static_cast<RDF_VERTEX0 *>(srv.LockVertexBuffer(vbuff[v].dev_buff));
        if (!vrt)
        {
            for (int32_t u = 0; u < v; u++)
                if (lockedVertexPtrs[u]) srv.UnlockVertexBuffer(vbuff[u].dev_buff);
            abortLoad(fmt::format("Failed to lock vertex buffer {} ({} bytes)", v, vbuff[v].size));
        }
        lockedVertexPtrs[v] = vrt;
        if (!srv.ReadFile(file, vrt, vbuff[v].size))
        {
            for (int32_t u = 0; u <= v; u++)
                if (lockedVertexPtrs[u]) srv.UnlockVertexBuffer(vbuff[u].dev_buff);
            abortLoad(fmt::format("Failed to read vertex buffer {} ({} bytes)", v, vbuff[v].size));
        }
        for (int32_t vr = 0; vr < vbuff[v].nverts; vr++)
        {
            auto *prv = (RDF_VERTEX0 *)((uint8_t *)(vrt) + vbuff[v].stride * vr);
            if(staticColours)intrinsicColours[colourOffsets[v]+vr]=prv->color;
            if (colData.size() == nvertices)
            {
                prv->color = *itColData;
                ++itColData;
            }
            else if (staticColours && (dynamicNoCol || (lightname != nullptr && colData.empty())))
            {
                // Preserve authored vertex alpha (window transparency / ground blend)
                // and calibrate neutral unbaked RGB (0x88 ~= 0.53) for DX9 Modulate2X (*2.0)
                // so .col-free islands/forts match natural luminance without double-exposure.
                prv->color = (prv->color & 0xff000000u) | 0x00888888u;
            }
            if(staticColours)physicalColours[colourOffsets[v]+vr]=prv->color;
        }
    }

    if (staticColours && wantsStaticMeshAo && !staticAoTriangles.empty())
    {
        std::vector<storm_geom_ao::Triangle> aoTris;
        aoTris.reserve(staticAoTriangles.size());
        std::vector<storm_geom_ao::VertexRef> aoVerts{static_cast<size_t>(nvertices)};
        for (int32_t vbIdx = 0; vbIdx < rhead.nvrtbuffs; ++vbIdx)
        {
            if (!lockedVertexPtrs[vbIdx]) continue;
            const auto *basePtr = reinterpret_cast<const uint8_t *>(lockedVertexPtrs[vbIdx]);
            for (int32_t vr = 0; vr < vbuff[vbIdx].nverts; ++vr)
            {
                const auto *prv = reinterpret_cast<const RDF_VERTEX0 *>(basePtr + vbuff[vbIdx].stride * vr);
                aoVerts[colourOffsets[vbIdx] + vr] = {{prv->pos.x, prv->pos.y, prv->pos.z},
                                                      {prv->norm.x, prv->norm.y, prv->norm.z}};
            }
        }
        for (int32_t o = 0; o < rhead.nobjects; ++o)
        {
            if (!(object[o].flags & VISIBLE)) continue;
            const int32_t vbIdx = object[o].vertex_buff;
            if (vbIdx < 0 || vbIdx >= rhead.nvrtbuffs || !lockedVertexPtrs[vbIdx]) continue;
            const size_t baseVertex = colourOffsets[vbIdx] + size_t(object[o].start_vertex);
            const size_t vbEnd = colourOffsets[vbIdx + 1];
            const int32_t triEnd = object[o].striangle + object[o].ntriangles;
            for (int32_t ti = object[o].striangle; ti >= 0 && ti < triEnd && ti < rhead.ntriangles; ++ti)
            {
                const auto &tri = staticAoTriangles[ti];
                const size_t i0 = baseVertex + tri.vindex[0];
                const size_t i1 = baseVertex + tri.vindex[1];
                const size_t i2 = baseVertex + tri.vindex[2];
                if (i0 < vbEnd && i1 < vbEnd && i2 < vbEnd)
                    aoTris.push_back({aoVerts[i0].pos, aoVerts[i1].pos, aoVerts[i2].pos});
            }
        }
        const auto vis = storm_geom_ao::computeVertexSkyVisibility(std::move(aoTris), aoVerts, rhead.radius);
        for (int32_t vbIdx = 0; vbIdx < rhead.nvrtbuffs; ++vbIdx)
        {
            if (!lockedVertexPtrs[vbIdx]) continue;
            auto *basePtr = reinterpret_cast<uint8_t *>(lockedVertexPtrs[vbIdx]);
            for (int32_t vr = 0; vr < vbuff[vbIdx].nverts; ++vr)
            {
                auto *prv = reinterpret_cast<RDF_VERTEX0 *>(basePtr + vbuff[vbIdx].stride * vr);
                const float vVis = vis[colourOffsets[vbIdx] + vr];
                const uint32_t c = uint32_t(std::clamp(std::lround(0.49f * vVis * 255.0f), 4L, 255L));
                prv->color = (uint32_t(prv->color) & 0xff000000u) | (c << 16) | (c << 8) | c;
                physicalColours[colourOffsets[vbIdx] + vr] = prv->color;
            }
        }
    }

    for (v = 0; v < rhead.nvrtbuffs; v++)
    {
        if (!lockedVertexPtrs[v]) continue;
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        if (captureIsland && !(vbuff[v].type >> 2)) {
            auto* bytes = reinterpret_cast<uint8_t*>(lockedVertexPtrs[v]);
            islandVertices[v].assign(bytes, bytes + vbuff[v].size);
        }
#endif
        srv.UnlockVertexBuffer(vbuff[v].dev_buff);
    }

    // read BSP
    // rhead.flags &= ~FLAGS_BSP_PRESENT;
    if (rhead.flags & FLAGS_BSP_PRESENT)
    {
        RDF_BSPHEAD bhead;
        srv.ReadFile(file, &bhead, sizeof(RDF_BSPHEAD));

        sroot = std::vector<BSP_NODE>(bhead.nnodes);
        srv.ReadFile(file, sroot.data(), sroot.size() * sizeof(BSP_NODE));

        vrt = std::vector<CVECTOR>(bhead.nvertices);
        srv.ReadFile(file, vrt.data(), vrt.size() * sizeof(RDF_BSPVERTEX));

        btrg = std::vector<RDF_BSPTRIANGLE>(bhead.ntriangles);
        srv.ReadFile(file, btrg.data(), btrg.size() * sizeof(RDF_BSPTRIANGLE));

        if constexpr (storm::kValidateCollisionData)  {
            const bool valid = std::all_of(std::begin(btrg), std::end(btrg), [this](const auto &triangle) {
                return triangle.getIndex(0) < vrt.size() && triangle.getIndex(1) < vrt.size() &&
                       triangle.getIndex(2) < vrt.size();
            });
            if (!valid)
            {
                throw std::runtime_error(fmt::format("Detected invalid collision data while loading file '{}'", fname));
            }
        }
    }

    srv.CloseFile(file);

    for (int32_t t = 0; t < rhead.ntextures; t++) {
        const char* textureName = &globname[tname[t]];
#ifdef STORM_METAL_ROCKK2
        const char* rockMode = std::getenv("STORM_METAL_ROCKK2");
        if ((!rockMode || std::strcmp(rockMode, "0")) && storm::iEquals(textureName, "rockK2.tga")) {
            const auto alias = storm_metal::rockk2::aliases[storm_metal::rockk2::candidate(fname ? fname : "")];
            std::string selected(alias);
            tlookup[t] = srv.CreateTexture(selected.c_str());
            continue;
        }
#endif
        tlookup[t] = srv.CreateTexture(textureName);
    }
    for (int32_t m = 0; m < rhead.nmaterials; m++)
    {
        material[m].group_name = &globname[rmat[m].group_name];
        material[m].name = &globname[rmat[m].name];
        material[m].diffuse = rmat[m].diffuse;
        material[m].specular = rmat[m].specular;
        material[m].gloss = rmat[m].gloss;
        material[m].selfIllum = rmat[m].selfIllum;
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        material[m].stormMetalBakedShadowMask = 0;
        material[m].stormMetalBakedBaseShadow = false;
#endif

        // relink textures
        for (int32_t tl = 0; tl < 4; tl++)
        {
            material[m].texture_type[tl] = static_cast<TEXTURE_TYPE>(rmat[m].texture_type[tl]);
            if (rmat[m].texture_type[tl] != TEXTURE_NONE) {
                material[m].texture[tl] = tlookup[rmat[m].texture[tl]];
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
                const std::string_view textureName = &globname[tname[rmat[m].texture[tl]]];
                const auto shadow = std::string_view("shadow");
                if (std::search(textureName.begin(), textureName.end(), shadow.begin(), shadow.end(),
                                [](char lhs, char rhs) {
                                    return std::tolower(static_cast<unsigned char>(lhs)) ==
                                           std::tolower(static_cast<unsigned char>(rhs));
                                }) != textureName.end())
                    material[m].stormMetalBakedShadowMask |= uint8_t(1u << tl);
                if (tl == 0 && storm::iEquals(textureName, "shadow.tga"))
                    material[m].stormMetalBakedBaseShadow = true;
#endif
            } else
                material[m].texture[tl] = -1;
        }
    }
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
    for (int32_t o = 0; o < rhead.nobjects; ++o) {
        const auto materialIndex = object[o].material;
        if ((object[o].flags & VISIBLE) && materialIndex >= 0 && materialIndex < rhead.nmaterials &&
            material[materialIndex].stormMetalBakedBaseShadow) {
            stormMetalBakedBaseShadow = true;
            break;
        }
    }
#endif
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    if (captureIsland && !islandTriangles.empty()) {
        std::vector<island_geometry::Face> faces, appearance;
        std::vector<std::array<uint32_t,3>> faceColourIndices, appearanceIndices;
        std::vector<island_geometry::Cover> covers(rhead.nobjects);
        for (int o=0; o<rhead.nobjects; ++o) {
            const auto& ob=object[o];
            if (!(ob.flags & VISIBLE) || ob.vertex_buff<0 || ob.vertex_buff>=rhead.nvrtbuffs) continue;
            const int materialIndex=ob.material;
            if(materialIndex<0 || materialIndex>=rhead.nmaterials)continue;
            const int textureIndex=rmat[materialIndex].texture[0];
            if(textureIndex<0 || textureIndex>=rhead.ntextures)continue;
            const auto* textureName=&globname[tname[textureIndex]];
            const auto cover=island_geometry::terrainCover(textureName,refineIsland);
            if(cover==island_geometry::Cover::none)continue;
            const bool appearanceOnly=!island_geometry::refinableTerrainTexture(textureName);
            const auto& bytes=islandVertices[ob.vertex_buff]; const auto& vb=vbuff[ob.vertex_buff];
            if (bytes.empty() || vb.stride<36 || vb.stride>60) continue;
            if(vb.type<2)covers[o]=cover;
            for (int t=0; t<ob.ntriangles; ++t) {
                const int triangle=ob.striangle+t;
                if (triangle<0 || size_t(triangle)>=islandTriangles.size()) continue;
                island_geometry::Face face{}; face.object=o;face.material=ob.material;bool valid=true;
                std::array<uint32_t,3> colourIndices{};
                for (int j=0;j<3;j++) {
                    const int64_t vertex=int64_t(ob.start_vertex)+islandTriangles[triangle].vindex[j];
                    if(vertex<0 || uint64_t(vertex)*vb.stride+vb.stride>bytes.size()){valid=false;break;}
                    std::memcpy(&face.v[j],bytes.data()+size_t(vertex)*vb.stride,vb.stride);
                    colourIndices[j]=uint32_t(colourOffsets[ob.vertex_buff]+size_t(vertex));
                }
                if(valid){
                    face.appearanceOnly=appearanceOnly;
                    (appearanceOnly?appearance:faces).push_back(face);
                    (appearanceOnly?appearanceIndices:faceColourIndices).push_back(colourIndices);
                }
            }
        }
        storm_metal::weatherTerrain.capture(static_cast<GEOS *>(this),faces);
        // Jamaica's rockK1a also meets jungle, but is not a PN/weather surface.
        faces.insert(faces.end(),appearance.begin(),appearance.end());
        faceColourIndices.insert(faceColourIndices.end(),appearanceIndices.begin(),appearanceIndices.end());
        if(refineIsland)island_geometry::markCoverContacts(faces,covers);
        islandDraws.resize(rhead.nobjects);
        size_t inputTriangles=0,outputTriangles=0;
        for(int o=0;refineIsland && o<rhead.nobjects;o++) {
            std::vector<island_geometry::Face> objectFaces;for(const auto& face:faces)if(face.object==o)objectFaces.push_back(face);
            if(objectFaces.empty())continue;
            island_geometry::Surface surface(objectFaces);
            const bool contact=covers[o]!=island_geometry::Cover::none && objectFaces.front().v[0].uv[4]!=0.f;
            if(!contact && objectFaces.front().appearanceOnly)continue;
            if(!contact && std::none_of(objectFaces.begin(),objectFaces.end(),[&](const auto&f){
                return surface.splitEdge(f.v[0],f.v[1])||surface.splitEdge(f.v[1],f.v[2])||surface.splitEdge(f.v[2],f.v[0]);
            }))continue;
            const auto& original=vbuff[object[o].vertex_buff];
            bool valid=true;
            for(const auto& chunk:island_geometry::chunks(surface,objectFaces,o)) {
                IslandDraw draw;draw.stride=contact?sizeof(RDF_VERTEX2):original.stride;draw.vertices=int(chunk.vertices.size());draw.triangles=int(chunk.indices.size()/3);
                draw.vb=srv.CreateVertexBuffer(contact?2:original.type,draw.vertices*draw.stride);
                draw.ib=srv.CreateIndexBuffer(int(chunk.indices.size()*sizeof(uint16_t)));
                auto* vertices=static_cast<uint8_t*>(srv.LockVertexBuffer(draw.vb));
                auto* indices=srv.LockIndexBuffer(draw.ib);
                if(!vertices||!indices){if(vertices)srv.UnlockVertexBuffer(draw.vb);if(indices)srv.UnlockIndexBuffer(draw.ib);srv.ReleaseVertexBuffer(draw.vb);srv.ReleaseIndexBuffer(draw.ib);valid=false;break;}
                for(size_t i=0;i<chunk.vertices.size();i++)std::memcpy(vertices+i*draw.stride,&chunk.vertices[i],draw.stride);
                std::memcpy(indices,chunk.indices.data(),chunk.indices.size()*sizeof(uint16_t));
                srv.UnlockVertexBuffer(draw.vb);srv.UnlockIndexBuffer(draw.ib);islandDraws[o].push_back(draw);
            }
            if(!valid){for(const auto&draw:islandDraws[o]){srv.ReleaseVertexBuffer(draw.vb);srv.ReleaseIndexBuffer(draw.ib);}islandDraws[o].clear();}
            else {islandRenderHorizontalMargin=16;inputTriangles+=objectFaces.size();for(const auto&draw:islandDraws[o])outputTriangles+=draw.triangles;}
        }
        if(islandRenderHorizontalMargin>0){
            for(size_t i=0;i<faces.size();++i)if(!islandDraws[faces[i].object].empty()){
                islandAppearanceFaces.push_back(faces[i]);
                islandAppearanceIndices.push_back(faceColourIndices[i]);
            }
            std::fprintf(stderr,"[StormMetal] island PN terrain geometry %s: %zu -> %zu triangles; authored vertical envelope and BSP retained\n",fname,inputTriangles,outputTriangles);
        }
    }
#endif
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    for(int o=0;o<rhead.nobjects;++o){const int m=object[o].material;if(m<0||m>=rhead.nmaterials||rmat[m].texture_type[0]!=RDF_TEXTURE_TYPE::TEXTURE_BASE)continue;
        const int texture=rmat[m].texture[0];if(texture<0||texture>=rhead.ntextures)continue;
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        const std::string_view textureName=&globname[tname[texture]];
        if(storm_world_cut::terrainTextureStem(island_geometry::textureStem(textureName)))worldTerrainObjects.insert(o);
#endif
        const float thickness=storm_ship_wood::thickness(fname?fname:"",&globname[tname[texture]]);if(thickness>0)laserWoodThickness.emplace(o,thickness);}
#endif
    srv.free(rmat);
    renderColours=physicalColours;
    hadBakedColours=staticColours && colData.size()==size_t(nvertices) && !colData.empty();
    if(hadBakedColours&&lightname)lightFile=lightname;
}

bool GEOM::PrepareLightPath(const char *file)
{
    static const bool dynamicNoCol = []() {
        const char *v = std::getenv("STORM_METAL_DYNAMIC_NO_COL");
        return !v || std::strcmp(v, "0") != 0;
    }();
    if (dynamicNoCol)
        return true;
    CancelLightPath();colourFailure.clear();
    const std::string target=file?file:"";
    if(target==lightFile)return true;
    const auto fail=[&](const char *reason){colourFailure=reason;CancelLightPath();return false;};
    try {
        ColStatus status=ColStatus::Valid;
        auto colours=target.empty()?intrinsicColours:getColData(srv,target,&status);
        // Native geometry creation uses authored GM colours when no COL exists.
        // Retain that material policy; an existing corrupt/read-failed file is
        // a different state and cannot replace the prior valid appearance.
        if(status==ColStatus::Missing)colours=intrinsicColours;
        else if(status!=ColStatus::Valid)return fail("invalid-col");
        if(colours.size()!=intrinsicColours.size())return fail("vertex-count");
        const bool changed=colours!=renderColours;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
        // Active baked receivers are static models. Ship damage uses intrinsic
        // models with no COL path; never reset a live damage job to relight it.
        if(changed&&(hullOwner||laserOwner||worldOwner||worldPrepared||worldPending||
                     hullRebuildJob||hullDesiredValid||laserPending||!hullDraws.empty()||!laserFragments.empty()))
            return fail("active-damage");
#endif
        pendingColours=std::make_unique<ColourUpdate>();
        auto&pending=*pendingColours;pending.file=target;pending.colours=std::move(colours);pending.changed=changed;
        if(!changed)return true;
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        const bool refined=std::any_of(islandDraws.begin(),islandDraws.end(),[](const auto&draws){return !draws.empty();});
        if(refined){
            if(islandAppearanceFaces.size()!=islandAppearanceIndices.size())return fail("pn-source");
            auto faces=islandAppearanceFaces;
            for(size_t f=0;f<faces.size();++f)for(unsigned n=0;n<3;++n){
                const auto index=islandAppearanceIndices[f][n];
                if(index>=pending.colours.size())return fail("pn-source");
                faces[f].v[n].color=pending.colours[index];
            }
            pending.islands.resize(islandDraws.size());pending.replaceIslands=true;
            for(size_t o=0;o<islandDraws.size();++o)if(!islandDraws[o].empty()){
                std::vector<island_geometry::Face> objectFaces;
                for(const auto&face:faces)if(face.object==int(o))objectFaces.push_back(face);
                if(objectFaces.empty())return fail("pn-source");
                island_geometry::Surface surface(objectFaces);
                const auto stride=islandDraws[o].front().stride;
                const int type=(stride-sizeof(RDF_VERTEX0))/8;
                for(const auto&chunk:island_geometry::chunks(surface,objectFaces,int(o))){
                    pending.islands[o].emplace_back();auto&draw=pending.islands[o].back();
                    draw.stride=stride;draw.vertices=int(chunk.vertices.size());draw.triangles=int(chunk.indices.size()/3);
                    draw.vb=srv.CreateVertexBuffer(type,draw.vertices*draw.stride);
                    draw.ib=srv.CreateIndexBuffer(draw.triangles*3*int(sizeof(uint16_t)));
                    auto*vertices=draw.vb>=0?static_cast<uint8_t*>(srv.LockVertexBuffer(draw.vb)):nullptr;
                    auto*indices=draw.ib>=0?srv.LockIndexBuffer(draw.ib):nullptr;
                    if(!vertices||!indices){if(vertices)srv.UnlockVertexBuffer(draw.vb);if(indices)srv.UnlockIndexBuffer(draw.ib);return fail("pn-buffer");}
                    for(size_t n=0;n<chunk.vertices.size();++n)std::memcpy(vertices+n*draw.stride,&chunk.vertices[n],draw.stride);
                    std::memcpy(indices,chunk.indices.data(),chunk.indices.size()*sizeof(uint16_t));
                    srv.UnlockVertexBuffer(draw.vb);srv.UnlockIndexBuffer(draw.ib);
                }
            }
        }
#endif
        // All validation/allocation precedes these locks and the tree's commit.
        for(int v=0;v<rhead.nvrtbuffs;++v)if(vbuff[v].nverts){
            pending.writes.push_back({vbuff[v].dev_buff,vbuff[v].stride,vbuff[v].nverts,colourOffsets[v],nullptr});
            auto&write=pending.writes.back();write.locked=srv.LockVertexBuffer(write.vb);
            if(!write.locked)return fail("vertex-buffer");
        }
        return true;
    } catch(const std::exception&) { return fail("allocation-or-io"); }
}

void GEOM::CommitLightPath()
{
    if(!pendingColours)return;
    auto&pending=*pendingColours;
    for(auto&write:pending.writes){
        auto*bytes=static_cast<uint8_t*>(write.locked);
        for(int n=0;n<write.count;++n)std::memcpy(bytes+size_t(n)*write.stride+24,&pending.colours[write.offset+n],4);
        srv.UnlockVertexBuffer(write.vb);write.locked=nullptr;
    }
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    if(pending.replaceIslands)islandDraws.swap(pending.islands);
#endif
    lightFile=std::move(pending.file);
    if(pending.changed){renderColours.swap(pending.colours);++appearanceEpoch;}
    if(!lightFile.empty())hadBakedColours=true;
    CancelLightPath();
}

void GEOM::CancelLightPath()
{
    if(!pendingColours)return;
    for(auto&write:pendingColours->writes)if(write.locked)srv.UnlockVertexBuffer(write.vb);
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    for(const auto&draws:pendingColours->islands)for(const auto&draw:draws){
        if(draw.vb>=0)srv.ReleaseVertexBuffer(draw.vb);
        if(draw.ib>=0)srv.ReleaseIndexBuffer(draw.ib);
    }
#endif
    pendingColours.reset();
}

// delete all textures, buffers, memory
GEOM::~GEOM()
{
    CancelLightPath();
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    RetireHullRebuild();
    ReleaseHullDraws(hullDraws);
    ReleaseHullDraws(worldDraws);
    ReleaseHullDraws(worldCapDraws);
    ReleaseHullDraws(worldPendingDraws);
    ReleaseHullDraws(worldPendingCapDraws);
    ReleaseLaserFragments();
#endif
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
    storm_metal::weatherTerrain.clear(static_cast<GEOS *>(this));
    for(const auto& objectDraws:islandDraws)for(const auto& draw:objectDraws){srv.ReleaseVertexBuffer(draw.vb);srv.ReleaseIndexBuffer(draw.ib);}
#endif
    for (int32_t v = 0; v < rhead.nvrtbuffs; v++)
        srv.ReleaseVertexBuffer(vbuff[v].dev_buff);
    srv.free(vbuff);

    srv.ReleaseIndexBuffer(idx_buff);

    srv.free(label);
    srv.free(object);
    srv.free(atriangles);
    srv.free(light);

    srv.free(material);

    for (int32_t t = 0; t < rhead.ntextures; t++)
        srv.ReleaseTexture(tlookup[t]);
    srv.free(tlookup);
    srv.free(tname);

    srv.free(names);
    srv.free(globname);
}

// visible analyze and draw all objects
void GEOM::Draw(const PLANE *pl, int32_t np, MATERIAL_FUNC mtf) const
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    // A queued clear can outlive its Blots binding. Drive only already-requested
    // work here, before any draw state is bound; never create a new desired state.
    if(hullDesiredValid||hullContactPending||hullRebuildJob)const_cast<GEOM*>(this)->PollHullRebuild();
    // A cut exposes the inside of the opposite, potentially uncut material.
    // Scope the complete node without duplicating any geometry or closing holes.
    struct HullSurfaceScope {
        GEOM_SERVICE &service;
        bool active, previous;
        HullSurfaceScope(GEOM_SERVICE &service, bool active)
            : service(service), active(active), previous(active ? service.SetHullTwoSided(true) : false) {}
        ~HullSurfaceScope() { if (active) service.SetHullTwoSided(previous); }
    } hullSurface(srv, !hullDraws.empty());
#endif
    srv.SetIndexBuffer(idx_buff);
    for (int32_t o = 0; o < rhead.nobjects; o++)
    {
        if (!(object[o].flags & VISIBLE))
            continue;
        // clip by external planes
        int32_t cp;
        for (cp = 0; cp < np; cp++)
        {
            const auto dist = object[o].center.x * pl[cp].nrm.x + object[o].center.y * pl[cp].nrm.y +
                              object[o].center.z * pl[cp].nrm.z - pl[cp].d;
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
            if (dist > object[o].radius + islandRenderHorizontalMargin)
#else
            if (dist > object[o].radius)
#endif
                break;
            // if(dist<-object[o].radius)    break;
        }
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        // Room objects have their own culling, even when the room node is visible.
        struct CasterScope {
            GEOM_SERVICE &service;
            bool active = false;
            ~CasterScope() { if (active) service.EndOffscreenPointCaster(); }
        } caster{srv};
        if (cp < np && !(caster.active = srv.BeginOffscreenPointCaster(object[o].center, object[o].radius)))
#else
        if (cp < np)
#endif
            continue;

        auto *const vb = &vbuff[object[o].vertex_buff];
        srv.SetVertexBuffer(vb->stride, vb->dev_buff);
        srv.SetMaterial(material[object[o].material]);
        if (mtf != nullptr)
            mtf(material[object[o].material]);
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
        const auto worldDamaged=worldDraws.find(o);
        if(worldDamaged!=worldDraws.end()){
            for(const auto&draw:worldDamaged->second){srv.SetIndexBuffer(draw.ib);srv.SetVertexBuffer(draw.stride,draw.vb);srv.DrawIndexedPrimitive(0,draw.vertices,draw.stride,0,draw.triangles);}
            const auto caps=worldCapDraws.find(o);if(caps!=worldCapDraws.end()){
                auto capMaterial=material[object[o].material];capMaterial.texture_type[1]=TEXTURE_NONE;capMaterial.texture[1]=-1;
                srv.SetMaterial(capMaterial);if(mtf!=nullptr)mtf(capMaterial);
                for(const auto&draw:caps->second){srv.SetIndexBuffer(draw.ib);srv.SetVertexBuffer(draw.stride,draw.vb);srv.DrawIndexedPrimitive(0,draw.vertices,draw.stride,0,draw.triangles);}
            }
            srv.SetIndexBuffer(idx_buff);continue;
        }
        const auto damaged=hullDraws.find(o);
        if(damaged!=hullDraws.end()){
            bool cutWall=false;for(const auto&draw:damaged->second){if(draw.cutWall!=cutWall){SetHullDrawMaterial(o,draw.cutWall,mtf);cutWall=draw.cutWall;}srv.SetIndexBuffer(draw.ib);srv.SetVertexBuffer(draw.stride,draw.vb);srv.DrawIndexedPrimitive(0,draw.vertices,draw.stride,0,draw.triangles);}
            srv.SetIndexBuffer(idx_buff);continue;
        }
#endif
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        if(size_t(o)<islandDraws.size()&&!islandDraws[o].empty()) {
            for(const auto& draw:islandDraws[o]) {
                srv.SetIndexBuffer(draw.ib);srv.SetVertexBuffer(draw.stride,draw.vb);
                srv.DrawIndexedPrimitive(0,draw.vertices,draw.stride,0,draw.triangles);
            }
            srv.SetIndexBuffer(idx_buff);
            continue;
        }
#endif
        srv.DrawIndexedPrimitive(object[o].start_vertex, object[o].num_vertices, vb->stride, object[o].striangle * 3,
                                 object[o].ntriangles);
    }
}

#ifdef STORM_METAL_SHIP_HULL_DAMAGE
void GEOM::ReleaseHullDraws(std::map<int,std::vector<HullDraw>>&draws)
{
    for(auto&entry:draws)for(auto&draw:entry.second){if(draw.vb>=0)srv.ReleaseVertexBuffer(draw.vb);if(draw.ib>=0)srv.ReleaseIndexBuffer(draw.ib);}draws.clear();
}
bool GEOM::CaptureHullRebuildSource()
{
    if(hullDecodedSource)return true;
    storm_ship_laser::Mesh decoded;double authoredArea=0.;
    for(int o=0;o<rhead.nobjects;++o){if(!CaptureHullObject(o))return false;const auto&source=hullOriginals.at(o);auto&triangles=decoded[o];triangles.reserve(source.indices.size()/3);
        for(size_t n=0;n<source.indices.size();n+=3){storm_ship_hull::Triangle triangle;for(unsigned c=0;c<3;++c)triangle[c]=storm_ship_hull::decode(source.vertices.data()+size_t(source.indices[n+c])*source.stride,source.stride);authoredArea+=storm_ship_hull::area(triangle);triangles.push_back(triangle);}}
    hullDecodedSource=std::make_shared<const storm_ship_laser::Mesh>(std::move(decoded));hullAuthoredSurfaceArea=authoredArea;return true;
}
void GEOM::RetireHullRebuild()
{
    storm_geom_hull::retirement().forget(hullContactPending);
    if(!hullRebuildJob)return;
    hullRebuildJob->cancel->store(true,std::memory_order_relaxed);hullRebuildJob->retired=true;hullRebuildJob.reset();
    storm_geom_hull::retirement().collect();
}
bool GEOM::HasPendingHullRebuild() const
{
    if(hullContactPending&&!hullContactPublishing)return true;
    return hullDesiredValid&&!(hullRejectedEpoch==hullDesiredEpoch&&hullRejectedRevision==collisionRevision);
}
bool GEOM::RequestHullRebuild(uint64_t owner,const std::vector<storm_ship_hull::Impact>&cuts,const std::vector<storm_ship_laser::Plane>&planes)
try {
    if(hullContactPending||!owner||worldOwner||(hullOwner&&hullOwner!=owner)||(laserOwner&&laserOwner!=owner)||(hullDesiredValid&&hullDesiredOwner!=owner)||cuts.size()>256||planes.size()>storm_hull_damage::MaxCutRecords)return false;
    for(const auto&cut:cuts)if(!storm_ship_hull::valid(cut)||cut.object>=rhead.nobjects)return false;
    unsigned cost=0;for(const auto&plane:planes){if(!storm_ship_laser::valid(plane))return false;cost+=storm_hull_damage::cutRecordCost(plane.beams.size());if(cost>storm_hull_damage::MaxCutRecords)return false;}
    const auto signature=storm_ship_hull::signature(cuts);
    if(signature==storm_ship_hull::signature(hullCutInputs)&&storm_geom_hull::samePlanes(planes,laserPlanes)){
        // The applied legacy state is unchanged. Observe/poll a material
        // bootstrap without retiring its different kind of requested work.
        if(hullDesiredValid&&hullDesiredMaterial){PollHullRebuild();return true;}
        RetireHullRebuild();hullDesiredValid=false;return true;}
    if(!hullDesiredValid||hullDesiredOwner!=owner||hullDesiredSignature!=signature||!storm_geom_hull::samePlanes(planes,hullDesiredPlanes)){
        auto desiredCuts=cuts;auto desiredPlanes=planes;
        RetireHullRebuild();hullDesiredMaterial=false;hullDesiredCuts=std::move(desiredCuts);hullDesiredPlanes=std::move(desiredPlanes);hullDesiredOwner=owner;hullDesiredSignature=signature;hullDesiredValid=true;++hullDesiredEpoch;}
    PollHullRebuild();return !hullDesiredValid;
}
catch(...) { return false; }
void GEOM::PollHullRebuild()
{
    auto&retirement=storm_geom_hull::retirement();retirement.collect();
    if(!hullDesiredValid&&!hullContactPending)return;
    const auto rejectContact=[&](const char*phase){
        retirement.forget(hullContactPending);
        hullContactRenderFailed=true;hullContactFailureCollision=collisionRevision;
        hullContactFailureAllowance=HullFragmentAllowance();
        fmt::print(stderr,"Hull contact {} failed: generation={} collision={} material={} allowance={}; physical delta retained, retry waits for collision/allowance change.\n",
            phase,geometryGeneration,collisionRevision,hullMaterialStateRevision,hullContactFailureAllowance);
    };
    if(hullRebuildJob){auto job=hullRebuildJob;
        if(job->future.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        storm_geom_hull::Output result;try{result=job->future.get();}catch(...){}
        hullRebuildJob.reset();retirement.collect();const auto&input=*job->input;
        if(input.contactDelta){
            if(input.generation!=geometryGeneration||input.revision!=collisionRevision||
               input.materialRevision!=hullMaterialStateRevision||input.contactDelta!=hullContactPending)return;
            storm_ship_laser::Result published;
            hullContactPublishing=true;
            const bool accepted=result.valid&&result.contactProjection&&
                StageLaserProjection(input.owner,std::move(*result.contactProjection),published);
            if(accepted)CommitLaserProjection(input.owner);
            hullContactPublishing=false;
            if(!accepted){rejectContact("projection/publication");return;}
            hullContactCompleted=std::move(hullContactPending);hullContactResult=std::move(published);return;
        }
        if(input.generation==geometryGeneration&&input.epoch==hullDesiredEpoch&&input.revision==collisionRevision&&!job->cancel->load(std::memory_order_relaxed)){
            std::map<int,std::vector<HullDraw>>replacement;
            if(!result.valid||!result.visual||!UploadLaserSurface(*result.visual,replacement,nullptr,true)){hullRejectedEpoch=hullDesiredEpoch;hullRejectedRevision=collisionRevision;return;}
            // All CPU preparation and uploads succeeded. No history/event/fragment
            // append here: this replaces the retained reconstruction atomically.
            SetLaserMaterial(std::move(result.render),std::move(result.materialCollision),std::move(result.materialCandidates));
            ReleaseHullDraws(hullDraws);hullDraws=std::move(replacement);laserSurface=std::move(result.canonical);laserVisualSurface=std::move(result.visual);laserClosedVolume=result.volume;laserPrepared=true;
            laserBroadphase=std::move(result.collision.broadphase);laserCollisionTriangles=std::move(result.collision.references);laserRayCandidates.clear();laserTraceObject=laserTraceTriangle=-1;traceid=-1;
            laserRetainedSupport=std::move(result.retainedSupport);laserReleasedSupport=std::move(result.releasedSupport);laserSupportCandidates=std::move(result.supportCandidates);laserSupportNearby=std::move(result.supportNearby);
            hullCutInputs=std::move(hullDesiredCuts);laserPlanes=std::move(hullDesiredPlanes);hullSignature=hullDesiredSignature;laserOwner=laserPlanes.empty()?0:input.owner;hullOwner=(!hullCutInputs.empty()||laserOwner)?input.owner:0;
            if(input.material){hullMaterialReady=true;hullDeferredSections=result.deferred;++hullMaterialStateRevision;hullMaterialFingerprint=result.fingerprint;hullMaterialStructuralArea=result.structuralArea;hullAuthoredCells=std::move(result.cells);hullAuthoredSupport=std::move(result.support);hullStructureState=laserVisualSurface->structure;hullMaterialPayload=std::move(result.payload);hullMaterialTail=std::move(result.tail);hullMaterialOpenings=std::move(result.openings);hullMaterialRestoreVersion=hullDesiredMaterialVersion;laserPlanes.clear();hullCutInputs.clear();laserOwner=hullOwner=input.owner;
                hullContactPrepared=std::move(result.contactPrepared);hullContactState=std::make_shared<const storm::ship::material::convex::ContactSnapshot>(storm::ship::material::convex::ContactSnapshot{laserVisualSurface->cells,hullStructureState,hullMaterialStateRevision});}
            hullDesiredValid=false;++collisionRevision;return;
        }
    }
    if(hullContactPending){
        if(hullContactRenderFailed){
            if(hullContactFailureCollision==collisionRevision&&hullContactFailureAllowance==HullFragmentAllowance())return;
            hullContactRenderFailed=false;
        }
        retirement.prioritize(hullContactPending);
        if(!retirement.contactSlot())return;
        try{
            auto input=std::make_shared<storm_geom_hull::Input>();input->owner=hullOwner;input->generation=geometryGeneration;
            input->revision=collisionRevision;input->materialRevision=hullMaterialStateRevision;input->snapshot=laserVisualSurface;
            input->contactDelta=hullContactPending;input->contactPrepared=hullContactPrepared;input->contactTransform=hullContactTransform;input->wood=laserWoodThickness;
            input->contactFingerprint=hullMaterialFingerprint;input->contactStructuralArea=hullMaterialStructuralArea;input->enclosed=laserEnclosedFragments;
            auto job=std::make_shared<storm_geom_hull::Job>();job->input=input;auto cancel=job->cancel;
            job->future=std::async(std::launch::async,[input=std::move(input),cancel,allowance=storm_geometry_work::allowance()]{try{storm_geometry_work::Scope budget(allowance,cancel);return storm_geom_hull::prepare(*input,*cancel);}catch(...){return storm_geom_hull::Output{};}});
            retirement.jobs.push_back(job);hullRebuildJob=std::move(job);
            retirement.forget(hullContactPending);
        }catch(...){rejectContact("worker admission");}
        return;
    }
    if(!retirement.backgroundSlot())return;
    if(!HasPendingHullRebuild())return;
    try{
        if(!CaptureHullRebuildSource()){hullRejectedEpoch=hullDesiredEpoch;hullRejectedRevision=collisionRevision;return;}
        auto input=std::make_shared<storm_geom_hull::Input>();input->authored=hullDecodedSource;input->cuts=hullDesiredCuts;input->planes=hullDesiredPlanes;input->wood=laserWoodThickness;input->owner=hullDesiredOwner;input->generation=geometryGeneration;input->revision=collisionRevision;input->epoch=hullDesiredEpoch;input->enclosed=laserEnclosedFragments;
        input->material=hullDesiredMaterial;
        input->contactTransform=hullContactTransform;
        input->contactEnabled=hullContactTransformSet;
        if(input->material){input->payload=hullDesiredMaterialPayload;input->tail=hullDesiredMaterialTail;input->snapshot=laserVisualSurface;input->structure=hullStructureState;input->cells=hullAuthoredCells;input->support=hullAuthoredSupport;input->reset=hullDesiredMaterialReset;input->repairPercent=hullDesiredRepairPercent;input->pristine=hullCutInputs.empty()&&laserPlanes.empty()&&!hullMaterialReady&&input->payload.empty();for(int o=0;o<rhead.nobjects;++o)input->objectMaterials.push_back(uint32_t(object[o].material));}
        auto job=std::make_shared<storm_geom_hull::Job>();job->input=input;auto cancel=job->cancel;
        job->future=std::async(std::launch::async,[input=std::move(input),cancel,allowance=storm_geometry_work::allowance()]{try{storm_geometry_work::Scope budget(allowance,cancel);return storm_geom_hull::prepare(*input,*cancel);}catch(...){return storm_geom_hull::Output{};}});
        retirement.jobs.push_back(job);hullRebuildJob=std::move(job);
    }catch(...){hullRejectedEpoch=hullDesiredEpoch;hullRejectedRevision=collisionRevision;}
}
bool GEOM::PrepareHullMaterial(uint64_t owner)
{
    return RestoreHullMaterial(owner,0,{});
}
bool GEOM::SetHullContactTransform(uint64_t owner,const std::array<double,12>&transform)
{
    if(!owner||worldOwner||(hullOwner&&hullOwner!=owner)||hullContactPending)return false;
    for(double value:transform)if(!std::isfinite(value))return false;
    if(hullContactTransformSet&&transform==hullContactTransform)return true;
    hullContactTransform=transform;hullContactTransformSet=true;hullContactPrepared.reset();hullContactState.reset();
    if(hullMaterialReady&&!HasPendingHullRebuild()){
        hullDesiredMaterial=true;hullDesiredMaterialReset=false;hullDesiredRepairPercent=0.;
        hullDesiredMaterialPayload.clear();hullDesiredMaterialTail.clear();hullDesiredMaterialVersion=hullMaterialRestoreVersion;
        hullDesiredCuts.clear();hullDesiredPlanes.clear();hullDesiredOwner=owner;hullDesiredValid=true;++hullDesiredEpoch;PollHullRebuild();}
    return true;
}
bool GEOM::GetHullContactSnapshot(uint64_t owner,storm::ship::material::convex::ContactSnapshot&snapshot,
    std::shared_ptr<const storm::ship::contact::MaterialSnapshot>&prepared) const
{
    // A queued renderer/reconstruction job has not replaced physical state.
    // Keep its current contacts and mass until the new snapshot commits.
    if(!owner||owner!=hullOwner||!hullMaterialReady||!hullContactState||!hullContactPrepared)return false;
    snapshot=*hullContactState;prepared=hullContactPrepared;return snapshot.revision==hullMaterialStateRevision;
}
bool GEOM::PrepareHullContactEdit(uint64_t owner,const storm_ship_laser::Plane&field,uint64_t revision,
    storm::ship::material::convex::ContactEdit&edit,std::shared_ptr<const storm::ship::contact::MaterialSnapshot>&prepared) const
try{
    using namespace storm::ship::material;
    if(owner!=hullOwner||!hullContactState||!hullContactPrepared||hullContactCompleted||
       hullDesiredValid||laserPending||revision!=hullMaterialStateRevision)return false;
    auto candidate=convex::tryContactEdit(*hullContactState,field,laserWoodThickness,hullMaterialStructuralArea,convex::ContactLimits{});
    if(!candidate.complete||!candidate.physicalDelta||
       (hullContactPending&&(hullContactPending->released.size()+candidate.physicalDelta->released.size()>storm_hull_damage::MaxFragmentGroups||
        hullContactPending->field.beams.size()+candidate.physicalDelta->field.beams.size()>storm_hull_damage::MaxBeamSamples)))return false;
    auto next=patchContactMaterial(hullContactPrepared,candidate,hullContactTransform);if(!next)return false;
    edit=std::move(candidate);prepared=std::move(next);return true;
}catch(...){return false;}
bool GEOM::CommitHullContactEdit(uint64_t owner,const storm::ship::material::convex::ContactEdit&edit,
    const std::shared_ptr<const storm::ship::contact::MaterialSnapshot>&prepared)
try{
    if(owner!=hullOwner||!edit.complete||!edit.physicalDelta||!prepared||!hullContactState||
       hullContactCompleted||hullDesiredValid||laserPending||edit.physicalDelta->before.revision!=hullMaterialStateRevision||
       edit.physicalDelta->before.cells!=hullContactState->cells||edit.next.revision!=hullMaterialStateRevision+1)return false;
    auto state=std::make_shared<const storm::ship::material::convex::ContactSnapshot>(edit.next);
    auto pending=storm::ship::material::convex::combineContactDeltas(hullContactPending,edit.physicalDelta);
    if(!pending)return false;
    RetireHullRebuild();
    hullContactState=std::move(state);hullContactPrepared=prepared;hullStructureState=edit.next.strength;
    hullMaterialStateRevision=edit.next.revision;hullContactPending=std::move(pending);hullContactRenderFailed=false;
    storm_geom_hull::retirement().prioritize(hullContactPending);
    storm_ship_damage_trace::event("contact-commit",owner);
    // Draw/Execute submits once after the simulation phase, rather than
    // launching and cancelling a renderer worker for every contact pass.
    return true;
}catch(...){return false;}
bool GEOM::TakeHullContactResult(std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>&delta,
    storm_ship_laser::Result&result)
{
    if(!hullContactCompleted)return false;delta=std::move(hullContactCompleted);result=std::move(hullContactResult);return true;
}
bool GEOM::RestoreHullMaterial(uint64_t owner,uint64_t version,const std::string&payload)
{ return RestoreHullMaterial(owner,version,payload,{}); }
bool GEOM::RestoreHullMaterial(uint64_t owner,uint64_t version,const std::string&payload,const std::vector<storm_ship_laser::Plane>&tail)
try {
    if(!owner||worldOwner||(hullOwner&&hullOwner!=owner)||(laserOwner&&laserOwner!=owner)||tail.size()>32)return false;
    for(const auto&field:tail)if(!storm_ship_laser::valid(field))return false;
    PollHullRebuild();
    if(hullContactPending)return false;
    if(hullMaterialReady&&(payload.empty()||hullMaterialRestoreVersion==version))return true;
    if(hullMaterialReady&&version<hullMaterialRestoreVersion)return false;
    if(hullDesiredValid){if(!hullDesiredMaterial)return false;if(hullDesiredMaterialVersion==version)return false;}
    RetireHullRebuild();hullDesiredMaterial=true;hullDesiredMaterialReset=false;hullDesiredRepairPercent=0.;hullDesiredMaterialVersion=version;hullDesiredMaterialPayload=payload;hullDesiredMaterialTail=tail;
    hullDesiredOwner=owner;hullDesiredCuts=hullCutInputs;hullDesiredPlanes=laserPlanes;hullDesiredSignature=hullSignature;hullDesiredValid=true;++hullDesiredEpoch;
    PollHullRebuild();return !hullDesiredValid&&hullMaterialReady;
}catch(...){return false;}
bool GEOM::ResetHullMaterial(uint64_t owner,uint64_t version)
{
    if(hullContactPending||!owner||worldOwner||(hullOwner&&hullOwner!=owner)||(laserOwner&&laserOwner!=owner))return false;
    PollHullRebuild();if(hullMaterialReady&&hullMaterialRestoreVersion==version&&!hullDesiredValid)return true;
    if(hullDesiredValid&&hullDesiredMaterial&&hullDesiredMaterialVersion==version)return false;
    RetireHullRebuild();hullDesiredMaterial=true;hullDesiredMaterialReset=true;hullDesiredRepairPercent=0.;hullDesiredMaterialPayload.clear();hullDesiredMaterialTail.clear();hullDesiredMaterialVersion=version;
    hullDesiredOwner=owner;hullDesiredCuts.clear();hullDesiredPlanes.clear();hullDesiredSignature=0;hullDesiredValid=true;++hullDesiredEpoch;PollHullRebuild();return false;
}
bool GEOM::RepairHullMaterial(uint64_t owner,uint64_t version,double percent)
{
    if(hullContactPending||!hullMaterialReady||!owner||owner!=hullOwner||!std::isfinite(percent)||percent<=0.)return false;
    PollHullRebuild();if(hullMaterialRestoreVersion==version&&!hullDesiredValid)return true;
    if(hullDesiredValid&&(HasPendingHullRebuild()||!hullDesiredMaterial||hullDesiredMaterialReset||hullDesiredRepairPercent<=0.||version<hullDesiredMaterialVersion||percent<=hullDesiredRepairPercent))return false;
    RetireHullRebuild();hullDesiredMaterial=true;hullDesiredMaterialReset=false;hullDesiredRepairPercent=percent;hullDesiredMaterialPayload.clear();hullDesiredMaterialTail.clear();hullDesiredMaterialVersion=version;
    hullDesiredOwner=owner;hullDesiredCuts.clear();hullDesiredPlanes.clear();hullDesiredSignature=0;hullDesiredValid=true;++hullDesiredEpoch;PollHullRebuild();return false;
}
bool GEOM::RestoreLaserCuts(uint64_t owner,const std::vector<storm_ship_laser::Plane>&planes)
{
    return RequestHullRebuild(owner,hullDesiredValid?hullDesiredCuts:hullCutInputs,planes);
}
void GEOM::ClearHullCuts(uint64_t owner)
{
    if(hullMaterialReady)return; // A legacy blot owner cannot heal authoritative material.
    if(owner!=hullOwner&&(!hullDesiredValid||owner!=hullDesiredOwner))return;
    if(laserOwner||hullDesiredValid){RequestHullRebuild(owner,{},hullDesiredValid?hullDesiredPlanes:laserPlanes);return;}
    const bool changed=!hullDraws.empty()||!hullCutInputs.empty();
    if(laserPrepared&&!hullCutInputs.empty()){auto previous=std::move(hullCutInputs);hullCutInputs.clear();if(!RebuildLaserSurface(false)){hullCutInputs=std::move(previous);return;}}
    if(changed)++collisionRevision;
    ReleaseHullDraws(hullDraws);hullCutInputs.clear();hullOwner=hullSignature=0;
}
bool GEOM::CaptureHullObject(int objectIndex)
{
    if(hullOriginals.count(objectIndex))return true;
    if(objectIndex<0||objectIndex>=rhead.nobjects)return false;const auto&ob=object[objectIndex];
    if(ob.vertex_buff<0||ob.vertex_buff>=rhead.nvrtbuffs||ob.num_vertices<=0||ob.ntriangles<=0||ob.start_vertex<0||ob.striangle<0)return false;
    const auto&vb=vbuff[ob.vertex_buff];if((vb.type>>2)||vb.stride<36||vb.stride>60||ob.start_vertex+ob.num_vertices>vb.nverts||ob.striangle+ob.ntriangles>rhead.ntriangles)return false;
    auto*vertices=static_cast<uint8_t*>(srv.LockVertexBuffer(vb.dev_buff));if(!vertices)return false;
    HullOriginal source;source.type=vb.type;source.stride=vb.stride;source.vertices.assign(vertices+size_t(ob.start_vertex)*vb.stride,vertices+size_t(ob.start_vertex+ob.num_vertices)*vb.stride);srv.UnlockVertexBuffer(vb.dev_buff);
    if(!physicalColours.empty())for(int n=0;n<ob.num_vertices;++n)
        std::memcpy(source.vertices.data()+size_t(n)*vb.stride+24,&physicalColours[colourOffsets[ob.vertex_buff]+ob.start_vertex+n],4);
    auto*indices=static_cast<uint16_t*>(srv.LockIndexBuffer(idx_buff));if(!indices)return false;source.indices.assign(indices+ob.striangle*3,indices+(ob.striangle+ob.ntriangles)*3);srv.UnlockIndexBuffer(idx_buff);
    for(auto index:source.indices)if(index>=ob.num_vertices)return false;
    source.broadphase.build(source.vertices,source.stride,source.indices);hullOriginals.emplace(objectIndex,std::move(source));return true;
}
bool GEOM::SetHullCuts(uint64_t owner,const std::vector<storm_ship_hull::Impact>&cuts)
{
    if(hullMaterialReady)return owner==hullOwner;
    if(worldOwner)return false;
    if(!owner||(hullOwner&&hullOwner!=owner)||cuts.size()>256)return false;
    if(laserOwner||hullDesiredValid)return RequestHullRebuild(owner,cuts,hullDesiredValid?hullDesiredPlanes:laserPlanes);
    const auto signature=storm_ship_hull::signature(cuts);if(owner==hullOwner&&signature==hullSignature)return true;
    if(cuts.empty()){ClearHullCuts(owner);return true;}
    std::map<int,std::vector<storm_ship_hull::Impact>>groups;
    for(const auto&cut:cuts){if(!storm_ship_hull::valid(cut)||!CaptureHullObject(cut.object))return false;groups[cut.object].push_back(cut);}
    // Mount has already captured ship originals. Reuse the clipped triangles
    // below for material tracing instead of clipping the whole ship twice.
    const bool prepareMaterial=laserPrepared;storm_ship_laser::Mesh materialSource;
    if(prepareMaterial)for(int o=0;o<rhead.nobjects;++o)if(!groups.count(o)){if(!CaptureHullObject(o))return false;const auto&source=hullOriginals.at(o);auto&triangles=materialSource[o];triangles.reserve(source.indices.size()/3);
        for(size_t n=0;n<source.indices.size();n+=3){storm_ship_hull::Triangle triangle;for(unsigned c=0;c<3;++c)triangle[c]=storm_ship_hull::decode(source.vertices.data()+size_t(source.indices[n+c])*source.stride,source.stride);triangles.push_back(triangle);}}
    std::map<int,std::vector<HullDraw>>replacement;
    for(const auto&group:groups){const auto&source=hullOriginals.at(group.first);
        auto*materialTriangles=prepareMaterial?&materialSource[group.first]:nullptr;
        struct PreparedCut {storm_ship_hull::Impact impact;std::array<storm_ship_hull::Plane,10>planes;};std::vector<PreparedCut>prepared;prepared.reserve(group.second.size());
        std::vector<std::vector<const PreparedCut*>>localCuts(source.indices.size()/3);std::vector<uint32_t>candidates;
        for(const auto&cut:group.second){prepared.push_back({cut,storm_ship_hull::prism(cut)});source.broadphase.query(cut,candidates,.055f);for(auto triangle:candidates)localCuts[triangle].push_back(&prepared.back());}
        std::vector<uint8_t>vertices;std::vector<uint16_t>indices;vertices.reserve(source.vertices.size());indices.reserve(source.indices.size());
        std::unordered_map<std::string,uint16_t>weld;std::vector<int32_t>originalLookup(source.vertices.size()/source.stride,-1);bool changed=false,failed=false;
        const auto upload=[&](){if(indices.empty())return true;HullDraw draw;draw.vertices=int(vertices.size()/source.stride);draw.triangles=int(indices.size()/3);draw.stride=source.stride;draw.vb=srv.CreateVertexBuffer(source.type,int(vertices.size()));draw.ib=srv.CreateIndexBuffer(int(indices.size()*2));
            auto*v=draw.vb>=0?srv.LockVertexBuffer(draw.vb):nullptr;auto*i=draw.ib>=0?srv.LockIndexBuffer(draw.ib):nullptr;
            if(!v||!i){if(v)srv.UnlockVertexBuffer(draw.vb);if(i)srv.UnlockIndexBuffer(draw.ib);srv.ReleaseVertexBuffer(draw.vb);srv.ReleaseIndexBuffer(draw.ib);return false;}
            std::memcpy(v,vertices.data(),vertices.size());std::memcpy(i,indices.data(),indices.size()*2);srv.UnlockVertexBuffer(draw.vb);srv.UnlockIndexBuffer(draw.ib);replacement[group.first].push_back(draw);vertices.clear();indices.clear();weld.clear();std::fill(originalLookup.begin(),originalLookup.end(),-1);return true;};
        const auto appendOriginal=[&](size_t triangle){if(vertices.size()/source.stride+3>=65535&&!upload()){failed=true;return;}
            if(materialTriangles){storm_ship_hull::Triangle face;for(unsigned c=0;c<3;++c)face[c]=storm_ship_hull::decode(source.vertices.data()+size_t(source.indices[triangle*3+c])*source.stride,source.stride);materialTriangles->push_back(face);}
            for(unsigned corner=0;corner<3;corner++){auto original=source.indices[triangle*3+corner];auto&mapped=originalLookup[original];if(mapped<0){mapped=int32_t(vertices.size()/source.stride);auto*start=source.vertices.data()+size_t(original)*source.stride;vertices.insert(vertices.end(),start,start+source.stride);}indices.push_back(uint16_t(mapped));}};
        const auto append=[&](const storm_ship_hull::Triangle&triangle){if(vertices.size()/source.stride+3>=65535&&!upload()){failed=true;return;}
            if(materialTriangles)materialTriangles->push_back(triangle);
            for(const auto&vertex:triangle){std::string bytes(size_t(source.stride),'\0');storm_ship_hull::encode(vertex,reinterpret_cast<uint8_t*>(bytes.data()),source.stride);auto found=weld.find(bytes);uint16_t index;
                if(found==weld.end()){index=uint16_t(vertices.size()/source.stride);vertices.insert(vertices.end(),bytes.begin(),bytes.end());weld.emplace(std::move(bytes),index);}else index=found->second;indices.push_back(index);}};
        for(size_t triangle=0;triangle<localCuts.size();triangle++){if(localCuts[triangle].empty()){appendOriginal(triangle);if(failed)break;continue;}storm_ship_hull::Triangle original;for(unsigned corner=0;corner<3;corner++)original[corner]=storm_ship_hull::decode(source.vertices.data()+size_t(source.indices[triangle*3+corner])*source.stride,source.stride);
            struct GeneratedRim {storm_ship_hull::Triangle triangle;const PreparedCut*owner;};std::vector<storm_ship_hull::Triangle>pieces{original};std::vector<GeneratedRim>rims;bool triangleChanged=false;
            for(const auto*cut:localCuts[triangle]){std::vector<storm_ship_hull::Triangle>next;
                for(const auto&piece:pieces){auto result=storm_ship_hull::subtract(piece,cut->impact,cut->planes);triangleChanged|=result.removedArea>0;next.insert(next.end(),result.surface.begin(),result.surface.end());for(const auto&rim:result.rim)rims.push_back({rim,cut});}pieces=std::move(next);}
            changed|=triangleChanged;if(!triangleChanged)appendOriginal(triangle);else{for(const auto&piece:pieces)append(piece);const auto receiverNormal=storm_ship_hull::normalized(original[0].normal+original[1].normal+original[2].normal);
                for(const auto&rim:rims){std::vector<storm_ship_hull::Triangle>rimPieces{rim.triangle};for(const auto*cut:localCuts[triangle]){if(cut==rim.owner||storm_ship_hull::dot(receiverNormal,cut->impact.normal)<.30f)continue;std::vector<storm_ship_hull::Triangle>outside;
                        for(const auto&piece:rimPieces){auto clipped=storm_ship_hull::clipRim(piece,cut->impact,cut->planes);outside.insert(outside.end(),clipped.begin(),clipped.end());}rimPieces=std::move(outside);if(rimPieces.empty())break;}for(const auto&piece:rimPieces)append(piece);}}
            if(failed)break;
        }
        if(failed||!upload()){ReleaseHullDraws(replacement);return false;}if(changed)replacement.try_emplace(group.first);
        if(!changed){auto found=replacement.find(group.first);if(found!=replacement.end()){for(auto&draw:found->second){srv.ReleaseVertexBuffer(draw.vb);srv.ReleaseIndexBuffer(draw.ib);}replacement.erase(found);}}
    }
    // Only geometry instances own these buffers. File names are never cache keys.
    // Existing resource identities/revisions invalidate ordinary and shadow draws.
    if(prepareMaterial){auto previous=std::move(hullCutInputs);hullCutInputs=cuts;if(!RebuildLaserSurface(false,&materialSource)){hullCutInputs=std::move(previous);ReleaseHullDraws(replacement);return false;}}
    ++collisionRevision;
    ReleaseHullDraws(hullDraws);hullDraws=std::move(replacement);hullCutInputs=cuts;hullOwner=owner;hullSignature=signature;return true;
}

void GEOM::SetHullDrawMaterial(int objectIndex,bool cutWall,MATERIAL_FUNC callback) const
{
    auto appearance=material[object[objectIndex].material];
    if(cutWall){appearance.texture[0]=appearance.texture[1]=-1;appearance.texture_type[0]=appearance.texture_type[1]=TEXTURE_NONE;appearance.diffuse=.7f;appearance.specular=appearance.selfIllum=0;appearance.gloss=1;}
    srv.SetMaterial(appearance);if(callback)callback(appearance);
}
bool GEOM::UploadLaserSurface(const storm_ship_laser::Surface&surface,std::map<int,std::vector<HullDraw>>&draws,const std::set<int>*objects,bool fullHull) try
{
    // A full replacement owns every authored object, including objects that
    // vanished completely. Without an empty override Draw() falls back to the
    // original GM object and renders it alongside the detached fragment.
    if(fullHull || (objects && objects->empty()))
        for(int objectIndex=0;objectIndex<rhead.nobjects;++objectIndex)draws.try_emplace(objectIndex);
    storm_ship_laser::Mesh authored=surface.outer,walls=surface.finiteWalls;
    const auto caps=storm_ship_laser::indexFaces(surface.canonicalCaps);
    for(const auto&o:surface.interior){if(objects&&!objects->empty()&&!objects->count(o.first))continue;
        for(const auto&t:o.second)(storm_ship_laser::planarRenderCap(t,o.first,surface,caps)?walls[o.first]:authored[o.first]).push_back(t);}
    if(!UploadLaserMesh(authored,draws,objects)||!UploadLaserMesh(walls,draws,objects,true)){ReleaseHullDraws(draws);return false;}return true;
}catch(...){ReleaseHullDraws(draws);return false;}
bool GEOM::UploadLaserMesh(const storm_ship_laser::Mesh&mesh,std::map<int,std::vector<HullDraw>>&draws,const std::set<int>*objects,bool cutWall)
{
    int lockedVertex=-1,lockedIndex=-1;try{if(objects)for(int id:*objects)draws.try_emplace(id);for(const auto&entry:mesh){if(objects&&!objects->empty()&&!objects->count(entry.first))continue;auto&owned=draws[entry.first];owned.reserve(owned.size()+(entry.second.size()+21843)/21844);const auto&source=hullOriginals.at(entry.first);size_t first=0;
        while(first<entry.second.size()){const size_t count=std::min(size_t(21844),entry.second.size()-first);owned.emplace_back();auto&draw=owned.back();draw.cutWall=cutWall;draw.stride=source.stride;draw.vertices=int(count*3);draw.triangles=int(count);
            draw.vb=srv.CreateVertexBuffer(source.type,draw.vertices*draw.stride);draw.ib=srv.CreateIndexBuffer(draw.vertices*2);
            auto*v=draw.vb>=0?static_cast<uint8_t*>(srv.LockVertexBuffer(draw.vb)):nullptr;if(v)lockedVertex=draw.vb;auto*i=draw.ib>=0?static_cast<uint16_t*>(srv.LockIndexBuffer(draw.ib)):nullptr;if(i)lockedIndex=draw.ib;
            if(!v||!i){if(v){srv.UnlockVertexBuffer(draw.vb);lockedVertex=-1;}if(i){srv.UnlockIndexBuffer(draw.ib);lockedIndex=-1;}ReleaseHullDraws(draws);return false;}
            for(size_t n=0;n<count;++n)for(unsigned c=0;c<3;++c){size_t index=n*3+c;auto vertex=entry.second[first+n][c];if(cutWall){uint32_t color=vertex.color&0xff000000u;constexpr float timber[3]={.36f,.53f,.72f};for(unsigned channel=0;channel<3;++channel)color|=uint32_t(float((vertex.color>>(channel*8))&255u)*timber[channel])<<(channel*8);vertex.color=color;}storm_ship_hull::encode(vertex,v+index*draw.stride,draw.stride);i[index]=uint16_t(index);}
            srv.UnlockVertexBuffer(draw.vb);lockedVertex=-1;srv.UnlockIndexBuffer(draw.ib);lockedIndex=-1;first+=count;
        }
    }return true;}catch(...){if(lockedVertex>=0)srv.UnlockVertexBuffer(lockedVertex);if(lockedIndex>=0)srv.UnlockIndexBuffer(lockedIndex);ReleaseHullDraws(draws);return false;}
}
bool GEOM::RebuildLaserSurface(bool upload,storm_ship_laser::Mesh *preparedSource)
{
    storm_geom_hull::Input input;
    if(preparedSource){input.authored=std::make_shared<const storm_ship_laser::Mesh>(std::move(*preparedSource));input.alreadyClipped=true;}
    else{if(!CaptureHullRebuildSource())return false;input.authored=hullDecodedSource;}
    input.cuts=hullCutInputs;input.planes=laserPlanes;input.wood=laserWoodThickness;input.enclosed=laserEnclosedFragments;
    const std::atomic<bool> cancel{false};auto result=storm_geom_hull::prepare(input,cancel);if(!result.valid)return false;
    std::map<int,std::vector<HullDraw>>replacement;if(upload&&(!result.visual||!UploadLaserSurface(*result.visual,replacement,nullptr,true)))return false;
    SetLaserMaterial(std::move(result.render),std::move(result.materialCollision),std::move(result.materialCandidates));
    laserSurface=std::move(result.canonical);laserVisualSurface=std::move(result.visual);laserClosedVolume=result.volume;laserPrepared=true;
    if(upload){ReleaseHullDraws(hullDraws);hullDraws=std::move(replacement);laserRetainedSupport=std::move(result.retainedSupport);laserReleasedSupport=std::move(result.releasedSupport);
        laserBroadphase=std::move(result.collision.broadphase);laserCollisionTriangles=std::move(result.collision.references);laserRayCandidates.clear();++collisionRevision;laserTraceObject=laserTraceTriangle=-1;}
    return true;
}
void GEOM::SetLaserMaterial(storm_ship_laser::Mesh &&surface, storm_ship_laser::FaceIndex &&collision, std::vector<uint32_t> &&candidates)
{
    // Publication only moves prepared values; ray scratch is retained between queries.
    laserMaterialSurface=std::move(surface);laserMaterialCollision=std::move(collision);laserMaterialCandidates=std::move(candidates);
}
void GEOM::ClearLaserMaterial()
{
    laserMaterialSurface.clear();laserMaterialCollision={};laserMaterialCandidates=std::vector<uint32_t>{};
}
void GEOM::RebuildLaserCollision()
{
    std::vector<storm_ship_hull::Bounds>boxes;laserCollisionTriangles.clear();laserRayCandidates.clear();
    const auto&surface=worldOwner?worldSurface:laserSurface;
    for(const auto&entry:surface)for(size_t n=0;n<entry.second.size();++n){const auto&t=entry.second[n];storm_ship_hull::Bounds box{t[0].position,t[0].position};for(unsigned c=1;c<3;++c)box=storm_ship_hull::merge(box,{t[c].position,t[c].position});boxes.push_back(box);laserCollisionTriangles.emplace_back(entry.first,uint32_t(n));}
    laserBroadphase.build(boxes);
    ++collisionRevision;
}
bool GEOM::CutByLaser(uint64_t owner,const storm_ship_laser::Plane&plane,storm_ship_laser::Result&result,unsigned fragmentLimit,const storm_ship_laser::SupportSpan *support)
{
    storm_ship_laser::Input input;storm_ship_laser::Projection projection;result={};if(!CaptureLaserInput(owner,plane,fragmentLimit,support,input)||!(hullMaterialReady?storm::ship::material::prepare(input,projection):storm_ship_laser::prepare(input,projection))||!StageLaserProjection(owner,std::move(projection),result))return false;CommitLaserProjection(owner);return true;
}
bool GEOM::CaptureLaserInput(uint64_t owner,const storm_ship_laser::Plane&plane,unsigned fragmentLimit,const storm_ship_laser::SupportSpan*support,storm_ship_laser::Input&input)
{
    if(HasPendingHullRebuild())return false;
    if(worldOwner||!owner||!storm_ship_laser::valid(plane)||(hullOwner&&owner!=hullOwner)||(laserOwner&&owner!=laserOwner)||(!hullMaterialReady&&!storm_hull_damage::canAppendCut(laserPlanes,plane.beams.size())))return false;
    if(!laserPrepared&&!RebuildLaserSurface(false))return false;size_t active=0;for(const auto&batch:laserFragments)active+=batch.fragments.size();if(active>storm_hull_damage::MaxFragmentBuffers)return false;
    bool physicalContact=plane.beams.empty();if(!physicalContact)for(const auto&beam:plane.beams){laserMaterialCollision.broadphase.queryBounds(storm_ship_laser::beamBounds(beam),laserMaterialCandidates);if(!laserMaterialCandidates.empty()){physicalContact=true;break;}}
    storm_ship_laser::Input next;next.surface=laserVisualSurface;next.structure=hullStructureState;next.wood=laserWoodThickness;next.plane=plane;next.fragmentLimit=std::min({fragmentLimit,storm_hull_damage::MaxFragmentGroups,unsigned(storm_hull_damage::MaxFragmentBuffers-active)});next.closedVolume=laserClosedVolume;next.generation=geometryGeneration;next.revision=collisionRevision;next.materialRevision=HullMaterialRevision();next.fingerprint=hullMaterialFingerprint;next.materialTailCount=unsigned(hullMaterialTail.size());next.structuralArea=hullMaterialStructuralArea;next.physicalContact=physicalContact;next.hasDeferredSections=hullDeferredSections;next.realizeMechanicalCrush=true;next.hasSupport=support!=nullptr;if(support)next.support=*support;next.enclosedFragments=laserEnclosedFragments&&!support;next.contactTransform=hullContactTransform;next.contactPrepared=hullContactPrepared;input=std::move(next);return true;
}
bool GEOM::StageLaserProjection(uint64_t owner,storm_ship_laser::Projection&&projection,storm_ship_laser::Result&result)
{
    result={};if(HasPendingHullRebuild()||!owner||worldOwner||(laserOwner&&owner!=laserOwner)||(hullOwner&&owner!=hullOwner)||projection.generation!=geometryGeneration||projection.revision!=collisionRevision||projection.materialRevision!=HullMaterialRevision()||(laserPendingOwner&&laserPendingOwner!=owner))return false;
    if(hullContactPending&&(!hullContactPublishing||projection.contactDelta!=hullContactPending))return false;
    DiscardLaserProjection(owner);if(!projection.result.changed){try{if(projection.result.stateChanged&&(!hullMaterialReady||!projection.structure))return false;result=projection.result;laserPending=std::make_unique<storm_ship_laser::Projection>(std::move(projection));laserPendingOwner=owner;return true;}catch(...){return false;}}
    if(!projection.kept||projection.result.fragments.size()!=projection.fragmentRender.size()||projection.fragmentWalls.size()!=projection.fragmentRender.size()||!storm_ship_laser::valid(projection.plane)||(!hullMaterialReady&&!storm_hull_damage::canAppendCut(laserPlanes,projection.plane.beams.size())))return false;
    std::map<int,std::vector<HullDraw>>replacement;LaserBatch batch;try{
        laserPlanes.reserve(laserPlanes.size()+1);laserFragments.reserve(laserFragments.size()+1);batch.fragments.resize(projection.fragmentRender.size());auto pending=std::make_unique<storm_ship_laser::Projection>(std::move(projection));
        uint64_t serial=laserSerial;if(serial>UINT64_MAX-batch.fragments.size()-1)return false;if(!batch.fragments.empty())batch.id=++serial;pending->result.fragment=batch.id;for(size_t n=0;n<batch.fragments.size();++n){pending->result.fragments[n].fragment=batch.fragments[n].id=++serial;batch.fragments[n].physical=storm_ship_laser::standaloneFragment(std::move(pending->fragmentRender[n]),std::move(pending->fragmentWalls[n]));}auto published=pending->result;
        if(!UploadLaserSurface(*pending->kept,replacement,&pending->changedObjects))return false;for(size_t n=0;n<batch.fragments.size();++n)if(!UploadLaserSurface(*batch.fragments[n].physical.surface,batch.fragments[n].draws)){for(auto&fragment:batch.fragments)ReleaseHullDraws(fragment.draws);ReleaseHullDraws(replacement);return false;}
        result=std::move(published);laserPending=std::move(pending);laserPendingDraws=std::move(replacement);laserPendingBatch=std::move(batch);laserPendingSerial=serial;laserPendingOwner=owner;return true;
    }catch(...){for(auto&fragment:batch.fragments)ReleaseHullDraws(fragment.draws);ReleaseHullDraws(replacement);return false;}
}
void GEOM::CommitLaserProjection(uint64_t owner)
{
    if(!laserPending||owner!=laserPendingOwner)return;if(laserPending->revision!=collisionRevision||laserPending->generation!=geometryGeneration||laserPending->materialRevision!=HullMaterialRevision()){DiscardLaserProjection(owner);return;}
    const bool paid=hullContactPublishing&&laserPending->contactDelta==hullContactPending;
    if(hullMaterialReady)hullDeferredSections=laserPending->hasDeferredSections;
    if(!laserPending->result.changed){
        if(laserPending->result.stateChanged){
            // Subcritical damage changes only bounded graph values. Keep all
            // rendered/collision meshes and GPU buffers, while sharing the
            // same material revision fence and SAVE transaction as a fracture.
            hullStructureState=std::move(laserPending->structure);
            if(laserPending->materialPayload.empty())hullMaterialTail.push_back(std::move(laserPending->plane));else{hullMaterialPayload=std::move(laserPending->materialPayload);hullMaterialTail.clear();}
            if(!paid)++hullMaterialStateRevision;
            if(hullContactState)hullContactState=std::make_shared<const storm::ship::material::convex::ContactSnapshot>(storm::ship::material::convex::ContactSnapshot{hullContactState->cells,hullStructureState,hullMaterialStateRevision,hullContactState->retainedSupports});
        }
        DiscardLaserProjection(owner);return;
    }
    const bool rejectedHull=hullDesiredValid&&!HasPendingHullRebuild();
    SetLaserMaterial(std::move(laserPending->render),std::move(laserPending->materialCollision),std::move(laserPending->materialCandidates));
    auto projection=std::move(laserPending);
    if(projection->changedObjects.empty()){ReleaseHullDraws(hullDraws);hullDraws=std::move(laserPendingDraws);}
    else{
        // Local ablation uploads only affected authored objects. Empty entries
        // deliberately suppress their original GM draws when fully removed.
        std::map<int,std::vector<HullDraw>>retired;
        for(int id:projection->changedObjects){auto old=hullDraws.extract(id);if(!old.empty())retired.insert(std::move(old));}
        hullDraws.merge(laserPendingDraws);ReleaseHullDraws(retired);
    }
    laserSurface=std::move(projection->canonical);laserVisualSurface=std::move(projection->kept);laserClosedVolume=projection->keptVolume;laserEnclosedFragments=projection->enclosedFragments;
    if(hullMaterialReady){if(!paid)++hullMaterialStateRevision;hullStructureState=projection->structure?std::move(projection->structure):laserVisualSurface->structure;if(projection->materialPayload.empty())hullMaterialTail.push_back(std::move(projection->plane));else{hullMaterialPayload=std::move(projection->materialPayload);hullMaterialTail.clear();}
        hullContactPrepared=std::move(projection->contactPrepared);hullContactState=std::make_shared<const storm::ship::material::convex::ContactSnapshot>(storm::ship::material::convex::ContactSnapshot{laserVisualSurface->cells,hullStructureState,hullMaterialStateRevision});}
    else laserPlanes.push_back(std::move(projection->plane));laserOwner=hullOwner=owner;
    laserBroadphase=std::move(projection->collision.broadphase);laserCollisionTriangles=std::move(projection->collision.references);laserRayCandidates.clear();laserTraceObject=laserTraceTriangle=-1;laserRetainedSupport=std::move(projection->retainedSupport);laserReleasedSupport=std::move(projection->releasedSupport);laserSupportCandidates=std::move(projection->supportCandidates);laserSupportNearby=std::move(projection->supportNearby);laserSerial=laserPendingSerial;if(!laserPendingBatch.fragments.empty())laserFragments.push_back(std::move(laserPendingBatch));laserPendingOwner=laserPendingSerial=0;++collisionRevision;
    // A later accepted cut invalidates a remembered failed snapshot. Its next
    // caller must capture current history rather than resurrect the old planes.
    if(rejectedHull){hullDesiredValid=false;++hullDesiredEpoch;}
}
void GEOM::DiscardLaserProjection(uint64_t owner)
{
    if(laserPendingOwner&&owner!=laserPendingOwner)return;ReleaseHullDraws(laserPendingDraws);for(auto&fragment:laserPendingBatch.fragments)ReleaseHullDraws(fragment.draws);laserPendingBatch={};laserPending.reset();laserPendingOwner=laserPendingSerial=0;
}
void GEOM::RefreshLaserSupportMemo(uint64_t owner) const
{
    const bool pending=owner==hullOwner&&hullContactPending&&hullContactState;
    if(laserSupportMemoOwner!=owner||laserSupportMemoSurface!=laserVisualSurface||
       laserSupportMemoContact!=hullContactState||laserSupportMemoPending!=pending)
    {
        laserSupportMemo.clear();
        laserSupportMemoOwner=owner;
        laserSupportMemoSurface=laserVisualSurface;
        laserSupportMemoContact=hullContactState;
        laserSupportMemoPending=pending;
    }
}
bool GEOM::IsLaserSupportRetained(uint64_t owner,const storm_ship_hull::Vec3&point) const
{
    RefreshLaserSupportMemo(owner);
    const bool finite=std::isfinite(point.x)&&std::isfinite(point.y)&&std::isfinite(point.z);
    const std::array<float,3> key{point.x,point.y,point.z};
    if(finite){const auto found=laserSupportMemo.find(key);if(found!=laserSupportMemo.end())return found->second!=0;}
    bool retained;
    if(owner==hullOwner&&hullContactPending&&hullContactState){
        retained=false;const storm_ship_hull::Vec3 pad{.025f,.025f,.025f};
        storm::ship::material::convex::forEachRetainedPiece(*hullContactState,{point-pad,point+pad},[&](const auto&piece){
            bool inside=true;for(const auto&face:piece.faces)inside&=storm_ship_hull::dot(face.plane.normal,point)<=face.plane.distance+.025f;
            retained|=inside;});}
    else retained=owner!=laserOwner||!laserVisualSurface||storm_ship_laser::supportRetained(*laserVisualSurface,laserRetainedSupport,laserReleasedSupport,point,&laserSupportCandidates,&laserSupportNearby);
    if(finite){if(laserSupportMemo.size()>=4096)laserSupportMemo.clear();laserSupportMemo[key]=retained;}
    return retained;
}
void GEOM::QueryLaserSupport(uint64_t owner,const storm_ship_hull::Vec3*points,unsigned char*retained,size_t count) const
{
    // Pending physical edits retain their existing scalar predicate. Only the
    // committed immutable surface is shared with joined numeric workers.
    if (count < 16 || (owner==hullOwner && hullContactPending && hullContactState))
    {
        for (size_t i=0;i<count;++i) retained[i]=IsLaserSupportRetained(owner,points[i]);
        return;
    }
    const auto surface=laserVisualSurface;
    if (owner!=laserOwner || !surface || (!surface->checkpointed && surface->released.empty()))
    {
        std::fill_n(retained,count,1);
        return;
    }
    RefreshLaserSupportMemo(owner);
    std::vector<size_t> missing;
    missing.reserve(count);
    for(size_t i=0;i<count;++i)
    {
        const auto &p=points[i];
        const bool finite=std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);
        const auto found=finite?laserSupportMemo.find({p.x,p.y,p.z}):laserSupportMemo.end();
        if(found!=laserSupportMemo.end())retained[i]=found->second;
        else missing.push_back(i);
    }
    if(missing.empty())return;
    storm_geometry_work::ParallelGroup group;
    if(!group.acquired)
    {
        for(size_t i=0;i<count;++i) retained[i]=IsLaserSupportRetained(owner,points[i]);
        return;
    }
    struct Scratch { std::vector<uint32_t> candidates,nearby;std::exception_ptr error; };
    std::array<Scratch,4> scratch;
    MetalCpuParallelFor(scratch.size(),[&](size_t chunk) noexcept {
        auto &local=scratch[chunk];
        try
        {
            for(size_t n=chunk;n<missing.size();n+=scratch.size())
            {
                const size_t i=missing[n];
                retained[i]=storm_ship_laser::supportRetained(*surface,laserRetainedSupport,laserReleasedSupport,
                    points[i],&local.candidates,&local.nearby);
            }
        }
        catch(...) { local.error=std::current_exception(); }
    });
    for(const auto &local:scratch) if(local.error) std::rethrow_exception(local.error);
    if(laserSupportMemo.size()+missing.size()>4096)laserSupportMemo.clear();
    for(const size_t i:missing)
    {
        const auto &p=points[i];
        if(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&laserSupportMemo.size()<4096)
            laserSupportMemo[{p.x,p.y,p.z}]=retained[i];
    }
}
float GEOM::TraceHullContact(VERTEX&start,VERTEX&finish,bool publish)
{
    using namespace storm_ship_hull;
    const Vec3 a{start.x,start.y,start.z},b{finish.x,finish.y,finish.z},direction=b-a;
    float nearest=2.f;if(publish)hullContactTraceValid=false;
    storm::ship::material::convex::forEachRetainedPiece(*hullContactState,merge(Bounds{a,a},{b,b}),[&](const auto&piece){
        float low=0,high=1;const storm::ship::material::convex::Face*entry=nullptr,*exit=nullptr;
        for(const auto&face:piece.faces){
            const float distance=face.plane.distance-dot(face.plane.normal,a),slope=dot(face.plane.normal,direction);
            if(std::abs(slope)<1.e-12f){if(distance<0)return;continue;}
            const float at=distance/slope;
            if(slope<0){if(at>low){low=at;entry=&face;}}else if(at<high){high=at;exit=&face;}
            if(low>high)return;}
        const auto*face=entry?entry:exit;const float at=entry?low:high;
        if(!face||face->vertices.size()<3||at<0||at>1||at>=nearest||face->object<0||face->object>=rhead.nobjects||
           !(object[face->object].flags&COLLISION_ENABLE))return;
        nearest=at;if(!publish)return;hullContactTrace={};hullContactTrace.obj=face->object;hullContactTrace.trg=-1;
        hullContactTrace.plane.nrm={face->plane.normal.x,face->plane.normal.y,face->plane.normal.z};hullContactTrace.plane.d=face->plane.distance;
        for(unsigned n=0;n<3;++n){const auto p=face->vertices[n].position;hullContactTrace.vrt[n]={p.x,p.y,p.z};}
        hullContactTraceValid=true;
    });return nearest;
}
bool GEOM::ClipHullContact(const PLANE*planes,int32_t nplanes,const VERTEX&center,float radius,ADD_POLYGON_FUNC addpoly)
{
    if(nplanes<0||nplanes>64||(nplanes&&!planes)||!std::isfinite(radius)||radius<0)return false;
    using namespace storm_ship_hull;
    const Vec3 origin{center.x,center.y,center.z},extent{radius,radius,radius};
    bool stopped=false;
    storm::ship::material::convex::forEachRetainedPiece(*hullContactState,{origin-extent,origin+extent},[&](const auto&piece){
        if(stopped)return;
        for(const auto&face:piece.faces){
            if(face.object<0||face.object>=rhead.nobjects||!(object[face.object].flags&COLLISION_ENABLE))continue;
            for(size_t triangle=1;triangle+1<face.vertices.size()&&!stopped;++triangle){
                std::array<VERTEX,68>polygon{},clipped{};int count=3;
                const Vec3 vertices[]{face.vertices[0].position,face.vertices[triangle].position,face.vertices[triangle+1].position};
                Bounds bounds{vertices[0],vertices[0]};for(unsigned n=0;n<3;++n){polygon[n]={vertices[n].x,vertices[n].y,vertices[n].z};bounds=merge(bounds,{vertices[n],vertices[n]});}
                const float x=std::clamp(center.x,bounds.lo.x,bounds.hi.x)-center.x,
                    y=std::clamp(center.y,bounds.lo.y,bounds.hi.y)-center.y,z=std::clamp(center.z,bounds.lo.z,bounds.hi.z)-center.z;
                if(x*x+y*y+z*z>radius*radius)continue;
                for(int plane=0;plane<nplanes&&count;++plane){
                    const auto&p=planes[plane];int kept=0;
                    const auto distance=[&](const VERTEX&v){return p.nrm.x*v.x+p.nrm.y*v.y+p.nrm.z*v.z-p.d;};
                    for(int n=0;n<count;++n){const auto&a=polygon[n],&b=polygon[(n+1)%count];const float da=distance(a),db=distance(b);
                        if(da<=0)clipped[kept++]=a;
                        if((da<0&&db>0)||(da>0&&db<0)){const float t=da/(da-db);clipped[kept++]={a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t};}}
                    polygon.swap(clipped);count=kept;
                }
                if(count){hullContactTrace={};hullContactTrace.obj=face.object;hullContactTrace.trg=-1;
                    hullContactTrace.plane.nrm={face.plane.normal.x,face.plane.normal.y,face.plane.normal.z};hullContactTrace.plane.d=face.plane.distance;
                    for(unsigned n=0;n<3;++n)hullContactTrace.vrt[n]={vertices[n].x,vertices[n].y,vertices[n].z};hullContactTraceValid=true;
                    if(!addpoly||!addpoly(polygon.data(),count))stopped=true;}
            }
        }
    });return stopped;
}
bool GEOM::DrawLaserFragment(uint64_t owner,uint64_t id) const
{
    if(owner!=laserOwner)return false;
    const auto draw=[&](const LaserFragment&fragment){
        for(const auto&entry:fragment.draws){if(!(object[entry.first].flags&VISIBLE))continue;bool cutWall=false;SetHullDrawMaterial(entry.first,false);
            for(const auto&draw:entry.second){if(draw.cutWall!=cutWall){SetHullDrawMaterial(entry.first,draw.cutWall);cutWall=draw.cutWall;}srv.SetIndexBuffer(draw.ib);srv.SetVertexBuffer(draw.stride,draw.vb);srv.DrawIndexedPrimitive(0,draw.vertices,draw.stride,0,draw.triangles);}}
    };
    for(const auto&batch:laserFragments)for(const auto&fragment:batch.fragments)if(batch.id==id||fragment.id==id){const bool previous=srv.SetHullTwoSided(true);
        if(batch.id==id)for(const auto&child:batch.fragments)draw(child);else draw(fragment);
        srv.SetHullTwoSided(previous);srv.SetIndexBuffer(idx_buff);return true;}
    return false;
}
bool GEOM::TraceLaserFragment(uint64_t owner,uint64_t generation,uint64_t token,const storm_ship_hull::Vec3&start,const storm_ship_hull::Vec3&end,float&fraction,storm_ship_hull::Vec3&normal) const
{
    fraction=2;normal={};if(!owner||owner!=laserOwner||generation!=geometryGeneration||!token)return false;
    for(const auto&batch:laserFragments)for(const auto&fragment:batch.fragments)if(fragment.id==token)return storm_ship_laser::traceFragment(fragment.physical,start,end,fraction,normal);return false;
}
bool GEOM::CaptureFragmentInput(uint64_t owner,uint64_t generation,uint64_t token,const storm_ship_laser::Plane&plane,unsigned successorLimit,storm_ship_laser::FragmentInput&input) const
{
    if(!owner||owner!=laserOwner||generation!=geometryGeneration||!token||!successorLimit||!storm_ship_laser::valid(plane))return false;
    size_t active=0;const LaserFragment*found=nullptr;for(const auto&batch:laserFragments)for(const auto&fragment:batch.fragments){++active;if(fragment.id==token)found=&fragment;}
    if(!found||!found->physical.surface||active>storm_hull_damage::MaxFragmentBuffers)return false;
    try{storm_ship_laser::FragmentInput next;next.owner=owner;next.generation=generation;next.token=token;next.successorLimit=std::min(successorLimit,unsigned(storm_hull_damage::MaxFragmentBuffers-active+1));
        next.input.surface=found->physical.surface;next.input.plane=plane;next.input.fragmentLimit=next.successorLimit;next.input.generation=generation;next.input.revision=token;next.input.enclosedFragments=true;input=std::move(next);return true;
    }catch(...){return false;}
}
bool GEOM::ReplaceLaserFragment(uint64_t owner,storm_ship_laser::FragmentProjection&&projection,std::vector<storm_ship_laser::Fragment>&successors)
{
    if(!owner||owner!=laserOwner||projection.owner!=owner||projection.generation!=geometryGeneration||!projection.token||!projection.changed||laserPending)return false;
    size_t active=0,batchIndex=0,fragmentIndex=0;bool found=false;
    for(size_t b=0;b<laserFragments.size();++b)for(size_t f=0;f<laserFragments[b].fragments.size();++f){++active;if(laserFragments[b].fragments[f].id==projection.token){batchIndex=b;fragmentIndex=f;found=true;}}
    if(!found||active-1+projection.successors.size()>storm_hull_damage::MaxFragmentBuffers||projection.successors.size()>UINT64_MAX-laserSerial)return false;
    std::vector<LaserFragment>replacement;std::vector<storm_ship_laser::Fragment>published;
    try{replacement.resize(projection.successors.size());published.reserve(replacement.size());auto&batch=laserFragments[batchIndex];batch.fragments.reserve(batch.fragments.size()-1+replacement.size());
        uint64_t serial=laserSerial;for(size_t n=0;n<replacement.size();++n){auto&piece=projection.successors[n];if(!piece.surface)return false;replacement[n].id=++serial;replacement[n].physical=std::move(piece);auto properties=replacement[n].physical.properties;properties.fragment=replacement[n].id;published.push_back(properties);}
        for(auto&fragment:replacement)if(!UploadLaserSurface(*fragment.physical.surface,fragment.draws)){for(auto&prepared:replacement)ReleaseHullDraws(prepared.draws);return false;}
        // No allocation or upload after this boundary: retire exactly this token.
        ReleaseHullDraws(batch.fragments[fragmentIndex].draws);batch.fragments.erase(batch.fragments.begin()+fragmentIndex);for(auto&fragment:replacement)batch.fragments.push_back(std::move(fragment));
        if(batch.fragments.empty())laserFragments.erase(laserFragments.begin()+batchIndex);laserSerial=serial;successors=std::move(published);return true;
    }catch(...){for(auto&fragment:replacement)ReleaseHullDraws(fragment.draws);return false;}
}
void GEOM::ReleaseLaserFragment(uint64_t owner,uint64_t id)
{
    if(owner!=laserOwner)return;
    for(auto batch=laserFragments.begin();batch!=laserFragments.end();++batch){if(batch->id==id){for(auto&fragment:batch->fragments)ReleaseHullDraws(fragment.draws);laserFragments.erase(batch);return;}
        for(auto fragment=batch->fragments.begin();fragment!=batch->fragments.end();++fragment)if(fragment->id==id){ReleaseHullDraws(fragment->draws);batch->fragments.erase(fragment);if(batch->fragments.empty())laserFragments.erase(batch);return;}}
}
void GEOM::ReleaseLaserFragments()
{
    DiscardLaserProjection(laserPendingOwner);
    for(auto&batch:laserFragments)for(auto&fragment:batch.fragments)ReleaseHullDraws(fragment.draws);laserFragments.clear();
}
void GEOM::ClearLaserCuts(uint64_t owner)
{
    if(hullMaterialReady)return; // Explicit repair/reset uses the versioned material transaction.
    if((laserOwner&&owner==laserOwner)||(hullDesiredValid&&owner==hullDesiredOwner)){RetireHullRebuild();hullDesiredValid=false;++hullDesiredEpoch;}
    if(!laserOwner||owner!=laserOwner)return;ReleaseLaserFragments();laserPlanes.clear();laserSurface.clear();laserVisualSurface={};ClearLaserMaterial();laserOwner=0;laserPrepared=false;laserEnclosedFragments=true;laserClosedVolume=0;laserRetainedSupport={};laserReleasedSupport.clear();laserCollisionTriangles.clear();laserRayCandidates.clear();laserBroadphase.build(std::vector<storm_ship_hull::Bounds>{});laserTraceObject=laserTraceTriangle=-1;++collisionRevision;
    ReleaseHullDraws(hullDraws);hullSignature=0;const auto inputs=hullCutInputs;SetHullCuts(owner,inputs);if(!laserPrepared)RebuildLaserSurface(false);
}

bool GEOM::CaptureWorldSurface(bool terrainModel)
{
    if(worldPrepared)return terrainModel==worldTerrainModel;
    storm_ship_laser::Mesh terrain,stone;
    for(int o=0;o<rhead.nobjects;++o){const auto&ob=object[o];
        if(!(ob.flags&(VISIBLE|COLLISION_ENABLE))||!ob.ntriangles)continue;
        if(!CaptureHullObject(o))return false;
        const auto&source=hullOriginals.at(o);auto&destination=(terrainModel&&worldTerrainObjects.count(o)?terrain:stone)[o];
#ifdef STORM_METAL_ISLAND_GEOMETRY_BRIDGE
        if(size_t(o)<islandDraws.size()&&!islandDraws[o].empty()){
            // PN render buffers may have a newer palette/welding. The physical
            // source retains the original face attributes and triangle order.
            std::vector<island_geometry::Face> faces;
            for(const auto&face:islandAppearanceFaces)if(face.object==o)faces.push_back(face);
            if(faces.empty())return false;
            island_geometry::Surface surface(faces);
            for(const auto&face:faces){const auto vertices=surface.refine(face);
                for(size_t n=0;n<vertices.size();n+=3){storm_ship_hull::Triangle triangle;
                    for(unsigned c=0;c<3;++c)triangle[c]=storm_ship_hull::decode(reinterpret_cast<const uint8_t*>(&vertices[n+c]),sizeof(island_geometry::Vertex));
                    destination.push_back(triangle);}}
            continue;
        }
#endif
        for(size_t n=0;n<source.indices.size();n+=3){storm_ship_hull::Triangle triangle;for(unsigned c=0;c<3;++c)triangle[c]=storm_ship_hull::decode(source.vertices.data()+size_t(source.indices[n+c])*source.stride,source.stride);destination.push_back(triangle);}
    }
    if(storm_world_cut::triangleCount(terrain)+storm_world_cut::triangleCount(stone)>storm_world_cut::MaxTriangles)return false;
    storm_ship_laser::Mesh original=std::move(terrain);storm_ship_laser::appendMesh(original,stone);
    if(!storm_world_cut::finite(original))return false;
    worldOriginal=std::make_shared<const storm_ship_laser::Mesh>(std::move(original));worldPrepared=true;worldTerrainModel=terrainModel;return true;
}
bool GEOM::WorldCutAffects(const storm_world_cut::Cut&cut,bool terrainModel) const
{
    for(int o=0;o<rhead.nobjects;++o){const auto&ob=object[o];
        if(!(ob.flags&(VISIBLE|COLLISION_ENABLE))||!ob.ntriangles||(terrainModel&&worldTerrainObjects.count(o)))continue;
        const storm_ship_hull::Vec3 center{ob.center.x,ob.center.y,ob.center.z},extent{ob.radius+1.f,ob.radius+1.f,ob.radius+1.f};
        if(storm_world_cut::affects({center-extent,center+extent},{cut}))return true;}
    return false;
}
bool GEOM::CaptureWorldInput(uint64_t owner,const std::vector<storm_world_cut::Cut>&cuts,bool terrainModel,storm_world_cut::Input&input,bool retainUnchanged)
{
    if(!owner||(worldOwner&&worldOwner!=owner)||laserOwner||hullOwner||cuts.size()>storm_world_cut::MaxCuts)return false;
    for(const auto&cut:cuts)if(!storm_world_cut::valid(cut))return false;
    const storm_ship_hull::Vec3 center{rhead.bbox_center.x,rhead.bbox_center.y,rhead.bbox_center.z};
    const storm_ship_hull::Vec3 extent{rhead.bbox_size.x*.5f+16,rhead.bbox_size.y*.5f+1.f,rhead.bbox_size.z*.5f+16};
    storm_ship_hull::Bounds bounds{center-extent,center+extent};
    storm_world_cut::Input result;result.original=worldOriginal;result.material=worldMaterial;
    for(const auto&cut:cuts)if(storm_world_cut::affects(bounds,{cut})&&WorldCutAffects(cut,terrainModel))result.cuts.push_back(cut);
    result.currentCheckpoint=worldCheckpoint;result.currentCoverage=worldCoverage;
    if(retainUnchanged&&result.cuts.empty()){
        result.active=bool(worldMaterial);result.unchanged=true;input=std::move(result);return true;
    }
    if(!CaptureWorldSurface(terrainModel))return false;
    result.original=worldOriginal;
    if(terrainModel)result.terrainObjects=worldTerrainObjects;
    result.active=bool(worldMaterial)||!result.cuts.empty();input=std::move(result);return true;
}
bool GEOM::IsWorldPositionRetained(uint64_t owner,const CVECTOR&point) const
{
    return worldOwner!=owner||!worldMaterial||storm_world_cut::positionRetained(*worldMaterial,{point.x,point.y,point.z});
}
bool GEOM::StageWorldProjection(uint64_t owner,storm_world_cut::Projection&&projection)
{
    if(!owner||(worldOwner&&worldOwner!=owner)||(worldPendingOwner&&worldPendingOwner!=owner)||laserOwner||hullOwner)return false;
    DiscardWorldProjection(owner);
    if(projection.unchanged)return true;
    std::map<int,std::vector<HullDraw>>draws,capDraws;
    std::unique_ptr<storm_world_cut::Projection>pending;
    std::shared_ptr<const std::string>checkpoint;
    std::shared_ptr<const std::vector<storm_world_cut::CapTriangle>>coverage;
    try {pending=std::make_unique<storm_world_cut::Projection>(std::move(projection));
    checkpoint=std::make_shared<const std::string>(std::move(pending->checkpoint));
    coverage=std::make_shared<const std::vector<storm_world_cut::CapTriangle>>(std::move(pending->acceptedCoverage));
    if(pending->active&&(!UploadLaserMesh(pending->outer,draws)||!UploadLaserMesh(pending->caps,capDraws))){ReleaseHullDraws(draws);ReleaseHullDraws(capDraws);return false;}}
    catch(const std::exception&){ReleaseHullDraws(draws);ReleaseHullDraws(capDraws);return false;}
    worldPending=std::move(pending);worldPendingOwner=owner;
    worldPendingCheckpoint=std::move(checkpoint);worldPendingCoverage=std::move(coverage);
    worldPendingDraws=std::move(draws);worldPendingCapDraws=std::move(capDraws);return true;
}
void GEOM::DiscardWorldProjection(uint64_t owner)
{
    if(worldPendingOwner&&worldPendingOwner!=owner)return;
    ReleaseHullDraws(worldPendingDraws);ReleaseHullDraws(worldPendingCapDraws);worldPending.reset();worldPendingOwner=0;
    worldPendingCheckpoint.reset();worldPendingCoverage.reset();
}
void GEOM::CommitWorldProjection(uint64_t owner)
{
    if(!worldPending||worldPendingOwner!=owner)return;
    if(!worldPending->active){DiscardWorldProjection(owner);ClearWorldCuts(owner);return;}
    auto&projection=*worldPending;
    ReleaseHullDraws(worldDraws);ReleaseHullDraws(worldCapDraws);worldDraws=std::move(worldPendingDraws);worldCapDraws=std::move(worldPendingCapDraws);
    worldSurface=std::move(projection.retained);worldRawOuter=std::move(projection.outer);worldRawCaps=std::move(projection.rawCaps);worldCuts=std::move(projection.cuts);worldOwner=owner;
    worldMaterial=std::move(projection.material);
    worldCheckpoint=std::move(worldPendingCheckpoint);
    worldCoverage=std::move(worldPendingCoverage);
    laserBroadphase=std::move(projection.broadphase);laserCollisionTriangles=std::move(projection.references);laserRayCandidates.clear();laserTraceObject=laserTraceTriangle=-1;++collisionRevision;
    worldPending.reset();worldPendingOwner=0;
}
bool GEOM::SetWorldCuts(uint64_t owner,const std::vector<storm_world_cut::Cut>&cuts,bool terrainModel)
{
    if(!owner||(worldOwner&&worldOwner!=owner)||laserOwner||hullOwner||cuts.size()>storm_world_cut::MaxCuts)return false;
    for(const auto&cut:cuts)if(!storm_world_cut::valid(cut))return false;
    if(cuts.empty()){ClearWorldCuts(owner);return true;}
    const storm_ship_hull::Vec3 center{rhead.bbox_center.x,rhead.bbox_center.y,rhead.bbox_center.z};
    const storm_ship_hull::Vec3 extent{rhead.bbox_size.x*.5f+16,rhead.bbox_size.y*.5f+1.f,rhead.bbox_size.z*.5f+16};
    storm_ship_hull::Bounds nodeBounds{center-extent,center+extent};
    if(!storm_world_cut::affects(nodeBounds,cuts)){ClearWorldCuts(owner);return true;}
    if(worldOwner==owner&&worldTerrainModel==terrainModel&&cuts.size()==worldCuts.size()&&std::equal(cuts.begin(),cuts.end(),worldCuts.begin(),[](const auto&a,const auto&b){return a.field==b.field&&storm_world_cut::equal(a,b);}))return true;
    // SAVE restoration and live jobs use the same material/collision projection.
    storm_world_cut::Input input;storm_world_cut::Projection projection;
    std::vector<storm_world_cut::CapTriangle>accepted;
    if(!CaptureWorldInput(owner,cuts,terrainModel,input)||!storm_world_cut::prepare(input,projection)||
       !storm_world_cut::finishCoverage(projection,{},accepted)||!StageWorldProjection(owner,std::move(projection)))return false;
    CommitWorldProjection(owner);return true;
}
bool GEOM::ResolveWorldCapCoverage(uint64_t owner,const std::vector<storm_world_cut::CapTriangle>&localEarlier,std::vector<storm_world_cut::CapTriangle>&localAccepted)
{
    if(!worldOwner){localAccepted.clear();return true;}
    if(worldOwner!=owner)return false;
    if(worldRawCaps.empty()){localAccepted.clear();return true;}
    storm_world_cut::Projection projection;projection.active=true;
    projection.outer=worldRawOuter;projection.rawCaps=worldRawCaps;
    std::vector<storm_world_cut::CapTriangle>accepted;
    if(!storm_world_cut::finishCoverage(projection,localEarlier,accepted))return false;
    std::shared_ptr<const std::vector<storm_world_cut::CapTriangle>>coverage;
    try{coverage=std::make_shared<const std::vector<storm_world_cut::CapTriangle>>(accepted);}catch(...){return false;}
    std::map<int,std::vector<HullDraw>>replacement;
    if(!UploadLaserMesh(projection.caps,replacement))return false;
    ReleaseHullDraws(worldCapDraws);worldCapDraws=std::move(replacement);worldSurface=std::move(projection.retained);
    worldCoverage=std::move(coverage);
    laserBroadphase=std::move(projection.broadphase);laserCollisionTriangles=std::move(projection.references);laserRayCandidates.clear();laserTraceObject=laserTraceTriangle=-1;++collisionRevision;
    localAccepted=std::move(accepted);return true;
}
void GEOM::ClearWorldCuts(uint64_t owner)
{
    if(!worldOwner||worldOwner!=owner)return;
    ReleaseHullDraws(worldDraws);ReleaseHullDraws(worldCapDraws);worldSurface.clear();worldCuts.clear();worldOwner=0;
    worldRawOuter.clear();worldRawCaps.clear();worldMaterial.reset();worldCheckpoint.reset();worldCoverage.reset();
    laserBroadphase.build(std::vector<storm_ship_hull::Bounds>{});laserCollisionTriangles.clear();laserRayCandidates.clear();laserTraceObject=laserTraceTriangle=-1;++collisionRevision;
}
#endif

bool GEOM::GetCollisionDetails(TRACE_INFO &ti) const
{
    ti = {};
    ti.a = ti.b = -1.f;
    ti.obj = ti.trg = -1;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if(hullContactPending){if(!hullContactTraceValid)return false;ti=hullContactTrace;return true;}
    if(laserOwner||worldOwner){if(laserTraceObject<0||laserTraceTriangle<0)return false;const auto&surface=worldOwner?worldSurface:laserSurface;const auto found=surface.find(laserTraceObject);if(found==surface.end()||size_t(laserTraceTriangle)>=found->second.size())return false;const auto&t=found->second[laserTraceTriangle];ti.obj=laserTraceObject;ti.trg=laserTraceTriangle;ti.a=laserTraceA;ti.b=laserTraceB;
        auto normal=storm_ship_hull::normalized(storm_ship_hull::cross(t[1].position-t[0].position,t[2].position-t[0].position));ti.plane.nrm={normal.x,normal.y,normal.z};ti.plane.d=storm_ship_hull::dot(normal,t[0].position);for(unsigned n=0;n<3;++n)ti.vrt[n]={t[n].position.x,t[n].position.y,t[n].position.z};return true;}
#endif
    if (!(rhead.flags & FLAGS_BSP_PRESENT) || traceid < 0 || size_t(traceid) >= btrg.size() || !atriangles)
    {
        ti.a = ti.b = -1.0;
        ti.obj = ti.trg = -1;
        memset(&ti.plane, 0, sizeof(PLANE));
        return false;
    }

    // triangle-based coord
    int32_t vindex[3];
    vindex[0] =
        (btrg[traceid].vindex[0][0] << 0) | (btrg[traceid].vindex[0][1] << 8) | (btrg[traceid].vindex[0][2] << 16);
    vindex[1] =
        (btrg[traceid].vindex[1][0] << 0) | (btrg[traceid].vindex[1][1] << 8) | (btrg[traceid].vindex[1][2] << 16);
    vindex[2] =
        (btrg[traceid].vindex[2][0] << 0) | (btrg[traceid].vindex[2][1] << 8) | (btrg[traceid].vindex[2][2] << 16);
    for (const auto index : vindex)
        if (index < 0 || size_t(index) >= vrt.size()) return false;

    const auto ve = dst - src;
    const DVECTOR a = vrt[vindex[1]] - vrt[vindex[0]];
    const DVECTOR b = vrt[vindex[2]] - vrt[vindex[0]];
    const auto pvec = ve ^ b;
    const double det = a | pvec;
    if (!std::isfinite(det) || det == 0.0) return false;
    const double invdet = 1.0 / det;
    const DVECTOR c = src - vrt[vindex[0]];

    ti.a = static_cast<float>((c | pvec) * invdet);
    ti.b = static_cast<float>((ve | (c ^ a)) * invdet);

    // plane info
    const DVECTOR nrm = !(a ^ b);
    const double pldist = nrm | vrt[vindex[0]];
    ti.plane.nrm.x = static_cast<float>(nrm.x);
    ti.plane.nrm.y = static_cast<float>(nrm.y);
    ti.plane.nrm.z = static_cast<float>(nrm.z);
    ti.plane.d = static_cast<float>(pldist);

    // object and triangle
    for (int32_t o = 0; o < rhead.nobjects; o++)
        if (atriangles[o] > traceid)
        {
            ti.obj = o;
            ti.trg = traceid;
            if (o > 0)
                ti.trg -= atriangles[o - 1];
            break;
        }

    // vertices
    for (int32_t v = 0; v < 3; v++)
    {
        ti.vrt[v].x = vrt[vindex[v]].x;
        ti.vrt[v].y = vrt[vindex[v]].y;
        ti.vrt[v].z = vrt[vindex[v]].z;
    }
    return ti.obj >= 0;
}

void GEOM::GetMaterial(int32_t m, MATERIAL &mt) const
{
    mt = material[m];
}

void GEOM::SetMaterial(int32_t m, const MATERIAL &mt)
{
    material[m].diffuse = mt.diffuse;
    material[m].gloss = mt.gloss;
    material[m].selfIllum = mt.selfIllum;
    material[m].specular = mt.specular;

    for (int32_t t = 0; t < 4; t++)
    {
        material[m].texture_type[t] = mt.texture_type[t];
        material[m].texture[t] = mt.texture[t];
    }
}

void GEOM::SetObj(int32_t o, const OBJECT &ob)
{
    object[o].flags = ob.flags;
    object[o].material = ob.material;
}

void GEOM::GetObj(int32_t o, OBJECT &ob) const
{
    ob = object[o];
    ob.vertex_buff = vbuff[object[o].vertex_buff].dev_buff;
}

void GEOM::GetInfo(INFO &i) const
{
    i.ntextures = rhead.ntextures;
    i.nmaterials = rhead.nmaterials;
    i.nlights = rhead.nlights;
    i.nobjects = rhead.nobjects;
    i.ntriangles = rhead.ntriangles;
    i.nvrtbuffs = rhead.nvrtbuffs;
    i.nlabels = rhead.nlabels;
    i.boxcenter.x = rhead.bbox_center.x;
    i.boxcenter.y = rhead.bbox_center.y;
    i.boxcenter.z = rhead.bbox_center.z;
    i.boxsize.x = rhead.bbox_size.x;
    i.boxsize.y = rhead.bbox_size.y;
    i.boxsize.z = rhead.bbox_size.z;
    i.radius = rhead.radius;
}

int32_t GEOM::GetVertexBuffer(int32_t vb) const
{
    return vbuff[vb].dev_buff;
}

int32_t GEOM::GetIndexBuffer() const
{
    return idx_buff;
}

int32_t GEOM::GetTexture(int32_t tx) const
{
    return tlookup[tx];
}

const char *GEOM::GetTextureName(int32_t tx) const
{
    return &globname[tname[tx]];
}

// ~!~
// leave it like that for now
// will think later
auto unbelievable_workaround(void *ptr)
{
    return reinterpret_cast<uint64_t>(ptr) & 0x7FFFFFFF;
}

int32_t GEOM::FindName(const char *name) const
{
    for (int32_t n = 0; n < rhead.names; n++)
        if (storm::iEquals(&globname[names[n]], name))
            return unbelievable_workaround(&globname[names[n]]);
    return -1;
}

//--------------------------------------------------
// label functions
//--------------------------------------------------
int32_t GEOM::FindLabelN(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nlabels; start_index++)
        if (unbelievable_workaround(label[start_index].name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindLabelG(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nlabels; start_index++)
        if (unbelievable_workaround(label[start_index].group_name) == name_id)
            return start_index;
    return -1;
}

void GEOM::GetLabel(int32_t l, LABEL &lb) const
{
    lb.flags = label[l].flags;
    lb.group_name = label[l].group_name;
    lb.name = label[l].name;
    memcpy(&lb.bones[0], &label[l].bones[0], sizeof(lb.bones));
    memcpy(&lb.weight[0], &label[l].weight[0], sizeof(lb.weight));
    memcpy(&lb.m[0][0], &label[l].m[0][0], sizeof(lb.m));
}

void GEOM::SetLabel(int32_t l, const LABEL &lb)
{
    label[l].flags = lb.flags;
    memcpy(&label[l].bones[0], &lb.bones[0], sizeof(lb.bones));
    memcpy(&label[l].weight[0], &lb.weight[0], sizeof(lb.weight));
    memcpy(&label[l].m[0][0], &lb.m[0][0], sizeof(lb.m));
}

//--------------------------------------------------
// object functions
//--------------------------------------------------
int32_t GEOM::FindObjN(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nobjects; start_index++)
        if (unbelievable_workaround(object[start_index].name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindObjG(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nobjects; start_index++)
        if (unbelievable_workaround(object[start_index].group_name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindMaterialN(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nmaterials; start_index++)
        if (unbelievable_workaround(material[start_index].name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindMaterialG(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nmaterials; start_index++)
        if (unbelievable_workaround(material[start_index].group_name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindLightN(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nlights; start_index++)
        if (unbelievable_workaround(light[start_index].name) == name_id)
            return start_index;
    return -1;
}

int32_t GEOM::FindLightG(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.nlights; start_index++)
        if (unbelievable_workaround(light[start_index].group_name) == name_id)
            return start_index;
    return -1;
}

void GEOM::SetLight(int32_t l, const LIGHT &lt)
{
    light[l].atten[0] = lt.atten[0];
    light[l].atten[1] = lt.atten[1];
    light[l].atten[2] = lt.atten[2];
    light[l].r = lt.r;
    light[l].g = lt.g;
    light[l].b = lt.b;
    light[l].dir = lt.dir;
    light[l].falloff = lt.falloff;
    light[l].flags = lt.flags;
    light[l].inner = lt.inner;
    light[l].outer = lt.outer;
    light[l].pos = lt.pos;
    light[l].range = lt.range;
    light[l].type = lt.type;
}

int32_t GEOM::FindTexture(int32_t start_index, int32_t name_id)
{
    for (; start_index < rhead.ntextures; start_index++)
        if (globname[tlookup[start_index]] == name_id)
            return start_index;
    return -1;
}

void GEOM::GetLight(int32_t l, LIGHT &lt) const
{
    lt = light[l];
}
