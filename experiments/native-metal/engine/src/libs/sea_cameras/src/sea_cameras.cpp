#include "shared/perf_capture.hpp"
#include "phonk_spectator_camera.hpp"
#include "sea_cameras.h"
#include "shared/sea_observer_listener.hpp"
#include "sea_map_transition.hpp"
#include "world_map_ship_visual.hpp"
#include "world_map_resources.hpp"
#include "deck_camera.h"
#include "free_camera.h"
#include "ship_camera.h"
#include "shared/sea_ai/script_defines.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>

// Keep sea entity knowledge in its existing native module, outside the renderer.
bool storm_map_player::seaBounds(CVECTOR &size, float &yaw, CVECTOR &position)
{
    for (auto id : core.GetEntityIds("ship"))
    {
        auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(id));
        if (!ship || !ship->GetACharacter() || !ship->GetACharacter()->GetAttributeAsDword("MainCharacter")) continue;
        size = ship->GetRealBoxsize();
        yaw = ship->GetAng().y;
        position = ship->GetPos();
        return size.x > 0 && size.y > 0 && size.z > 0 && std::isfinite(~size);
    }
    return false;
}

// Reuse the native main-ship owner; copied visuals outlive sea teardown.
namespace
{
struct WarmVisualFailure
{
    entid_t source = 0;
    int characterIndex = -1;
    uint64_t signature = 0;
    std::string model;
};
WarmVisualFailure warmVisualFailure;
entid_t warmedVisualSource = 0;
}

static VAI_OBJBASE *mainVisualShip()
{
    for (auto id : core.GetEntityIds("ship"))
    {
        auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(id));
        if (ship && ship->GetACharacter() && ship->GetACharacter()->GetAttributeAsDword("MainCharacter")) return ship;
    }
    return nullptr;
}
bool storm_map_player::seaVisualBounds(CVECTOR &size, CVECTOR &center)
{
    auto *ship = mainVisualShip();
    return ship && liveVisualBounds(ship->GetModel(), size, center);
}
bool storm_map_player::prepareSeaVisual(const char *modelName)
{
    auto *ship = mainVisualShip();
    return ship && preparePlayerVisual(seaPlayerVisual(), ship->GetModel(), ship->GetACharacter(), modelName);
}
void storm_map_player::pollSeaVisual()
{
    auto &visual = seaPlayerVisual();
    if (visual) visual->pollHullRebuild();
}
void storm_map_player::discardSeaVisual()
{
    discardPlayerVisual();
    warmVisualFailure = {};
    warmedVisualSource = 0;
    storm_map_resources::RearmPlayerVisual();
}

bool storm_map_player::warmSeaVisual()
{
    auto *ship = mainVisualShip();
    if (!ship || !ship->GetModel()) return false;
    // Scripts own the current hull/model identity. This event only projects
    // metadata; it starts no map, weather, calendar or encounter simulation.
    auto *data = core.Event("WorldMap_PlayerShipVisual");
    auto *attributes = data ? data->GetAClass() : nullptr;
    auto *descriptor = attributes ? attributes->GetAttributeClass("playerShipVisual") : nullptr;
    const char *name = descriptor ? descriptor->GetAttribute("model") : nullptr;
    if (!name) return false;
    const auto source = ship->GetModel()->GetId();
    const int characterIndex = int(descriptor->GetAttributeAsDword("characterIndex", -1));
    const auto signature = visualSignature(ship->GetACharacter());
    auto &visual = seaPlayerVisual();
    if (warmedVisualSource == source && visual && visual->alive() && visual->modelName == name &&
        visual->characterIndex == characterIndex && visual->stateSignature == signature) return true;
    // A failed checkpoint/model is not new work on the next Execute. Retry
    // only for changed visual state, a new sea model, or explicit disposal.
    if (warmVisualFailure.source == source && warmVisualFailure.characterIndex == characterIndex &&
        warmVisualFailure.model == name && warmVisualFailure.signature == signature) return false;
    if (preparePlayerVisual(visual, ship->GetModel(), ship->GetACharacter(), name))
    {
        warmVisualFailure = {};
        warmedVisualSource = source;
        return true;
    }
    warmVisualFailure = {source, characterIndex, signature, name};
    return false;
}

CREATE_CLASS(SeaMapTransition)

CREATE_CLASS(SEA_CAMERAS)

CREATE_CLASS(FREE_CAMERA)

CREATE_CLASS(SHIP_CAMERA)

CREATE_CLASS(DECK_CAMERA)

SEA_CAMERAS::SEA_CAMERAS()
{
    bActive = true;
    //    ShowCursor(false);
}

SEA_CAMERAS::~SEA_CAMERAS()
{
    storm::sea_observer_listener::clear();
    ClearMissileControl();
    RestoreDartView();
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (extendedSeaFar && render) {
        float nearClip, farClip;
        render->GetNearFarPlane(nearClip, farClip);
        if (farClip == sailingFar) render->SetNearFarPlane(nearClip, shippedFar);
    }
#endif
    //    ShowCursor(true);
}

bool SEA_CAMERAS::Init()
{
    storm_map_resources::Ensure();
    render = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
#ifdef STORM_METAL_RENDERER_CONSUMERS
    if (render) {
        float nearClip, farClip;
        render->GetNearFarPlane(nearClip, farClip);
        if (farClip == shippedFar) {
            render->SetNearFarPlane(nearClip, sailingFar);
            extendedSeaFar = true;
        }
    }
#endif
    // Restore before gameplay/cameras execute; cut once before any sea drawing.
    // Normal camera mode, input, walking and aim-zoom state keep their owners.
    core.AddToLayer(SEA_EXECUTE, GetId(), 0);
    core.AddToLayer(SEA_REALIZE, GetId(), 0);
    dartPauseRevision = core.GetScenePauseRevision();
    return true;
}

