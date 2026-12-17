#include "ship.h"
#include "ship_laser_geometry.hpp"
#include "ship_hull_material.hpp"
#include "ship_hull_contact_geometry.hpp"
#include "geometry_work_budget.hpp"
#include "ship_damage_trace.hpp"
#include "phonk_targeting.hpp"
#include "ship_hull_damage_bridge.hpp"
#include "ship_debris_bridge.hpp"
#include "../../sea_ai/src/ai_helper.h"
#include "../../sea_ai/src/ai_ship.h"
#include "shared/sea_ai/script_defines.h"
#include "shared/messages.h"
#include "shared/sound.h"
#include "shared/sea_ai/manual_aim_geometry.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdlib>

#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
extern "C" bool StormMetalSceneLight(void *, uint64_t, const storm_render::Light *);
#endif

namespace
{
constexpr float beamCutRadius = .32f;
constexpr float beamDepthPerSecond = 56.f;
constexpr float beamClothDose = 2.6f;

template <class LaserStateT, class QueueT>
bool compactLegacyBeamHistory(LaserStateT &state, const QueueT &queue, std::size_t incomingSamples,
                              ATTRIBUTES *character, const char *modelName)
{
    if (state.materialReady || storm_hull_damage::canAppendCut(state.cuts, incomingSamples)) return true;
    if (queue.active.has_value() || !queue.requests.empty()) return false;
    const unsigned incomingCost = storm_hull_damage::cutRecordCost(incomingSamples);
    if (incomingCost > storm_hull_damage::MaxCutRecords) return false;
    const unsigned targetBudget = storm_hull_damage::MaxCutRecords > incomingCost + 64u
        ? (storm_hull_damage::MaxCutRecords - incomingCost - 64u)
        : (storm_hull_damage::MaxCutRecords - incomingCost);
    const std::size_t oldSize = state.cuts.size();
    bool removedAny = false;
    while (!storm_hull_damage::canAppendCut(state.cuts, incomingSamples) ||
           storm_hull_damage::cutHistoryCost(state.cuts) > targetBudget)
    {
        const auto it = std::find_if(state.cuts.begin(), state.cuts.end(),
                                     [](const auto &c) { return !c.beams.empty(); });
        if (it == state.cuts.end()) break;
        state.cuts.erase(it);
        removedAny = true;
    }
    if (removedAny)
    {
        const auto newSize = unsigned(state.cuts.size());
        for (auto &binding : state.bindings)
        {
            if (binding.planes == unsigned(oldSize)) binding.planes = newSize;
            if (binding.restoreCount == unsigned(oldSize)) binding.restoreCount = newSize;
        }
        if (character)
        {
            if (auto *shipAttr = character->GetAttributeClass("Ship"))
            {
                if (auto *oldSaved = shipAttr->GetAttributeClass("PhonkLaserCuts"))
                    shipAttr->DeleteAttributeClassX(oldSaved);
                auto *saved = shipAttr->VerifyAttributeClass("PhonkLaserCuts");
                if (modelName) saved->SetAttribute("model", modelName);
                saved->SetAttributeUseFloat("remaining", state.remaining);
                for (std::size_t idx = 0; idx < state.cuts.size(); ++idx)
                {
                    const auto &c = state.cuts[idx];
                    auto *entry = saved->VerifyAttributeClass("c" + std::to_string(idx));
                    entry->SetAttributeUseFloat("x", c.normal.x);
                    entry->SetAttributeUseFloat("y", c.normal.y);
                    entry->SetAttributeUseFloat("z", c.normal.z);
                    entry->SetAttributeUseFloat("d", c.distance);
                    entry->SetAttributeUseDword("charred", c.charred);
                    entry->SetAttributeUseFloat("gx", c.grain.x);
                    entry->SetAttributeUseFloat("gy", c.grain.y);
                    entry->SetAttributeUseFloat("gz", c.grain.z);
                    entry->SetAttributeUseFloat("roughness", c.roughness);
                    entry->SetAttributeUseFloat("spacing", c.spacing);
                    entry->SetAttributeUseFloat("phase", c.phase);
                    entry->SetAttributeUseDword("kind", c.beams.empty() ? 0 : 1);
                    storm_hull_damage::writeBeamSamples(entry, c.beams);
                }
            }
        }
    }
    return storm_hull_damage::canAppendCut(state.cuts, incomingSamples);
}

// One receiver snapshot is shared by every fragment/event in this frame. It is
// captured through the ordinary Clip owner, so released nodes, collision flags
// and retained cannon/laser topology keep their existing admission semantics.
struct FragmentContactMesh
{
    using Triangle = std::array<storm_ship_hull::Vec3, 3>;
    std::vector<Triangle> triangles;
    storm_ship_hull::Broadphase index;
    storm_ship_hull::Bounds coverage{};
    bool ready = false;
};
}

// Late Execute sees coherent frame-end poses. Transparent laser effects must
// also follow Sea (65530), which otherwise paints over their unwritten depth.
class SHIP_CUT_FRAGMENTS final : public Entity
{
    using Piece = storm::ship::phonk::LaserFragment;
    using Hit = storm::ship::debris::Hit;
    struct Orphan { entid_t model = 0; uint64_t owner = 0; double time = 0.; std::vector<Piece> pieces; };
    struct Group { entid_t model; uint64_t owner; double time; std::vector<Piece> *pieces; };
    struct Request { Hit hit; storm_ship_laser::Plane plane; };
    struct Work { Request request; storm_ship_laser::FragmentProjection projection; bool valid = false; };
    layer_index_t executeLayer{}, realizeLayer{};
    bool attached = false;
    entid_t chipAssets = 0;
    std::vector<Orphan> orphans;
    std::vector<Request> requests;
    std::optional<Request> active;
    std::future<Work> future;
    std::vector<FragmentContactMesh> fragmentContacts;
    std::vector<Group> Groups();
    Piece *Find(const Hit &, Group *group = nullptr);
    void AdvanceCutFragments();
    void LimitBodies();
    void PollDamage();
    void DrawOrphans();
    void Chips(const CVECTOR &, const CVECTOR &, float radius);
  public:
    bool Init() override
    {
        chipAssets = core.CreateEntity("ship_hull_chip_assets");
        return true;
    }
    ~SHIP_CUT_FRAGMENTS() override
    {
        // The worker owns values only. Joining is confined to sea teardown;
        // an ordinary empty-scene retirement waits for its completed future.
        if (future.valid()) future.wait();
        for (const auto &orphan : orphans) core.EraseEntity(orphan.model);
        if (chipAssets) core.EraseEntity(chipAssets);
    }
    bool Adopt(SHIP &);
    Hit Trace(const CVECTOR &, const CVECTOR &);
    bool Queue(const Hit &, const storm_ship_laser::Plane &);
    bool Impact(const Hit &, const CVECTOR &, float massKg, int32_t attacker);
    bool Position(const Hit &, CVECTOR &);
    bool Beam(const Hit &, const CVECTOR &worldDirection, float depth);
    bool Crush(const Hit &, const CVECTOR &worldPoint, const CVECTOR &worldNormal, float energy);
    void Blast(const CVECTOR &, float radius);
    void Attach(layer_index_t nextExecute, layer_index_t nextRealize)
    {
        if (attached && executeLayer == nextExecute && realizeLayer == nextRealize) return;
        if (attached)
        {
            core.RemoveFromLayer(executeLayer, GetId());
            core.RemoveFromLayer(realizeLayer, GetId());
        }
        executeLayer = nextExecute; realizeLayer = nextRealize; attached = true;
        core.AddToLayer(executeLayer, GetId(), std::numeric_limits<priority_t>::max());
        core.AddToLayer(realizeLayer, GetId(), 65532);
    }
    void ProcessStage(Stage stage, uint32_t delta) override
    {
        if (stage != Stage::execute && stage != Stage::realize) return;
        // A rounded zero-millisecond slow-motion frame still advances the
        // fractional render clock. Refresh camera presentation without running
        // flight, collision, effects, or lifetime simulation.
        if (!delta && stage == Stage::execute) {
            for (const auto id : core.GetEntityIds("ship"))
                if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted)
                    ship->FinishPhonkMissilesLate();
            return;
        }
        const auto ships = core.GetEntityIds("ship");
        if (delta && ships.empty() && orphans.empty() && !future.valid()) { core.EraseEntity(GetId()); return; }
        std::vector<std::pair<entid_t, uint64_t>> forts;
        if (AIFort::pAIFort)
            for (unsigned n = 0; n < AIFort::pAIFort->GetNumForts(); ++n) {
                auto *fort = AIFort::pAIFort->GetFort(n);
                if (fort && fort->GetPhonkOrdnance())
                    forts.emplace_back(fort->GetModelEID(), fort->GetPhonkOrdnanceGeneration());
            }
        // One late-frame owner advances the entire fleet together. A per-ship
        // pass cannot resolve reciprocal debris contact from coherent poses.
        if(stage==Stage::execute){
            const bool airFrame = SHIP::PreparePhonkAirFrame(ships);
            if (airFrame) {
                for (const auto id : ships)
                    if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted)
                        ship->ExecutePhonkMissilesLate(delta, true);
                for (const auto &[id, generation] : forts)
                    SHIP::ExecutePhonkMissilesForOwner(nullptr, id, generation, delta, true);
                SHIP::ResolvePhonkAirFrame(ships, delta);
            }
            if (airFrame) SHIP::ExecutePhonkAirFrame(ships, delta);
            else for (const auto id : ships)
                if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted)
                    ship->ExecutePhonkMissilesLate(delta);
            if (!airFrame)
                for (const auto &[id, generation] : forts)
                    SHIP::ExecutePhonkMissilesForOwner(nullptr, id, generation, delta);
            for (const auto id : ships)
                if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted)
                    ship->FinishPhonkInterceptorsLate();
            for (const auto &[id, generation] : forts)
                for (std::size_t i = 0;; ++i) {
                    const auto owner = storm::ship::phonk::fortOrdnanceOwner(id, generation);
                    auto *state = owner.fort ? owner.fort->GetPhonkOrdnance() : nullptr;
                    if (!state || i >= state->interceptors.size()) break;
                    if (!SHIP::FinishPhonkInterceptorForOwner(nullptr, id, generation, false, i)) break;
                }
            for (auto &orphan : orphans) orphan.time += delta * .001;
            AdvanceCutFragments();
            PollDamage();
            LimitBodies();
            return;
        }
        const auto visible = core.GetEntityIds(realizeLayer);
        for (const auto id : ships)
            if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted)
            {
                if (std::find(visible.begin(), visible.end(), id) != visible.end())
                {
                    // Sea is priority 65530. Translucent world effects must
                    // follow it, without writing depth over the water/hull.
                    ship->DrawPhonkGlow(delta);
                    if (delta) ship->DrawPhonkLaser();
                }
                // A missile may be near the camera while its launching ship
                // is far outside the visible layer.
                ship->DrawPhonkOrdnance();
            }
        for (const auto &[id, generation] : forts)
            SHIP::DrawPhonkOrdnanceForOwner(nullptr, id, generation);
        if (delta) DrawOrphans();
    }
};
CREATE_CLASS(SHIP_CUT_FRAGMENTS)

bool SHIP::EnsureCutFragments()
{
    auto id = core.GetEntityId("ship_cut_fragments");
    if (!id) id = core.CreateEntity("ship_cut_fragments");
    auto *stepper = static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(id));
    if (!stepper) return false;
    stepper->Attach(ExecuteLayer, RealizeLayer);
    return true;
}

bool SHIP::OrphanCutFragments()
{
    // Never create an entity during destructor/EraseAll traversal.
    auto *stepper = static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));
    return stepper && stepper->Adopt(*this);
}

namespace
{
using namespace storm::ship::phonk;
bool finite(const CVECTOR &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
float fragmentScale(const CMatrix &world)
{
    const float squared = ~world.Vx();
    if (!std::isfinite(squared) || squared < 1.e-12f ||
        std::abs((~world.Vy()) - squared) > .001f * squared ||
        std::abs((~world.Vz()) - squared) > .001f * squared) return 0.f;
    return std::sqrt(squared);
}
bool isPhysicalHullNode(NODE*node){return storm::ship::material::isPhysicalNode(node);}
uint64_t hullWorkFence(MODEL*model){uint64_t hash=1469598103934665603ull;if(model)for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)){
    const uint64_t values[]={uint64_t(n),node->geo->GeometryGeneration(),node->geo->CollisionRevision(),node->geo->HullMaterialRevision(),node->geo->HullFragmentAllowance()};hash=storm::ship::material::hashBytes(values,sizeof(values),hash);}return hash?hash:1;}
GEOS *fragmentGeometry(MODEL *model, const std::string &name)
{
    auto *node = model ? (name.empty() ? model->GetNode(0) : model->FindNode(name.c_str())) : nullptr;
    return isPhysicalHullNode(node)?node->geo:nullptr;
}
bool traceFragmentMaterial(GEOS&geometry,const LaserFragment&piece,uint64_t owner,
                           storm_ship_hull::Vec3 from,storm_ship_hull::Vec3 to,float&fraction,storm_ship_hull::Vec3&normal)
{
    if(piece.physical)return storm::ship::material::convex::traceBody(*piece.physical,from,to,fraction,normal);
    return geometry.TraceLaserFragment(owner,piece.generation,piece.token,from,to,fraction,normal);
}
void rememberBinding(LaserState &state, NODE *node, unsigned planes)
{
    const std::string name = node->GetName() ? node->GetName() : "";
    auto entry = std::find_if(state.bindings.begin(), state.bindings.end(), [&](const auto &binding) { return binding.node == name; });
    if (entry == state.bindings.end()) { state.bindings.push_back({name}); entry = std::prev(state.bindings.end()); }
    entry->generation = node->geo->GeometryGeneration(); entry->planes = planes;
    entry->restoreSnapshot.clear(); entry->restoreGeneration = 0; entry->restoreCount = 0;
}
bool completeModelBounds(MODEL *model, storm_ship_hull::Bounds &bounds)
{
    if (!model) return false;
    bool first = true;
    for (int n = 0; auto *node = model->GetNode(n); ++n)
    {
        if (!isPhysicalHullNode(node)) continue;
        GEOS::INFO info{}; node->geo->GetInfo(info);
        const auto center = node->glob_mtx * CVECTOR(info.boxcenter.x, info.boxcenter.y, info.boxcenter.z);
        const auto x = node->glob_mtx.Vx(), y = node->glob_mtx.Vy(), z = node->glob_mtx.Vz();
        const CVECTOR half(std::abs(info.boxsize.x) * .5f, std::abs(info.boxsize.y) * .5f, std::abs(info.boxsize.z) * .5f);
        const CVECTOR extent(std::abs(x.x) * half.x + std::abs(y.x) * half.y + std::abs(z.x) * half.z + .01f,
                             std::abs(x.y) * half.x + std::abs(y.y) * half.y + std::abs(z.y) * half.z + .01f,
                             std::abs(x.z) * half.x + std::abs(y.z) * half.y + std::abs(z.z) * half.z + .01f);
        if (!finite(center) || !finite(extent)) return false;
        storm_ship_hull::Bounds box{{center.x - extent.x, center.y - extent.y, center.z - extent.z},
                                    {center.x + extent.x, center.y + extent.y, center.z + extent.z}};
        bounds = first ? box : storm_ship_hull::merge(bounds, box); first = false;
    }
    return !first;
}
storm_ship_laser::Plane cutField(const LaserPlane &plane)
{
    return {{plane.normal.x, plane.normal.y, plane.normal.z}, plane.distance, plane.charred,
            {plane.grain.x, plane.grain.y, plane.grain.z}, plane.roughness, plane.spacing, plane.phase, plane.beams};
}
void returnImpact(LaserState &state, const LaserCutRequest &request)
{
    if (!request.impact || request.releaseOnly) return;
    const auto &reserved = *request.impact;
    auto &current = state.impact;
    // Only the same still-live contact owns refunded work. A new contact or
    // an expired episode must not inherit an old asynchronous crush attempt.
    if (current.age <= 1.f && current.other == reserved.other && (current.normal | reserved.normal) >= .9f &&
        (~(current.point - reserved.point)) <= request.impactRadius * request.impactRadius)
        current.energy = std::min(1.e6f, current.energy + reserved.energy);
}
float cutDistance(const LaserPlane &plane, const CVECTOR &point)
{
    if (!plane.beams.empty())
    {
        float inside = -std::numeric_limits<float>::infinity();
        for (const auto &beam : plane.beams)
            inside = std::max(inside, storm_ship_laser::beamDistance(beam, {point.x, point.y, point.z}));
        return inside;
    }
    return storm_ship_laser::distance(cutField(plane), {point.x, point.y, point.z});
}
storm_ship_laser::Plane nodeCutField(CMatrix &modelWorld, NODE *node, const LaserPlane &plane)
{
    CVECTOR origin, x, y, z;
    modelWorld.MulToInv(node->glob_mtx.Pos(), origin);
    modelWorld.MulToInvNorm(node->glob_mtx.Vx(), x);
    modelWorld.MulToInvNorm(node->glob_mtx.Vy(), y);
    modelWorld.MulToInvNorm(node->glob_mtx.Vz(), z);
    CVECTOR normal(plane.normal | x, plane.normal | y, plane.normal | z);
    CVECTOR grain(plane.grain | x, plane.grain | y, plane.grain | z);
    const float n = std::max(1.e-8f, std::sqrt(~normal));
    normal *= 1.f / n;
    grain -= normal * (grain | normal);
    const float g = std::max(1.e-8f, std::sqrt(~grain));
    grain *= 1.f / g;
    storm_ship_laser::Plane result{{normal.x, normal.y, normal.z}, (plane.distance - (plane.normal | origin)) / n,
            plane.charred, {grain.x, grain.y, grain.z}, plane.roughness / n,
            plane.spacing / g, (plane.phase + (plane.grain | origin)) / g, plane.beams};
    const float scale = std::sqrt(~x);
    if (!plane.beams.empty() && (!std::isfinite(scale) || scale < 1.e-6f ||
        std::abs((~y) - scale * scale) > .001f * scale * scale || std::abs((~z) - scale * scale) > .001f * scale * scale))
    { result.beams.front().depth = -1.f; return result; }
    for (auto &beam : result.beams)
    {
        const CVECTOR start(beam.start[0], beam.start[1], beam.start[2]);
        const CVECTOR direction(beam.direction[0], beam.direction[1], beam.direction[2]);
        const auto t = storm_ship_laser::beamTangent(beam); const CVECTOR tangent(t.x, t.y, t.z);
        const auto delta = start - origin;
        beam.start = {(delta | x) / (scale * scale), (delta | y) / (scale * scale), (delta | z) / (scale * scale)};
        beam.direction = {(direction | x) / scale, (direction | y) / scale, (direction | z) / scale};
        beam.tangent = {(tangent | x) / scale, (tangent | y) / scale, (tangent | z) / scale};
        beam.radius /= scale; beam.depth /= scale;
        if(beam.backDepth>=0)beam.backDepth/=scale;
        for(auto&point:beam.crossSection){point[0]/=scale;point[1]/=scale;}
    }
    return result;
}
float contourArea(const std::vector<CVECTOR> &contour)
{
    double area = 0.;
    for (size_t n = 0; n < contour.size(); ++n)
    {
        const auto &a = contour[n], &b = contour[(n + 1) % contour.size()];
        area += double(a.x) * b.z - double(b.x) * a.z;
    }
    return float(std::abs(area) * .5);
}
bool clipHullWaterline(const std::vector<CVECTOR> &source, const storm_ship_laser::Plane &field,
                       bool materialReady, std::vector<CVECTOR> &out)
{
    out.clear();
    std::vector<storm_ship_laser::Vec3> waterline;
    waterline.reserve(source.size());
    for (const auto &point : source) waterline.push_back({point.x, point.y, point.z});
    const auto clipped = storm_ship_laser::clipContour(waterline, field);
    if (!clipped.valid) {
        out = source;
        return true;
    }
    float bestArea = -1.f;
    for (const auto &loop : clipped.loops) {
        std::vector<CVECTOR> candidate;
        candidate.reserve(loop.size());
        for (const auto &point : loop) candidate.emplace_back(point.x, point.y, point.z);
        const float area = contourArea(candidate);
        if (area > bestArea) {
            bestArea = area;
            out = std::move(candidate);
        }
    }
    if (out.size() < 3) out.clear();
    return true;
}
CMatrix fragmentPose(const LaserFragment &piece, float seconds)
{
    CMatrix rotation, basis = piece.world;
    const CVECTOR center = basis * piece.center;
    basis.Pos() = CVECTOR(0.f);
    rotation.BuildMatrix(piece.spin * seconds);
    CMatrix pose = basis * rotation;
    pose.Pos() = center + piece.velocity * seconds - pose * piece.center;
    return pose;
}
struct FragmentSweep
{
    storm::ship::fragment_contact::Proxy shape;
    storm_ship_hull::Vec3 translation, angular, center;
    float padding = 0.f;
    storm::ship::fragment_contact::Hit hit;
};
thread_local FragmentContactMesh *activeFragmentCapture = nullptr;
bool fragmentPolygon(const CVECTOR *vertices, int32_t count)
{
    auto &mesh = *activeFragmentCapture;
    for (int32_t n = 1; n + 1 < count; ++n)
    {
        mesh.triangles.push_back({{
            {vertices[0].x, vertices[0].y, vertices[0].z},
            {vertices[n].x, vertices[n].y, vertices[n].z},
            {vertices[n + 1].x, vertices[n + 1].y, vertices[n + 1].z}}});
    }
    return true;
}
bool fragmentContains(storm_ship_hull::Bounds outer, storm_ship_hull::Bounds inner)
{
    return inner.lo.x >= outer.lo.x && inner.hi.x <= outer.hi.x &&
        inner.lo.y >= outer.lo.y && inner.hi.y <= outer.hi.y && inner.lo.z >= outer.lo.z && inner.hi.z <= outer.hi.z;
}
void fragmentContact(FragmentContactMesh &mesh, MODEL &model, storm_ship_hull::Bounds prediction,
                     storm_ship_hull::Bounds box, FragmentSweep &query)
{
    const storm_ship_hull::Vec3 tolerance{.00001f,.00001f,.00001f};
    box.lo=box.lo-tolerance;box.hi=box.hi+tolerance;
    if (!mesh.ready || !fragmentContains(mesh.coverage, box)) {
        mesh.coverage = storm_ship_hull::merge(mesh.ready ? mesh.coverage : prediction, box);
        // A margin amortizes numerical/impulse changes. Every real query still
        // checks containment; a changed trajectory can never escape the cache.
        const storm_ship_hull::Vec3 margin{.02f,.02f,.02f};
        mesh.coverage.lo = mesh.coverage.lo-margin; mesh.coverage.hi = mesh.coverage.hi+margin;
        const auto &bounds = mesh.coverage;
        const PLANE planes[6]={{1,0,0,bounds.hi.x},{-1,0,0,-bounds.lo.x},{0,1,0,bounds.hi.y},
            {0,-1,0,-bounds.lo.y},{0,0,1,bounds.hi.z},{0,0,-1,-bounds.lo.z}};
        const auto center = (bounds.lo+bounds.hi)*.5f;
        mesh.triangles.clear();
        struct CaptureScope {
            FragmentContactMesh *previous;
            explicit CaptureScope(FragmentContactMesh &next) : previous(activeFragmentCapture) { activeFragmentCapture=&next; }
            ~CaptureScope() { activeFragmentCapture=previous; }
        } capture(mesh);
        model.Clip(planes,6,CVECTOR(center.x,center.y,center.z),storm_ship_hull::length(bounds.hi-center),fragmentPolygon);
        std::vector<storm_ship_hull::Bounds> boxes; boxes.reserve(mesh.triangles.size());
        for (const auto &triangle : mesh.triangles) {
            storm_ship_hull::Bounds bounds{triangle[0],triangle[0]};
            for (unsigned n=1;n<3;++n) bounds=storm_ship_hull::merge(bounds,{triangle[n],triangle[n]});
            boxes.push_back(bounds);
        }
        mesh.index.build(boxes);
        mesh.ready = true;
    }
    const storm::ship::fragment_contact::SweepBounds lower(query.shape,query.translation,query.padding,box);
    uint32_t source=UINT32_MAX;
    const auto admissible=[&](double entry,uint32_t minimum){
        if(!std::isfinite(entry)||entry>double(std::nextafter(query.hit.fraction,std::numeric_limits<float>::infinity())))return false;
        // sweep publishes float TOIs. Keep rounded equal-time lower source IDs,
        // including t=0; later nodes cannot replace an earlier source witness.
        const float earliest=float(entry);
        return earliest<query.hit.fraction||(query.hit.hit&&earliest==query.hit.fraction&&minimum<source);
    };
    mesh.index.queryNearest(lower,admissible,[&](uint32_t candidate){
        const auto hit = storm::ship::fragment_contact::sweep(query.shape,query.translation,mesh.triangles[candidate],
                                                            query.padding,query.angular,query.center,query.hit.fraction);
        if(hit.hit&&(hit.fraction<query.hit.fraction||
            (query.hit.hit&&hit.fraction==query.hit.fraction&&candidate<source))){query.hit=hit;source=candidate;}
    });
}
}

