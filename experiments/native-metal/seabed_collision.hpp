#pragma once
#include "model.h"
#include "island_base.h"
#include "core.h"
#include "world_cut_geometry.hpp"
#include <array>
#include <map>
#include <unordered_map>
#include <memory>
#include <set>
#include <functional>
#include <mutex>

// Queries and disposal are serialized because the consuming engine MODEL/GEOS
// API is game-thread-owned. Candidate arrays are query-local for re-entry.
namespace seabed_collision {
using V=storm_ship_hull::Vec3; using T=storm_ship_hull::Triangle;
struct Entry { GEOS *geo=nullptr;uint64_t generation=0,revision=0;GEOS::INFO bounds{};std::vector<T> triangles;std::vector<int> objects;storm_ship_hull::Broadphase index; };
inline std::recursive_mutex mutex;
inline std::map<std::pair<entid_t,int>,std::shared_ptr<Entry>> entries;
struct EntryMru { entid_t id=0; int n=-1; GEOS *geo=nullptr; uint64_t generation=0, revision=0; const Entry *entry=nullptr; };
struct ModelMru { entid_t id=0; Entity *entity=nullptr; MODEL *model=nullptr; };
inline std::array<EntryMru, 8> entryMru{};
// A coastal sweep visits all resident models in the same order for
// every hull point. A smaller ring thrashes once nine regions are live.
inline std::unordered_map<entid_t,ModelMru> modelMru;
inline size_t entryMruCursor = 0;
inline std::set<std::pair<entid_t,int>> reportedFailures;
inline std::set<entid_t> reportedGroundFailures;
inline void release(entid_t id) {std::lock_guard guard(mutex);for(auto &m:entryMru)if(m.id==id)m={};modelMru.erase(id);reportedGroundFailures.erase(id);auto it=entries.lower_bound({id,0});while(it!=entries.end()&&it->first.first==id)it=entries.erase(it);auto failure=reportedFailures.lower_bound({id,0});while(failure!=reportedFailures.end()&&failure->first==id)failure=reportedFailures.erase(failure);}
// Caller holds mutex for the whole query, including re-entrant engine calls.
inline MODEL *resolveModelLocked(entid_t id) {
    if (!id) return nullptr;
    auto *raw = core.GetEntityPointer(id);
    if (!raw) return nullptr;
    auto &m = modelMru[id];
    if (m.entity == raw) return m.model;
    auto *model = dynamic_cast<MODEL *>(raw);
    m = {id, raw, model};
    return model;
}
inline const Entry *getLocked(entid_t id,int n,NODE *node) {
    if(!node||!node->geo||node->geo->HasWorldCuts())return nullptr;
    auto *g=node->geo;
    const auto gen=g->GeometryGeneration(), rev=g->CollisionRevision();
    for (const auto &m : entryMru)
        if (m.id==id && m.n==n && m.geo==g && m.generation==gen && m.revision==rev) return m.entry;
    auto &slot=entries[{id,n}];
    if(slot&&slot->geo==g&&slot->generation==gen&&slot->revision==rev){
        entryMru[entryMruCursor++ & 7u]={id,n,g,gen,rev,slot.get()};
        return slot.get();
    }
    storm_world_cut::Input input;if(!g->CaptureWorldInput(uint64_t(id),{},true,input)||!input.original||input.material){if(reportedFailures.insert({id,n}).second)core.Trace("Seabed collision mesh unavailable for model %llu node %d; falling back to native geometry, which may lack BSP",(unsigned long long)id,n);return nullptr;}
    reportedFailures.erase({id,n});
    auto next=std::make_shared<Entry>();next->geo=g;next->generation=gen;next->revision=rev;g->GetInfo(next->bounds);std::vector<storm_ship_hull::Bounds> boxes;
    for(const auto &o:*input.original)for(const auto&t:o.second){auto b=storm_ship_hull::Bounds{t[0].position,t[0].position};for(int k=1;k<3;k++)b=storm_ship_hull::merge(b,{t[k].position,t[k].position});next->triangles.push_back(t);next->objects.push_back(o.first);boxes.push_back(b);}
    next->index.build(boxes);
    for (auto &m : entryMru) if (m.id==id && m.n==n) m={};
    slot=next;
    entryMru[entryMruCursor++ & 7u]={id,n,g,gen,rev,slot.get()};
    return slot.get();
}
inline bool enabled(GEOS *g,int object){GEOS::OBJECT value{};g->GetObj(object,value);return (value.flags&(GEOS::VISIBLE|GEOS::COLLISION_ENABLE))!=0;}
inline void nodes(NODE *node,bool trace,std::vector<NODE*>&out){if(!node)return;const int self=trace?NODE::TRACE_ENABLE:NODE::CLIP_ENABLE,tree=trace?NODE::TRACE_ENABLE_TREE:NODE::CLIP_ENABLE_TREE;if((node->flags&self)&&node->geo)out.push_back(node);if(node->flags&tree)for(auto*child:node->next)nodes(child,trace,out);}
template<size_t N>
inline void nodesSmall(NODE *node,bool trace,NODE *(&buf)[N],size_t &count,std::vector<NODE*>&overflow){
    if(!node)return;
    const int self=trace?NODE::TRACE_ENABLE:NODE::CLIP_ENABLE,tree=trace?NODE::TRACE_ENABLE_TREE:NODE::CLIP_ENABLE_TREE;
    if((node->flags&self)&&node->geo){
        if(overflow.empty()&&count<N)buf[count++]=node;
        else{if(overflow.empty()){overflow.reserve(N*2);overflow.insert(overflow.end(),buf,buf+count);}overflow.push_back(node);}
    }
    if(node->flags&tree)for(auto*child:node->next)nodesSmall(child,trace,buf,count,overflow);
}
inline bool segmentIntersectsAabb(const V &a,const V &b,const GEOS::INFO &bounds,float pad){
    const float hx=0.5f*bounds.boxsize.x+pad,hy=0.5f*bounds.boxsize.y+pad,hz=0.5f*bounds.boxsize.z+pad;
    const float minX=bounds.boxcenter.x-hx,maxX=bounds.boxcenter.x+hx;
    const float minY=bounds.boxcenter.y-hy,maxY=bounds.boxcenter.y+hy;
    const float minZ=bounds.boxcenter.z-hz,maxZ=bounds.boxcenter.z+hz;
    if(std::max(a.x,b.x)<minX||std::min(a.x,b.x)>maxX)return false;
    if(std::max(a.y,b.y)<minY||std::min(a.y,b.y)>maxY)return false;
    if(std::max(a.z,b.z)<minZ||std::min(a.z,b.z)>maxZ)return false;
    float tmin=0.f,tmax=1.f;
    auto slab=[&](float p0,float d,float lo,float hi){
        if(std::abs(d)<1e-8f)return p0>=lo&&p0<=hi;
        float inv=1.f/d,t0=(lo-p0)*inv,t1=(hi-p0)*inv;
        if(t0>t1)std::swap(t0,t1);
        tmin=std::max(tmin,t0);tmax=std::min(tmax,t1);
        return tmin<=tmax;
    };
    return slab(a.x,b.x-a.x,minX,maxX)&&slab(a.y,b.y-a.y,minY,maxY)&&slab(a.z,b.z-a.z,minZ,maxZ);
}
inline V local(CMatrix &m,CVECTOR p){CVECTOR q;m.MulToInv(p,q);return {q.x,q.y,q.z};}
// Every wet contour ray lies in a horizontal rectangle. Transform its
// corners once per node, preserving the same padded local bounds as trace.
// Do not use the land box: underwater skirts can extend beyond it.
inline void filterWaterline(std::vector<entid_t> &models, CVECTOR a, CVECTOR b, float radius) {
    const float x0=std::min(a.x,b.x)-radius, x1=std::max(a.x,b.x)+radius;
    const float z0=std::min(a.z,b.z)-radius, z1=std::max(a.z,b.z)+radius;
    std::lock_guard guard(mutex);
    std::vector<NODE*> active;
    std::erase_if(models,[&](entid_t id){
        auto *model=resolveModelLocked(id);
        if (!model) return false;
        active.clear();
        nodes(model->GetNode(0),true,active);
        for (auto *node : active) {
            if (node->geo->HasWorldCuts()) return false;
            GEOS::INFO box{};
            node->geo->GetInfo(box);
            auto &m=node->glob_mtx;
            const auto p=local(m,{x0,0.f,z0}), q=local(m,{x0,0.f,z1});
            const auto r=local(m,{x1,0.f,z0}), s=local(m,{x1,0.f,z1});
            auto outside=[](float center,float size,float u,float v,float w,float t){
                if (!std::isfinite(size) || size<0.f) return false;
                const float pad=.5f*size+2.f;
                return std::max({u,v,w,t})<center-pad || std::min({u,v,w,t})>center+pad;
            };
            if (!outside(box.boxcenter.x,box.boxsize.x,p.x,q.x,r.x,s.x) &&
                !outside(box.boxcenter.y,box.boxsize.y,p.y,q.y,r.y,s.y) &&
                !outside(box.boxcenter.z,box.boxsize.z,p.z,q.z,r.z,s.z)) return false;
        }
        return true;
    });
}
// A query may produce a legacy hit while still being incomplete: a node that
// fell back to native geometry can lack BSP and hide a nearer intersection.
enum class GroundRayState { hit, clear, unavailable };
struct ModelTrace { GroundRayState state = GroundRayState::unavailable; float fraction = 2.f; };
inline ModelTrace traceModelLocked(entid_t id, CVECTOR a, CVECTOR b, TRIANGLE &hit, float initial, bool boundedMiss=false) {
    auto *model = resolveModelLocked(id);
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root) return {GroundRayState::unavailable, initial};
    NODE *activeBuf[32];
    size_t activeCount = 0;
    std::vector<NODE*> activeOverflow;
    nodesSmall(root, true, activeBuf, activeCount, activeOverflow);
    NODE *const *activeData = activeOverflow.empty() ? activeBuf : activeOverflow.data();
    const size_t totalActive = activeOverflow.empty() ? activeCount : activeOverflow.size();
    if (totalActive == 0) return {GroundRayState::unavailable, initial};
    float best=initial;
    bool unavailable=false;
    std::vector<uint32_t> candidates;
    for(int n=0;n<int(totalActive);n++){auto*node=activeData[n];
        auto &m=node->glob_mtx;
        const auto x=local(m,a), y=local(m,b);
        auto nativeTrace=[&](bool reliable){
            GEOS::VERTEX src{x.x,x.y,x.z},dst{y.x,y.y,y.z};
            float f=node->geo->Trace(src,dst);GEOS::TRACE_INFO detail{};
            if(!std::isfinite(f) || f<0.f) unavailable=true;
            if(f<best && node->geo->GetCollisionDetails(detail)){
                best=f;for(int k=0;k<3;k++)hit.vrt[k]=m*CVECTOR(detail.vrt[k].x,detail.vrt[k].y,detail.vrt[k].z);
            } else if (reliable && std::isfinite(f) && f>=0.f && f<=1.f && f<best) unavailable=true;
        };
        if(node->geo->HasWorldCuts()){nativeTrace(true);continue;}
        auto entry=getLocked(id,n,node);
        if(!entry){
            if(boundedMiss){
                GEOS::INFO bounds{};node->geo->GetInfo(bounds);
                if(std::isfinite(bounds.boxsize.x)&&std::isfinite(bounds.boxsize.y)&&std::isfinite(bounds.boxsize.z)&&
                   !segmentIntersectsAabb(x,y,bounds,1.f)) continue;
            }
            unavailable=true;nativeTrace(false);continue;
        }
        if(boundedMiss &&
           std::isfinite(entry->bounds.boxsize.x)&&std::isfinite(entry->bounds.boxsize.y)&&std::isfinite(entry->bounds.boxsize.z)&&
           !segmentIntersectsAabb(x,y,entry->bounds,1.f)) continue;
        candidates.clear();entry->index.queryRay(x,y,candidates);uint32_t winner=UINT32_MAX;
        for(auto i:candidates){if(!enabled(node->geo,entry->objects[i]))continue;float u=0,v=0;auto &t=entry->triangles[i];
            float f=storm_ship_laser::trace(t,x,y,u,v);if(!std::isfinite(f)||f<0.f)unavailable=true;
            if(f>1.f||f>best||(f==best&&i>=winner))continue;best=f;winner=i;
            for(int k=0;k<3;k++){auto p=t[k].position;hit.vrt[k]=m*CVECTOR(p.x,p.y,p.z);}}
    }
    return {unavailable ? GroundRayState::unavailable :
        (best<=1.f ? GroundRayState::hit : GroundRayState::clear),best};
}
inline ModelTrace traceModel(entid_t id, CVECTOR a, CVECTOR b, TRIANGLE &hit, float initial=2.f) {
    std::lock_guard guard(mutex);
    return traceModelLocked(id,a,b,hit,initial);
}
inline void reportGroundUnavailable(entid_t id) {
    std::lock_guard guard(mutex);
    if (reportedGroundFailures.insert(id).second)
        core.Trace("Seabed ground query unavailable for model %llu; retaining previous ground depth", (unsigned long long)id);
}
inline float trace(const std::vector<entid_t> &models,CVECTOR a,CVECTOR b,TRIANGLE &hit) {
    std::lock_guard guard(mutex);float best=2.f;
    for(auto id:models) {
        const auto result=traceModelLocked(id,a,b,hit,best,true);
        best=result.fraction;
    }
    return best;
}
inline float trace(ISLAND_BASE *island,CVECTOR a,CVECTOR b,TRIANGLE &hit) {
    return island?trace(island->GetSeabedModels(),a,b,hit):2.f;
}
inline thread_local std::function<bool(const GEOS::VERTEX*,int)> *clipCallback=nullptr;
inline bool forwardPolygon(const GEOS::VERTEX *v,int n){return clipCallback?(*clipCallback)(v,n):true;}
template<class F> bool clip(entid_t id,CVECTOR center,float radius,F emit) {
    std::lock_guard guard(mutex);auto *model=resolveModelLocked(id);if(!model)return false;
    std::vector<NODE*> active;nodes(model->GetNode(0),false,active);std::vector<std::pair<NODE *,const Entry *>> ready;
    for(int n=0;n<int(active.size());n++){auto*node=active[n];if(node->geo->HasWorldCuts()){ready.push_back({node,nullptr});continue;}const auto *entry=getLocked(id,n,node);if(!entry)return false;ready.push_back({node,entry});}
    for(auto &[node,entry]:ready){auto&m=node->glob_mtx;auto p=local(m,center);
        if(!entry){std::vector<std::vector<CVECTOR>> polygons;std::function<bool(const GEOS::VERTEX*,int)> callback=[&](const GEOS::VERTEX*v,int n){auto &world=polygons.emplace_back();world.reserve(n);for(int i=0;i<n;i++)world.push_back(m*CVECTOR(v[i].x,v[i].y,v[i].z));return true;};
            {auto *previous=clipCallback;struct Restore{std::function<bool(const GEOS::VERTEX*,int)>*&slot;std::function<bool(const GEOS::VERTEX*,int)>*previous;~Restore(){slot=previous;}} restore{clipCallback,previous};clipCallback=&callback;GEOS::VERTEX cp{p.x,p.y,p.z};node->geo->Clip(nullptr,0,cp,radius,forwardPolygon);}
            for(const auto &polygon:polygons)emit(polygon.data(),int(polygon.size()));continue;}
        V e{radius,radius,radius};std::vector<uint32_t> candidates;entry->index.queryBounds({p-e,p+e},candidates);
        for(auto i:candidates){if(!enabled(node->geo,entry->objects[i]))continue;auto&t=entry->triangles[i];CVECTOR v[3];for(int k=0;k<3;k++){auto q=t[k].position;v[k]=m*CVECTOR(q.x,q.y,q.z);}emit(v,3);}}
    return true;
}
}