void SEA_CAMERAS::RestoreDartView()
{
    if (dartViewApplied && render)
    {
        CVECTOR position, angles;
        float perspective;
        render->GetCamera(position, angles, perspective);
        // A menu/scene may have taken the renderer since our last sea frame.
        if (~(position - dartPosition) < .0001f && std::abs(perspective - dartPerspective) < .00001f)
            render->SetCamera(returnPosition, returnAngles, returnPerspective, returnMagnification);
    }
    dartViewApplied = false;
}

void SEA_CAMERAS::CancelDartView()
{
    RestoreDartView();
    dartViewPending = dartViewActive = false;
    dartStarted = dartLastHit = {};
}

void SEA_CAMERAS::ProcessStage(Stage stage, uint32_t)
{
    if (stage == Stage::execute) RestoreDartView();
    if (stage == Stage::realize) RealizeDartView();
}

void SEA_CAMERAS::RealizeDartView()
{
    // The comparison orbit is frame-locked. The continuous passage is
    // locked to the script clock, independent of rendering throughput.
    static const bool orbit = std::getenv("STORM_SEA_BENCH_FLIGHT") != nullptr;
    if ((orbit || storm::perf::passage) && render) {
        auto *ship = mainVisualShip();
        if (ship) {
            if (benchmarkFlightFrame == 0) benchmarkFlightAnchor = ship->GetPos();
            const uint32_t frame = benchmarkFlightFrame++;
            const float t = float(frame % 900u) / 900.f;
            const float voyage = std::clamp(storm::perf::seaTimeMs * .001f, 0.f, 30.f);
            const float angle = storm::perf::passage ? -.9f + .29f * voyage : t * 6.2831853f;
            const float arc = .5f - .5f * std::cos(angle);
            float radius = 190.f + 90.f * arc;
            float height = 12.f + 120.f * arc;
            float targetHeight = 25.f + 35.f * arc;
            auto ease=[&](float lo,float hi){
                float x=std::clamp((voyage-lo)/(hi-lo),0.f,1.f);
                return x*x*(3.f-2.f*x);
            };
            if (storm::perf::passage) {
                // One continuous crane from coastal relief through the waterline
                // to a deck pass, then pull out over the fight.
                float high=1.f-ease(.5f,6.f), wide=ease(13.f,19.f)-.65f*ease(23.f,29.f);
                radius=42.f+810.f*high+154.f*wide;
                height=11.f+460.f*high+90.f*wide;
                targetHeight=8.f+42.f*high+10.f*wide;
            }
            const auto anchor = storm::perf::passage ? ship->GetPos() : benchmarkFlightAnchor;
            CVECTOR position = anchor + CVECTOR(radius * std::sin(angle), height, radius * std::cos(angle));
            CVECTOR focus = anchor + CVECTOR(0.f, targetHeight, 0.f);
            if (storm::perf::passage) {
                auto *water = static_cast<SEA_BASE *>(core.GetEntityPointer(core.GetEntityId("sea")));
                if (water && voyage < 10.f) {
                    const float wave = water->WaveXZ(position.x, position.z);
                    const float d = std::clamp(std::abs(voyage-7.5f)/2.5f,0.f,1.f);
                    const float dive = 1.f-d*d*(3.f-2.f*d);
                    position.y = std::lerp(std::max(position.y, wave + 6.f), wave - 7.f, dive);
                    focus.y = std::lerp(focus.y, wave + 1.f, dive);
                }
                // Put the funnel and the action in front of the lens instead
                // of orbiting the empty wake behind the player's stern.
                const float yaw=ship->GetAng().y;
                const CVECTOR forward(std::sin(yaw),0.f,std::cos(yaw));
                const float follow=ease(10.7f,14.4f)*(1.f-ease(23.3f,27.8f));
                const float sweep=(voyage-18.f)*.14f;
                const float high=ease(15.f,21.f);
                const float cx=-105.f-60.f*high, cz=96.f*std::sin(sweep);
                const float bearing=yaw+std::atan2(cz,cx);
                // Unwrap around the previous turn, not the moving orbit.
                // A principal-angle crossing during a blend otherwise snaps by pi.
                const float delta=bearing-angle;
                if (follow==0.f) benchmarkTurn = std::remainder(delta,6.2831853f);
                else benchmarkTurn += std::remainder(delta-benchmarkTurn,6.2831853f);
                const float theta=angle+benchmarkTurn*follow;
                const float arm=radius+(std::hypot(cx,cz)-radius)*follow;
                position.x=anchor.x+arm*std::sin(theta);
                position.z=anchor.z+arm*std::cos(theta);
                position.y+=(anchor.y+29.f+46.f*high-position.y)*follow;
                const auto lead=anchor+forward*(118.f+60.f*high)+CVECTOR(0.f,38.f-15.f*high,0.f);
                focus+=(lead-focus)*follow;
                // Establish the broadside, not just the FX in front of the bow.
                // Hold the selected formation across smoke and sinking ships.
                if (voyage >= 15.8f && !benchmarkFleetReady) {
                    float closest = 1200.f*1200.f;
                    for (auto id : core.GetEntityIds("ship")) {
                        auto *other = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(id));
                        if (!other || other==ship) continue;
                        CVECTOR offset = other->GetPos()-anchor;
                        offset.y = 0.f;
                        const float distance2 = ~offset;
                        if (distance2 > 30.f*30.f && distance2 < closest) {
                            benchmarkFleet = offset;
                            benchmarkFleetReady = true;
                            closest = distance2;
                        }
                    }
                    if (benchmarkFleetReady)
                        std::fprintf(stderr,"[TourBroadside] range=%.1f\n",std::sqrt(closest));
                }
                if (benchmarkFleetReady) {
                    const float blend = ease(16.f,18.8f)*(1.f-ease(20.f,23.f));
                    const CVECTOR mid = anchor+benchmarkFleet*.5f;
                    const float scale = .95f+ease(16.5f,21.f)*.45f;
                    CVECTOR side(benchmarkFleet.z,0.f,-benchmarkFleet.x);
                    if ((side|forward)>0.f) side = -side;
                    position += (mid+side*scale+CVECTOR(0.f,88.f,0.f)-position)*blend;
                    focus += (mid+CVECTOR(0.f,12.f,0.f)-focus)*blend;
                }
                if (water && follow>0.f)
                    position.y=std::max(position.y,water->WaveXZ(position.x,position.z)+7.f);
                // Keep the distant coastline and sky in frame on the climb.
                focus.y+=220.f*(1.f-ease(1.f,5.f));
            }
            if (frame == 0 || frame == 450 || (storm::perf::passage && frame%300==0)) {
                unsigned ships=0;
                for (auto id : core.GetEntityIds("ship")) if (core.GetEntityPointer(id)) ++ships;
                std::fprintf(stderr, "[TourFleet] frame=%u ships=%u\n",frame,ships);
            }
            if (frame == 0 || frame == 450) fprintf(stderr, "[SeaBenchFlight] frame=%u camera=(%.2f,%.2f,%.2f) focus=(%.2f,%.2f,%.2f)\n", frame, position.x, position.y, position.z, focus.x, focus.y, focus.z);
            render->GetCamera(returnPosition, returnAngles, returnPerspective);
            returnMagnification = render->GetCameraMagnification();
            render->SetCamera(position, focus, CVECTOR(0.f, 1.f, 0.f));
            CVECTOR renderedAngles;
            render->GetCamera(dartPosition, renderedAngles, dartPerspective);
            storm::sea_observer_listener::publish(dartPosition, renderedAngles, core.GetScenePauseRevision());
            dartViewApplied = true;
            return;
        }
    }
    if (RealizeMissileView()) return;
    storm::sea_observer_listener::clear();
    // Prevent remote impact camera from disconnecting player perspective to horizon
    CancelDartView();
    return;
    RestoreDartView();
    if (!render || !AttributesPointer) return;
    const auto pauseRevision = core.GetScenePauseRevision();
    const auto cancel = AttributesPointer->GetAttributeAsDword("DartViewCancel", 0);
    const auto source = core.GetEntityId("AIBalls");
    auto *balls = core.GetEntityPointer(source);
    auto *view = balls && balls->AttributesPointer ? balls->AttributesPointer->GetAttributeClass("DartView") : nullptr;
    auto *player = mainVisualShip();
    const auto playerId = player ? player->GetId() : 0;
    const bool interrupted = pauseRevision != dartPauseRevision || cancel != dartCancel ||
                             source != dartSource || playerId != dartPlayer;
    dartPauseRevision = pauseRevision;
    dartCancel = cancel;
    dartSource = source;
    dartPlayer = playerId;
    const auto sequence = view ? view->GetAttributeAsDword("sequence", 0) : 0;
    const bool enabled = AttributesPointer->GetAttributeAsDword("DartViewEnabled", 0) != 0;
    COMMON_CAMERA *current = nullptr;
    for (auto *camera : CamerasArray) if (camera->isOn()) current = camera;
    const bool telescope = current && current->AttributesPointer &&
                           current->AttributesPointer->GetAttributeAsDword("TelescopeActive", 0) != 0;
    if (interrupted || !enabled || !view || !player ||
        !current || !current->isActive() || telescope ||
        core.GetTimeScale() <= 0.f || core.IsLayerFrozen(SEA_EXECUTE) ||
        !core.Controls || core.Controls->IsControlLocked("DartImpactCamera"))
    {
        CancelDartView();
        dartSequence = sequence;
        return;
    }
    auto *hp = player->GetACharacter()->FindAClass(player->GetACharacter(), "Ship.HP");
    if (!hp || hp->GetAttributeAsFloat() <= 0.f)
    {
        CancelDartView();
        dartSequence = sequence;
        return;
    }
    const auto inFlight = view->GetAttributeAsDword("inFlight", 0);
    const auto hits = view->GetAttributeAsDword("hits", 0);
    if (sequence != dartSequence)
    {
        CancelDartView();
        dartSequence = sequence;
        dartHits = hits;
        dartViewPending = inFlight > 0;
        dartStarted = std::chrono::steady_clock::now();
    }
    if (!dartViewPending && !dartViewActive) return;

    CVECTOR target(view->GetAttributeAsFloat("targetX"), view->GetAttributeAsFloat("targetY"),
                   view->GetAttributeAsFloat("targetZ"));
    float distance = 80.f, height = 14.f;
    const int targetIndex = int(view->GetAttributeAsDword("target", uint32_t(-1)));
    if (targetIndex >= 0)
    {
        VAI_OBJBASE *targetShip = nullptr;
        for (auto id : core.GetEntityIds("ship"))
        {
            auto *ship = static_cast<VAI_OBJBASE *>(core.GetEntityPointer(id));
            if (ship && ship->GetACharacter() &&
                int(ship->GetACharacter()->GetAttributeAsDword("index", uint32_t(-1))) == targetIndex)
            {
                targetShip = ship;
                break;
            }
        }
        auto *targetHP = targetShip ? targetShip->GetACharacter()->FindAClass(targetShip->GetACharacter(), "Ship.HP") : nullptr;
        if (targetShip == player)
        {
            CancelDartView();
            return;
        }
        // Keep watching the impact after a lethal hit. A removed receiver
        // leaves the serialized launch aim point; it does not cancel the shot.
        if (targetShip && targetHP)
        {
            const auto box = targetShip->GetRealBoxsize();
            target = targetShip->GetPos();
            target.y += std::min(12.f, box.y * .2f);
            distance = std::max(65.f, std::max(box.x, box.z) * 1.25f);
            height = std::max(14.f, box.y * .45f);
        }
    }
    const CVECTOR projectile(view->GetAttributeAsFloat("x"), view->GetAttributeAsFloat("y"), view->GetAttributeAsFloat("z"));
    CVECTOR incoming(view->GetAttributeAsFloat("dx"), 0.f, view->GetAttributeAsFloat("dz"));
    if (!std::isfinite(~target) || !std::isfinite(~projectile) || !std::isfinite(~incoming) || ~incoming < .001f)
    {
        CancelDartView();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const float slowMotion = std::min(1.f, core.GetTimeScale());
    const auto seconds = [now, slowMotion](auto time) { return std::chrono::duration<float>(now - time).count()*slowMotion; };
    if (seconds(dartStarted) >= 10.f) { CancelDartView(); return; }
    const bool dartViewStarting = dartViewPending;
    if (dartViewPending)
    {
        if (!inFlight) { CancelDartView(); return; }
        // Observe a real approaching projectile; never predict or replay a hit.
        if (~(target - projectile) > 300.f * 300.f) return;
        dartDirection = !incoming;
        dartViewActive = true;
        dartViewPending = false;
    }
    if (hits != dartHits)
    {
        dartHits = hits;
        dartLastHit = now;
    }
    if (!inFlight && (dartLastHit == std::chrono::steady_clock::time_point{} || seconds(dartLastHit) >= .9f))
    {
        CancelDartView();
        return;
    }
    float renderedPerspective;
    render->GetCamera(returnPosition, returnAngles, renderedPerspective);
    returnPerspective = current->GetPerspective();
    returnMagnification = render->GetCameraMagnification();
    CVECTOR inputAngles;
    float inputDistance;
    if (!current->GetOrbitInput(inputAngles, inputDistance) || !std::isfinite(~inputAngles) ||
        !std::isfinite(inputDistance) || inputDistance <= 0.f)
    {
        CancelDartView();
        return;
    }
    if (dartViewStarting)
    {
        dartInputAngles = inputAngles;
        dartInputDistance = inputDistance;
    }
    // Reuse the normal camera's processed input, including sensitivity,
    // inversion, inertia and limits, without borrowing its moving hull pose.
    const float azimuth = atan2f(dartDirection.x, dartDirection.z) + inputAngles.y - dartInputAngles.y;
    const float elevation = std::clamp(atan2f(height, distance) + inputAngles.x - dartInputAngles.x, .05f, 1.5f);
    const float radius = hypotf(distance, height) * inputDistance / dartInputDistance;
    const CVECTOR position = target + radius * CVECTOR(-sinf(azimuth) * cosf(elevation), sinf(elevation),
                                                      -cosf(azimuth) * cosf(elevation));
    render->SetCamera(position, target, CVECTOR(0.f, 1.f, 0.f));
    render->SetPerspective(.9f, -1.f, returnMagnification);
    CVECTOR renderedAngles;
    render->GetCamera(dartPosition, renderedAngles, dartPerspective);
    dartViewApplied = true;
}