bool SHIP::IsHullPositionRetained(const CVECTOR &localPosition) const
{
    if(!phonkLaser.materialReady)for (const auto &plane : phonkLaser.cuts)
        if (cutDistance(plane, localPosition) > (plane.beams.empty() ? .05f : 0.f)) return false;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return true;
    // Root-local support is independent of the ship's changing world pose.
    CVECTOR local; root->loc_mtx.MulToInv(localPosition, local);
    return root->geo->IsLaserSupportRetained(uint64_t(blots_id), {local.x, local.y, local.z});
#else
    return true;
#endif
}

void SHIP::QueryHullSupport(const CVECTOR *positions,unsigned char *retained,size_t count) const
{
    std::fill_n(retained,count,1);
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    // Resolve entity/model state and coordinate transforms on the owning thread.
    auto *model=GetModel();
    auto *root=model?model->GetNode(0):nullptr;
    if(root && root->geo)
    {
        std::vector<storm_ship_hull::Vec3> local(count);
        for(size_t i=0;i<count;++i)
        {
            CVECTOR point;root->loc_mtx.MulToInv(positions[i],point);
            local[i]={point.x,point.y,point.z};
        }
        root->geo->QueryLaserSupport(uint64_t(blots_id),local.data(),retained,count);
    }
#endif
    if(!phonkLaser.materialReady)
        for(size_t i=0;i<count;++i)
            for(const auto &plane:phonkLaser.cuts)
                if(cutDistance(plane,positions[i])>(plane.beams.empty()?.05f:0.f)) { retained[i]=0;break; }
}

bool SHIP::IsAuthoredMastNode(const NODE *node) const
{
    for (auto *ancestor = node; ancestor; ancestor = ancestor->parent)
        for (const auto &mast : pMasts)
            if (mast.pNode == ancestor) return true;
    return false;
}

void SHIP::DetachUnsupportedCutMasts(const storm::ship::phonk::LaserPlane &plane)
{
    // A point inside a bore is not proof that the whole mast section is gone.
    // Finite cuts use GEOM's retained support-section result below instead.
    if (!plane.beams.empty()) return;
    std::vector<mast_t *> detached;
    const auto retained = [&](const CVECTOR &point)
    { return IsHullPositionRetained(point) && cutDistance(plane, point) <= (plane.beams.empty() ? .05f : 0.f); };
    for (auto &mast : pMasts)
        if (!mast.bBroken && mast.pNode && (!retained(mast.vSrc) || !retained(mast.vDst)))
            detached.push_back(&mast);
    std::sort(detached.begin(), detached.end(), [](const auto *a, const auto *b)
    { return std::min(a->vSrc.y, a->vDst.y) < std::min(b->vSrc.y, b->vDst.y); });
    for (auto *mast : detached)
        if (!mast->bBroken && mast->pNode)
        { mast->fDamage = 1.f; MastFall(mast); }
}

void SHIP::UpdateCutStructuralFailure()
{
    if (phonkLaser.remaining <= .35f ||
        (phonkLaser.originalWaterplaneArea > .001f &&
         contourArea(phonkLaser.contour) <= phonkLaser.originalWaterplaneArea * .65f))
        phonkLaser.structuralFailure = true;
    // A bottom cut can retain the entire waterplane while removing the keel.
    // Measure lost draft at the original keel samples, not projected substitutes.
    unsigned failed = 0;
    for (const auto &point : phonkLaser.originalKeel)
    {
        CVECTOR support = point;
        support.y += std::max(.5f, -point.y) * .35f;
        bool lost = phonkLaser.materialReady&&!IsHullPositionRetained(support);
        if(!phonkLaser.materialReady)for (const auto &cut : phonkLaser.cuts)
            if ((!cut.beams.empty() || cut.normal.y < -.5f) && cutDistance(cut, support) >= 0.f) lost = true;
        if (lost) ++failed;
    }
    if (!phonkLaser.originalKeel.empty() && failed * 5 >= phonkLaser.originalKeel.size() * 3)
        phonkLaser.structuralFailure = true;
}

void SHIP::PublishHullCut(float removed, bool partial)
{
    auto *result = core.Event("SeaPhonk_HullCut", "alfll", GetACharacter(), phonkLaser.floodOwner,
                              removed, int32_t(phonkLaser.structuralFailure), int32_t(partial));
    if (phonkLaser.structuralFailure && result && result->GetInt() != 0)
        phonkLaser.failureReported = true;
}

void SHIP::CancelPhonkLaserWork()
{
    ++phonkLaserWork.epoch;
    if (phonkLaserWork.cancel) phonkLaserWork.cancel->store(true, std::memory_order_relaxed);
    phonkLaserWork.requests.clear();
    phonkLaserWork.active.reset();
    phonkLaser.stroke.reset();phonkLaser.sampledRay.reset();phonkLaser.deferredRelease.reset();phonkLaser.pendingBeam.clear();phonkLaser.rays.clear();phonkLaser.sampleClock=0.f;
}

void SHIP::SaveHullMaterial() try
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    using namespace storm::ship::material;
    auto*model=GetModel();auto*character=GetACharacter();if(!phonkLaser.materialReady||!model||!character)return;
    phonkLaser.materialSavePending=true;
    for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)&&(!node->geo->HullMaterialReady()||node->geo->HasPendingHullRebuild()))return;
    const uint64_t next=phonkLaser.materialRevision+1;if(!next)return;
    auto*state=character->VerifyAttributeClass("Ship")->VerifyAttributeClass("HullMaterial");
    state->SetAttributeUseDword("version",1);state->SetAttribute("model",cShipIniName);
    for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)){
        const std::string name=node->GetName()?node->GetName():"";auto binding=std::find_if(phonkLaser.bindings.begin(),phonkLaser.bindings.end(),[&](const auto&b){return b.node==name;});
        if(binding==phonkLaser.bindings.end()){phonkLaser.bindings.push_back({name});binding=std::prev(phonkLaser.bindings.end());}
        if(binding->savedGeometry!=node->geo->GeometryGeneration()||binding->savedCollision!=node->geo->HullMaterialRevision()||binding->materialRestorePayload.empty()){
            const auto&payload=node->geo->HullMaterialPayload();if(payload.empty())return;
            writeNode(state,unsigned(n),name,next,payload,node->geo->HullMaterialTail());
            if(binding->materialRestorePayload.size()!=payload.size()||binding->materialRestorePayload.compare(payload.size()>16?payload.size()-16:0,16,payload,payload.size()>16?payload.size()-16:0,16)!=0)binding->materialRestorePayload=payload;
            binding->materialRestoreTail=node->geo->HullMaterialTail();
            binding->savedGeometry=node->geo->GeometryGeneration();binding->savedCollision=node->geo->HullMaterialRevision();
        }
        binding->materialGeneration=node->geo->GeometryGeneration();
    }
    auto*meta=writableMetadata(state);meta->SetAttributeUseFloat("remaining",phonkLaser.remaining);meta->SetAttributeUseFloat("waterplane",phonkLaser.originalWaterplaneArea);
    char repairPercent[32];std::snprintf(repairPercent,sizeof(repairPercent),"%.17g",phonkLaser.materialRepairPercent);meta->SetAttribute("repairPercent",repairPercent);
    for(const auto&record:{std::make_pair("contour",&phonkLaser.contour),std::make_pair("keel",&phonkLaser.originalKeel)}){auto*points=meta->VerifyAttributeClass(record.first);points->SetAttributeUseDword("count",uint32_t(record.second->size()));for(size_t n=0;n<record.second->size();++n){const auto&p=(*record.second)[n];auto*point=points->VerifyAttributeClass("p"+std::to_string(n));point->SetAttributeUseFloat("x",p.x);point->SetAttributeUseFloat("y",p.y);point->SetAttributeUseFloat("z",p.z);}}
    meta->SetAttribute("revision",std::to_string(next).c_str());
    // Node bytes were packed by the value worker. This last scalar is the only
    // publication marker; a SAVE never observes an uncommitted node version.
    state->SetAttribute("revision",std::to_string(next).c_str());phonkLaser.materialRevision=next;
    for(auto&binding:phonkLaser.bindings)binding.materialRevision=next;phonkLaser.materialSavePending=false;
#endif
}
catch(...){phonkLaser.materialSavePending=true;}

bool SHIP::EnsureHullMaterial()
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (!storm_hull_damage::EnableHullSectionRelease) return false;
    using namespace storm::ship::material;
    auto*model=GetModel();auto*character=GetACharacter();if(!model||!character)return false;
    ConfigureHullContactFrame(model->GetNode(0));
    if(phonkLaser.materialReady&&phonkLaser.materialRevision&&!character->FindAClass(character,"Ship.HullMaterial")&&!phonkLaser.materialResetPending){
        CancelPhonkLaserWork();phonkLaser.materialSavePending=false;phonkLaser.materialResetPending=true;phonkLaser.materialPendingRevision=phonkLaser.materialRevision+1;}
    if(phonkLaser.materialSavePending){SaveHullMaterial();if(phonkLaser.materialSavePending)return false;}
    auto*state=character->FindAClass(character,"Ship.HullMaterial");uint64_t version=0;
    const bool saved=stateHeader(state,cShipIniName,version);
    // Absence while mounting means old SAVE import. Absence after a committed
    // owner existed is an explicit repair/reset, never permission to reimport it.
    if(phonkLaser.materialReady&&!state&&!phonkLaser.materialResetPending){
        CancelPhonkLaserWork();phonkLaser.materialResetPending=true;phonkLaser.materialPendingRevision=phonkLaser.materialRevision+1;
    }
    if(state&&!saved)return false; // malformed/foreign state leaves the last good surface intact
    float savedRemaining=1.f,savedWaterplane=0.f;double savedRepair=0.;std::vector<CVECTOR>savedContour,savedKeel;
    if(saved&&(!phonkLaser.materialReady||version!=phonkLaser.materialRevision)){auto*meta=metadata(state,version);if(!meta)return false;savedRemaining=meta->GetAttributeAsFloat("remaining",1.f);savedWaterplane=meta->GetAttributeAsFloat("waterplane");
        const char*r=meta->GetAttribute("repairPercent");char*end=nullptr;savedRepair=r?std::strtod(r,&end):0.;if(!std::isfinite(savedRemaining)||savedRemaining<0||savedRemaining>1||!std::isfinite(savedWaterplane)||savedWaterplane<0||!std::isfinite(savedRepair)||savedRepair<0||(r&&(!end||*end)))return false;
        for(const auto&record:{std::make_pair("contour",&savedContour),std::make_pair("keel",&savedKeel)})if(auto*points=meta->GetAttributeClass(record.first)){const unsigned count=points->GetAttributeAsDword("count");if(count>128)return false;for(unsigned n=0;n<count;++n){auto*p=points->GetAttributeClass("p"+std::to_string(n));if(!p)return false;CVECTOR point(p->GetAttributeAsFloat("x"),p->GetAttributeAsFloat("y"),p->GetAttributeAsFloat("z"));if(!finite(point))return false;record.second->push_back(point);}}
    }
    const auto rebuildIngress=[&]{auto*root=model->GetNode(0);if(!root||!root->geo)return;phonkLaser.breaches.clear();phonkLaser.breachIndex.clear();const float scale=~root->loc_mtx.Vx();
        for(const auto&opening:root->geo->HullMaterialOpenings()){CVECTOR point;model->mtx.MulToInv(root->glob_mtx*CVECTOR(opening.point.x,opening.point.y,opening.point.z),point);storm::ship::phonk::LaserBreach breach{point,0.f,6.f,opening.area*scale};breach.source=opening.source;phonkLaser.breachIndex[breach.source]=phonkLaser.breaches.size();phonkLaser.breaches.push_back(breach);}};
    if(phonkLaser.materialResetPending){
        bool ready=true;for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node))ready=node->geo->ResetHullMaterial(uint64_t(blots_id),phonkLaser.materialPendingRevision)&&ready;
        if(!ready)return false;
        phonkLaser.cuts.clear();phonkLaser.cutSequence=phonkLaser.cutHistoryBase=0;phonkLaser.breaches.clear();phonkLaser.breachIndex.clear();phonkLaser.edges.clear();phonkLaser.contour.clear();phonkLaser.originalKeel.clear();
        phonkLaser.originalWaterplaneArea=0;phonkLaser.remaining=1;phonkLaser.flooded=phonkLaser.floodCapacity=0;phonkLaser.structuralFailure=phonkLaser.failureReported=false;
        phonkLaser.zoneStress.fill(0.f);phonkLaser.zoneLastCleavedAt.fill(0.);phonkLaser.lastGunCleavedAt=-10.;phonkLaser.fractureCount=0;
        phonkLaser.materialRepairPercent=0.;phonkLaser.materialRepairPending=false;phonkLaser.materialResetPending=false;
        for(auto&binding:phonkLaser.bindings){binding.savedGeometry=binding.savedCollision=0;binding.materialRestorePayload.clear();}
        SaveHullMaterial();return true;
    }
    // Decode only a changed persisted revision or a recreated node. Ordinary
    // frames read two scalar markers and immutable cached payload references.
    bool ready=true;
    for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)){
        const std::string name=node->GetName()?node->GetName():"";auto binding=std::find_if(phonkLaser.bindings.begin(),phonkLaser.bindings.end(),[&](const auto&b){return b.node==name;});
        if(binding==phonkLaser.bindings.end()){phonkLaser.bindings.push_back({name});binding=std::prev(phonkLaser.bindings.end());}
        if(saved){
            if(binding->materialRevision!=version){uint64_t checked=0;std::string payload;std::vector<storm_ship_laser::Plane>tail;if(!readNode(state,cShipIniName,unsigned(n),name,checked,payload,&tail))return false;binding->materialRestorePayload=std::move(payload);binding->materialRestoreTail=std::move(tail);binding->materialRevision=version;binding->materialGeneration=0;}
            if(binding->materialGeneration!=node->geo->GeometryGeneration()||!node->geo->HullMaterialReady()){
                if(!node->geo->RestoreHullMaterial(uint64_t(blots_id),version,binding->materialRestorePayload,binding->materialRestoreTail))ready=false;
                else binding->materialGeneration=node->geo->GeometryGeneration();
            }
        }else{
            if(!phonkLaser.cuts.empty()&&(binding->generation!=node->geo->GeometryGeneration()||binding->planes!=phonkLaser.cuts.size())){ready=false;continue;}
            // Prepare also polls an existing request. Every node must advance
            // in Execute even when its rendering is hidden or frustum-culled.
            if(!node->geo->PrepareHullMaterial(uint64_t(blots_id)))ready=false;
        }
    }
    if(!ready)return false;
    if(!phonkLaser.materialReady||(saved&&version!=phonkLaser.materialRevision)){
        if(saved){phonkLaser.materialRevision=version;phonkLaser.remaining=savedRemaining;phonkLaser.originalWaterplaneArea=savedWaterplane;phonkLaser.materialRepairPercent=savedRepair;phonkLaser.contour=std::move(savedContour);phonkLaser.originalKeel=std::move(savedKeel);}
        rebuildIngress();phonkLaser.materialReady=true;
        phonkLaser.cuts.clear();phonkLaser.cutHistoryBase=phonkLaser.cutSequence=0;
        if(!saved)SaveHullMaterial();
    }
    auto*repair=character->FindAClass(character,"Ship.HullMaterialRepair");const double percent=repair?repair->GetAttributeAsFloat("percent"):0.;
    if(!phonkLaser.materialRepairPending&&std::isfinite(percent)&&percent>phonkLaser.materialRepairPercent){
        // Freeze one actual repaired quota until its material publication. A
        // later script repair remains pending as a subsequent positive delta.
        phonkLaser.materialRepairPending=true;phonkLaser.materialRepairTarget=percent;phonkLaser.materialPendingRevision=phonkLaser.materialRevision+1;
    }
    if(phonkLaser.materialRepairPending){auto*root=model->GetNode(0);if(!root||!root->geo)return false;
        // Poll the frozen quota first: Draw may already have published it. Only
        // a rejected, unpublished quota may be replaced at this same revision.
        if(!root->geo->RepairHullMaterial(uint64_t(blots_id),phonkLaser.materialPendingRevision,phonkLaser.materialRepairTarget-phonkLaser.materialRepairPercent)){
            if(!root->geo->HasPendingHullRebuild()&&std::isfinite(percent)&&percent>phonkLaser.materialRepairTarget){
                phonkLaser.materialRepairTarget=percent;
                root->geo->RepairHullMaterial(uint64_t(blots_id),phonkLaser.materialPendingRevision,phonkLaser.materialRepairTarget-phonkLaser.materialRepairPercent);
            }
            return false;
        }
        phonkLaser.materialRepairPercent=phonkLaser.materialRepairTarget;phonkLaser.materialRepairPending=false;
        rebuildIngress();
        SaveHullMaterial();
    }
    return true;
#else
    return false;
#endif
}

bool SHIP::ApplyPhonkLaserCut(const storm::ship::phonk::LaserPlane &plane, bool restoring,
                            int32_t sourceOwner, ATTRIBUTES *attacker, bool payPartialDamage,
                            const CVECTOR &fragmentImpulse, float impactRadius)
{
    if (!restoring && PhonkActive()) return false;
    for (const auto &beam : plane.beams)
        if (!storm_hull_damage::validPhysicalBeam(beam)) return false;
    if (restoring) return ApplyPhonkLaserCutNow(plane, true, sourceOwner, attacker, payPartialDamage);
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (!bMounted || !GetACharacter() || !GetModel() ||
        !storm_ship_laser::valid(cutField(plane)) || !finite(plane.normal) ||
        std::abs((~plane.normal) - 1.f) > .002f || !finite(fragmentImpulse) ||
        (!phonkLaser.materialReady && !compactLegacyBeamHistory(phonkLaser, phonkLaserWork, plane.beams.size(), GetACharacter(), cShipIniName)) ||
        !EnsureCutFragments()) return false;
    unsigned reserved = (phonkLaser.materialReady?0:storm_hull_damage::cutHistoryCost(phonkLaser.cuts)) +
        storm_hull_damage::cutRecordCost(plane.beams.size());
    for (const auto &pending : phonkLaserWork.requests)
        reserved += storm_hull_damage::cutRecordCost(pending.plane.beams.size());
    if (phonkLaserWork.active) reserved += storm_hull_damage::cutRecordCost(phonkLaserWork.active->plane.beams.size());
    if (reserved > storm_hull_damage::MaxCutRecords) return false;
    storm::ship::phonk::LaserCutRequest request;
    request.plane = plane; request.owner = sourceOwner; request.payPartialDamage = payPartialDamage;
    request.queuedAt=phonkLaser.time;
    request.predecessors = phonkLaser.materialReady?phonkLaser.cutSequence:phonkLaser.cuts.size(); request.impulse = fragmentImpulse;
    if (plane.charred && !plane.beams.empty()) for (const auto &prior : phonkLaser.cuts)
        storm_ship_laser::continueBeamDose(request.plane.beams, prior.beams);
    if (impactRadius > 0.f) { request.impact = phonkLaser.impact; request.impactRadius = impactRadius; }
    if (attacker) for (const auto id : core.GetEntityIds("ship"))
        if (auto *ship = dynamic_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->GetACharacter() == attacker)
        { request.attacker = uint64_t(id); break; }
    if(!request.plane.beams.empty()&&!request.impact&&~request.impulse==0.f&&!phonkLaserWork.requests.empty()){
        auto&tail=phonkLaserWork.requests.back();
        const auto thermal=[](const auto&field){return field.charred&&std::all_of(field.beams.begin(),field.beams.end(),[](const auto&beam){return beam.specificWork==0.f&&beam.contactStrength==0.f;});};
        const bool sameEpisode=thermal(request.plane)&&thermal(tail.plane);
        const bool sameSalvo=!sameEpisode&&std::abs(request.queuedAt-tail.queuedAt)<=0.12;
        if(!tail.releaseOnly&&!tail.rejectedFence&&(sameEpisode||sameSalvo)&&!tail.impact&&~tail.impulse==0.f&&!tail.plane.beams.empty()&&tail.owner==request.owner&&tail.attacker==request.attacker&&tail.payPartialDamage==request.payPartialDamage&&tail.plane.charred==request.plane.charred&&tail.plane.laserGlow==request.plane.laserGlow&&(sameEpisode||tail.predecessors==request.predecessors)&&tail.plane.beams.size()+request.plane.beams.size()<=storm_hull_damage::MaxBeamSamples){
            tail.predecessors=std::min(tail.predecessors,request.predecessors);tail.plane.beams.insert(tail.plane.beams.end(),request.plane.beams.begin(),request.plane.beams.end());return true;}
    }
    if(phonkLaserWork.requests.size()+bool(phonkLaserWork.active)>=storm_hull_damage::MaxSplitPlanes)return false;
    phonkLaserWork.requests.push_back(std::move(request));
    if(!phonkLaserWork.future.valid())StartPhonkLaserWork();
    return true;
#else
    return false;
#endif
}

bool SHIP::StartPhonkLaserWork() try
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    using namespace storm::ship::phonk;
    if (phonkLaserWork.future.valid() || phonkLaserWork.requests.empty()) return true;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!bMounted || !root || !root->geo) return false;
    if (storm_hull_damage::EnableHullSectionRelease && !EnsureHullMaterial()) return true;
    const auto fence=hullWorkFence(model);size_t waiting=phonkLaserWork.requests.size();
    while(waiting&&phonkLaserWork.requests.front().rejectedFence==fence){
        auto rejected=std::move(phonkLaserWork.requests.front());
        phonkLaserWork.requests.pop_front();
        if (++rejected.retryCount <= 2) phonkLaserWork.requests.push_back(std::move(rejected));
        --waiting;
    }
    if(!waiting)return true;
    // Ordinary cannon damage and history restoration publish one combined
    // surface. Keep the exact queued dose until that snapshot is available.
    for (int n = 0; auto *node = model->GetNode(n); ++n)
        if (isPhysicalHullNode(node))
        {
            if (node->geo->HasPendingHullRebuild()) return true;
            if (!phonkLaser.materialReady&&!phonkLaser.cuts.empty() && std::none_of(phonkLaser.bindings.begin(), phonkLaser.bindings.end(), [&](const auto &binding)
                { return binding.node == (node->GetName() ? node->GetName() : "") &&
                         binding.generation == node->geo->GeometryGeneration() && binding.planes == phonkLaser.cuts.size(); }))
                return true; // Failed restores also retain the queued dose.
        }
    LaserCutWork work;
    work.epoch = phonkLaserWork.epoch; work.model = uint64_t(GetModelEID()); work.modelName = cShipIniName;
    work.request = phonkLaserWork.requests.front();
    auto &plane = work.request.plane;
    // A stale trace can still see the previous bore entrance while its worker
    // runs. Advance only through predecessors which actually committed.
    if (!work.request.releaseOnly&&plane.charred && !plane.beams.empty())
        for (size_t n = phonkLaser.materialReady?size_t(work.request.predecessors>phonkLaser.cutHistoryBase?work.request.predecessors-phonkLaser.cutHistoryBase:0):work.request.predecessors; n < phonkLaser.cuts.size(); ++n)
            storm_ship_laser::continueBeamDose(plane.beams, phonkLaser.cuts[n].beams);
    work.originalContour = phonkLaser.contour; work.originalKeel = phonkLaser.originalKeel;
    work.originalArea = phonkLaser.originalWaterplaneArea;
    if (work.originalContour.empty() && phonkLaser.cuts.empty())
    {
        CVECTOR contour[128]; int32_t count = 0;
        const auto visible = model->mtx;
        BuildContour(contour, count, 1.f); model->mtx = visible; model->Update();
        if (count >= 3 && count <= 128)
        {
            work.originalContour.assign(contour, contour + count);
            work.originalArea = contourArea(work.originalContour);
            if (bKeelContour) work.originalKeel.assign(std::begin(vKeelContour), std::end(vKeelContour));
        }
        else if (!plane.beams.empty()) return false;
    }
    if(work.request.releaseOnly||!plane.beams.empty())work.contour=work.originalContour;
    else if (!clipHullWaterline(work.originalContour, cutField(plane), phonkLaser.materialReady, work.contour))
        return false;
    if (work.contour.size() < 3) work.contour.clear();
    unsigned nodes = 0;
    std::vector<NODE*> affected, supportReceivers;
    for (int n = 0; auto *node = model->GetNode(n); ++n)
        if (isPhysicalHullNode(node) && (!IsAuthoredMastNode(node) || !plane.beams.empty())) {
            ++nodes;
            bool intersects=plane.beams.empty()||work.request.releaseOnly;
            if(!intersects){
                GEOS::INFO info{};node->geo->GetInfo(info);
                storm_ship_laser::Bounds box;bool first=true;
                for(unsigned corner=0;corner<8;++corner){
                    CVECTOR point(info.boxcenter.x+((corner&1)?1.f:-1.f)*info.boxsize.x*.5f,
                        info.boxcenter.y+((corner&2)?1.f:-1.f)*info.boxsize.y*.5f,
                        info.boxcenter.z+((corner&4)?1.f:-1.f)*info.boxsize.z*.5f),local;
                    model->mtx.MulToInv(node->glob_mtx*point,local);
                    const storm_ship_laser::Vec3 p{local.x,local.y,local.z};
                    if(first){box={p,p};first=false;}else {
                        box.lo={std::min(box.lo.x,p.x),std::min(box.lo.y,p.y),std::min(box.lo.z,p.z)};
                        box.hi={std::max(box.hi.x,p.x),std::max(box.hi.y,p.y),std::max(box.hi.z,p.z)};
                    }
                }
                for(const auto&beam:plane.beams)if(storm_ship_hull::overlaps(box,storm_ship_laser::beamBounds(beam))){intersects=true;break;}
            }
            if(intersects)affected.push_back(node);
        }
    work.physicalNodes=nodes;
    // A mast need not intersect the beam to lose its supporting hull. Include
    // dependent assemblies as support-only consumers of the same transaction.
    std::vector<NODE*> dependents;
    for(const auto&mast:pMasts)if(!mast.bBroken&&isPhysicalHullNode(mast.pNode)&&
        std::find(affected.begin(),affected.end(),mast.pNode)==affected.end())
        for(auto*ancestor=mast.pNode->parent;ancestor;ancestor=ancestor->parent)
            if(std::find(affected.begin(),affected.end(),ancestor)!=affected.end()){
                dependents.push_back(mast.pNode);break;}
    supportReceivers.insert(supportReceivers.end(),dependents.begin(),dependents.end());
    for(auto*node:affected)if(IsAuthoredMastNode(node))for(auto*ancestor=node->parent;ancestor;ancestor=ancestor->parent)
        if(isPhysicalHullNode(ancestor)&&std::find(affected.begin(),affected.end(),ancestor)==affected.end()&&std::find(supportReceivers.begin(),supportReceivers.end(),ancestor)==supportReceivers.end())supportReceivers.push_back(ancestor);
    const unsigned budget = std::max(storm_hull_damage::MaxFragmentGroups, nodes);
    for (int n = 0; auto *node = model->GetNode(n); ++n)
    {
        if (!isPhysicalHullNode(node) || (IsAuthoredMastNode(node) && plane.beams.empty())) continue;
        const bool supportOnly=std::find(affected.begin(),affected.end(),node)==affected.end();
        if(supportOnly&&std::find(supportReceivers.begin(),supportReceivers.end(),node)==supportReceivers.end())continue;
        LaserCutTarget target; target.node = n; target.name = node->GetName() ? node->GetName() : ""; target.local = node->loc_mtx;
        target.supportOnly=supportOnly;
        storm_ship_laser::SupportSpan span; const storm_ship_laser::SupportSpan *support = nullptr;
        if (!plane.beams.empty()) for (const auto &mast : pMasts) if (!mast.bBroken && mast.pNode == node)
        {
            CVECTOR base,tip;node->glob_mtx.MulToInv(model->mtx*mast.vSrc,base);node->glob_mtx.MulToInv(model->mtx*mast.vDst,tip);
            span={{base.x,base.y,base.z},{tip.x,tip.y,tip.z}};support=&span;break;
        }
        // Capture this geometry's remaining buffer allowance. The worker debits
        // only actual outputs; untouched later nodes need no reserved fragment.
        if (!node->geo->CaptureLaserInput(uint64_t(blots_id), nodeCutField(model->mtx, node, plane), budget,
                                          support, target.input)) {
            // Never let a non-root decorative/child node abort a planar hull cleavage.
            if (n != 0 && plane.beams.empty()) continue;
            return false;
        }
        target.input.releaseOnly=work.request.releaseOnly;
        // Work is normalized in one whole-hull area domain. Convert that root
        // area to the target node's local metric, including authored node scale.
        const double rootScale=~root->glob_mtx.Vx(),nodeScale=~node->glob_mtx.Vx();
        target.input.structuralArea=root->geo->HullMaterialStructuralArea()*rootScale/std::max(1.e-12,nodeScale);
        work.targets.push_back(std::move(target));
    }
    // Only authored ancestors can carry this mast. Capture values here; joint
    // intersection and retained-material work stay inside the existing worker.
    for(auto &target:work.targets)if(target.input.hasSupport){
        auto *node=model->GetNode(target.node);
        CMatrix relative=node->loc_mtx;
        for(auto *ancestor=node->parent;ancestor;ancestor=ancestor->parent){
            auto receiver=std::find_if(work.targets.begin(),work.targets.end(),[&](const auto &entry){return model->GetNode(entry.node)==ancestor;});
            const CMatrix captured=relative;
            relative=CMatrix(relative,ancestor->loc_mtx);
            if(receiver==work.targets.end())continue;
            LaserMastContact joint;joint.receiver=receiver->node;joint.receiverGeneration=receiver->input.generation;joint.mastGeneration=target.input.generation;
            const CVECTOR values[]={captured.Pos(),captured.Vx(),captured.Vy(),captured.Vz()};
            for(unsigned n=0;n<4;++n)joint.transform[n]={values[n].x,values[n].y,values[n].z};
            const auto binding=std::find_if(phonkLaser.bindings.begin(),phonkLaser.bindings.end(),[&](const auto &entry){return entry.node==target.name;});
            if(binding!=phonkLaser.bindings.end())for(const auto &cached:binding->mastContacts){
                bool same=cached.receiver==joint.receiver&&cached.receiverGeneration==joint.receiverGeneration&&cached.mastGeneration==joint.mastGeneration;
                for(unsigned n=0;n<4;++n)same=same&&cached.transform[n].x==joint.transform[n].x&&cached.transform[n].y==joint.transform[n].y&&cached.transform[n].z==joint.transform[n].z;
                if(same){joint.contact=cached.contact;break;}
            }
            target.mastContacts.push_back(std::move(joint));receiver->mastSupportReceiver=true;
        }
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto future = std::async(std::launch::async, [work = std::move(work), cancel, budget, traceOwner=uint64_t(blots_id), allowance = storm_geometry_work::allowance()]() mutable {
        try {
            storm_ship_damage_trace::Phase timing("laser-work",traceOwner);
            storm_geometry_work::Scope scope(allowance, cancel);
            unsigned remaining = budget;
            for (auto &target : work.targets) {
                if (cancel->load(std::memory_order_relaxed)) return std::move(work);
                if(target.supportOnly)continue;
                storm_ship_damage_trace::Phase targetTiming("laser-target",traceOwner,target.node);
                work.failedNode=target.node;work.failure="prepare";
                target.input.fragmentLimit = std::min(target.input.fragmentLimit, remaining);
                if (!(target.input.fingerprint?storm::ship::material::prepare(target.input,target.projection):storm_ship_laser::prepare(target.input, target.projection))) {
                    // Never let a failing secondary child node abort the root hull cleavage.
                    if (target.node != 0 && work.request.plane.beams.empty()) {
                        target.projection = {};
                        target.supportOnly = true;
                        continue;
                    }
                    return std::move(work);
                }
                if(target.node==0&&target.input.fingerprint)storm::ship::material::prepareContactProjection(target.input,target.projection,target.input.contactTransform);
                if (target.node == 0 && !target.projection.result.changed && work.request.plane.beams.empty() && !work.request.releaseOnly) return std::move(work);
                const auto produced = unsigned(target.projection.result.fragments.size());
                if (produced > remaining){work.failure="fragment-budget";return std::move(work);}
                remaining -= produced;
            }
            using namespace storm::ship::mast_support;
            storm_ship_damage_trace::Phase supportTiming("mast-joints",traceOwner);
            work.failedNode=-1;work.failure="support-validation";
            std::map<int,std::unique_ptr<Index<storm_ship_laser::SurfaceBase>>>authoredIndices;
            std::map<int,std::unique_ptr<Index<storm_ship_laser::Surface>>>retainedIndices;
            for(auto &target:work.targets)if(target.input.hasSupport){
                bool known=false,supported=false;
                const auto mast=target.input.surface->supportOriginal?target.input.surface->supportOriginal:target.input.surface->original;
                if(!mast)continue;
                for(auto &joint:target.mastContacts){
                    auto receiver=std::find_if(work.targets.begin(),work.targets.end(),[&](const auto &entry){return entry.node==joint.receiver;});
                    if(receiver==work.targets.end())continue;
                    const auto hull=receiver->input.surface->supportOriginal?receiver->input.surface->supportOriginal:receiver->input.surface->original;
                    if(!hull)continue;
                    if(!joint.contact||joint.contact->hull!=hull||joint.contact->mast!=mast){
                        auto &index=authoredIndices[joint.receiver];if(!index)index=std::make_unique<Index<storm_ship_laser::SurfaceBase>>(*hull);
                        joint.contact=capture(hull,mast,*index,receiver->input.wood,receiver->input.hasSupport,[&](storm_ship_laser::Vec3 p){return joint.transform[0]+joint.transform[1]*p.x+joint.transform[2]*p.y+joint.transform[3]*p.z;});
                    }
                    if(joint.contact->regions.empty())continue;
                    known=true;
                    // A health-only projection has the identical material. It
                    // cannot remove any of the previously valid finite joints.
                    const auto &after=receiver->projection.kept?*receiver->projection.kept:*receiver->input.surface;
                    auto &index=retainedIndices[joint.receiver];if(!index)index=std::make_unique<Index<storm_ship_laser::Surface>>(after);
                    if(!lost(*joint.contact,*index)){supported=true;break;}
                }
                if(known&&!supported)target.projection.result.supportSevered=true;
            }
            work.valid = !cancel->load(std::memory_order_relaxed);
            if(work.valid)work.failure.clear();
        } catch (const std::exception &error) { work.valid = false;work.failure+=std::string(": ")+error.what(); }
        return std::move(work);
    });
    phonkLaserWork.future = std::move(future); phonkLaserWork.cancel = std::move(cancel);
    phonkLaserWork.active = std::move(phonkLaserWork.requests.front()); phonkLaserWork.requests.pop_front();
#endif
    return true;
}
catch (const std::exception &) { return false; }

bool SHIP::PrepareHullContactBodies(const std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>&delta,
                                  const CMatrix&nodeToModel,const CMatrix&eventWorld,const CVECTOR&eventVelocity,
                                  float eventYawVelocity,double preEditMassKg,double beforeRetainedVolume) try
{
    using namespace storm::ship::phonk;
    if(!delta||phonkLaser.contactTransfer||delta->released.size()>storm_hull_damage::MaxFragmentGroups)return false;
    auto*model=GetModel();auto*root=model?model->GetNode(0):nullptr;
    if(!root||!root->geo)return false;
    if(!delta->released.empty()&&(!EnsureCutFragments()||!(preEditMassKg>0.)||!(beforeRetainedVolume>0.)||!std::isfinite(preEditMassKg)||!std::isfinite(beforeRetainedVolume)))return false;
    std::vector<LaserFragment> prepared;prepared.reserve(delta->released.size());
    double releasedMass=0.;
    for(size_t index=0;index<delta->released.size();++index){
        const auto&body=delta->released[index];
        if(!(body.volume>0.)||!std::isfinite(body.volume)||!std::isfinite(body.surfaceArea))return false;
        LaserFragment piece;piece.node=root->GetName()?root->GetName():"";
        piece.token=phonkLaser.contactToken+index;piece.generation=root->geo->GeometryGeneration();
        piece.world=eventWorld*nodeToModel;piece.time=phonkLaser.time;
        piece.center=CVECTOR(body.centroid.x,body.centroid.y,body.centroid.z);
        piece.contactOrigin=eventWorld.Pos();
        piece.velocity=eventVelocity+(CVECTOR(0.f,eventYawVelocity,0.f)^(piece.world*piece.center-piece.contactOrigin));
        piece.spin=CVECTOR(0.f,eventYawVelocity,0.f);piece.surfaceArea=float(body.surfaceArea);
        const float scale=fragmentScale(piece.world);
        if(!(scale>0.f))return false;
        piece.mass=float(preEditMassKg*body.volume/beforeRetainedVolume);
        if(!(piece.mass>0.f)||!std::isfinite(piece.mass))return false;
        releasedMass+=piece.mass;if(releasedMass>preEditMassKg*(1.+1.e-6))return false;
        const CVECTOR lo(body.bounds.lo.x,body.bounds.lo.y,body.bounds.lo.z),hi(body.bounds.hi.x,body.bounds.hi.y,body.bounds.hi.z),center=(lo+hi)*.5f;
        std::array<storm_ship_hull::Vec3,14>support;
        for(unsigned corner=0;corner<8;++corner)piece.support[corner]=CVECTOR((corner&1)?hi.x:lo.x,(corner&2)?hi.y:lo.y,(corner&4)?hi.z:lo.z);
        piece.support[8]=CVECTOR(lo.x,center.y,center.z);piece.support[9]=CVECTOR(hi.x,center.y,center.z);
        piece.support[10]=CVECTOR(center.x,lo.y,center.z);piece.support[11]=CVECTOR(center.x,hi.y,center.z);
        piece.support[12]=CVECTOR(center.x,center.y,lo.z);piece.support[13]=CVECTOR(center.x,center.y,hi.z);
        piece.radiusSquared=.25f;
        for(unsigned n=0;n<support.size();++n){const auto&p=piece.support[n];support[n]={p.x,p.y,p.z};piece.radiusSquared=std::max(piece.radiusSquared,~(p-piece.center));}
        piece.contactShape=storm::ship::fragment_contact::makeProxy(support);
        if(!piece.contactShape.valid())return false;
        piece.timber=storm::ship::fragment_contact::timberBuoyancy({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z});
        piece.physical=std::shared_ptr<const storm::ship::material::convex::Body>(delta,&body);
        piece.transfer=delta;piece.transferIndex=index;prepared.push_back(std::move(piece));
    }
    phonkLaser.fragments.reserve(phonkLaser.fragments.size()+prepared.size());
    phonkLaser.contactBodies=std::move(prepared);phonkLaser.contactTransfer=delta;
    return true;
}
catch(const std::exception&){return false;}

void SHIP::CommitHullContactBodies(const std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>&delta) noexcept
{
    if(phonkLaser.contactTransfer!=delta)return;
    for(auto&piece:phonkLaser.contactBodies)phonkLaser.fragments.push_back(std::move(piece));
    phonkLaser.contactToken+=phonkLaser.contactBodies.size();
    phonkLaser.contactBodies.clear();phonkLaser.contactTransfer.reset();
}

void SHIP::DiscardHullContactBodies(const std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>&delta) noexcept
{
    if(phonkLaser.contactTransfer!=delta)return;
    phonkLaser.contactBodies.clear();phonkLaser.contactTransfer.reset();
}

void SHIP::ApplyHullContactBodyImpulse(const std::shared_ptr<const storm::ship::material::convex::PhysicalDelta>&delta,
                                     const CVECTOR&velocity,float yaw)
{
    for(auto&piece:phonkLaser.fragments)if(piece.transfer==delta){
        piece.velocity+=velocity+(CVECTOR(0.f,yaw,0.f)^(piece.world*piece.center-piece.contactOrigin));
        piece.spin.y+=yaw;
    }
}

void SHIP::PollPhonkLaserWork(uint32_t delta)
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (!delta) return;
    if(auto*model=GetModel())for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)){
        node->geo->PollHullRebuild();
        std::shared_ptr<const storm::ship::material::convex::PhysicalDelta> transfer;
        storm_ship_laser::Result result;
        if(!node->geo->TakeHullContactResult(transfer,result))continue;
        for(size_t index=0;index<result.fragments.size();++index){
            auto bodyTransfer=transfer;size_t bodyIndex=index;
            if(!transfer->steps.empty())for(const auto&step:transfer->steps){
                if(bodyIndex<step->released.size()){bodyTransfer=step;break;}
                bodyIndex-=step->released.size();
            }
            const auto found=std::find_if(phonkLaser.fragments.begin(),phonkLaser.fragments.end(),[&](const auto&piece){return piece.transfer==bodyTransfer&&piece.transferIndex==bodyIndex;});
            if(found==phonkLaser.fragments.end()){node->geo->ReleaseLaserFragment(uint64_t(blots_id),result.fragments[index].fragment);continue;}
            const auto&body=result.fragments[index];
            found->token=body.fragment;found->generation=node->geo->GeometryGeneration();found->surfaceArea=body.surfaceArea;
            found->contactShape=storm::ship::fragment_contact::makeProxy(body.support);
            for(unsigned p=0;p<found->support.size();++p)found->support[p]=CVECTOR(body.support[p].x,body.support[p].y,body.support[p].z);
            found->physical.reset();found->transfer.reset();
        }
        if(phonkLaser.contactPublication){
            auto publication=std::move(*phonkLaser.contactPublication);
            phonkLaser.contactPublication.reset();
            // These bodies already transferred in the physical contact phase.
            // Publish only the material consequences, never duplicate bodies/HP.
            result.fragment=0;result.fragments.clear();
            storm::ship::phonk::LaserCutTarget target;target.node=n;target.result=std::move(result);
            publication.targets.push_back(std::move(target));
            ApplyPhonkLaserCutNow(publication.request.plane,false,publication.request.owner,nullptr,false,&publication);
            // Reconcile assemblies against the newly retained support through
            // the same cached joint worker, with no second weapon dose.
            auto support=publication.request;support.releaseOnly=true;support.payPartialDamage=false;
            support.predecessors=phonkLaser.cutSequence;
            phonkLaserWork.requests.push_front(std::move(support));
        }
        phonkLaser.materialSavePending=true;
    }
    if(auto*model=GetModel();model&&phonkLaser.materialReady){bool pending=false,available=false;for(int n=0;auto*node=model->GetNode(n);++n)if(isPhysicalHullNode(node)&&node->geo->HasDeferredHullSections()){pending=true;available|=node->geo->HullFragmentAllowance()>0;}
        if(!pending)phonkLaser.deferredRelease.reset();
        else{if(!phonkLaser.deferredRelease){storm::ship::phonk::LaserCutRequest request;request.plane.normal=CVECTOR(0.f,1.f,0.f);request.owner=phonkLaser.floodOwner;request.releaseOnly=true;request.payPartialDamage=false;phonkLaser.deferredRelease=std::move(request);}
            if(available&&phonkLaserWork.requests.size()+bool(phonkLaserWork.active)<storm_hull_damage::MaxSplitPlanes&&(!phonkLaserWork.active||!phonkLaserWork.active->releaseOnly)&&std::none_of(phonkLaserWork.requests.begin(),phonkLaserWork.requests.end(),[](const auto&r){return r.releaseOnly;})){
                auto request=*phonkLaser.deferredRelease;request.releaseOnly=true;request.payPartialDamage=false;request.impact.reset();request.impactRadius=0.f;request.rejectedFence=0;request.predecessors=phonkLaser.cutSequence;phonkLaserWork.requests.push_back(std::move(request));}}}
    if (phonkLaserWork.future.valid())
    {
        if (phonkLaserWork.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        storm::ship::phonk::LaserCutWork work;
        try { work = phonkLaserWork.future.get(); }
        catch (const std::exception &) {
            if (phonkLaserWork.active){
                auto rejected = std::move(*phonkLaserWork.active);
                if (++rejected.retryCount <= 2) {
                    rejected.rejectedFence=hullWorkFence(GetModel());
                    phonkLaserWork.requests.push_back(std::move(rejected));
                }
                core.Trace("Ship cut future rejected; request discarded or retried");
            }
            phonkLaserWork.active.reset();
        }
        phonkLaserWork.cancel.reset();
        auto *model = GetModel();
        bool identity = bMounted && model && work.model == uint64_t(GetModelEID()) && work.modelName == cShipIniName;
        bool rebuilding = false;
        if (identity) for (int n = 0; auto *node = model->GetNode(n); ++n)
            rebuilding = rebuilding || (isPhysicalHullNode(node) && node->geo->HasPendingHullRebuild());
        std::vector<GEOS *> geometries;
        if (work.epoch == phonkLaserWork.epoch && phonkLaserWork.active)
        {
            size_t count = 0;
            if (identity) for (int n = 0; auto *node = model->GetNode(n); ++n)
                if (isPhysicalHullNode(node) && (!IsAuthoredMastNode(node) || !work.request.plane.beams.empty())) ++count;
            identity = identity && count == work.physicalNodes;
            for (const auto &target : work.targets)
            {
                auto *node = identity ? model->GetNode(target.node) : nullptr;
                identity = identity && isPhysicalHullNode(node) && target.name == (node->GetName() ? node->GetName() : "") &&
                    node->geo->GeometryGeneration() == target.input.generation && node->geo->CollisionRevision() == target.input.revision && node->geo->HullMaterialRevision() == target.input.materialRevision;
                // The dose belongs to the captured node-local material at hit
                // time. Subsequent animation cannot erase that accepted hit.
                // Generation/material revisions still fence actual replacement.
                if (!identity) break;
                geometries.push_back(node->geo);
            }
            bool valid = work.valid && identity && !rebuilding;
            bool changed = false;
            if (valid) for (size_t n = 0; n < geometries.size(); ++n)
            {
                if(work.targets[n].supportOnly){work.targets[n].result=work.targets[n].projection.result;
                    changed=changed||work.targets[n].result.supportSevered;continue;}
                if (!geometries[n]->StageLaserProjection(uint64_t(blots_id), std::move(work.targets[n].projection), work.targets[n].result)) {
                    if (work.targets[n].node != 0 && work.request.plane.beams.empty()) {
                        work.targets[n].supportOnly = true;
                        work.targets[n].result = {};
                        continue;
                    }
                    valid = false; work.failedNode = work.targets[n].node; work.failure = "stage-publication"; break;
                }
                changed = changed || work.targets[n].result.changed || work.targets[n].result.stateChanged || work.targets[n].result.supportSevered;
            }
            if (valid)
            {
                for (size_t n=0;n<geometries.size();++n)if(!work.targets[n].supportOnly)geometries[n]->CommitLaserProjection(uint64_t(blots_id));
                for(auto &target:work.targets)if(target.input.hasSupport){
                    auto binding=std::find_if(phonkLaser.bindings.begin(),phonkLaser.bindings.end(),[&](const auto &entry){return entry.node==target.name;});
                    if(binding==phonkLaser.bindings.end()){phonkLaser.bindings.push_back({target.name});binding=std::prev(phonkLaser.bindings.end());}
                    binding->mastContacts=std::move(target.mastContacts);
                }
                auto *attackerShip = dynamic_cast<SHIP *>(core.GetEntityPointer(work.request.attacker));
                if(changed)ApplyPhonkLaserCutNow(work.request.plane, false, work.request.owner,
                    attackerShip ? attackerShip->GetACharacter() : nullptr, work.request.payPartialDamage, &work);
                if(changed){phonkLaser.deferredRelease=work.request;phonkLaser.deferredRelease->releaseOnly=true;phonkLaser.deferredRelease->payPartialDamage=false;phonkLaser.deferredRelease->rejectedFence=0;}
            }
            else
            {
                for (auto *geometry : geometries) geometry->DiscardLaserProjection(uint64_t(blots_id));
                if ((!identity || rebuilding) && bMounted && model && work.model == uint64_t(GetModelEID()) && work.modelName == cShipIniName)
                    phonkLaserWork.requests.push_front(std::move(*phonkLaserWork.active));
                else if(identity&&!rebuilding){
                    auto rejected=std::move(*phonkLaserWork.active);
                    if (work.failure.empty() || work.failure == "unchanged-snapshot" || ++rejected.retryCount > 2) {
                        core.Trace("Ship cut discarded at node %d (%s); queue unblocked", work.failedNode, work.failure.c_str());
                        if (work.request.plane.beams.empty())
                            fprintf(stderr, "[HullCleavage] discarded ship=%s node=%d reason=%s\n", cShipIniName, work.failedNode, work.failure.c_str());
                    } else {
                        rejected.rejectedFence=hullWorkFence(model);
                        phonkLaserWork.requests.push_back(std::move(rejected));
                        core.Trace("Ship cut rejected at node %d, phase %s; retrying (attempt %u)", work.failedNode, work.failure.c_str(), rejected.retryCount);
                    }
                }
                else returnImpact(phonkLaser, *phonkLaserWork.active);
            }
        }
        phonkLaserWork.active.reset();
    }
    if (!StartPhonkLaserWork()&&!phonkLaserWork.requests.empty())
    {
        auto rejected=std::move(phonkLaserWork.requests.front());
        phonkLaserWork.requests.pop_front();
        if (++rejected.retryCount <= 2) {
            rejected.rejectedFence=hullWorkFence(GetModel());
            phonkLaserWork.requests.push_back(std::move(rejected));
        }
    }
#endif
}