void SEA_CAMERAS::ClearMissileControl()
{
    if (missileControlView) {
        spectatorDolly.chosen = spectatorDolly.displayed = std::clamp(std::log(missileZoom), -1.25f, 1.25f);
        missileControlView = false;
    }
    missileManual = false;
    missileFireReleased = false;
    missileFireWasHeld = false;
    missileReleaseWasHeld = false;
    missileMouseCaptured = false;
    spectatorOwnsZoomKeys = false;
    spectatorKeyDirection = 0;
    missileViewSequence = 0;
    missileLastFlight = {};
    missileInputCamera = nullptr;
    auto *sea = core.GetEntityPointer(core.GetEntityId("sea"));
    auto *phonk = sea && sea->AttributesPointer ? sea->AttributesPointer->GetAttributeClass("Phonk") : nullptr;
    auto *view = phonk ? phonk->GetAttributeClass("MissileView") : nullptr;
    auto *control = view ? view->GetAttributeClass("Control") : nullptr;
    if (control) {
        control->SetAttributeUseDword("aimHeld", 0);
        control->SetAttributeUseDword("release", 0);
        control->SetAttributeUseDword("manual", 0);
        control->SetAttributeUseDword("active", 0);
    }
}

struct SEA_CAMERAS::MissileViewContext
{
    Entity *sea = nullptr;
    ATTRIBUTES *phonk = nullptr;
    ATTRIBUTES *view = nullptr;
    COMMON_CAMERA *current = nullptr;
    uint32_t viewMode = 0;
    uint32_t sequence = 0;
    CVECTOR projectile{0.f};
    CVECTOR target{0.f};
    bool flight = false;
    bool cluster = false;
    bool timedOut = false;
    bool pausedOrOverlay = false;
    std::chrono::steady_clock::time_point now{};
};