bool SHIP::ApplyPhonkLaserCutNow(const storm::ship::phonk::LaserPlane &plane, bool restoring,
                               int32_t sourceOwner, ATTRIBUTES *attacker, bool payPartialDamage,
                               storm::ship::phonk::LaserCutWork *prepared)
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    using namespace storm::ship::phonk;
    for (const auto &beam : plane.beams)
        if (!storm_hull_damage::validPhysicalBeam(beam)) return false;
    if (!restoring && !phonkLaser.materialReady)
        compactLegacyBeamHistory(phonkLaser, phonkLaserWork, plane.beams.size(), GetACharacter(), cShipIniName);
    if (!storm_ship_laser::valid(cutField(plane)) || !finite(plane.normal) || !std::isfinite(plane.distance) ||
        std::abs((~plane.normal) - 1.f) > .002f ||
        (!phonkLaser.materialReady&&!storm_hull_damage::canAppendCut(phonkLaser.cuts, plane.beams.size())))
        return false;
    auto *model = GetModel();
    auto *root = model ? model->GetNode(0) : nullptr;
    if (!root || !root->geo) return false;
    if (!restoring && !EnsureCutFragments()) return false;
    unsigned pendingNodes = 0;
    for (int n = 0; auto *node = model->GetNode(n); ++n)
        if (isPhysicalHullNode(node) && (!IsAuthoredMastNode(node) || !plane.beams.empty())) ++pendingNodes;
    unsigned cutBudget = std::max(storm_hull_damage::MaxFragmentGroups, pendingNodes);
    const auto fragmentBudget = [&] { return cutBudget; };
    CMatrix modelWorld = model->mtx;
    if (prepared)
    {
        phonkLaser.contour = prepared->originalContour;
        phonkLaser.originalWaterplaneArea = prepared->originalArea;
        phonkLaser.originalKeel = prepared->originalKeel;
    }
    else if (phonkLaser.cuts.empty() && phonkLaser.contour.empty())
    {
        CVECTOR contour[128]; int32_t count = 0;
        BuildContour(contour, count, 1.f);
        model->mtx = modelWorld;
        model->Update();
        if (count < 3 || count > 128) return false;
        phonkLaser.contour.assign(contour, contour + count);
        phonkLaser.originalWaterplaneArea = contourArea(phonkLaser.contour);
        if (bKeelContour) phonkLaser.originalKeel.assign(std::begin(vKeelContour), std::end(vKeelContour));
    }
    std::vector<CVECTOR> contour;
    if (prepared) contour = std::move(prepared->contour);
    else if(!plane.beams.empty())contour=phonkLaser.contour;
    else if (!clipHullWaterline(phonkLaser.contour, cutField(plane), phonkLaser.materialReady, contour))
        return false;
    const CVECTOR worldNormal = modelWorld * plane.normal - modelWorld.Pos();
    const uint64_t owner = uint64_t(blots_id);
    const auto cut = [&](int index, NODE *node, storm_ship_laser::Result &result, const storm_ship_laser::SupportSpan *support = nullptr) {
        if (!prepared) return node->geo->CutByLaser(owner, nodeCutField(modelWorld, node, plane), result, fragmentBudget(), support);
        auto target = std::find_if(prepared->targets.begin(), prepared->targets.end(), [&](const auto &entry) { return entry.node == index; });
        if (target == prepared->targets.end()) return false;
        result = std::move(target->result); return true;
    };
    storm_ship_laser::Result hull;
    if (!cut(0, root, hull) ||
        (!hull.changed && plane.beams.empty() && !(prepared&&prepared->request.releaseOnly))) return false;
    bool changed = hull.changed;
    if(prepared){
        bool geometryChanged=false,stateChanged=false;
        for(const auto&target:prepared->targets){geometryChanged|=target.result.changed||target.result.supportSevered;stateChanged|=target.result.stateChanged;}
        // A dose below fracture changes strength, not the skin, contour, HP or
        // debris. Do not deep-copy meshes or pretend that wood was removed.
        if(!geometryChanged){if(stateChanged&&!restoring&&phonkLaser.materialReady)SaveHullMaterial();return stateChanged;}
    }
    --pendingNodes;
    GEOS::INFO info{}; if (root && root->geo) root->geo->GetInfo(info);
    const float approxWaterplane = (info.boxsize.x > 0.f && info.boxsize.z > 0.f) ?
        (info.boxsize.x * info.boxsize.z * 0.55f) : 100.f;
    const float waterplane = phonkLaser.originalWaterplaneArea > 1.f ?
        phonkLaser.originalWaterplaneArea : approxWaterplane;
    const float draft = std::max(1.5f, State.fShipImmersion + SP.fWaterLine - info.boxcenter.y + info.boxsize.y * .5f);
    const float realCapacity = std::max(100.f, waterplane * draft * .35f);
    if (phonkLaser.floodCapacity < realCapacity) phonkLaser.floodCapacity = realCapacity;
    phonkLaser.wetCut = false;
    // Keep actual opening points in sixteen height bands. Averaging upper and
    // lower seams can put every sample above water while the keel is open.
    constexpr unsigned bins = 16;
    std::array<LaserBreach, bins> samples{};
    std::vector<LaserBreach> openings;
    float low = 0.f, high = 0.f;
    for (size_t n = 0; n < hull.seam.size(); ++n)
    {
        const auto &segment = hull.seam[n];
        const CVECTOR localA(segment.a.position.x, segment.a.position.y, segment.a.position.z);
        const CVECTOR localB(segment.b.position.x, segment.b.position.y, segment.b.position.z);
        CVECTOR a, b;
        modelWorld.MulToInv(root->glob_mtx * localA, a);
        modelWorld.MulToInv(root->glob_mtx * localB, b);
        const float length = std::sqrt(~(b - a));
        if (length <= .0001f) continue;
        const CVECTOR midpoint = (a + b) * .5f;
        const CVECTOR world = modelWorld * midpoint;
        if (plane.beams.empty())
        {
            if (openings.empty()) low = high = world.y;
            low = std::min(low, world.y); high = std::max(high, world.y);
            openings.push_back({midpoint, length, 0.f});
        }
        if (!restoring && plane.laserGlow && phonkLaser.edges.size() < 512) phonkLaser.edges.push_back({a, b, 0.f});
        if (pSea && world.y < pSea->WaveXZ(world.x, world.z)) phonkLaser.wetCut = true;
    }
    // Only newly removed authored skin opens water ingress. Synthetic bore caps
    // do not, so drilling deeper cannot count the same entrance a second time.
    for (const auto &opening : hull.openings)
    {
        CVECTOR point;
        modelWorld.MulToInv(root->glob_mtx * CVECTOR(opening.point.x, opening.point.y, opening.point.z), point);
        const auto world = modelWorld * point;
        if(phonkLaser.materialReady){
            if(opening.source==UINT64_MAX||opening.area<=0.f)continue;
            const float area=opening.area*(~root->loc_mtx.Vx());const auto found=phonkLaser.breachIndex.find(opening.source);
            if(found==phonkLaser.breachIndex.end()){LaserBreach sample{point,0.f,0.f,area};sample.source=opening.source;phonkLaser.breachIndex[opening.source]=phonkLaser.breaches.size();phonkLaser.breaches.push_back(sample);}
            else{auto&sample=phonkLaser.breaches[found->second];sample.point=(sample.point*sample.area+point*area)*(1.f/(sample.area+area));sample.area+=area;}
            if(pSea&&world.y<pSea->WaveXZ(world.x,world.z))phonkLaser.wetCut=true;
            continue;
        }
        if (openings.empty()) low = high = world.y;
        low = std::min(low, world.y); high = std::max(high, world.y);
        openings.push_back({point, 0.f, 0.f, opening.area});
    }
    for (const auto &opening : openings)
    {
        const float height = (modelWorld * opening.point).y;
        const unsigned bin = std::min(bins - 1, unsigned(std::max(0.f, height - low) * bins / std::max(.001f, high - low)));
        auto &sample = samples[bin];
        if ((sample.length == 0.f && sample.area == 0.f) || height < (modelWorld * sample.point).y) sample.point = opening.point;
        sample.length += opening.length;
        sample.area += opening.area;
    }
    for (auto &sample : samples)
        if (sample.length > .0001f || sample.area > .0000001f)
            phonkLaser.breaches.push_back(sample);
    const auto fragment = [&](NODE *node, const storm_ship_laser::Result &result)
    {
        if (!result.fragment) return;
        if (restoring)
        {
            cutBudget -= unsigned(result.fragments.size());
            node->geo->ReleaseLaserFragment(owner, result.fragment); return;
        }
        const float c = std::cos(State.vAng.y), s = std::sin(State.vAng.y);
        const CVECTOR shipVelocity = phonkDrift.initialized ?
            CVECTOR(KNOTS2METERS(phonkDrift.worldX), State.vSpeed.y + phonkFlight.velocity, KNOTS2METERS(phonkDrift.worldZ)) :
            CVECTOR(KNOTS2METERS(State.vSpeed.x) * c + KNOTS2METERS(State.vSpeed.z) * s, State.vSpeed.y,
                    KNOTS2METERS(State.vSpeed.z) * c - KNOTS2METERS(State.vSpeed.x) * s);
        for (const auto &body : result.fragments)
        {
            LaserFragment piece;
            piece.node = node->GetName() ? node->GetName() : "";
            piece.token = body.fragment; piece.generation = node->geo->GeometryGeneration();
            piece.world = node->glob_mtx;
            piece.time = phonkLaser.time;
            piece.center = CVECTOR(body.centroid.x, body.centroid.y, body.centroid.z);
            const CVECTOR offset = piece.world * piece.center - modelWorld.Pos();
            const CVECTOR angular(0.f, State.vRotate.y, 0.f);
            piece.surfaceArea = body.surfaceArea;
            piece.radiusSquared = .25f;
            piece.contactShape = storm::ship::fragment_contact::makeProxy(body.support);
            for (unsigned n = 0; n < piece.support.size(); ++n)
            {
                const auto p = body.support[n];
                piece.support[n] = CVECTOR(p.x, p.y, p.z);
                piece.radiusSquared = std::max(piece.radiusSquared, ~(piece.support[n] - piece.center));
            }
            const float fragRadius = std::sqrt(std::max(1.f, piece.radiusSquared));
            const float massScale = std::clamp(3.2f / fragRadius, .18f, 1.f);
            // Inherit point velocity, including sideways drift and hull yaw.
            CVECTOR sepNormal = worldNormal;
            if (fragRadius > 4.f) sepNormal.y = std::clamp(sepNormal.y, -.15f, .06f);
            piece.velocity = shipVelocity + (angular ^ offset) + sepNormal * ((plane.charred ? .35f : .9f) * massScale);
            if (prepared) {
                CVECTOR imp = prepared->request.impulse * massScale;
                if (fragRadius > 4.f) imp.y = std::min(imp.y, .45f);
                piece.velocity += imp;
            }
            if (fragRadius > 4.f) piece.velocity.y = std::min(piece.velocity.y, .65f);
            // Large severed hull halves pitch/roll heavily into the sea rather than spinning like light debris.
            CVECTOR rollAxis = (offset ^ sepNormal);
            piece.spin = angular + rollAxis * ((plane.charred ? .018f : .055f) * massScale);
            const float rate = std::sqrt(~piece.spin);
            const float maxSpin = fragRadius > 4.f ? .16f : .55f;
            if (rate > maxSpin) piece.spin *= maxSpin / rate;
            phonkLaser.fragments.push_back(piece);
            --cutBudget;
        }
    };
    fragment(root, hull);
    rememberBinding(phonkLaser, root, unsigned(phonkLaser.cuts.size() + 1));
    model->Update();
    std::vector<mast_t *> severedMasts;
    for (int n = 1; auto *node = model->GetNode(n); ++n)
    {
        if (!isPhysicalHullNode(node) || (IsAuthoredMastNode(node) && plane.beams.empty())) continue;
        storm_ship_laser::Result result;
        mast_t *support = nullptr;
        storm_ship_laser::SupportSpan span;
        if (!plane.beams.empty()) for (auto &mast : pMasts)
            if (!mast.bBroken && mast.pNode == node)
            {
                support = &mast;CVECTOR base,tip;
                node->glob_mtx.MulToInv(modelWorld*mast.vSrc,base);node->glob_mtx.MulToInv(modelWorld*mast.vDst,tip);
                span={{base.x,base.y,base.z},{tip.x,tip.y,tip.z}};break;
            }
        if (cut(n, node, result, support ? &span : nullptr))
        {
            if (support && result.supportSevered) severedMasts.push_back(support);
            if (result.changed)
            {
                changed = true; fragment(node, result);
                if (!restoring && plane.laserGlow)
                    for (const auto &edge : result.seam)
                    {
                        if (phonkLaser.edges.size() >= 512) break;
                        CVECTOR a, b;
                        modelWorld.MulToInv(node->glob_mtx * CVECTOR(edge.a.position.x, edge.a.position.y, edge.a.position.z), a);
                        modelWorld.MulToInv(node->glob_mtx * CVECTOR(edge.b.position.x, edge.b.position.y, edge.b.position.z), b);
                        phonkLaser.edges.push_back({a, b, 0.f});
                    }
            }
            rememberBinding(phonkLaser, node, unsigned(phonkLaser.cuts.size() + 1));
        }
        --pendingNodes;
    }
    if (!changed)
    {
        for (int n = 0; auto *node = model->GetNode(n); ++n)
            if (isPhysicalHullNode(node) && (!IsAuthoredMastNode(node) || !plane.beams.empty())) rememberBinding(phonkLaser, node, unsigned(phonkLaser.cuts.size()));
        for(auto *mast:severedMasts)if(!mast->bBroken&&mast->pNode){mast->fDamage=1.f;MastFall(mast);}
        return !severedMasts.empty(); // Reconcile retained support without another dose/HP/SAVE event.
    }
    // Only accepted material removal can take its supported rigging with it.
    DetachUnsupportedCutMasts(plane);
    for (auto *mast : severedMasts)
        if (!mast->bBroken && mast->pNode) { mast->fDamage = 1.f; MastFall(mast); }
    if(prepared&&prepared->request.releaseOnly){
        phonkLaser.remaining*=1.f-std::clamp(hull.removedFraction,0.f,1.f);phonkLaser.contour=std::move(contour);UpdateCutStructuralFailure();++phonkLaser.contourRevision;
        // Ownership completion emits the newly available bodies, not another
        // weapon dose, chip burst, crew hit, aggression or script HP debit.
        if(phonkLaser.materialReady)SaveHullMaterial();return true;
    }
    phonkLaser.cuts.push_back(plane);
    if(phonkLaser.materialReady){++phonkLaser.cutSequence;
        // Only doses admitted while the previous worker was pending need this
        // transient continuation tail. It is neither SAVE nor material history.
        while(phonkLaser.cuts.size()>storm_hull_damage::MaxSplitPlanes){phonkLaser.cuts.erase(phonkLaser.cuts.begin());++phonkLaser.cutHistoryBase;}}
    const float removed = phonkLaser.remaining * std::clamp(hull.removedFraction, 0.f, 1.f);
    phonkLaser.remaining = std::max(0.f, phonkLaser.remaining - removed);
    phonkLaser.contour = contour;
    UpdateCutStructuralFailure();
    ++phonkLaser.contourRevision;
    for (auto &point : vKeelContour)
    {
        const float outside = cutDistance(plane, point);
        if (outside > 0.f && plane.beams.empty()) point -= plane.normal * outside;
    }
    if (!restoring)
    {
        // Reuse the existing globally bounded wood-chip entity and its assets.
        // Chips accompany the real mesh separation; they never own damage.
        const unsigned bursts = std::min(4u, unsigned(hull.seam.size()));
        for (unsigned n = 0; n < bursts; ++n)
        {
            const auto &edge = hull.seam[size_t(n) * hull.seam.size() / bursts];
            const auto a = edge.a.position, b = edge.b.position;
            const CVECTOR point = root->glob_mtx * CVECTOR((a.x + b.x) * .5f, (a.y + b.y) * .5f, (a.z + b.z) * .5f);
            const auto chips = core.CreateEntity("ship_hull_chips");
            if (!chips) break;
            core.Send_Message(chips, "lfffffffl", storm_hull_damage::ChipBurstMessage,
                point.x, point.y, point.z, worldNormal.x, worldNormal.y, worldNormal.z,
                plane.charred ? .16f : .32f, int32_t(phonkLaser.cuts.size() * 65537 + n + 1));
            auto *priority = static_cast<VDATA *>(core.GetScriptVariable("iShipPriorityRealize"));
            core.AddToLayer(ExecuteLayer, chips, 0);
            core.AddToLayer(RealizeLayer, chips, (priority ? priority->GetInt() : 31) + 5);
        }
        auto *saved = GetACharacter()->VerifyAttributeClass("Ship")->VerifyAttributeClass("PhonkLaserCuts");
        saved->SetAttribute("model", cShipIniName);
        auto *entry = phonkLaser.materialReady?GetACharacter()->VerifyAttributeClass("Ship")->VerifyAttributeClass("HullMaterial")->VerifyAttributeClass("event"):
            saved->VerifyAttributeClass("c" + std::to_string(phonkLaser.cuts.size() - 1));
        entry->SetAttributeUseFloat("x", plane.normal.x);
        entry->SetAttributeUseFloat("y", plane.normal.y);
        entry->SetAttributeUseFloat("z", plane.normal.z);
        entry->SetAttributeUseFloat("d", plane.distance);
        entry->SetAttributeUseDword("charred", plane.charred);
        entry->SetAttributeUseFloat("gx", plane.grain.x);
        entry->SetAttributeUseFloat("gy", plane.grain.y);
        entry->SetAttributeUseFloat("gz", plane.grain.z);
        entry->SetAttributeUseFloat("roughness", plane.roughness);
        entry->SetAttributeUseFloat("spacing", plane.spacing);
        entry->SetAttributeUseFloat("phase", plane.phase);
        entry->SetAttributeUseDword("kind", plane.beams.empty() ? 0 : 1);
        storm_hull_damage::writeBeamSamples(entry, plane.beams);
        if(phonkLaser.materialReady)SaveHullMaterial();
        // Shared script damage owner consumes only a successfully removed part.
        saved->SetAttributeUseFloat("lastFraction", removed);
        saved->SetAttributeUseFloat("remaining", phonkLaser.remaining);
        auto *flood = GetACharacter()->VerifyAttributeClass("Ship")->VerifyAttributeClass("PhonkFlood");
        flood->SetAttributeUseFloat("capacity", phonkLaser.floodCapacity);
        phonkLaser.floodOwner = sourceOwner;
        flood->SetAttributeUseDword("owner", uint32_t(sourceOwner));
        if (attacker)
        {
            const auto relation = Helper.GetRelationSafe(attacker, GetACharacter());
            if (relation != RELATION_UNKNOWN)
                core.Event(SHIP_FIRE_ACTION, "aal", GetACharacter(), Helper.GetMainCharacter(GetACharacter()), relation);
        }
        if (auto sailors = core.GetEntityId("sailors"))
            core.Send_Message(sailors, "laffffl", MSG_PEOPLES_ON_SHIP_HULLCUT,
                GetACharacter(), plane.normal.x, plane.normal.y, plane.normal.z,
                plane.beams.empty() ? plane.distance : float(phonkLaser.cuts.size() - 1), int32_t(plane.beams.empty() ? plane.charred : phonkLaser.materialReady?3:2));
        float effectiveDamageFraction = removed;
        CVECTOR thermalHitWorld = modelWorld.Pos();
        float deliveredThermalSeconds = 0.f;
        const bool isLaserBeamCut = plane.charred && plane.laserGlow && !plane.beams.empty();
        if(plane.charred&&!plane.beams.empty()){
            const auto deepest=std::max_element(plane.beams.begin(),plane.beams.end(),[](const auto&a,const auto&b){return a.depth<b.depth;});
            float depth=0.f;for(const auto&beam:plane.beams)depth+=beam.depth;
            const auto&start=deepest->start;
            thermalHitWorld = modelWorld*CVECTOR(start[0],start[1],start[2]);
            IgniteShipFire(thermalHitWorld,std::min(1.f,depth*.24f),sourceOwner,false);
            if (isLaserBeamCut)
            {
                deliveredThermalSeconds = std::clamp(depth / beamDepthPerSecond, 0.f, 0.5f);
                const float maxHP = std::max(400.f, GetAShip() ? GetAShip()->GetAttributeAsFloat("HP", 1200.f) : 1200.f);
                const float thermalDamage = (620.f + 0.045f * maxHP) * deliveredThermalSeconds;
                effectiveDamageFraction = std::max(removed, std::clamp(thermalDamage / maxHP, 0.f, 0.45f));
            }
        }
        saved->SetAttributeUseFloat("lastFraction", effectiveDamageFraction);
        PublishHullCut(payPartialDamage ? effectiveDamageFraction : 0.f, plane.charred);
        if (isLaserBeamCut && bMounted && GetACharacter() && GetModel())
        {
            const float maxHP = std::max(400.f, GetAShip() ? GetAShip()->GetAttributeAsFloat("HP", 1200.f) : 1200.f);
            const float nominalThermal = maxHP * effectiveDamageFraction;
            const float wreckThermalKe = isDead() ? (nominalThermal / 0.0018f) : 0.f;
            AccumulateHullZoneStress(thermalHitWorld, nominalThermal, wreckThermalKe,
                sourceOwner, attacker, true, std::min(0.42f, deliveredThermalSeconds * 1.5f), true);
        }
    }
    return true;
#else
    return false;
#endif
}

std::vector<SHIP_CUT_FRAGMENTS::Group> SHIP_CUT_FRAGMENTS::Groups()
{
    std::vector<Group> groups;
    for (const auto id : core.GetEntityIds("ship"))
        if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id)); ship && ship->bMounted && ship->GetModel())
            groups.push_back({ship->GetModelEID(), uint64_t(ship->blots_id), ship->phonkLaser.time, &ship->phonkLaser.fragments});
    for (auto &orphan : orphans)
        if (core.GetEntityPointer(orphan.model)) groups.push_back({orphan.model, orphan.owner, orphan.time, &orphan.pieces});
    return groups;
}

SHIP_CUT_FRAGMENTS::Piece *SHIP_CUT_FRAGMENTS::Find(const Hit &hit, Group *found)
{
    for (const auto &group : Groups())
        if (uint64_t(group.model) == hit.model && group.owner == hit.owner)
        {
            auto *geometry = fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)), hit.node);
            if (!geometry || geometry->GeometryGeneration() != hit.generation) return nullptr;
            for (auto &piece : *group.pieces)
                if (piece.token == hit.token && piece.generation == hit.generation && piece.node == hit.node)
                { if (found) *found = group; return &piece; }
        }
    return nullptr;
}

bool SHIP_CUT_FRAGMENTS::Adopt(SHIP &ship)
{
    if (ship.phonkLaser.fragments.empty() || !ship.GetModel()) return false;
    // Bound retained MODEL/material ownership, including beached fragments.
    if (orphans.size() >= 32)
    { core.EraseEntity(orphans.front().model); orphans.erase(orphans.begin()); }
    try { orphans.push_back({ship.GetModelEID(), uint64_t(ship.blots_id), ship.phonkLaser.time, {}}); }
    catch (const std::exception &) { return false; }
    orphans.back().pieces = std::move(ship.phonkLaser.fragments);
    return true;
}

SHIP_CUT_FRAGMENTS::Hit SHIP_CUT_FRAGMENTS::Trace(const CVECTOR &from, const CVECTOR &to)
{
    Hit nearest;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (!finite(from) || !finite(to)) return nearest;
    auto traceGroup = [&](entid_t modelId, uint64_t owner, std::vector<Piece> &pieces) {
        auto *model = static_cast<MODEL *>(core.GetEntityPointer(modelId));
        if (!model) return;
        for (auto &piece : pieces)
        {
            auto *geometry = fragmentGeometry(model, piece.node);
            if (!geometry || geometry->GeometryGeneration() != piece.generation) continue;
            const float scale = fragmentScale(piece.world);
            if (!scale) continue;
            CVECTOR a, b; piece.world.MulToInv(from, a); piece.world.MulToInv(to, b);
            a *= 1.f / (scale * scale); b *= 1.f / (scale * scale);
            CVECTOR lo = piece.support[0], hi = lo;
            for (const auto &p : piece.support) for (unsigned n = 0; n < 3; ++n)
            { lo.v[n] = std::min(lo.v[n], p.v[n]); hi.v[n] = std::max(hi.v[n], p.v[n]); }
            if (!storm_ship_hull::rayBounds({{lo.x,lo.y,lo.z},{hi.x,hi.y,hi.z}}, {a.x,a.y,a.z}, {b.x,b.y,b.z})) continue;
            float fraction = 2.f; storm_ship_hull::Vec3 normal;
            if (!traceFragmentMaterial(*geometry,piece,owner,
                {a.x,a.y,a.z}, {b.x,b.y,b.z}, fraction, normal) || fraction >= nearest.fraction) continue;
            nearest = {uint64_t(modelId), owner, piece.token, piece.generation, piece.node, fraction,
                a + (b-a)*fraction, CVECTOR(normal.x,normal.y,normal.z)};
        }
    };
    for (const auto id : core.GetEntityIds("ship"))
        if (auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id));
            ship && ship->bMounted && !ship->phonkLaser.fragments.empty() && ship->GetModel())
            traceGroup(ship->GetModelEID(), uint64_t(ship->blots_id), ship->phonkLaser.fragments);
    for (auto &orphan : orphans)
        if (!orphan.pieces.empty())
            traceGroup(orphan.model, orphan.owner, orphan.pieces);
#endif
    return nearest;
}

bool SHIP_CUT_FRAGMENTS::Queue(const Hit &hit, const storm_ship_laser::Plane &plane)
{
    const auto*piece=Find(hit);
    if (!piece || piece->physical || plane.beams.empty() || !storm_ship_laser::valid(plane)) return false;
    for (auto &request : requests)
        if (request.hit.model == hit.model && request.hit.owner == hit.owner && request.hit.token == hit.token &&
            request.hit.generation == hit.generation && request.hit.node == hit.node && request.plane.charred == plane.charred)
        {
            for (const auto &sample : plane.beams)
            {
                bool merged = false;
                for (auto &prior : request.plane.beams)
                    if (prior.start == sample.start && prior.direction == sample.direction && prior.radius == sample.radius)
                    {
                        const float depth = prior.depth + sample.depth;
                        if (!std::isfinite(depth)) return false;
                        prior.depth = depth; merged = true; break;
                    }
                if (!merged && request.plane.beams.size() < storm_hull_damage::MaxBeamSamples)
                    request.plane.beams.push_back(sample);
            }
            return true;
        }
    if (requests.size() >= 64) return false;
    requests.push_back({hit, plane});
    return true;
}

bool SHIP_CUT_FRAGMENTS::Crush(const Hit &identity, const CVECTOR &point, const CVECTOR &normal, float energy)
{
    if (!finite(point) || !finite(normal) || !std::isfinite(energy) || energy < 80.f) return false;
    auto *piece = Find(identity);
    if (!piece) return false;
    const float scale = fragmentScale(piece->world);
    if (!scale) return false;
    Hit hit = identity;
    piece->world.MulToInv(point, hit.point); piece->world.MulToInvNorm(normal, hit.normal);
    hit.point *= 1.f / (scale * scale);
    if ((~hit.normal) < .1f) return false;
    hit.normal = !hit.normal;
    storm_ship_laser::Plane plane; plane.charred = false;
    storm_hull_damage::BeamSample beam;
    const auto direction = -hit.normal;
    beam.start = {hit.point.x,hit.point.y,hit.point.z}; beam.direction = {direction.x,direction.y,direction.z};
    const auto tangent = storm_ship_laser::beamTangent(beam); beam.tangent = {tangent.x,tangent.y,tangent.z};
    beam.radius = std::clamp(.06f + std::sqrt(energy)*.003f,.07f,1.2f);
    beam.depth = std::clamp((std::sqrt(energy)-std::sqrt(80.f))*.002f,.005f,.8f);
    if (!storm_hull_damage::validPhysicalBeamDimensions(beam.radius, beam.depth)) return false;
    beam.radius /= scale; beam.depth /= scale;
    plane.beams.push_back(beam);
    return Queue(hit, plane);
}

bool SHIP_CUT_FRAGMENTS::Impact(const Hit &hit, const CVECTOR &velocity, float massKg, int32_t)
{
    auto *piece = Find(hit);
    if (!piece || !finite(velocity) || !std::isfinite(massKg) || massKg <= 0.f) return false;
    namespace fc = storm::ship::fragment_contact;
    const auto vector=[](CVECTOR v){return storm_ship_hull::Vec3{v.x,v.y,v.z};};
    const float mass = std::max(.5f,piece->mass > 0.f ? piece->mass : piece->surfaceArea*24.f);
    const auto point = piece->world*hit.point, lever = point-piece->world*piece->center;
    const auto outward = !(piece->world*hit.normal-piece->world.Pos());
    const auto normal = -outward; // from the incoming projectile toward this body
    const auto relative = piece->velocity+(piece->spin^lever)-velocity;
    const auto impulse = fc::pairImpulse(vector(relative),vector(lever),{},vector(normal),
        1.f/mass,1.f/massKg,.35f/(mass*piece->radiusSquared),0.f);
    const CVECTOR push(impulse.x,impulse.y,impulse.z);
    piece->velocity += push/mass; piece->spin += (lever^push)*(.35f/(mass*piece->radiusSquared));
    const float inward = std::max(0.f,-(relative|normal));
    return Crush(hit, point, outward, .5f*(mass*massKg/(mass+massKg))*inward*inward);
}

bool SHIP_CUT_FRAGMENTS::Position(const Hit &hit,CVECTOR &point)
{
    auto *piece=Find(hit);if(!piece)return false;point=piece->world*hit.point;return true;
}

bool SHIP_CUT_FRAGMENTS::Beam(const Hit &hit,const CVECTOR &worldDirection,float depth)
{
    storm_hull_damage::BeamSample beam;
    beam.radius = beamCutRadius;
    if (!storm_hull_damage::validPhysicalBeamDimensions(beam.radius, depth)) return false;
    auto *piece=Find(hit);if(!piece||!finite(worldDirection))return false;
    const float scale=fragmentScale(piece->world);if(!scale)return false;
    CVECTOR direction;piece->world.MulToInvNorm(worldDirection,direction);
    if((~direction)<.1f)return false;direction=!direction;
    beam.start={hit.point.x,hit.point.y,hit.point.z};beam.direction={direction.x,direction.y,direction.z};
    const auto tangent=storm_ship_laser::beamTangent(beam);beam.tangent={tangent.x,tangent.y,tangent.z};
    beam.radius/=scale;beam.depth=depth/scale;
    storm_ship_laser::Plane plane;plane.beams.push_back(beam);return Queue(hit,plane);
}

void SHIP_CUT_FRAGMENTS::LimitBodies()
{
    std::erase_if(orphans,[&](auto &orphan){
        if(!orphan.pieces.empty()&&core.GetEntityPointer(orphan.model))return false;
        core.EraseEntity(orphan.model);return true;
    });
    auto groups=Groups();size_t count=0;for(const auto &group:groups)count+=group.pieces->size();
    if(count<=48)return;
    struct Candidate {float age;Hit hit;};
    std::vector<Candidate> oldest;oldest.reserve(count);
    for(const auto &group:groups)for(const auto &piece:*group.pieces)
        oldest.push_back({piece.age,{uint64_t(group.model),group.owner,piece.token,piece.generation,piece.node}});
    std::stable_sort(oldest.begin(),oldest.end(),[](const auto&a,const auto&b){return a.age>b.age;});
    oldest.resize(count-48);
    const auto key=[](const Hit &hit){return std::tie(hit.model,hit.owner,hit.node,hit.token);};
    std::sort(oldest.begin(),oldest.end(),[&](const auto&a,const auto&b){return key(a.hit)<key(b.hit);});
    for(const auto &group:groups)std::erase_if(*group.pieces,[&](auto &piece){
        const auto target=std::tie(group.model,group.owner,piece.node,piece.token);
        const auto found=std::lower_bound(oldest.begin(),oldest.end(),target,[&](const auto &candidate,const auto &value){return key(candidate.hit)<value;});
        if(found==oldest.end()||key(found->hit)!=target)return false;
        if(auto *geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),piece.node))
            geometry->ReleaseLaserFragment(group.owner,piece.token);
        return true;
    });
}

void SHIP_CUT_FRAGMENTS::Chips(const CVECTOR &point, const CVECTOR &normal, float radius)
{
    const auto chips = core.CreateEntity("ship_hull_chips");
    if (!chips) return;
    core.Send_Message(chips,"lfffffffl",storm_hull_damage::ChipBurstMessage,point.x,point.y,point.z,
        normal.x,normal.y,normal.z,std::clamp(radius,.12f,.7f),int32_t(core.GetRDeltaTime()+uint64_t(chips)));
    core.AddToLayer(executeLayer,chips,0); core.AddToLayer(realizeLayer,chips,36);
}

void SHIP_CUT_FRAGMENTS::PollDamage()
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (future.valid())
    {
        if (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        Work work;
        try { work = future.get(); } catch (const std::exception &) { active.reset(); }
        Group group{};
        auto *piece = work.valid ? Find(work.request.hit, &group) : nullptr;
        if (piece && work.projection.changed)
        {
            try
            {
                Piece original = *piece;
                const size_t index = size_t(piece-group.pieces->data());
                auto &successors = work.projection.successors;
                // Sub-hand-sized material becomes the same bounded floating
                // chip effect as ordinary hull damage; large boards stay bodies.
                std::erase_if(successors, [](const auto &next) {
                    const auto size=next.properties.bounds.hi-next.properties.bounds.lo;
                    return next.properties.surfaceArea<.025f || std::max({size.x,size.y,size.z})<.12f;
                });
                std::vector<Piece> newborn; newborn.reserve(successors.size());
                float area=0.f;for(const auto &next:successors)area+=next.properties.surfaceArea;
                const float mass=std::max(.5f,original.mass>0.f?original.mass:original.surfaceArea*24.f);
                for(const auto &next:successors)
                {
                    Piece body=original;const auto &props=next.properties;
                    body.token=0;body.center=CVECTOR(props.centroid.x,props.centroid.y,props.centroid.z);
                    body.surfaceArea=props.surfaceArea;body.mass=mass*props.surfaceArea/std::max(area,1.e-8f);
                    body.velocity=original.velocity+(original.spin^(original.world*(body.center-original.center)-original.world.Pos()));
                    body.radiusSquared=.01f;
                    for(size_t n=0;n<body.support.size();++n){const auto p=props.support[n];body.support[n]=CVECTOR(p.x,p.y,p.z);
                        body.radiusSquared=std::max(body.radiusSquared,~(body.support[n]-body.center));}
                    body.contactShape=storm::ship::fragment_contact::makeProxy(props.support);
                    if(!body.contactShape.valid())throw std::runtime_error("invalid secondary contact shape");
                    const auto size=props.bounds.hi-props.bounds.lo;
                    body.timber=storm::ship::fragment_contact::timberBuoyancy(size);
                    body.time=group.time;newborn.push_back(std::move(body));
                }
                // Prepare every consumer allocation before geometry retires the
                // old token. A queued laser dose follows the same local material.
                std::vector<Request> continued;continued.reserve(64);
                std::vector<std::pair<size_t,size_t>> retarget;retarget.reserve(64);
                for(const auto &queued:requests)
                {
                    const bool same=queued.hit.model==work.request.hit.model&&queued.hit.owner==work.request.hit.owner&&
                        queued.hit.node==work.request.hit.node&&queued.hit.token==work.request.hit.token&&queued.hit.generation==work.request.hit.generation;
                    if(!same){if(continued.size()<64)continued.push_back(queued);continue;}
                    auto next=queued;
                    if(next.plane.charred)storm_ship_laser::continueBeamDose(next.plane.beams,work.request.plane.beams);
                    for(size_t n=0;n<successors.size()&&continued.size()<64;++n)
                    {
                        const auto &bounds=successors[n].properties.bounds;bool intersects=false;
                        for(const auto &beam:next.plane.beams)intersects|=storm_ship_laser::beamIntersectsBox(beam,(bounds.lo+bounds.hi)*.5f,(bounds.hi-bounds.lo)*.5f);
                        if(intersects){retarget.emplace_back(continued.size(),n);continued.push_back(next);}
                    }
                }
                group.pieces->reserve(group.pieces->size()-1+newborn.size());
                auto *geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),original.node);
                std::vector<storm_ship_laser::Fragment> committed;
                if(geometry&&geometry->ReplaceLaserFragment(group.owner,std::move(work.projection),committed))
                {
                    // Ordered metadata is the GEOM transaction contract.
                    for(size_t n=0;n<newborn.size();++n)newborn[n].token=committed[n].fragment;
                    for(const auto &[request,n]:retarget)continued[request].hit.token=committed[n].fragment;
                    group.pieces->erase(group.pieces->begin()+index);
                    for(auto &body:newborn)group.pieces->push_back(std::move(body));
                    requests.swap(continued);
                    const auto point=original.world*work.request.hit.point;
                    const auto normal=original.world*work.request.hit.normal-original.world.Pos();
                    Chips(point,normal,.25f);
                }
            }
            catch(const std::exception &) { /* Keep the old body on failed preparation/upload. */ }
        }
        active.reset();
    }
    while(!requests.empty())
    {
        Request request=std::move(requests.front());requests.erase(requests.begin());
        Group group{};if(!Find(request.hit,&group))continue;
        auto *geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),request.hit.node);
        storm_ship_laser::FragmentInput input;
        if(!geometry||!geometry->CaptureFragmentInput(group.owner,request.hit.generation,request.hit.token,request.plane,8,input))continue;
        try
        {
            active=request;
            future=std::async(std::launch::async,[request=std::move(request),input=std::move(input),allowance=storm_geometry_work::allowance()]()mutable{
                Work work;work.request=std::move(request);
                try{storm_geometry_work::Scope scope(allowance);work.valid=storm_ship_laser::prepareFragment(input,work.projection);}catch(const std::exception &){}
                return work;
            });
        }
        catch(const std::exception &){active.reset();}
        break; // One immutable CPU job for the entire fleet.
    }
#endif
}

void SHIP_CUT_FRAGMENTS::DrawOrphans()
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    auto *rs=static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    auto *gs=static_cast<VGEOMETRY *>(core.GetService("geometry"));
    if(!rs||!gs||orphans.empty())return;
    CMatrix previous;rs->GetTransform(storm_render::TransformWorld,previous);
    DWORD lighting;rs->GetRenderState(storm_render::RenderLighting,&lighting);
    const std::string technique=gs->GetTechnique();rs->SetRenderState(storm_render::RenderLighting,true);
    for(const auto &orphan:orphans)
    {
        auto *model=static_cast<MODEL *>(core.GetEntityPointer(orphan.model));
        for(const auto &piece:orphan.pieces)
        {
            auto *node=model?(piece.node.empty()?model->GetNode(0):model->FindNode(piece.node.c_str())):nullptr;
            if(!node||!node->geo||node->geo->GeometryGeneration()!=piece.generation)continue;
            gs->SetTechnique(node->GetTechnique());rs->SetTransform(storm_render::TransformWorld,piece.world);
            node->geo->DrawLaserFragment(orphan.owner,piece.token);
        }
    }
    gs->SetTechnique(technique.c_str());rs->SetRenderState(storm_render::RenderLighting,lighting);
    rs->SetTransform(storm_render::TransformWorld,previous);
#endif
}

void SHIP_CUT_FRAGMENTS::Blast(const CVECTOR &center,float radius)
{
    if(!finite(center)||!std::isfinite(radius)||radius<=0.f)return;
    for(const auto &group:Groups())for(auto &piece:*group.pieces)
    {
        const auto middle=piece.world*piece.center;auto away=middle-center;
        const float distance=std::sqrt(~away);if(distance>=radius)continue;
        if(distance<.01f)away=CVECTOR(1.f,0.f,0.f);else away*=1.f/distance;
        const float strength=1.f-distance/radius;
        const float fragRadius=std::sqrt(std::max(1.f,piece.radiusSquared));
        const float massScale=std::clamp(3.5f/fragRadius,.16f,1.f);
        CVECTOR shove=away;
        if(fragRadius>4.f)shove.y=std::clamp(shove.y,-.2f,.16f);
        piece.velocity+=shove*(16.f*strength*massScale);
        if(fragRadius>4.f)piece.velocity.y=std::min(piece.velocity.y,2.2f);
        auto *geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),piece.node);
        if(!geometry||geometry->GeometryGeneration()!=piece.generation||!fragmentScale(piece.world))continue;
        CVECTOR axis;piece.world.MulToInvNorm(away,axis);axis=!axis;
        float reach=.01f;
        for(const auto &point:piece.support)reach=std::max(reach,std::sqrt(~(point-piece.center))+.01f);
        const auto from=piece.center-axis*reach,to=piece.center+axis*reach;
        float fraction=2.f;storm_ship_hull::Vec3 normal;
        if(!traceFragmentMaterial(*geometry,piece,group.owner,
            {from.x,from.y,from.z},{to.x,to.y,to.z},fraction,normal))continue;
        Hit hit{uint64_t(group.model),group.owner,piece.token,piece.generation,piece.node,fraction,
            from+(to-from)*fraction,CVECTOR(normal.x,normal.y,normal.z)};
        const auto outward=!(piece.world*hit.normal-piece.world.Pos());
        Crush(hit,piece.world*hit.point,outward,2.e5f*strength*strength);
    }
}

namespace storm::ship::debris
{
Hit Trace(const CVECTOR &from,const CVECTOR &to)
{
    auto *scene=static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));
    return scene?scene->Trace(from,to):Hit{};
}
bool Impact(const Hit &hit,const CVECTOR &velocity,float mass,int32_t attacker)
{
    auto *scene=static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));
    return scene&&scene->Impact(hit,velocity,mass,attacker);
}
bool Position(const Hit &hit,CVECTOR &point)
{
    auto *scene=static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));
    return scene&&scene->Position(hit,point);
}
void Blast(const CVECTOR &center,float radius)
{
    if(auto *scene=static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments"))))scene->Blast(center,radius);
}
}