bool SEA_CAMERAS::QueryMissileView(MissileViewContext &ctx) const
{
    if (!render || !AttributesPointer || !core.Controls)
        return false;
    ctx.sea = core.GetEntityPointer(core.GetEntityId("sea"));
    ctx.phonk = ctx.sea && ctx.sea->AttributesPointer ? ctx.sea->AttributesPointer->GetAttributeClass("Phonk") : nullptr;
    ctx.viewMode = ctx.phonk ? ctx.phonk->GetAttributeAsDword("MissileViewEnabled", 0) : 0u;
    ctx.view = ctx.phonk ? ctx.phonk->GetAttributeClass("MissileView") : nullptr;
    auto *player = mainVisualShip();
    ctx.current = nullptr;
    for (auto *camera : CamerasArray)
        if (camera && camera->isOn()) ctx.current = camera;
    if (!ctx.phonk || !ctx.phonk->GetAttributeAsDword("Active", 0) || !ctx.viewMode ||
        !ctx.view || !ctx.view->GetAttributeAsDword("active", 0) || !player || !ctx.current)
        return false;
    auto *character = player->GetACharacter();
    auto *hp = character ? character->FindAClass(character, "Ship.HP") : nullptr;
    if (!hp || hp->GetAttributeAsFloat() <= 0.f) return false;
    ctx.projectile = CVECTOR(ctx.view->GetAttributeAsFloat("x"), ctx.view->GetAttributeAsFloat("y"), ctx.view->GetAttributeAsFloat("z"));
    ctx.target = CVECTOR(ctx.view->GetAttributeAsFloat("targetX"), ctx.view->GetAttributeAsFloat("targetY"), ctx.view->GetAttributeAsFloat("targetZ"));
    ctx.sequence = ctx.view->GetAttributeAsDword("sequence", 0);
    if (!std::isfinite(~ctx.projectile) || !std::isfinite(~ctx.target) || !ctx.sequence) return false;
    ctx.flight = ctx.view->GetAttributeAsDword("flight", 0) != 0;
    ctx.cluster = ctx.view->GetAttributeAsDword("cluster", 0) != 0;
    ctx.now = std::chrono::steady_clock::now();
    ctx.pausedOrOverlay = core.GetTimeScale() <= 0.f || core.IsLayerFrozen(SEA_EXECUTE) ||
                          core.Controls->IsControlLocked("DartImpactCamera") ||
                          !ctx.current->isActive() ||
                          ctx.phonk->GetAttributeAsDword("MissileSettings", 0) != 0;
    if (missileExpiredSequence == ctx.sequence) {
        return false;
    }
    if (!ctx.pausedOrOverlay && !ctx.flight && ctx.sequence == missileViewSequence &&
        missileLastFlight != std::chrono::steady_clock::time_point{} &&
        std::chrono::duration<float>(ctx.now - missileLastFlight).count() >= 1.5f) {
        ctx.timedOut = true;
        return false;
    }
    return true;
}