void SHIP_CUT_FRAGMENTS::AdvanceCutFragments()
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    LimitBodies(); // Admission precedes even the newborn/zero-elapsed return.
    namespace fc=storm::ship::fragment_contact;
    using storm::ship::phonk::LaserFragment;
    const auto vector=[](const CVECTOR&v){return storm_ship_hull::Vec3{v.x,v.y,v.z};};
    const auto native=[](storm_ship_hull::Vec3 v){return CVECTOR(v.x,v.y,v.z);};
    struct Body { Hit identity; LaserFragment*piece;float start; };
    struct Receiver { SHIP*ship;MODEL*model;storm_ship_hull::Bounds bounds;CVECTOR velocity,delta=CVECTOR(0.f);float yaw=0,deltaYaw=0,mass=0,inertia=0; };
    auto *pSea = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
    auto groups = Groups();
    float elapsed=0.f;
    for (const auto &group : groups) for (const auto &piece : *group.pieces)
        elapsed = std::max(elapsed,float(std::max(0.,group.time-piece.time)));
    if(!(elapsed>0.f))return;
    std::vector<Body>bodies;std::vector<Receiver>receivers;
    for(const auto id:core.GetEntityIds("ship"))if(auto*ship=static_cast<SHIP*>(core.GetEntityPointer(id));ship&&ship->bMounted){
        auto*model=ship->GetModel();storm_ship_hull::Bounds bounds;
        if(!model||!completeModelBounds(model,bounds))continue;
        const float c=std::cos(ship->State.vAng.y),s=std::sin(ship->State.vAng.y);
        CVECTOR velocity(KNOTS2METERS(ship->State.vSpeed.x)*c+KNOTS2METERS(ship->State.vSpeed.z)*s,
            ship->State.vSpeed.y,KNOTS2METERS(ship->State.vSpeed.z)*c-KNOTS2METERS(ship->State.vSpeed.x)*s);
        if(ship->phonkDrift.initialized)velocity=CVECTOR(KNOTS2METERS(ship->phonkDrift.worldX),ship->State.vSpeed.y+ship->phonkFlight.velocity,KNOTS2METERS(ship->phonkDrift.worldZ));
        const float mass=std::max(100.f,float(ship->GetHullContactMass()*50.)); // approximate kg/cwt; same cargo owner as TOUCH
        const float radius=std::max(1.f,ship->State.vBoxSize.x*ship->State.vBoxSize.x+ship->State.vBoxSize.z*ship->State.vBoxSize.z);
        receivers.push_back({ship,model,bounds,velocity,CVECTOR(0.f),ship->State.vRotate.y,0.f,
            mass,mass*radius/12.f});
    }
    // The island owner already enrolls shore, seabed and static world MODELs
    // in ISLAND_TRACE. Its own ISLAND::Clip is deliberately an empty stub.
    for(const auto id:core.GetEntityIds(ISLAND_TRACE))if(auto*model=static_cast<MODEL*>(core.GetEntityPointer(id))){
        storm_ship_hull::Bounds bounds;if(completeModelBounds(model,bounds))receivers.push_back({nullptr,model,bounds,CVECTOR(0.f)});
    }
    std::vector<float>boundaries{0.f,elapsed};
    for(const auto &group:groups)for(auto&piece:*group.pieces){
        auto*geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),piece.node);
        if(!geometry||geometry->GeometryGeneration()!=piece.generation)continue;
        const float seconds=float(std::max(0.,group.time-piece.time));
        piece.time=group.time;
        if(!(seconds>0.f))continue;
        if(!(piece.mass>0.f)){
            CVECTOR lo=piece.support[0],hi=lo;
            for(const auto&p:piece.support)for(unsigned n=0;n<3;++n){lo.v[n]=std::min(lo.v[n],p.v[n]);hi.v[n]=std::max(hi.v[n],p.v[n]);}
            const auto size=hi-lo;piece.timber=fc::timberBuoyancy(vector(size));
            // Measured GM surface area, not inferred closed volume. The
            // fallback serves only older transient fixtures without that field.
            const float area=piece.surfaceArea>0.f?piece.surfaceArea:2.f*(size.x*size.y+size.y*size.z+size.z*size.x);
            piece.mass=std::max(.5f,area*24.f); // effective 4cm timber skin at600kg/m3
        }
        const float start=std::max(0.f,elapsed-seconds);boundaries.push_back(start);
        bodies.push_back({{uint64_t(group.model),group.owner,piece.token,piece.generation,piece.node},&piece,start});
    }
    std::sort(boundaries.begin(),boundaries.end());boundaries.erase(std::unique(boundaries.begin(),boundaries.end()),boundaries.end());
    fragmentContacts.resize(bodies.empty()?0:receivers.size());
    for (auto &mesh : fragmentContacts) mesh.ready=false;
    // Predict only actual body sweeps which overlap this receiver. In particular
    // an island snapshot never expands to its complete model bounds. Prediction
    // is a reuse hint; containment below handles every post-impulse trajectory.
    std::vector<std::optional<storm_ship_hull::Bounds>> receiverCoverage(receivers.size());
    for (size_t r=0;r<receivers.size();++r) {
        const auto &receiver=receivers[r];const auto origin=receiver.model->mtx.Pos();bool first=true;
        for (const auto &body:bodies) {
            // Bound speculative coverage on a hitch, not simulated time. A
            // later actual query outside it enlarges the snapshot immediately.
            auto &piece=*body.piece;const float seconds=std::min(elapsed-body.start,.25f);
            CMatrix rotation;rotation.BuildRotateY(receiver.yaw*seconds);
            const auto snapshot=[&](const CVECTOR &point,float until){CMatrix turn;turn.BuildRotateY(receiver.yaw*until);
                return origin+turn*(point-origin+receiver.velocity*until);};
            const auto shape=fc::transformed(piece.contactShape,[&](storm_ship_hull::Vec3 p){return vector(snapshot(piece.world*native(p),seconds));});
            if (!shape.valid()) continue;
            const auto center=piece.world*piece.center;
            const auto travel=center+piece.velocity*seconds-snapshot(center,seconds);
            const auto angular=rotation*piece.spin-CVECTOR(0.f,receiver.yaw,0.f);
            const float margin=std::sqrt(piece.radiusSquared*(~angular))*seconds+4.905f*seconds*seconds+.005f;
            const auto box=fc::bounds(shape,vector(travel),margin);
            if (!storm_ship_hull::overlaps(box,receiver.bounds)) continue;
            receiverCoverage[r]=first?box:storm_ship_hull::merge(*receiverCoverage[r],box);first=false;
        }
    }
    std::vector<size_t>active,order;active.reserve(bodies.size());order.reserve(bodies.size());
    std::vector<fc::Proxy>shapes(bodies.size());std::vector<storm_ship_hull::Bounds>swept(bodies.size());
    std::vector<float>padding(bodies.size());std::vector<bool>blocked(bodies.size());
    struct Contact {size_t a=0,b=SIZE_MAX,receiver=SIZE_MAX;float fraction=1.f;CVECTOR normal=CVECTOR(0.f),point=CVECTOR(0.f),velocity=CVECTOR(0.f);};
    for(size_t interval=1;interval<boundaries.size();++interval){
        const float duration=boundaries[interval]-boundaries[interval-1];
        // Consume the interval with at most 2 bounded steps to prevent main-thread hitches.
        const unsigned steps=unsigned(std::clamp(std::ceil(duration/.03f),1.f,2.f));const float dt=duration/steps;
        active.clear();for(size_t n=0;n<bodies.size();++n)if(bodies[n].start<=boundaries[interval-1])active.push_back(n);
        for(unsigned step=0;step<steps;++step){
            for(auto n:active){auto&piece=*bodies[n].piece;const auto center=piece.world*piece.center;float low=center.y,high=center.y;
                for(const auto&sample:piece.support){const float y=(piece.world*sample).y;low=std::min(low,y);high=std::max(high,y);}
                const float water=pSea?pSea->WaveXZ(center.x,center.z):low-1.f,depth=std::max(.05f,high-low);
                const float submerged=std::clamp((water-low)/depth,0.f,1.f);piece.wetAge+=submerged*dt;piece.age+=dt;
                const bool heavyHull=piece.radiusSquared>16.f;
                float density=fc::waterDensity(piece.wetAge,piece.timber,piece.age);
                float buoyAccel=9.81f*(submerged/density-1.f);
                if(heavyHull){
                    const float flood=std::clamp(piece.wetAge/10.f,0.f,1.f);
                    density=std::max(density,1.08f+.40f*flood);
                    const float variance=.88f+.24f*std::abs(std::sin(piece.radiusSquared*.73f));
                    // Match a broken main hull's sinking pace (~0.45-0.65 m/s) instead of plunging like lead.
                    const float sinkAccel=-(.95f+1.55f*flood)*variance;
                    buoyAccel=submerged>0.f?std::clamp(9.81f*(submerged-(.55f+.70f*flood)),-2.6f,sinkAccel):-9.81f;
                }
                piece.velocity.y+=buoyAccel*dt;
                piece.velocity*=std::exp(-(.02f+submerged*(heavyHull?2.2f:1.6f))*dt);
                if(heavyHull&&submerged>0.f)piece.velocity.y*=std::exp(-submerged*2.2f*dt);
                piece.spin*=std::exp(-(.05f+submerged*(heavyHull?2.2f:1.1f))*dt);
                if(submerged>0.f){CVECTOR torque(0.f);for(const auto&sample:piece.support){const auto point=piece.world*sample;
                    const float localWater=pSea?pSea->WaveXZ(point.x,point.z):water;
                    torque+=(point-center)^CVECTOR(0.f,9.81f*std::clamp((localWater-point.y)/depth,0.f,1.f)/density,0.f);}
                    const float torqueScale=heavyHull?.22f:1.f;
                    piece.spin+=torque*(torqueScale*dt/(piece.support.size()*piece.radiusSquared));}
            }
            float remaining=dt,progress=0.f;
            // Bounded continuous event solve. The final search freezes only
            // bodies with an unresolved contact; free bodies consume all time.
            // No admitted body is advanced through a contact on budget expiry.
            for(unsigned iteration=0;iteration<=2&&remaining>1.e-7f;++iteration){
                Contact nearest;std::fill(blocked.begin(),blocked.end(),false);
                for(auto n:active){auto&piece=*bodies[n].piece;
                    shapes[n]=fc::transformed(piece.contactShape,[&](storm_ship_hull::Vec3 p){return vector(piece.world*native(p));});
                    padding[n]=std::sqrt(piece.radiusSquared*(~piece.spin))*remaining+.005f;
                    if(!shapes[n].valid()){blocked[n]=true;continue;}
                    swept[n]=fc::bounds(shapes[n],vector(piece.velocity*remaining),padding[n]);
                    const auto center=piece.world*piece.center;
                    for(size_t r=0;r<receivers.size();++r){const auto&receiver=receivers[r];
                        // Cleaved hull sections share jagged cut seam faces with their parent ship;
                        // skip parent self-collision so detached halves never pin at fraction=0 and sink cleanly.
                        if(receiver.ship&&uint64_t(receiver.ship->GetModelEID())==bodies[n].identity.model)continue;
                        const float untilEnd=elapsed-(boundaries[interval-1]+step*dt+progress);
                        const auto origin=receiver.model->mtx.Pos();
                        const auto snapshot=[&](const CVECTOR&point,float until){CMatrix rotation;rotation.BuildRotateY(receiver.yaw*until);
                            return origin+rotation*(point-origin+receiver.velocity*until);};
                        FragmentSweep query;query.shape=fc::transformed(piece.contactShape,[&](storm_ship_hull::Vec3 p){return vector(snapshot(piece.world*native(p),untilEnd));});
                        const auto mappedCenter=snapshot(center,untilEnd);
                        const auto travel=snapshot(center+piece.velocity*remaining,untilEnd-remaining)-mappedCenter;
                        CMatrix rotation;rotation.BuildRotateY(receiver.yaw*untilEnd);
                        const auto angular=(rotation*piece.spin-CVECTOR(0.f,receiver.yaw,0.f))*remaining;
                        query.translation=vector(travel);query.angular=vector(angular);query.center=vector(mappedCenter);
                        query.padding=std::sqrt(piece.radiusSquared*(~angular))+.005f;
                        const auto box=fc::bounds(query.shape,query.translation,query.padding);
                        if(!storm_ship_hull::overlaps(box,receiver.bounds))continue;
                        fragmentContact(fragmentContacts[r],*receiver.model,receiverCoverage[r].value_or(box),box,query);
                        if(!query.hit.hit)continue;blocked[n]=true;
                        if(query.hit.fraction>=nearest.fraction)continue;
                        const float until=untilEnd-remaining*query.hit.fraction;CMatrix undo;undo.BuildRotateY(-receiver.yaw*until);
                        nearest={n,SIZE_MAX,r,query.hit.fraction,undo*native(query.hit.normal),
                            origin-receiver.velocity*until+undo*(native(query.hit.point)-origin),CVECTOR(0.f)};
                        nearest.velocity=receiver.velocity+receiver.delta+
                            (CVECTOR(0.f,receiver.yaw+receiver.deltaYaw,0.f)^(nearest.point-origin+receiver.velocity*until));
                    }
                }
                // Sweep-and-prune rejects distant pieces before SAT. Eight
                // event iterations bound solver work independently of contacts.
                order=active;std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){return swept[a].lo.x<swept[b].lo.x;});
                for(size_t i=0;i<order.size();++i)for(size_t j=i+1;j<order.size();++j){const auto a=order[i],b=order[j];
                    if(swept[b].lo.x>swept[a].hi.x)break;if(!storm_ship_hull::overlaps(swept[a],swept[b]))continue;
                    if(bodies[a].identity.model==bodies[b].identity.model)continue;
                    auto&pa=*bodies[a].piece;auto&pb=*bodies[b].piece;
                    const auto hit=fc::sweepPair(shapes[a],vector(pa.velocity*remaining),shapes[b],vector(pb.velocity*remaining),
                        padding[a]+padding[b],vector(pa.spin*remaining),vector(pa.world*pa.center),vector(pb.spin*remaining),vector(pb.world*pb.center));
                    if(!hit.hit)continue;blocked[a]=blocked[b]=true;
                    if(hit.fraction<nearest.fraction)nearest={a,b,SIZE_MAX,hit.fraction,native(hit.normal),native(hit.point),CVECTOR(0.f)};
                }
                if(iteration==2){for(auto n:active)if(!blocked[n])bodies[n].piece->world=fragmentPose(*bodies[n].piece,remaining);break;}
                const float advance=remaining*nearest.fraction;
                for(auto n:active)if(shapes[n].valid())bodies[n].piece->world=fragmentPose(*bodies[n].piece,advance);
                progress+=advance;remaining-=advance;if(nearest.fraction>=1.f)break;
                auto&a=*bodies[nearest.a].piece;const auto leverA=nearest.point-a.world*a.center;
                const float invMassA=1.f/a.mass,invInertiaA=.35f*invMassA/a.radiusSquared;
                CVECTOR leverB(0.f),velocityB=nearest.velocity;float invMassB=0.f,invInertiaB=0.f;
                if(nearest.b!=SIZE_MAX){auto&b=*bodies[nearest.b].piece;leverB=nearest.point-b.world*b.center;
                    velocityB=b.velocity+(b.spin^leverB);invMassB=1.f/b.mass;invInertiaB=.35f*invMassB/b.radiusSquared;}
                else if(nearest.receiver!=SIZE_MAX){const auto&r=receivers[nearest.receiver];leverB=nearest.point-r.model->mtx.Pos();
                    if(r.mass>0.f){invMassB=1.f/r.mass;invInertiaB=1.f/r.inertia;}}
                const auto impulse=native(fc::pairImpulse(vector(a.velocity+(a.spin^leverA)-velocityB),vector(leverA),vector(leverB),vector(nearest.normal),
                    invMassA,invMassB,invInertiaA,invInertiaB,nearest.receiver!=SIZE_MAX));
                // Capture material-local requests while the contact is known;
                // no fragment vector changes until the fleet solve has ended.
                const float inward=std::max(0.f,-((a.velocity+(a.spin^leverA)-velocityB)|nearest.normal));
                const float work=.5f*std::abs(impulse|nearest.normal)*inward/1.12f;
                Crush(bodies[nearest.a].identity,nearest.point,nearest.normal,work);
                if(nearest.b!=SIZE_MAX)Crush(bodies[nearest.b].identity,nearest.point,nearest.normal*-1.f,work);
                a.velocity+=impulse*invMassA;a.spin+=(leverA^impulse)*invInertiaA;
                const float receiverNormalMass=nearest.receiver!=SIZE_MAX?invMassB*(nearest.normal.x*nearest.normal.x+nearest.normal.z*nearest.normal.z):invMassB;
                const float share=invMassA/std::max(1.e-8f,invMassA+receiverNormalMass);a.world.Pos()+=nearest.normal*(.012f*share);
                if(nearest.b!=SIZE_MAX){auto&b=*bodies[nearest.b].piece;b.velocity-=impulse*invMassB;b.spin-=(leverB^impulse)*invInertiaB;
                    b.world.Pos()-=nearest.normal*(.012f*(1.f-share));}
                else if(nearest.receiver!=SIZE_MAX){auto&r=receivers[nearest.receiver];r.delta-=CVECTOR(impulse.x*invMassB,0.f,impulse.z*invMassB);
                    r.deltaYaw-=(leverB^impulse).y*invInertiaB;}
            }
        }
    }
    // Late impulses update native/Phonk velocity through the existing owner.
    // Zero milliseconds deliberately skips its pre-Execute pose prediction.
    for(auto&r:receivers)if(r.ship&&r.mass>0.f&&((~r.delta)>0.f||r.deltaYaw!=0.f))
        r.ship->ApplyHullContactMotion(r.delta,r.deltaYaw,r.ship->State.vPos,r.ship->State.vAng.y,0);
    // A receiver that no longer contacts debris must not retain a peak-size
    // triangle snapshot for the remainder of the sea session.
    for(auto &mesh:fragmentContacts)if(!mesh.ready)mesh=FragmentContactMesh{};
    for(const auto &group:groups)std::erase_if(*group.pieces,[&](auto&piece){
        auto*geometry=fragmentGeometry(static_cast<MODEL *>(core.GetEntityPointer(group.model)),piece.node);
        if(!geometry||geometry->GeometryGeneration()!=piece.generation)return true;
        bool submerged=piece.age>.5f;for(const auto&sample:piece.support){const auto point=piece.world*sample;
            const float water=pSea?pSea->WaveXZ(point.x,point.z):-200.f;if(point.y>=water-2.f){submerged=false;break;}}
        if(!submerged&&piece.age<75.f)return false; // keep floating halves until they actually sink beneath the waves
        geometry->ReleaseLaserFragment(group.owner,piece.token);return true;
    });
    std::erase_if(orphans,[&](auto &orphan){if(!orphan.pieces.empty()&&core.GetEntityPointer(orphan.model))return false;
        core.EraseEntity(orphan.model);return true;});
#endif
}

void SHIP::ExecutePhonkLaser(uint32_t deltaTime)
{
    using namespace storm::ship::phonk;
    if (!bMounted || !GetACharacter()) return;
    if (!phonkLaser.restored)
    {
        phonkLaser.restored = true;
        auto *saved = GetACharacter()->FindAClass(GetACharacter(), "Ship.PhonkLaserCuts");
        if (!GetACharacter()->FindAClass(GetACharacter(),"Ship.HullMaterial")&&saved && saved->GetAttribute("model") &&
            std::string(saved->GetAttribute("model")) == cShipIniName)
            for (unsigned n = 0; n < maxLaserCuts; ++n)
            {
                auto *entry = saved->GetAttributeClass("c" + std::to_string(n));
                if (!entry) break;
                LaserPlane plane{CVECTOR(entry->GetAttributeAsFloat("x"), entry->GetAttributeAsFloat("y"),
                                         entry->GetAttributeAsFloat("z")), entry->GetAttributeAsFloat("d"),
                                 entry->GetAttributeAsDword("charred", 1) != 0};
                plane.grain = CVECTOR(entry->GetAttributeAsFloat("gx"), entry->GetAttributeAsFloat("gy", 1.f),
                                      entry->GetAttributeAsFloat("gz"));
                plane.roughness = entry->GetAttributeAsFloat("roughness");
                plane.spacing = entry->GetAttributeAsFloat("spacing", 1.f);
                plane.phase = entry->GetAttributeAsFloat("phase");
                const auto kind = entry->GetAttributeAsDword("kind");
                if (kind > 1 || !storm_hull_damage::readBeamSamples(entry, plane.beams) ||
                    (kind == 1) != !plane.beams.empty()) break;
                if(!storm_ship_laser::valid(cutField(plane))||!storm_hull_damage::canAppendCut(phonkLaser.cuts,plane.beams.size()))break;
                phonkLaser.cuts.push_back(std::move(plane)); // GEOM imports once in its bounded value worker.
            }
        if(saved)phonkLaser.remaining=std::clamp(saved->GetAttributeAsFloat("remaining",1.f),0.f,1.f);
        auto *flood = GetACharacter()->FindAClass(GetACharacter(), "Ship.PhonkFlood");
        if (flood)
        {
            phonkLaser.flooded = std::max(0.f, flood->GetAttributeAsFloat("volume"));
            phonkLaser.floodCapacity=std::max(0.f,flood->GetAttributeAsFloat("capacity"));
            phonkLaser.floodOwner = int32_t(flood->GetAttributeAsDword("owner", uint32_t(-1)));
            // Saved ingress resumes with the same open cut, already separated.
            for (auto &sample : phonkLaser.breaches) sample.age = 6.f;
        }
    }
    // A renderer reset recreates GEOM independently of SHIP. Rebind the
    // existing planes without duplicating contact, ingress, damage or pieces.
    if (!phonkLaser.materialReady&&!GetACharacter()->FindAClass(GetACharacter(),"Ship.HullMaterial")&&!phonkLaser.cuts.empty())
    {
        auto *model = GetModel();
        for (int n = 0; auto *node = model->GetNode(n); ++n)
        {
            if (!isPhysicalHullNode(node)) continue;
            const std::string name = node->GetName() ? node->GetName() : "";
            auto binding = std::find_if(phonkLaser.bindings.begin(), phonkLaser.bindings.end(), [&](const auto &b)
                { return b.node == name; });
            if (binding == phonkLaser.bindings.end())
            {
                phonkLaser.bindings.push_back({name});
                binding = std::prev(phonkLaser.bindings.end());
            }
            const auto generation = node->geo->GeometryGeneration();
            if (binding->generation == generation && binding->planes == phonkLaser.cuts.size()) continue;
            // An animated yard must not replace its in-flight restore every
            // frame with another pose. Freeze the request until its identity changes.
            if (binding->restoreGeneration != generation || binding->restoreCount != phonkLaser.cuts.size())
            {
                binding->restoreGeneration = generation;
                binding->restoreCount = unsigned(phonkLaser.cuts.size());
                binding->restoreSnapshot.clear();
                binding->restoreSnapshot.reserve(phonkLaser.cuts.size());
                for (const auto &plane : phonkLaser.cuts)
                    if (!IsAuthoredMastNode(node) || !plane.beams.empty())
                        binding->restoreSnapshot.push_back(nodeCutField(model->mtx, node, plane));
            }
            if (node->geo->RestoreLaserCuts(uint64_t(blots_id), binding->restoreSnapshot))
                rememberBinding(phonkLaser, node, unsigned(phonkLaser.cuts.size()));
        }
    }
    if (storm_hull_damage::EnableHullSectionRelease) {
        auto *hullChar = GetACharacter();
        const bool needsHullMaterial = phonkLaser.materialReady || phonkLaser.materialResetPending ||
            phonkLaser.materialSavePending || phonkLaser.materialRepairPending ||
            !phonkLaser.cuts.empty() || !phonkLaserWork.requests.empty() || phonkLaserWork.active.has_value() ||
            (hullChar && hullChar->FindAClass(hullChar, "Ship.HullMaterial") != nullptr);
        if (needsHullMaterial) EnsureHullMaterial();
    }
    if (!deltaTime) return;
    if (PhonkActive() && (phonkLaserWork.active || !phonkLaserWork.requests.empty()))
        CancelPhonkLaserWork();
    PollPhonkLaserWork(deltaTime);
    phonkLaser.time += deltaTime * .001;
    if (phonkLaser.structuralFailure && !phonkLaser.failureReported)
        PublishHullCut(0.f, false);
    const float seconds = deltaTime * .001f;
    const auto submitDose = [&](uint64_t contact,bool world,const auto &beams) {
        const int32_t owner = int32_t(GetACharacter()->GetAttributeAsDword("index"));
        if(world)return !pIsland||pIsland->CutWorldBeam(contact,beams,owner);
        if (auto *receiver = dynamic_cast<SHIP *>(core.GetEntityPointer(contact)); receiver && receiver->bMounted)
        {
            LaserPlane field; field.beams = beams;
            const auto &direction = field.beams.front().direction;
            field.normal = CVECTOR(direction[0], direction[1], direction[2]);
            field.charred = true;
            field.laserGlow = true;
            // A permanently full receiver (all planar cleavage slots occupied)
            // must not retain this shooter's dose forever. Finite beam history
            // compacts once the receiver's async worker is idle.
            if (!receiver->phonkLaser.materialReady &&
                !compactLegacyBeamHistory(receiver->phonkLaser, receiver->phonkLaserWork, field.beams.size(),
                                          receiver->GetACharacter(), receiver->cShipIniName) &&
                std::none_of(receiver->phonkLaser.cuts.begin(), receiver->phonkLaser.cuts.end(),
                             [](const auto &c) { return !c.beams.empty(); }))
                return true;
            return receiver->ApplyPhonkLaserCut(field, false, owner, GetACharacter());
        }
        return true; // The exact receiver was unloaded; never apply it elsewhere.
    };
    // Retained doses belong to their receiver, not to the visible aim. A full
    // ship queue must not pin a later shot at another ship or at the ground.
    for(size_t n=phonkLaser.pendingDoses.size();n;--n){
        auto dose=std::move(phonkLaser.pendingDoses.front());phonkLaser.pendingDoses.pop_front();
        if(!submitDose(dose.target,dose.world,dose.beams))phonkLaser.pendingDoses.push_back(std::move(dose));
    }
    const auto commitBeam = [&](bool releaseRejected = false) {
        if (phonkLaser.pendingBeam.empty()) return true;
        bool admitted=submitDose(phonkLaser.pendingContact,phonkLaser.pendingWorld,phonkLaser.pendingBeam);
        if(!admitted&&!releaseRejected&&phonkLaser.pendingDoses.size()<storm_hull_damage::MaxSplitPlanes){
            phonkLaser.pendingDoses.push_back({phonkLaser.pendingContact,phonkLaser.pendingWorld,std::move(phonkLaser.pendingBeam)});
            admitted=true;
        }
        if (admitted || releaseRejected) { phonkLaser.pendingBeam.clear(); phonkLaser.burn = 0.f; }
        return admitted || releaseRejected;
    };
    phonkLaser.impact.age = std::min(2.f, phonkLaser.impact.age + seconds);
    if (phonkLaser.impact.age > 1.f) phonkLaser.impact.energy = 0.f;
    phonkLaser.reload = std::max(0.f, phonkLaser.reload - seconds);
    phonkLaser.beamAge += seconds;
    // A busy spatial cursor cannot discard the time for which fire was held.
    // The next admitted interval covers that elapsed dose and its aim path.
    phonkLaser.sampleClock += seconds;
    for (auto &edge : phonkLaser.edges) edge.age += seconds;
    std::erase_if(phonkLaser.edges, [](const auto &edge) { return edge.age >= 5.f; });
    const bool canFlood = !PhonkActive() && !isDead() && pSea &&
        (!phonkLaser.breaches.empty() || phonkLaser.flooded > 0.f);
    // A new breach starts now; intact sailing must never become ingress time.
    if (canFlood) phonkLaser.floodClock += seconds;
    else phonkLaser.floodClock = 0.f;
    if (canFlood && phonkLaser.floodClock >= .25f)
    {
        const float elapsed = phonkLaser.floodClock;
        phonkLaser.floodClock = 0.f;
        float ingressRate = 0.f;
        for (auto &sample : phonkLaser.breaches)
        {
            sample.age += elapsed;
            const auto point = GetModel()->mtx * sample.point;
            const float depth = pSea->WaveXZ(point.x, point.z) - point.y;
            sample.wetArea = 0.f;
            if (depth <= 0.f) continue;
            const float slitWidth = phonkLaser.fractureCount > 0 ? 1.8f : std::min(0.08f, 0.02f + sample.age * 0.02f);
            const float opening = sample.area > 0.f ? sample.area : sample.length * slitWidth;
            sample.wetArea = opening;
            ingressRate += .62f * opening * std::sqrt(2.f * 9.81f * depth);
        }
        float pumpRate = 0.f;
        if (phonkLaser.fractureCount == 0)
        {
            if (auto *rate = core.Event("Ship_DewaterRate", "a", GetACharacter()))
            {
                const float fractionPerSecond = rate->GetFloat();
                if (std::isfinite(fractionPerSecond) && fractionPerSecond >= 0.f)
                    pumpRate = phonkLaser.floodCapacity * fractionPerSecond;
            }
        }
        phonkLaser.flooded = std::clamp(phonkLaser.flooded + elapsed * (ingressRate - pumpRate),
                                      0.f, phonkLaser.floodCapacity);
        const float fraction = std::clamp(phonkLaser.flooded / std::max(50.f, phonkLaser.floodCapacity), 0.f, 1.f);
        auto *flood = GetACharacter()->VerifyAttributeClass("Ship")->VerifyAttributeClass("PhonkFlood");
        flood->SetAttributeUseFloat("volume", phonkLaser.flooded);
        flood->SetAttributeUseDword("owner", uint32_t(phonkLaser.floodOwner));
        core.Event("SeaPhonk_Flood", "alf", GetACharacter(), phonkLaser.floodOwner, fraction);
    }
    if (!PhonkActive())
    {
        phonkLaser.stroke.reset();
        phonkLaser.sampledRay.reset();
        commitBeam();
        phonkLaser.charge = std::min(1.f, phonkLaser.charge + seconds * .10f);
        phonkLaser.beamAge = 1.f; phonkLaser.reload = 0.f; phonkLaser.contact = 0;
        phonkLaser.fragment = {};
        phonkLaser.burn = phonkLaser.triggerAge = phonkLaser.sampleClock = 0.f;
        return;
    }
    CONTROL_STATE fire;
    core.Controls->GetControlState("Ship_Fire", fire);
    auto *missileControl = pSea->AttributesPointer->FindAClass(pSea->AttributesPointer, "Phonk.MissileView.Control");
    const bool missileManual = missileControl && missileControl->GetAttributeAsDword("active", 0) &&
        missileControl->GetAttributeAsDword("manual", 0);
    const bool shipSubmerged = phonkJet.submarine || PhonkSubmarineActive() ||
        (pSea && GetPos().y + std::max(1.5f, State.vBoxSize.y * .28f) < pSea->WaveXZ(GetPos().x, GetPos().z));
    const bool held = !shipSubmerged && !missileManual && phonkOrdnance.weapon == 6 &&
        (fire.state == CST_ACTIVE || fire.state == CST_ACTIVATED);
    // The player requested an unlimited beam for destruction acceptance.
    phonkLaser.charge = 1.f;
    auto *mode = pSea->AttributesPointer->VerifyAttributeClass("Phonk");
    mode->SetAttributeUseFloat("LaserCharge", phonkLaser.charge);
    mode->SetAttributeUseDword("LaserActive", 0);
    mode->SetAttributeUseDword("LaserContact", 0);
    if (shipSubmerged)
    {
        phonkLaser.stroke.reset();
        phonkLaser.sampledRay.reset();
        phonkLaser.rays.clear();
        commitBeam();
        phonkLaser.beamAge = 1.f;
        phonkLaser.contact = 0; phonkLaser.burn = 0.f;
        phonkLaser.fragment = {};
        phonkLaser.triggerAge = phonkLaser.sampleClock = phonkLaser.soundAge = 0.f;
        return;
    }
    if (!held) { phonkLaser.triggerAge = 0.f; phonkLaser.soundAge = 0.f; }
    if (!held&&!phonkLaser.stroke)
    {
        commitBeam();
        phonkLaser.sampledRay.reset();
        phonkLaser.contact = 0; phonkLaser.burn = 0.f;
        phonkLaser.fragment = {};
        phonkLaser.triggerAge = phonkLaser.sampleClock = phonkLaser.soundAge = 0.f;
        return;
    }
    if (!phonkLaser.rays.empty()) phonkLaser.beamAge = 0.f;
    // A new hit is admitted on this frame; batching only subsequent motion
    // must not add a fixed warm-up delay to the first visible wound.
    const float sampleTime = phonkLaser.stroke||(phonkLaser.sampledRay&&phonkLaser.sampleClock<laserSampleTime)?0.f:
        std::min(phonkLaser.sampleClock,storm_hull_damage::MaxBeamDepth/beamDepthPerSecond);
    auto previousRay=phonkLaser.sampledRay;
    CMatrix view;
    pRS->GetTransform(storm_render::TransformView, view);
    view.Transposition();
    const auto camera = view.Pos(), direction = !view.Vz();
    if (!finite(camera) || !finite(direction)) return;
    const bool automatic = automaticLaserCamera();
    const float laserRange = missileRange(mode->GetAttributeAsFloat("MissileRange", nuclearRange));
    // The camera selects the point, but neither camera distance nor zoom
    // changes the maximum reach from the firing ship.
    const auto end = camera + direction * (laserRange + std::sqrt(~(camera - GetPos())));
    float nearest = 1.f;
    SHIP *target = nullptr;
    entid_t worldTarget = 0;
    if (!automatic && pIsland) nearest = std::min(nearest, pIsland->TraceWorldWeapon(camera, end, worldTarget));
    if (!automatic)
        if (const auto piece = storm::ship::debris::Trace(camera, end); piece && piece.fraction < nearest)
        { nearest = piece.fraction; worldTarget = 0; }
    if (!automatic)
        if (const auto cloth = storm::ship::laser_cloth::Trace(camera, end, uint64_t(GetId()));
            cloth && cloth.fraction < nearest)
        { nearest = cloth.fraction; worldTarget = 0; }
    struct Receiver { entid_t id; storm_ship_hull::Bounds bounds; bool bounded; };
    std::vector<Receiver> receivers;
    for (const auto id : core.GetEntityIds("ship"))
    {
        auto *ship = static_cast<SHIP *>(core.GetEntityPointer(id));
        if (!ship || ship == this || !ship->bMounted || !ship->GetModel()) continue;
        if (ship->isDead() && pSea &&
            ship->GetPos().y + std::max(3.5f, ship->State.vBoxSize.y * .45f) <
                pSea->WaveXZ(ship->GetPos().x, ship->GetPos().z) - .5f)
            continue;
        Receiver receiver{id, {}, false};
        receiver.bounded = completeModelBounds(ship->GetModel(), receiver.bounds);
        receivers.push_back(receiver);
        if (automatic) continue;
        if (receiver.bounded && !storm_ship_hull::rayBounds(receiver.bounds,
            {camera.x, camera.y, camera.z}, {end.x, end.y, end.z})) continue;
        const float hit = ship->GetModel()->TraceLaserMaterial(camera, end);
        if (hit >= 0.f && hit < nearest) { nearest = hit; target = ship; worldTarget = 0; }
    }
    phonkLaser.endpoint = camera + (end - camera) * nearest;
    auto *ai = dynamic_cast<AIShip *>(AIHelper::FindAIInnerObj(GetACharacter()));
    auto *cannons = ai ? ai->GetCannonController() : nullptr;
    // Manual aim keeps the crosshair's picked geometry. Automatic selection
    // must reach its hostile receiver through this same real muzzle ray.
    const auto traceLaser = [&](const CVECTOR &picked, LaserRay &ray, SHIP *&receiver,
                                entid_t &worldReceiver, CVECTOR *origin = nullptr,const CVECTOR *fixedOrigin=nullptr)
    {
        ray = LaserRay{};
        const auto muzzles = !fixedOrigin&&cannons ? cannons->GetLaserMuzzles(picked) : std::vector<CVECTOR>{};
        if (!fixedOrigin&&muzzles.empty()) return false;
        auto muzzle = fixedOrigin?*fixedOrigin:muzzles[muzzles.size() / 2];
        // A lower gun deck may be under a crest. Prefer the nearest intact
        // exposed gun on this same bort; keep its real origin and occlusion.
        if (!fixedOrigin&&pSea && muzzle.y < pSea->WaveXZ(muzzle.x, muzzle.z) + .15f)
        {
            size_t nearestGun = muzzles.size();
            for (size_t n = 0; n < muzzles.size(); ++n)
                if (muzzles[n].y >= pSea->WaveXZ(muzzles[n].x, muzzles[n].z) + .15f &&
                    (nearestGun == muzzles.size() ||
                     std::abs(int(n) - int(muzzles.size() / 2)) < std::abs(int(nearestGun) - int(muzzles.size() / 2))))
                    nearestGun = n;
            if (nearestGun < muzzles.size()) muzzle = muzzles[nearestGun];
            else if (muzzle.y < pSea->WaveXZ(muzzle.x, muzzle.z) + .05f) return false;
        }
        if (pSea && muzzle.y < pSea->WaveXZ(muzzle.x, muzzle.z) + .05f) return false;
        if (origin) *origin = muzzle;
        if (!finite(picked) || (~(picked - muzzle)) < .001f ||
            (automatic && (~(picked - muzzle)) > laserRange * laserRange)) return false;
        const auto aim = picked - muzzle;
        const auto rayEnd = muzzle + !aim * std::min(laserRange, std::sqrt(~aim) + .5f);
        float fraction = 1.f;
        receiver = nullptr;
        worldReceiver = 0;
        if (pIsland) fraction = std::min(fraction, pIsland->TraceWorldWeapon(muzzle, rayEnd, worldReceiver));
        const auto piece = storm::ship::debris::Trace(muzzle, rayEnd);
        if (piece && piece.fraction < fraction)
        { fraction = piece.fraction; ray.fragment = piece; worldReceiver = 0; }
        for (const auto &candidate : receivers)
        {
            auto *ship = dynamic_cast<SHIP *>(core.GetEntityPointer(candidate.id));
            if(!ship||!ship->bMounted||!ship->GetModel())continue;
            if (candidate.bounded && !storm_ship_hull::rayBounds(candidate.bounds,
                {muzzle.x, muzzle.y, muzzle.z}, {rayEnd.x, rayEnd.y, rayEnd.z})) continue;
            const float hit = ship->GetModel()->TraceLaserMaterial(muzzle, rayEnd);
            if (hit >= 0.f && hit < fraction)
            { fraction = hit; receiver = ship; worldReceiver = 0; ray.fragment = {}; }
        }
        const auto cloth = storm::ship::laser_cloth::Trace(muzzle, rayEnd, uint64_t(GetId()));
        if (cloth && cloth.fraction < fraction)
        {
            auto *ship = dynamic_cast<SHIP *>(core.GetEntityPointer(cloth.ship));
            if (ship && ship->bMounted && ship->GetModel())
            { fraction = cloth.fraction; receiver = ship; worldReceiver = 0; ray.fragment = {}; ray.cloth = cloth; }
        }
        if (receiver && !receiver->isDead() && GetACharacter() && receiver->GetACharacter() &&
            !Helper.isEnemy(GetACharacter(), receiver->GetACharacter()))
        {
            receiver = nullptr;
            ray = LaserRay{};
            return false;
        }
        if (!receiver && !worldReceiver && !ray.fragment && !ray.cloth &&
            (~(picked - muzzle)) > laserRange * laserRange)
            return false;
        GetModel()->mtx.MulToInv(muzzle, ray.muzzle);
        ray.endpoint = muzzle + (rayEnd - muzzle) * fraction;
        if (receiver)
        {
            ray.target = uint64_t(receiver->GetId());
            receiver->GetModel()->mtx.MulToInv(ray.endpoint, ray.localHit);
        }
        else if (worldReceiver)
        {
            ray.target = uint64_t(worldReceiver);
            ray.worldTarget = true;
            ray.localHit = ray.endpoint; // Static world records use authored world coordinates.
        }
        return true;
    };
    const auto drainStroke=[&]{
        unsigned processed=0;
        while(phonkLaser.stroke&&processed<storm_hull_damage::MaxBeamSamples){
            const auto stroke=*phonkLaser.stroke;const auto epoch=phonkLaserWork.epoch;
            auto*receiver=stroke.world?nullptr:dynamic_cast<SHIP*>(core.GetEntityPointer(stroke.target));
            if(!stroke.world&&(!receiver||!receiver->bMounted||!receiver->GetModel())){phonkLaser.stroke.reset();break;}
            const float first=float(stroke.next)/float(stroke.steps),last=float(stroke.next+1)/float(stroke.steps),fraction=stroke.steps==1?1.f:(first+last)*.5f;
            const float delivered=stroke.seconds*last-stroke.seconds*first;
            const auto local=stroke.from+(stroke.to-stroke.from)*fraction;
            const auto picked=stroke.world?local:receiver->GetModel()->mtx*local;
            const auto muzzle=GetModel()->mtx*(stroke.muzzleFrom+(stroke.muzzleTo-stroke.muzzleFrom)*fraction);
            LaserRay physical;SHIP*hitShip=nullptr;entid_t hitWorld=0;
            const bool traced=traceLaser(picked,physical,hitShip,hitWorld,nullptr,&muzzle);
            const auto hitTarget=hitShip?uint64_t(hitShip->GetId()):uint64_t(hitWorld);
            const bool special=bool(physical.fragment)||bool(physical.cloth);
            if((special||(hitTarget&&(phonkLaser.pendingContact!=hitTarget||phonkLaser.pendingWorld!=bool(hitWorld))))&&!commitBeam())return false;
            if(!special&&hitTarget&&phonkLaser.pendingBeam.size()>=storm_hull_damage::MaxBeamSamples&&!commitBeam())return false;
            const int32_t owner=int32_t(GetACharacter()->GetAttributeAsDword("index"));
            if(traced&&physical.fragment){auto*pieces=static_cast<SHIP_CUT_FRAGMENTS*>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));if(pieces)pieces->Beam(physical.fragment,!(physical.endpoint-muzzle),delivered*beamDepthPerSecond);}
            else if(traced&&physical.cloth){if(storm::ship::laser_cloth::Apply(physical.cloth,delivered*beamClothDose,owner))if(auto*ship=dynamic_cast<SHIP*>(core.GetEntityPointer(physical.target));ship&&ship->bMounted)ship->IgniteShipFire(physical.endpoint,delivered*2.f,owner,true);}
            else if(traced&&hitTarget&&(!hitShip||!hitShip->PhonkActive())){
                const auto directionWorld=!(physical.endpoint-muzzle);auto directionLocal=directionWorld;if(hitShip)hitShip->GetModel()->mtx.MulToInvNorm(directionWorld,directionLocal);directionLocal=!directionLocal;
                storm_hull_damage::BeamSample sample;sample.start={physical.localHit.x,physical.localHit.y,physical.localHit.z};sample.direction={directionLocal.x,directionLocal.y,directionLocal.z};const auto tangent=storm_ship_laser::beamTangent(sample);sample.tangent={tangent.x,tangent.y,tangent.z};sample.radius=beamCutRadius;sample.depth=delivered*beamDepthPerSecond;
                if(storm_ship_laser::valid(sample)){
                    phonkLaser.pendingContact=hitTarget;phonkLaser.pendingWorld=bool(hitWorld);storm_ship_laser::continueBeamDose(sample,phonkLaser.pendingBeam);phonkLaser.pendingBeam.push_back(std::move(sample));phonkLaser.burn+=delivered;
                }
            }
            if(epoch!=phonkLaserWork.epoch||!phonkLaser.stroke||phonkLaser.stroke->target!=stroke.target||phonkLaser.stroke->next!=stroke.next)return false;
            ++phonkLaser.stroke->next;++processed;
            if(phonkLaser.stroke->next==stroke.steps)phonkLaser.stroke.reset();
            if(phonkLaser.burn>=laserBurnTime||phonkLaser.pendingBeam.size()>=storm_hull_damage::MaxBeamSamples)if(!commitBeam())return false;
        }
        // A long sweep can exhaust this frame's trace budget before it fills
        // a dose. Start its completed cuts now instead of holding them until
        // the remaining sweep has been traced over later frames.
        if(phonkLaser.stroke&&!phonkLaser.pendingBeam.empty()&&!commitBeam())return false;
        return !phonkLaser.stroke;
    };
    if(!held&&phonkLaser.stroke){drainStroke();commitBeam();phonkLaser.beamAge=1.f;return;}
    LaserRay ray;
    target = nullptr;
    worldTarget = 0;
    bool aimed = false;
    if (automatic)
    {
        for (const auto &candidate : hostileTargets(GetACharacter(), GetPos(), laserRange))
        {
            const auto reachesTarget = [&](const CVECTOR &point, CVECTOR *origin = nullptr)
            {
                SHIP *receiver = nullptr;
                entid_t worldReceiver = 0;
                if (!traceLaser(point, ray, receiver, worldReceiver, origin) ||
                    (candidate.ship ? (!receiver || receiver->GetId() != candidate.receiver) :
                                      worldReceiver != candidate.receiver)) return false;
                target = receiver; worldTarget = worldReceiver;
                return true;
            };
            CVECTOR origin(std::numeric_limits<float>::quiet_NaN());
            aimed = reachesTarget(candidate.point, &origin);
            if (!aimed && candidate.ship && finite(origin))
            {
                const auto surfaces = laserHullCandidates(candidate.ship, origin, laserRange);
                for (size_t n = 0; n < surfaces.count; ++n)
                    if (reachesTarget(surfaces.points[n])) { aimed = true; break; }
            }
            if (aimed) break;
        }
    }
    else aimed = traceLaser(phonkLaser.endpoint, ray, target, worldTarget);
    phonkLaser.rays.clear();
    if (!aimed)
    { if(phonkLaser.stroke)drainStroke();commitBeam(); phonkLaser.sampledRay.reset();phonkLaser.beamAge = 1.f; phonkLaser.contact = 0; phonkLaser.fragment = {}; phonkLaser.burn = 0.f; phonkLaser.sampleClock = 0.f; return; }
    const bool hasSolidContact = (target != nullptr) || (worldTarget != 0) || bool(ray.fragment) || bool(ray.cloth);
    mode->SetAttributeUseDword("LaserActive", held ? 1 : 0);
    mode->SetAttributeUseDword("LaserContact", (held && hasSolidContact) ? 1 : 0);
    phonkLaser.beamAge = 0.f;
    phonkLaser.muzzle = GetModel()->mtx * ray.muzzle;
    const bool changedContact=phonkLaser.contact!=ray.target||phonkLaser.contactWorld!=ray.worldTarget;
    const bool pulseDischargeSound = (phonkLaser.triggerAge == 0.f) ||
        (held && hasSolidContact && (phonkLaser.soundAge >= 1.15f || (changedContact && phonkLaser.soundAge >= 0.38f)));
    if (pulseDischargeSound) {
        phonkLaser.soundAge = 0.f;
        if (const auto sound = core.GetEntityId("sound"))
            core.Send_Message(sound, "lsllllllfff", MSG_SOUND_PLAY, "phonk_laser_fire", SOUND_WAV_3D,
                VOLUME_FX, false, false, false, 0, phonkLaser.muzzle.x, phonkLaser.muzzle.y, phonkLaser.muzzle.z);
    } else {
        phonkLaser.soundAge += seconds;
    }
    phonkLaser.triggerAge += seconds;
    phonkLaser.endpoint = ray.endpoint;
    phonkLaser.rays.push_back(ray);
    if(changedContact||ray.fragment||ray.cloth){previousRay.reset();phonkLaser.sampledRay.reset();}
    const auto previousFragment = phonkLaser.fragment;
    phonkLaser.fragment=ray.fragment;
    phonkLaser.contact=ray.fragment?0:ray.target;
    phonkLaser.contactWorld=ray.worldTarget;
    phonkLaser.lastHit=ray.localHit;
    if(changedContact)phonkLaser.firstHit=ray.localHit;
    if(phonkLaser.stroke){drainStroke();return;}
    if(!(sampleTime>0.f))return;
    phonkLaser.sampleClock-=sampleTime;
    if (ray.fragment)
    {
        const auto &before = previousFragment;
        phonkLaser.fragment = ray.fragment;
        phonkLaser.contact = 0;
        if(!commitBeam()){phonkLaser.sampleClock+=sampleTime;return;}
        if (before.model != ray.fragment.model || before.owner != ray.fragment.owner ||
            before.generation != ray.fragment.generation || before.token != ray.fragment.token ||
            before.node != ray.fragment.node) phonkLaser.burn = 0.f;
        if (phonkLaser.triggerAge * 16000.f < std::sqrt(~(phonkLaser.endpoint - phonkLaser.muzzle))) return;
        auto *pieces = static_cast<SHIP_CUT_FRAGMENTS *>(core.GetEntityPointer(core.GetEntityId("ship_cut_fragments")));
        if (pieces && pieces->Beam(ray.fragment, !(ray.endpoint - phonkLaser.muzzle), sampleTime * beamDepthPerSecond))
            phonkLaser.burn += sampleTime;
        return;
    }
    phonkLaser.fragment = {};
    if (ray.cloth)
    {
        // Cloth owns its existing cell mask and saved sail damage. Never pass a
        // sail contact into the wood cutter or spend it on a hidden hull.
        if(!commitBeam()){phonkLaser.sampleClock+=sampleTime;return;}
        if (phonkLaser.contact != ray.target || phonkLaser.contactWorld) phonkLaser.burn = 0.f;
        phonkLaser.contact = ray.target; phonkLaser.contactWorld = false;
        phonkLaser.lastHit = ray.localHit;
        if (phonkLaser.triggerAge * 16000.f < std::sqrt(~(ray.endpoint - phonkLaser.muzzle))) return;
        const int32_t owner = int32_t(GetACharacter()->GetAttributeAsDword("index"));
        if (storm::ship::laser_cloth::Apply(ray.cloth, sampleTime * beamClothDose, owner))
        {
            phonkLaser.burn += sampleTime;
            // Apply crosses the script boundary: reacquire the live receiver.
            if (auto *ship = dynamic_cast<SHIP *>(core.GetEntityPointer(ray.target)); ship && ship->bMounted)
                ship->IgniteShipFire(ray.endpoint, sampleTime * 2.f, owner, true);
        }
        return;
    }
    if (!target && !worldTarget) { commitBeam(); phonkLaser.contact = 0; phonkLaser.burn = 0.f; return; }
    CVECTOR hit = phonkLaser.endpoint;
    if (target) target->GetModel()->mtx.MulToInv(phonkLaser.endpoint, hit);
    const auto contact = worldTarget ? uint64_t(worldTarget) : uint64_t(target->GetId());
    if (phonkLaser.contact != contact || phonkLaser.contactWorld != bool(worldTarget))
    {
        phonkLaser.contact = contact; phonkLaser.contactWorld = bool(worldTarget);
        phonkLaser.firstHit = hit; phonkLaser.burn = 0.f;
    }
    phonkLaser.lastHit = hit;
    if (phonkLaser.triggerAge * 16000.f < std::sqrt(~(phonkLaser.endpoint - phonkLaser.muzzle))) return;
    LaserStroke stroke;stroke.target=contact;stroke.world=bool(worldTarget);stroke.from=stroke.to=hit;stroke.muzzleFrom=stroke.muzzleTo=ray.muzzle;stroke.seconds=sampleTime;
    if(previousRay&&previousRay->target==contact&&previousRay->worldTarget==stroke.world&&!previousRay->cloth&&!previousRay->fragment){stroke.from=previousRay->localHit;stroke.muzzleFrom=previousRay->muzzle;}
    const auto from=target?target->GetModel()->mtx*stroke.from:stroke.from,to=target?target->GetModel()->mtx*stroke.to:stroke.to;
    const float radius=beamCutRadius;
    // Consecutive actual aim/muzzle poses define one admitted interval. Trace
    // its finite contacts at spatial beam-radius and existing time resolution;
    // do not connect hits by a cutter through an untraced chord or empty hold.
    stroke.steps=uint32_t(std::max(1.,std::ceil(double(std::max(std::sqrt(~(to-from))/radius,sampleTime/laserSampleTime)))));
    if (target && target->bMounted && target->phonkLaser.edges.size() < 512)
    {
        const float segLenSq = ~(stroke.to - stroke.from);
        if (segLenSq > 1.e-6f)
            target->phonkLaser.edges.push_back({stroke.from, stroke.to, 0.f});
        else
            target->phonkLaser.edges.push_back({stroke.from - CVECTOR(0.08f, 0, 0), stroke.from + CVECTOR(0.08f, 0, 0), 0.f});
    }
    phonkLaser.sampledRay=ray;
    phonkLaser.stroke=std::move(stroke);drainStroke();
    if(!phonkLaser.stroke)commitBeam();
}