bool SEA_CAMERAS::IsMissileViewActive() const
{
    MissileViewContext ctx{};
    return QueryMissileView(ctx) && !ctx.pausedOrOverlay;
}

bool SEA_CAMERAS::RealizeMissileView()
{
    RestoreDartView();
    MissileViewContext ctx{};
    if (!QueryMissileView(ctx)) {
        if (ctx.timedOut) missileExpiredSequence = ctx.sequence;
        else if (!ctx.viewMode && missileViewSequence) missileExpiredSequence = missileViewSequence;
        ClearMissileControl();
        return false;
    }
    if (ctx.flight || ctx.pausedOrOverlay) {
        if (ctx.flight || missileLastFlight != std::chrono::steady_clock::time_point{})
            missileLastFlight = ctx.now;
        if (ctx.flight && missileExpiredSequence != ctx.sequence) missileExpiredSequence = 0;
    }
    auto *const sea = ctx.sea;
    auto *const phonk = ctx.phonk;
    const uint32_t viewMode = ctx.viewMode;
    auto *const view = ctx.view;
    auto *const current = ctx.current;
    const CVECTOR projectile = ctx.projectile;
    const CVECTOR target = ctx.target;
    const auto sequence = ctx.sequence;
    const bool flight = ctx.flight;
    const bool cluster = ctx.cluster;
    const bool paused = ctx.pausedOrOverlay;
    const auto now = ctx.now;
    const bool fireHeld = !paused && core.Controls->GetAsyncKeyState(VK_LBUTTON) < 0;
    const bool releaseHeld = !paused && core.Controls->GetAsyncKeyState(VK_RBUTTON) < 0;
    CONTROL_STATE zoomIn{}, zoomOut{};
    if (!paused) {
        core.Controls->GetControlState("ShipCamera_Forward", zoomIn);
        core.Controls->GetControlState("ShipCamera_Backward", zoomOut);
        if (dynamic_cast<const DECK_CAMERA *>(current)) {
            core.Controls->GetControlState("Phonk_FollowZoomIn", zoomIn);
            core.Controls->GetControlState("Phonk_FollowZoomOut", zoomOut);
        }
    }
    if (sequence != missileViewSequence) {
        if (auto *control = view->GetAttributeClass("Control")) control->SetAttributeUseDword("release", 0);
        missileManual = false;
        missileFireReleased = !fireHeld;
        missileFireWasHeld = fireHeld;
        missileReleaseWasHeld = releaseHeld;
        missileMouseCaptured = false;
        missileViewSequence = sequence;
        missileLastFlight = ctx.flight ? now : std::chrono::steady_clock::time_point{};
        const auto direction = target - projectile;
        if ((~direction) > 1.e-4f)
            missileOrbitOffset = CVECTOR(.48f, std::atan2(direction.x, direction.z), 0.f);
        else
            missileOrbitOffset.x = .48f;
        spectatorDolly.beginView();
        missileZoom = std::clamp(std::exp(spectatorDolly.displayed), .25f, 8.f);
        missileControlView = false;
        spectatorKeyDirection = 0;
        missileSmoothFocus = projectile;
        missileSmoothRadius = viewMode == 1 ? (cluster ? 70.f : 35.f) : (viewMode == 2 ? (cluster ? 1200.f : 600.f) : (cluster ? 500.f : 220.f));
        missileClusterSeen = cluster;
        missileSmoothTime = now;
    } else if (!paused) {
        CONTROL_STATE input{};
        core.Controls->GetControlState("FreeCamera_Turn_H", input);
        missileOrbitOffset.y = std::remainder(missileOrbitOffset.y + .0015f * input.fValue, 6.2831853f);
        core.Controls->GetControlState("FreeCamera_Turn_V", input);
        missileOrbitOffset.x = std::clamp(missileOrbitOffset.x + .0015f * input.fValue, -1.50f, 1.50f);
    }
    auto *control = view->VerifyAttributeClass("Control");
    // The flight integrator rebases age while manually steered. Once acquired,
    // keep steering available across menus and the N paper map until the tracked shot changes or ends.
    const bool steeringReady = !paused && flight && !cluster &&
        (missileManual || view->GetAttributeAsFloat("flightAge", 0.f) >= .5f);
    if (!fireHeld) {
        if (!paused) missileFireReleased = true;
        missileMouseCaptured = false;
    }
    const bool firePressed = !paused && fireHeld && !missileFireWasHeld;
    missileFireWasHeld = fireHeld;
    const bool releasePressed = !paused && releaseHeld && !missileReleaseWasHeld;
    missileReleaseWasHeld = releaseHeld;
    const bool mouseAvailable = steeringReady && missileFireReleased &&
        !phonk->GetAttributeAsDword("MissileSettings", 0) && !core.Controls->IsControlLocked("Ship_Fire");
    const bool mouseCapture = mouseAvailable && firePressed;
    missileMouseCaptured = !paused && (missileMouseCaptured || mouseCapture);
    const bool aimHeld = mouseAvailable && missileMouseCaptured && fireHeld;
    // W/S pitch, A/D yaw. Any steering latches manual mode for this shot; opening menus or N-map preserves it.
    if (flight && !cluster) {
        const auto held = [](int key) { return core.Controls->GetAsyncKeyState(key) < 0; };
        const int yaw = steeringReady ? int(held('D')) - int(held('A')) : 0;
        const int pitch = steeringReady ? int(held('S')) - int(held('W')) : 0;
        missileManual = missileManual || mouseCapture || yaw != 0 || pitch != 0;
        control->SetAttributeUseDword("sequence", sequence);
        control->SetAttributeUseFloat("yaw", float(yaw));
        control->SetAttributeUseFloat("pitch", float(pitch));
        control->SetAttributeUseDword("manual", missileManual);
        control->SetAttributeUseDword("active", 1);
    } else {
        control->SetAttributeUseDword("active", 0);
        if (!flight) missileManual = false;
        control->SetAttributeUseDword("manual", 0);
    }
    control->SetAttributeUseDword("aimHeld", aimHeld || mouseCapture);
    if (steeringReady && missileManual && releasePressed &&
        !phonk->GetAttributeAsDword("MissileSettings", 0) && !core.Controls->IsControlLocked("Ship_Fire"))
        control->SetAttributeUseDword("release", 1);
    missileClusterSeen = missileClusterSeen || cluster;
    const bool controlView = aimHeld || mouseCapture;
    const auto zoomControlSteps = [](const CONTROL_STATE &state) {
        return storm::spectator_camera::zoomSteps(state.state == CST_ACTIVATED, state.state == CST_ACTIVE, state.fValue);
    };
    if (!missileControlView && controlView) {
        missileZoom = std::clamp(std::exp(spectatorDolly.displayed), .25f, 8.f);
        missileControlView = true;
    } else if (missileControlView && !controlView) {
        spectatorDolly.chosen = spectatorDolly.displayed = std::clamp(std::log(missileZoom), -1.25f, 1.25f);
        missileControlView = false;
    }
    if (controlView && !paused) {
        const float wheel = zoomControlSteps(zoomOut) - zoomControlSteps(zoomIn);
        if (wheel != 0.f) {
            missileZoom = std::clamp(missileZoom * std::exp(storm::spectator_camera::logWheelStep * wheel), .25f, 8.f);
        }
    }
    spectatorOwnsZoomKeys = !controlView && !paused;
    if (controlView || paused) spectatorKeyDirection = 0;
    // While the group is visible, the producer publishes its rendered centre.
    // Looking immediately at the future impact caused a spectator snap on split.
    CVECTOR focus = flight ? projectile : target;
    const float azimuth = missileOrbitOffset.y;
    const float elevation = missileOrbitOffset.x;
    float baseRadius = cluster ? 500.f : 220.f;
    float targetPerspective = .9f;
    if (viewMode == 1) {
        baseRadius = cluster ? 85.f : 45.f;
    } else if (viewMode == 2) {
        baseRadius = cluster ? 1200.f : 600.f;
        targetPerspective = .25f;
    }
    // Keep close-framing modes close on single/conventional contacts; preserve automatic
    // wide overview shots for overview modes and genuine cluster/nuclear area footprints.
    const float impactRadius = view->GetAttributeAsFloat("impactRadius", 0.f);
    const float wideThreshold = viewMode == 1 ? 320.f : 140.f;
    const bool wideImpact = std::isfinite(impactRadius) && impactRadius > wideThreshold && (!flight || cluster);
    if (wideImpact) {
        const float wideScale = viewMode == 1 ? 1.15f : 1.9f;
        const float wideCap = viewMode == 1 ? 950.f : 2200.f;
        baseRadius = std::clamp(impactRadius * wideScale, viewMode == 1 ? 180.f : 260.f, wideCap);
    }
    const float spectatorDt = paused ? 0.f : std::clamp(std::chrono::duration<float>(now - missileSmoothTime).count(), 0.f, .1f);
    if (!controlView && (!flight || missileClusterSeen || wideImpact)) {
        const float blend = paused ? 0.f : storm::spectator_camera::clusterFollowBlend(spectatorDt, flight && missileClusterSeen);
        missileSmoothFocus = missileSmoothFocus + (focus - missileSmoothFocus) * blend;
        missileSmoothRadius += (baseRadius - missileSmoothRadius) * blend;
        focus = missileSmoothFocus;
        baseRadius = missileSmoothRadius;
    } else {
        // Preserve the exact unsmoothed manual control ray while keeping smooth handoff state live.
        missileSmoothFocus = focus;
        missileSmoothRadius = baseRadius;
    }
    missileSmoothTime = now;
    float radius = std::clamp(baseRadius * missileZoom, 45.f, 3000.f);
    float pitch = elevation;
    if (!controlView) {
        // Spectator framing is display-only. Never feed a dolly or overview pose back to the control ray.
        const float spectatorWheel = paused ? 0.f : (zoomControlSteps(zoomOut) - zoomControlSteps(zoomIn));
        const float keyDelta = paused ? 0.f : storm::spectator_camera::keyboardLogDelta(
            core.Controls->GetAsyncKeyState('Z') < 0, core.Controls->GetAsyncKeyState('X') < 0,
            spectatorDt, spectatorKeyDirection);
        if (!paused) spectatorDolly.advance(keyDelta, spectatorWheel, spectatorDt);
        const float neutralRadius = (viewMode == 1 && !flight && !wideImpact) ? std::max(baseRadius, 65.f) : baseRadius;
        radius = storm::spectator_camera::orbitRadius(neutralRadius, spectatorDolly.displayed, 0.f, 6000.f);
        pitch = viewMode == 2 ? std::clamp(elevation + .62f, -1.50f, 1.50f) : elevation;
        targetPerspective = .9f;
    }
    CVECTOR position = focus + radius * CVECTOR(-std::sin(azimuth)*std::cos(pitch), std::sin(pitch),
                                                -std::cos(azimuth)*std::cos(pitch));
    if (auto *water = static_cast<SEA_BASE *>(sea))
        position.y = std::max(position.y, water->WaveXZ(position.x, position.z) + 2.f);
    const CVECTOR aim = !(focus - position);
    CVECTOR renderPosition = position;
    CVECTOR renderFocus = focus;
    CVECTOR steerAim = aim;
    if (!cluster && (controlView || missileManual || !flight)) {
        // Lift chase camera slightly above the missile tail so the body doesn't obscure the crosshair,
        // and keep that vertical offset continuous into post-contact framing.
        CVECTOR camRight = aim ^ CVECTOR(0.f, 1.f, 0.f);
        if ((~camRight) > 1e-4f) {
            camRight = !camRight;
            const CVECTOR camUp = !(camRight ^ aim);
            const float chaseLift = std::clamp(radius * .075f, 2.2f, 9.5f);
            renderPosition += camUp * chaseLift;
            renderFocus += camUp * chaseLift;
            if (flight && (controlView || missileManual)) {
                const CVECTOR convergePoint = renderPosition + aim * 450.f;
                const CVECTOR toCenter = convergePoint - focus;
                if ((~toCenter) > 1.f) steerAim = !toCenter;
            }
        }
    }
    if (controlView && !paused) {
        // Steer the missile straight into the screen-center crosshair convergence point.
        control->SetAttributeUseFloat("aimX", steerAim.x);
        control->SetAttributeUseFloat("aimY", steerAim.y);
        control->SetAttributeUseFloat("aimZ", steerAim.z);
    }
    float ignoredPerspective;
    render->GetCamera(returnPosition, returnAngles, ignoredPerspective);
    returnPerspective = current->GetPerspective();
    returnMagnification = render->GetCameraMagnification();
    render->SetCamera(renderPosition, renderFocus, CVECTOR(0.f, 1.f, 0.f));
    render->SetPerspective(targetPerspective, -1.f, 1.f);
    CVECTOR renderedAngles;
    render->GetCamera(dartPosition, renderedAngles, dartPerspective);
    storm::sea_observer_listener::publish(dartPosition, renderedAngles, core.GetScenePauseRevision());
    dartViewApplied = true;
    return true;
}