CVECTOR SHIP::PhonkLaserEndpoint()
{
    if (phonkLaser.fragment)
    {
        CVECTOR point;
        if (storm::ship::debris::Position(phonkLaser.fragment, point)) return point;
        return phonkLaser.endpoint;
    }
    if (phonkLaser.contact && phonkLaser.contactWorld) return phonkLaser.lastHit;
    if (phonkLaser.contact)
        if (auto *target = static_cast<SHIP *>(core.GetEntityPointer(phonkLaser.contact)))
            if (target->GetModel()) return target->GetModel()->mtx * phonkLaser.lastHit;
    return phonkLaser.endpoint;
}

void SHIP::PublishPhonkLaserLight()
{
#if defined(STORM_METAL_SHIP_HULL_DAMAGE) && defined(STORM_METAL_DYNAMIC_LIGHTING_BRIDGE)
    using namespace storm::ship::phonk;
    if (phonkLaser.beamAge >= laserBeamLife || phonkLaser.rays.empty() ||
        (!phonkLaser.contact && !phonkLaser.fragment)) return;
    const auto end = PhonkLaserEndpoint();
    const auto muzzle = GetModel()->mtx * phonkLaser.rays[phonkLaser.rays.size() / 2].muzzle;
    if (std::sqrt(~(end - muzzle)) > phonkLaser.triggerAge * 16000.f) return;
    const float heat = std::clamp(phonkLaser.burn / laserBurnTime, 0.f, 1.f);
    storm_render::Light light{};
    light.Type = storm_render::LightKind::Point;
    light.Position = {end.x, end.y, end.z};
    light.Diffuse = {4.f + 3.f * heat, 1.5f + heat, .5f, 1.f};
    light.Range = 14.f; light.Attenuation0 = 1.f; light.Attenuation2 = 6.f / (14.f * 14.f);
    StormMetalSceneLight(pRS->GetNativeDevice(), (uint64_t(1) << 60) | uint64_t(GetId()), &light);
#endif
}

void SHIP::DrawPhonkLaserFragments()
{
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (phonkLaser.fragments.empty()) return;
    CMatrix previous;
    pRS->GetTransform(storm_render::TransformWorld, previous);
    if (!phonkLaser.fragments.empty())
    {
        DWORD previousLighting;
        pRS->GetRenderState(storm_render::RenderLighting, &previousLighting);
        const std::string previousTechnique = pGS->GetTechnique();
        pRS->SetRenderState(storm_render::RenderLighting, true);
        SetLightAndFog(true); SetLights();
        for (const auto &piece : phonkLaser.fragments)
        {
            auto *geometry = fragmentGeometry(GetModel(), piece.node);
            if (!geometry || geometry->GeometryGeneration() != piece.generation) continue;
            auto *node = piece.node.empty() ? GetModel()->GetNode(0) : GetModel()->FindNode(piece.node.c_str());
            pGS->SetTechnique(node->GetTechnique());
            pRS->SetTransform(storm_render::TransformWorld, piece.world);
            geometry->DrawLaserFragment(uint64_t(blots_id), piece.token);
        }
        UnSetLights(); RestoreLightAndFog();
        pRS->SetRenderState(storm_render::RenderLighting, previousLighting);
        pGS->SetTechnique(previousTechnique.c_str());
    }
    pRS->SetTransform(storm_render::TransformWorld, previous);
#endif
}

void SHIP::DrawPhonkLaser()
{
    using namespace storm::ship::phonk;
#ifdef STORM_METAL_SHIP_HULL_DAMAGE
    if (phonkLaser.edges.empty() && (phonkLaser.beamAge >= laserBeamLife || !PhonkActive())) return;
    CMatrix previous;
    pRS->GetTransform(storm_render::TransformWorld, previous);
    pRS->SetTransform(storm_render::TransformWorld, CMatrix());
    struct Vertex { CVECTOR position; uint32_t color; };
    std::array<Vertex, 6400> vertices;
    unsigned at = 0;
    CVECTOR camera, angles; float perspective;
    pRS->GetCamera(camera, angles, perspective);
    const auto strip = [&](CVECTOR from, CVECTOR to, CVECTOR offset, uint32_t color)
    {
        if (at + 6 > vertices.size()) return;
        const Vertex a{from - offset, color}, b{from + offset, color};
        const Vertex c{to + offset, color}, d{to - offset, color};
        for (const auto &v : {a,b,c,a,c,d}) vertices[at++] = v;
    };
    for (const auto &edge : phonkLaser.edges)
    {
        const auto a = GetModel()->mtx * edge.a, b = GetModel()->mtx * edge.b;
        auto side = (b - a) ^ (camera - (a + b) * .5f);
        if ((~side) < 1.e-8f) continue;
        const float heat = std::exp(-edge.age * 1.1f);
        const uint32_t color = (uint32_t(230.f * heat) << 24) | 0x00ff0000u |
                              (uint32_t(160.f * heat) << 8) | uint32_t(40.f * heat * heat);
        strip(a, b, !side * (.035f + .045f * heat), color);
    }
    if (phonkLaser.beamAge < laserBeamLife && PhonkActive() && !phonkLaser.rays.empty())
    {
        const auto endpoint = PhonkLaserEndpoint();
        const auto muzzle = GetModel()->mtx * phonkLaser.rays[phonkLaser.rays.size() / 2].muzzle;
        const auto ray = endpoint - muzzle;
        const float length = std::sqrt(~ray);
        const auto end = muzzle + ray * std::clamp(phonkLaser.triggerAge * 16000.f / std::max(.01f, length), 0.f, 1.f);
        auto side = ray ^ (camera - muzzle);
        if ((~side) < 1.e-6f) side = ray ^ (std::abs((!ray).y) < .9f ? CVECTOR(0.f, 1.f, 0.f) : CVECTOR(1.f, 0.f, 0.f));
        if ((~side) > 1.e-6f)
        {
            side = !side;
            const auto other = !((!ray) ^ side);
            const float pulse = .85f + .15f * std::sin(phonkLaser.triggerAge * 95.f);
            const auto alpha = uint32_t(220.f * (1.f - phonkLaser.beamAge / laserBeamLife));
            for (const auto &beam : phonkLaser.rays)
            {
                const auto source = GetModel()->mtx * beam.muzzle;
                auto destination = beam.endpoint;
                if (beam.fragment) storm::ship::debris::Position(beam.fragment, destination);
                else if (beam.target && !beam.worldTarget)
                    if (auto *receiver = static_cast<SHIP *>(core.GetEntityPointer(beam.target)))
                        if (receiver->GetModel()) destination = receiver->GetModel()->mtx * beam.localHit;
                const auto axis = destination - source;
                const float travel = phonkLaser.triggerAge * 16000.f;
                const float waterHit = pSea ? manual_aim::waterContact(source, destination,
                    [&](float x, float z) { return pSea->WaveXZ(x, z); }) : 2.f;
                // Keep the underwater damage ray. Render the air path up to
                // the wave and a contact ring above it instead of burying the
                // entire effect behind the opaque sea depth buffer.
                CVECTOR waterPoint(0.f);
                if (waterHit <= 1.f)
                {
                    waterPoint = source + axis * waterHit;
                    waterPoint.y = pSea->WaveXZ(waterPoint.x, waterPoint.z) + .16f;
                    destination = waterPoint;
                }
                const auto visibleAxis = destination - source;
                destination = source + visibleAxis * std::clamp(travel / std::max(.01f, std::sqrt(~visibleAxis)), 0.f, 1.f);
                strip(source, destination, side * (.32f * pulse), (alpha << 24) | 0x00be53ffu);
                strip(source, destination, other * (.32f * pulse), (alpha << 24) | 0x00be53ffu);
                strip(source, destination, side * .065f, (alpha << 24) | 0x00fff2ffu);
                strip(source, destination, other * .065f, (alpha << 24) | 0x00fff2ffu);
                if (waterHit <= 1.f && travel >= std::sqrt(~(waterPoint - source)))
                {
                    const float radius = .7f + .25f * pulse;
                    for (unsigned n = 0; n < 20; ++n)
                    {
                        const float a = float(n) * .314159265f, b = float(n + 1) * .314159265f;
                        auto from = waterPoint + CVECTOR(std::cos(a), 0.f, std::sin(a)) * radius;
                        auto to = waterPoint + CVECTOR(std::cos(b), 0.f, std::sin(b)) * radius;
                        from.y = pSea->WaveXZ(from.x, from.z) + .16f;
                        to.y = pSea->WaveXZ(to.x, to.z) + .16f;
                        strip(from, to, CVECTOR(std::cos((a + b) * .5f), 0.f, std::sin((a + b) * .5f)) * .075f,
                              (alpha << 24) | 0x00ffa3ffu);
                    }
                }
            }
            if (phonkLaser.contact && length <= phonkLaser.triggerAge * 16000.f)
            {
                const float heat = std::clamp(phonkLaser.burn / laserBurnTime, 0.f, 1.f);
                const auto color = (uint32_t(150.f + 100.f * heat) << 24) | 0x00ffb43bu;
                // A hot contact star grows during the dwell, before the last
                // material bridge parts; deterministic streaks need no emitters.
                for (unsigned n = 0; n < 8; ++n)
                {
                    const float angle = n * .785398163f + phonkLaser.triggerAge * 1.7f;
                    const auto radial = side * std::cos(angle) + other * std::sin(angle);
                    const float extent = (.25f + heat * .8f) * (1.f + .3f * std::sin(phonkLaser.triggerAge * 47.f + n));
                    strip(end - radial * extent, end + radial * extent,
                          (side * -std::sin(angle) + other * std::cos(angle)) * .035f, color);
                }
            }
        }
    }
    if (at) pRS->DrawPrimitiveUP(storm_render::PrimitiveTriangleList,
        storm_render::vertexFormat::xyz | storm_render::vertexFormat::diffuse,
        at / 3, vertices.data(), sizeof(Vertex), "PhonkLaser");
    pRS->SetTransform(storm_render::TransformWorld, previous);
#endif
}

void SHIP::ApplyHullImpact(const CVECTOR &worldPoint, const CVECTOR &outwardNormal,
                           float specificEnergy, int32_t otherCharacterIndex)
{
    // TOUCH owns collision work and HP damage. This hook owns only actual
    // material loss; the same retained geometry/contour/ingress serves both jobs.
    if (!bMounted || PhonkActive() || !GetACharacter() || !GetModel() || !GetModel()->GetNode(0) || !GetModel()->GetNode(0)->geo ||
        !finite(worldPoint) || !finite(outwardNormal) ||
        !std::isfinite(specificEnergy) || specificEnergy <= 0.f) return;
    auto *ship = GetACharacter() ? GetACharacter()->GetAttributeClass("Ship") : nullptr;
    const float hp = ship ? ship->GetAttributeAsFloat("HP", 1.f) : 1.f;
    const float maximum = GetAShip() ? GetAShip()->GetAttributeAsFloat("HP", hp) : hp;
    const float integrity = isDead() ? 0.f : std::clamp(hp / std::max(1.f, maximum), 0.f, 1.f);
    storm::ship::phonk::LaserPlane plane;
    plane.charred = false;
    CVECTOR point;
    GetModel()->mtx.MulToInv(worldPoint, point);
    GetModel()->mtx.MulToInvNorm(outwardNormal, plane.normal);
    if ((~plane.normal) < .5f) return;
    plane.normal = !plane.normal;
    const float threshold = (1.5f + 6.0f * integrity) *
        float(GetHullContactStrength(point.z, plane.normal.z) / 75.0);
    auto *root = GetModel()->GetNode(0);
    GEOS::INFO info{}; root->geo->GetInfo(info);
    const CVECTOR center(info.boxcenter.x, info.boxcenter.y, info.boxcenter.z);
    const CVECTOR seedUp=std::abs(plane.normal.y)<.9f?CVECTOR(0.f,1.f,0.f):CVECTOR(0.f,0.f,1.f);
    const CVECTOR up = !(seedUp-plane.normal*(seedUp|plane.normal));
    const CVECTOR along=!(up^plane.normal);
    storm_ship_laser::Bounds ownBounds{{center.x-info.boxsize.x*.5f,center.y-info.boxsize.y*.5f,center.z-info.boxsize.z*.5f},{center.x+info.boxsize.x*.5f,center.y+info.boxsize.y*.5f,center.z+info.boxsize.z*.5f}};
    root->geo->HullMaterialBounds(ownBounds);
    float normalLow = std::numeric_limits<float>::infinity(), normalHigh = -normalLow;
    float upLow=normalLow,upHigh=normalHigh,alongLow=normalLow,alongHigh=normalHigh;
    for (unsigned corner = 0; corner < 8; ++corner)
    {
        const auto p = root->loc_mtx * CVECTOR(corner&1?ownBounds.hi.x:ownBounds.lo.x,corner&2?ownBounds.hi.y:ownBounds.lo.y,corner&4?ownBounds.hi.z:ownBounds.lo.z);
        normalLow = std::min(normalLow, plane.normal | p);
        normalHigh = std::max(normalHigh, plane.normal | p);
        upLow=std::min(upLow,up|p);upHigh=std::max(upHigh,up|p);alongLow=std::min(alongLow,along|p);alongHigh=std::max(alongHigh,along|p);
    }
    bool contactBand=false, arcadeContact=false;
    if(otherCharacterIndex>=0)for(const auto id:core.GetEntityIds("ship"))if(auto*other=dynamic_cast<SHIP*>(core.GetEntityPointer(id));other&&other!=this&&other->bMounted&&other->GetACharacter()&&int32_t(other->GetACharacter()->GetAttributeAsDword("index",uint32_t(-1)))==otherCharacterIndex){
        arcadeContact=other->GetHullContactHandling().arcade;
        auto*otherModel=other->GetModel();auto*otherRoot=otherModel?otherModel->GetNode(0):nullptr;if(!otherRoot||!otherRoot->geo)break;GEOS::INFO otherInfo{};otherRoot->geo->GetInfo(otherInfo);
        storm_ship_laser::Bounds otherBounds{{otherInfo.boxcenter.x-otherInfo.boxsize.x*.5f,otherInfo.boxcenter.y-otherInfo.boxsize.y*.5f,otherInfo.boxcenter.z-otherInfo.boxsize.z*.5f},{otherInfo.boxcenter.x+otherInfo.boxsize.x*.5f,otherInfo.boxcenter.y+otherInfo.boxsize.y*.5f,otherInfo.boxcenter.z+otherInfo.boxsize.z*.5f}};
        otherRoot->geo->HullMaterialBounds(otherBounds);float loUp=INFINITY,hiUp=-INFINITY,loAlong=INFINITY,hiAlong=-INFINITY;
        for(unsigned corner=0;corner<8;++corner){CVECTOR p;GetModel()->mtx.MulToInv(otherRoot->glob_mtx*CVECTOR(corner&1?otherBounds.hi.x:otherBounds.lo.x,corner&2?otherBounds.hi.y:otherBounds.lo.y,corner&4?otherBounds.hi.z:otherBounds.lo.z),p);
            loUp=std::min(loUp,up|p);hiUp=std::max(hiUp,up|p);loAlong=std::min(loAlong,along|p);hiAlong=std::max(hiAlong,along|p);}
        upLow=std::max(upLow,loUp);upHigh=std::min(upHigh,hiUp);alongLow=std::max(alongLow,loAlong);alongHigh=std::min(alongHigh,hiAlong);contactBand=upHigh-upLow>.001f&&alongHigh-alongLow>.001f;break;
    }
    const float support = normalHigh - normalLow;
    if (!std::isfinite(support) || support <= .01f) return;
    auto &work = phonkLaser.impact;
    const float radius = std::max(.75f, support * .05f);
    if (work.age > 1.f || work.other != otherCharacterIndex ||
        (~(work.point - point)) > radius * radius || (work.normal | plane.normal) < .9f)
        work = {point, plane.normal, 0.f, 0.f, otherCharacterIndex};
    work.age = 0.f;
    work.energy = std::min(1.e6f, work.energy + specificEnergy);
    if (work.energy < threshold) return;
    const float energy = work.energy;
    // A finite ram patch can meet planking above/below an open gunport while
    // its centre ray crosses only air. That ray must not veto the entire impact.
    // Query the real timber throughout the bounded patch; the material kernel
    // spends only the accepted dissipated work, in travel order, not in air.
    // The boosted mode pays for a shallow local dent. Ordinary rams retain
    // their existing through-hull work and contact-band fracture footprint.
    const float depth = arcadeContact ? std::min(support, radius) : support + .025f;
    point += plane.normal * (normalHigh - (plane.normal | point));
    plane.distance = (plane.normal | point) - depth;
    plane.grain = !(up * .82f + !(up ^ plane.normal) * .58f);
    const float timberSpan = std::max(.5f, std::min(info.boxsize.x, info.boxsize.y));
    plane.roughness = std::min(depth * .65f, std::clamp(timberSpan * .11f, .25f, 1.2f));
    plane.spacing = std::clamp(timberSpan * .17f, .55f, 1.6f);
    plane.phase = point.x * .31f + point.y * .17f + point.z * .13f + float(phonkLaser.cuts.size()) * .47f;
    {
        // TOUCH supplies actual contact work at this receiver patch. A finite
        // grain-shaped crush/tear prism consumes that work in the common cells;
        // no synthetic vertical corridor spans untouched hull above/below it.
        const CVECTOR inward = -plane.normal;
        const float radius = std::clamp(.3f + .22f * std::sqrt(std::max(0.f, energy - threshold)),
                                        .3f, std::min(2.f, std::max(.3f, timberSpan * .2f)));
        const auto start=point+plane.normal*.025f;storm_hull_damage::BeamSample sample;
        sample.start={start.x,start.y,start.z};sample.direction={inward.x,inward.y,inward.z};sample.tangent={up.x,up.y,up.z};
        sample.crossSection={{{-.72f*radius,-.42f*radius}},{{-.18f*radius,-radius}},{{.62f*radius,-.7f*radius}},{{1.55f*radius,-.12f*radius}},{{.9f*radius,.5f*radius}},{{.18f*radius,radius}},{{-.62f*radius,.7f*radius}},{{-1.1f*radius,.12f*radius}}};
        sample.radius=1.56f*radius;sample.depth=.025f+depth;sample.backDepth=.025f;
        sample.specificWork=energy;sample.contactStrength=float(GetHullContactStrength(point.z,plane.normal.z));
        if(contactBand && !arcadeContact){
            // The material kernel spends work inside the actual contact patch.
            // Shrinking it again by an asymptotic HP fraction leaves uncut
            // deck/keel strips even when the ram has enough work to pass through.
            const float u0=upLow-(up|point),u1=upHigh-(up|point),v0=alongLow-(along|point),v1=alongHigh-(along|point);
            if(u1-u0>.001f&&v1-v0>.001f){const float du=(u1-u0)*.12f,dv=(v1-v0)*.12f;
                sample.crossSection={{{u0+du,v0}},{{u1-du,v0}},{{u1,v0+dv}},{{u1,v1-dv}},{{u1-du,v1}},{{u0+du,v1}},{{u0,v1-dv}},{{u0,v0+dv}}};
                sample.radius=storm_hull_damage::MinBeamRadius;for(const auto&p:sample.crossSection)sample.radius=std::max(sample.radius,std::hypot(p[0],p[1]));}}
        plane.beams.push_back(std::move(sample));
        plane.roughness = 0.f;
    }
    const auto impulse = !outwardNormal * (std::sqrt(2.f * energy) * .18f);
    if (!ApplyPhonkLaserCut(plane, false, otherCharacterIndex, nullptr, false, impulse, radius)) return;
    work.energy = 0.f;
}

#include "ship_contact_material_impl.hpp"