bool storm_sea_cameras::FollowActive()
{
    const auto *owner = static_cast<SEA_CAMERAS *>(core.GetEntityPointer(core.GetEntityId("SEA_CAMERAS")));
    return owner && owner->IsMissileViewActive();
}

bool storm_sea_cameras::FollowOwnsZoomKeys()
{
    return FollowActive();
}

bool storm_sea_cameras::ReferencesCharacter(int index)
{
    const auto *owner = static_cast<SEA_CAMERAS *>(core.GetEntityPointer(core.GetEntityId("SEA_CAMERAS")));
    if (index < 0 || !owner) return false;
    for (const auto *camera : owner->CamerasArray)
        if (camera && camera->ReferencesCharacter(index)) return true;
    return false;
}

bool storm_dart_view::ReferencesCharacter(int index)
{
    auto *camera = static_cast<SEA_CAMERAS *>(core.GetEntityPointer(core.GetEntityId("SEA_CAMERAS")));
    if (index < 0 || !camera || !camera->AttributesPointer ||
        camera->AttributesPointer->GetAttributeAsDword("DartViewEnabled", 0) == 0 ||
        camera->AttributesPointer->GetAttributeAsDword("DartViewCancel", 0) != camera->dartCancel ||
        core.GetScenePauseRevision() != camera->dartPauseRevision || core.IsLayerFrozen(SEA_EXECUTE)) return false;
    const auto source = core.GetEntityId("AIBalls");
    auto *balls = core.GetEntityPointer(source);
    auto *view = balls && balls->AttributesPointer ? balls->AttributesPointer->GetAttributeClass("DartView") : nullptr;
    if (source != camera->dartSource || !view || int(view->GetAttributeAsDword("target", uint32_t(-1))) != index) return false;
    const auto sequence = view->GetAttributeAsDword("sequence", 0);
    const auto inFlight = view->GetAttributeAsDword("inFlight", 0);
    // A launch can precede the first Realize in this frame. It already borrows
    // its accepted target; a cancelled/expired sequence must never reacquire it.
    if (sequence != camera->dartSequence) return inFlight > 0;
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<float>(now - camera->dartStarted).count() >= 10.f) return false;
    if (camera->dartViewPending) return inFlight > 0;
    if (!camera->dartViewActive) return false;
    return inFlight > 0 || view->GetAttributeAsDword("hits", 0) != camera->dartHits ||
           (camera->dartLastHit != std::chrono::steady_clock::time_point{} &&
            std::chrono::duration<float>(now - camera->dartLastHit).count() < .9f);
}

void SEA_CAMERAS::ProcessMessage(uint32_t iMsg, uint32_t wParam, uint32_t lParam)
{
    /*    //GUARD(SEA_CAMERAS::ProcessMessage(uint32_t,uint32_t,uint32_t))
      switch(iMsg)
      {
        case WM_ACTIVATE:
        {
          WORD wActive = LOWORD(wParam);
          bActive = (wActive == WA_CLICKACTIVE || wActive == WA_ACTIVE);
          for (uint32_t i=0;i<CamerasArray.size();i++) CamerasArray[i]->SetActive(bActive);
        }
        break;
      }
      //UNGUARD*/
}

uint64_t SEA_CAMERAS::ProcessMessage(MESSAGE &message)
{
    uint32_t i;
    switch (message.Long())
    {
    case AI_CAMERAS_ADD_CAMERA: {
        const auto eidCamera = message.EntityID();
        auto *pCamera = static_cast<COMMON_CAMERA *>(core.GetEntityPointer(eidCamera));
        // if (CamerasArray.Find(pCamera) == INVALID_ARRAY_INDEX) CamerasArray.Add(pCamera);
        const auto it = std::find(CamerasArray.begin(), CamerasArray.end(), pCamera);
        if (it == CamerasArray.end())
            CamerasArray.push_back(pCamera);
        pCamera->SetOn(false);
        pCamera->SetActive(bActive);
    }
    break;
    case AI_CAMERAS_SET_CAMERA: {
        CancelDartView();
        const auto eidCamera = message.EntityID();
        auto *const pACharacter = message.AttributePointer();
        auto *pCamera = static_cast<COMMON_CAMERA *>(core.GetEntityPointer(eidCamera));
        // if (CamerasArray.Find(pCamera) == INVALID_ARRAY_INDEX) CamerasArray.Add(pCamera);
        const auto it = std::find(CamerasArray.begin(), CamerasArray.end(), pCamera);
        if (it == CamerasArray.end())
            CamerasArray.push_back(pCamera);
        for (i = 0; i < CamerasArray.size(); i++)
            CamerasArray[i]->SetOn(false);
        pCamera->SetOn(true);
        pCamera->SetActive(bActive);
        pCamera->SetCharacter(pACharacter);
    }
    break;
    case AI_MESSAGE_SEASAVE: {
        CancelDartView();
        auto *pSL = (CSaveLoad *)message.Pointer();
        for (i = 0; i < CamerasArray.size(); i++)
            CamerasArray[i]->Save(pSL);
    }
    break;
    case AI_MESSAGE_SEALOAD: {
        CancelDartView();
        dartSequence = 0;
        auto *pSL = (CSaveLoad *)message.Pointer();
        for (i = 0; i < CamerasArray.size(); i++)
            CamerasArray[i]->Load(pSL);
    }
    break;
    }
    return 0;
}
