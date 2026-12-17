#pragma once

#include "core.h"
#include "dx9render.h"
#include "entity.h"
#include "shared/layers.h"
#include "world_map_player_model.hpp"
#include "logging.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

// One owner for the outgoing camera and GPU-only handoff. The map loader owns
// readiness; elapsed time never exposes an incomplete destination.
class SeaMapTransition final : public Entity
{
    VDX9RENDER *rs = nullptr;
    storm_render::Texture *frame = nullptr;
    float flightTime = 0, landingTime = 0;
    uint64_t pauseRevision = 0;
    CVECTOR origin{}, angles{}, focus{}, look{}, offset{};
    float perspective = 1.285f;
    float targetArea = 0, targetDistance = 0, shipYaw = 0, baseShipYaw = 0, mapYaw = 0, mapPitch = 1.0f;
    float mapWorldYaw = 0, mapDistance = 0;
    static constexpr float flightDuration = 1.25f, tiltDuration = .40f, revealDuration = .30f;
    CVECTOR miniatureSize{}, miniatureCenter{}, visualSize{}, visualCenter{};
    bool mapLocked = false;
    bool captured = false, committed = false, ready = false;
    bool reverse = false, seaOnly = false;
    inline static SeaMapTransition *active = nullptr;
    using Clock = std::chrono::steady_clock;
    Clock::time_point started = Clock::now(), previousExecute = started;
    const char *phase = "flight";
    double largestGapMs = 0;

    static storm::logging::logger_ptr log()
    {
        static const auto logger = [] {
            try { return storm::logging::getOrCreateLogger("sea-map-transition"); }
            catch (...) { return storm::logging::logger_ptr{}; }
        }();
        return logger;
    }

    void tracePhase(const char *next)
    {
        if (seaOnly) return;
        phase = next;
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        if (const auto logger = log())
        {
            logger->info("{} phase={} elapsed_ms={:.3f} max_frame_gap_ms={:.3f}",
                         reverse ? "map-to-sea" : "sea-to-map", phase, elapsed, largestGapMs);
            if (std::strcmp(next, "done") == 0) logger->flush();
        }
    }

    static float ease(float t)
    {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }
    bool matchShip()
    {
        CVECTOR size, position;
        if (!storm_map_player::seaBounds(size, shipYaw, position)) return false;
        if (mapLocked) mapYaw = mapWorldYaw - shipYaw;
        targetArea = storm_map_player::area(miniatureSize, miniatureCenter, mapYaw, mapPitch,
                                            storm_map_player::perspective, mapDistance);
        targetDistance = storm_map_player::distance(visualSize, visualCenter, mapYaw, mapPitch,
                                                    storm_map_player::perspective, targetArea);
        return std::isfinite(targetDistance) && targetDistance > 0;
    }
    bool measureShip()
    {
        // Read the complete hull/mast/cloth bounds once, never during flight.
        if (!storm_map_player::seaVisualBounds(visualSize, visualCenter)) return false;
        const float scale = storm_map_player::miniatureScale(visualSize);
        if (!(scale > 0) || !std::isfinite(scale)) return false;
        miniatureSize = visualSize * scale;
        miniatureCenter = visualCenter * scale;
        return matchShip();
    }
    void camera(float time)
    {
        // Follow live translation throughout ascent/descent, including Phonk
        // and moving waves. The old fade used to tear down the sea immediately.
        CVECTOR size, shipPosition;
        float yawNow;
        if (storm_map_player::seaBounds(size, yawNow, shipPosition))
        {
            look += shipPosition - focus;
            focus = shipPosition;
            shipYaw = yawNow;
            if (mapLocked) matchShip();
        }
        // Establish the overhead view first; then change only vertical range.
        // Quintic easing and logarithmic distance keep both ends continuous.
        const float step = ease((time - tiltDuration) / (flightDuration - tiltDuration));
        const float distance = std::max(1.0f, std::sqrt(~offset));
        const float range = distance * std::pow(targetDistance / distance, step);
        const float tilt = ease(time / tiltDuration);
        const float fromYaw = std::atan2(-offset.x, -offset.z) + std::remainder(shipYaw - baseShipYaw, 6.283185307f);
        const float deltaYaw = std::remainder(shipYaw + mapYaw - fromYaw, 6.283185307f);
        const float yaw = fromYaw + deltaYaw * tilt;
        const float pitch = std::asin(std::clamp(offset.y / distance, -1.0f, 1.0f)) * (1 - tilt) + mapPitch * tilt;
        const CVECTOR position = focus + CVECTOR(-std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                                 -std::cos(yaw) * std::cos(pitch)) * range;
        const CVECTOR target = look + (focus - look) * tilt;
        rs->SetCamera(position, target, CVECTOR(0.0f, 1.0f, 0.0f));
        rs->SetPerspective(perspective + (storm_map_player::perspective - perspective) * step);
    }
    bool capture()
    {
        storm_render::Surface *source = nullptr, *destination = nullptr;
        storm_render::SurfaceDesc desc{};
        bool ok = storm_render::succeeded(rs->GetRenderTarget(&source)) && source &&
                  storm_render::succeeded(source->GetDesc(&desc)) &&
                  storm_render::succeeded(rs->CreateTexture(desc.Width, desc.Height, 1,
                      storm_render::usage::renderTarget, desc.Format, storm_render::MemoryClass::Default, &frame)) &&
                  storm_render::succeeded(frame->GetSurfaceLevel(0, &destination)) &&
                  storm_render::succeeded(rs->StretchRect(source, nullptr, destination, nullptr, storm_render::TextureFilterNone));
        if (destination) destination->Release();
        if (source) source->Release();
        if (!ok && frame) { frame->Release(); frame = nullptr; }
        return ok;
    }
    void quad(uint32_t color, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1,
              const char *technique = "Fader")
    {
        storm_render::Viewport viewport{};
        rs->GetViewport(&viewport);
        struct Vertex { float x, y, z, rhw; uint32_t color; float u, v; };
        const float w = static_cast<float>(viewport.Width), h = static_cast<float>(viewport.Height);
        const Vertex vertices[] = {
            {-.5f, -.5f, .5f, 1, color, u0, v0}, {w, -.5f, .5f, 1, color, u1, v0},
            {-.5f, h, .5f, 1, color, u0, v1}, {-.5f, h, .5f, 1, color, u0, v1},
            {w, -.5f, .5f, 1, color, u1, v0}, {w, h, .5f, 1, color, u1, v1}};
        rs->DrawPrimitiveUP(storm_render::PrimitiveTriangleList, storm_render::vertexFormat::xyzwTransformed | storm_render::vertexFormat::diffuse | storm_render::vertexFormat::tex1,
                            2, vertices, sizeof(Vertex), technique);
    }
    void realize()
    {
        if (seaOnly)
        {
            if (!captured)
            {
                // Retain the ordinary sea view before any scene teardown.
                rs->GetCamera(origin, angles, perspective);
                CVECTOR size;
                float yaw;
                storm_map_player::seaBounds(size, yaw, focus);
                if (!capture())
                {
                    core.Trace("SeaMapTransition: sea frame unavailable; region handoff cancelled");
                    core.PostEvent("Sea_DirectSailAbort", 0, nullptr);
                    core.EraseEntity(GetId());
                    return;
                }
                captured = true;
            }
            if (committed && !ready && AttributesPointer->GetAttributeAsDword("scenePrepared"))
            {
                // The same physical view follows the ship into the new local
                // origin. Retained orbit/deck cameras own subsequent motion.
                CVECTOR destination(AttributesPointer->GetAttributeAsFloat("x"),
                                    AttributesPointer->GetAttributeAsFloat("y"),
                                    AttributesPointer->GetAttributeAsFloat("z"));
                CVECTOR boundSize, boundPos;
                float boundYaw = 0.0f;
                if (storm_map_player::seaBounds(boundSize, boundYaw, boundPos))
                    destination = boundPos;
                CVECTOR viewOffset = origin - focus;
                if (!std::isfinite(~viewOffset) || ~viewOffset > 1200.0f * 1200.0f)
                {
                    const float span = std::max(boundSize.x, boundSize.z);
                    const float chaseDist = std::clamp(span * 1.45f, 42.0f, 160.0f);
                    const float chaseHeight = std::clamp(boundSize.y * 0.72f, 16.0f, 64.0f);
                    viewOffset = CVECTOR(-std::sin(boundYaw) * chaseDist, chaseHeight, -std::cos(boundYaw) * chaseDist);
                    angles = CVECTOR(0.30f, boundYaw, 0.0f);
                }
                rs->SetCamera(destination + viewOffset, angles, perspective);
                ready = true;
                landingTime = 0;
            }
            drawOverlay();
            return;
        }
        const float time = flightTime;
        if (!captured && time >= (reverse ? tiltDuration : flightDuration))
        {
            // Capture the rendered apex before deleting sea entities.
            // No readback, synchronization or screenshot.
            if (!capture()) core.Trace("SeaMapTransition: GPU frame capture failed");
            captured = true;
            tracePhase("captured");
            if (!reverse && !storm_map_player::prepareSeaVisual(AttributesPointer->GetAttribute("shipModel")))
                core.Trace("SeaMapTransition: live player miniature unavailable");
        }
        if (reverse && committed && !ready && AttributesPointer->GetAttributeAsDword("scenePrepared"))
        {
            // Called after SEA_REALIZE: this is the first complete destination
            // frame, not merely SeaLogin's completion or a timer.
            rs->GetCamera(origin, angles, perspective);
            focus = CVECTOR(AttributesPointer->GetAttributeAsFloat("x"),
                            AttributesPointer->GetAttributeAsFloat("y"),
                            AttributesPointer->GetAttributeAsFloat("z"));
            CVECTOR liveSize, liveFocus;
            float liveYaw = 0.0f;
            if (storm_map_player::seaBounds(liveSize, liveYaw, liveFocus))
            {
                focus = liveFocus;
                shipYaw = liveYaw;
            }
            if (!measureShip()) core.Trace("SeaMapTransition: destination ship bounds unavailable");
            baseShipYaw = shipYaw;
            offset = origin - focus;
            if (!std::isfinite(~offset) || ~offset > 1200.0f * 1200.0f)
            {
                const float span = std::max(visualSize.x, visualSize.z);
                const float chaseDist = std::clamp(span * 1.45f, 42.0f, 160.0f);
                const float chaseHeight = std::clamp(visualSize.y * 0.72f, 16.0f, 64.0f);
                offset = CVECTOR(-std::sin(shipYaw) * chaseDist, chaseHeight, -std::cos(shipYaw) * chaseDist);
                origin = focus + offset;
                angles = CVECTOR(0.30f, shipYaw, 0.0f);
                rs->SetCamera(origin, angles, perspective);
            }
            const float distance = std::max(20.0f, std::sqrt(~offset));
            look = origin + CVECTOR(std::sin(angles.y) * std::cos(angles.x), -std::sin(angles.x),
                                    std::cos(angles.y) * std::cos(angles.x)) * distance;
            ready = true;
            landingTime = 0;
            tracePhase("scene-ready");
        }
        drawOverlay();
    }
    void drawOverlay()
    {
        const float landing = ready ? landingTime : 0;
        const float reveal = ready ? ease(landing / revealDuration) : 0;
        if (committed && frame)
        {
            rs->SetTexture(0, frame);
            // Continue the outgoing scale impulse while preparation advances.
            quad((static_cast<uint32_t>((1 - reveal) * 255) << 24) | 0x00ffffff,
                 0, 0, 1, 1);
        }
        if (ready && (seaOnly ? reveal >= 1 : reverse ? landing >= flightDuration : reveal >= 1))
        {
            tracePhase("done");
            core.PostEvent("Sea_MapTransitionDone", 0, nullptr);
            core.EraseEntity(GetId());
        }
    }
public:
    uint32_t AttributeChanged(ATTRIBUTES *attribute) override
    {
        if (active == this && !seaOnly && attribute && std::strcmp(attribute->GetThisName(), "trace") == 0)
            if (const auto logger = log())
                logger->info("{} step={} elapsed_ms={:.3f}", reverse ? "map-to-sea" : "sea-to-map",
                             attribute->GetValue(), std::chrono::duration<double, std::milli>(Clock::now() - started).count());
        return 0;
    }
    static void TraceDuration(const char *phase, double milliseconds)
    {
        if (Active())
            if (const auto logger = log()) logger->info("{} cpu_ms={:.3f}", phase, milliseconds);
    }
    static float MapViewPitch(float destination)
    {
        if (!active || active->reverse) return destination;
        const float blend = active->ready ? ease(active->landingTime / revealDuration) : 0;
        return storm_map_player::overheadPitch + (destination - storm_map_player::overheadPitch) * blend;
    }
    static bool Loading() { return active && active->captured && !active->ready; }
    static void DrawProgress() { if (active) active->drawOverlay(); }
    static bool OverrideMapCamera()
    {
        if (!active || !active->reverse || active->committed) return false;
        // Tilt the map to the same overhead axis before starting descent.
        CVECTOR view = active->angles;
        view.x += (storm_map_player::overheadPitch - view.x) * ease(active->flightTime / tiltDuration);
        const float range = active->origin.y / std::sin(view.x);
        const CVECTOR cameraPosition = active->focus +
            CVECTOR(-std::sin(view.y) * std::cos(view.x), std::sin(view.x),
                    -std::cos(view.y) * std::cos(view.x)) * range;
        active->rs->SetCamera(cameraPosition, view, active->perspective);
        return true;
    }
    static bool Active() { return active != nullptr; }
    ~SeaMapTransition() override
    {
        if (active == this) active = nullptr;
        if (frame) frame->Release();
        storm_map_player::discardSeaVisual();
    }
    bool Init() override
    {
        rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
        if (!rs || !AttributesPointer || active) return false;
        seaOnly = AttributesPointer->GetAttributeAsDword("seaOnly") != 0;
        reverse = AttributesPointer->GetAttributeAsDword("reverse") != 0;
        mapPitch = storm_map_player::overheadPitch;
        rs->GetCamera(origin, angles, perspective);
        focus = CVECTOR(AttributesPointer->GetAttributeAsFloat("x"),
                        AttributesPointer->GetAttributeAsFloat("y"),
                        AttributesPointer->GetAttributeAsFloat("z"));
        pauseRevision = core.GetScenePauseRevision();
        if (seaOnly)
        {
            active = this;
            core.SetLayerType(FADER_EXECUTE, layer_type_t::execute);
            core.SetLayerType(FADER_REALIZE, layer_type_t::realize);
            core.AddToLayer(FADER_EXECUTE, GetId(), 65535);
            core.AddToLayer(FADER_REALIZE, GetId(), 65535);
            return true;
        }
        mapYaw = AttributesPointer->GetAttributeAsFloat("mapYaw");
        if (!storm_map_player::bounds(miniatureSize, miniatureCenter)) return false;
        const float mapHeight = std::clamp(AttributesPointer->GetAttributeAsFloat("mapHeight", storm_map_player::minHeight),
                                          storm_map_player::minHeight, storm_map_player::maxHeight);
        mapLocked = reverse || AttributesPointer->GetAttributeAsDword("mapRotLock");
        if (reverse)
        {
            shipYaw = AttributesPointer->GetAttributeAsFloat("shipHeading");
            mapWorldYaw = angles.y;
            mapYaw = mapWorldYaw - shipYaw;
        }
        mapDistance = (reverse ? origin.y : mapHeight) / std::sin(mapPitch);
        targetArea = storm_map_player::area(miniatureSize, miniatureCenter, mapYaw, mapPitch,
                                            storm_map_player::perspective, mapDistance);
        if (!(targetArea > 0) || !std::isfinite(targetArea)) return false;
        if (!reverse && !measureShip()) return false;
        baseShipYaw = shipYaw;
        focus = CVECTOR(AttributesPointer->GetAttributeAsFloat("x"),
                        AttributesPointer->GetAttributeAsFloat("y"),
                        AttributesPointer->GetAttributeAsFloat("z"));
        offset = origin - focus;
        const float distance = std::max(20.0f, std::sqrt(~offset));
        look = origin + CVECTOR(std::sin(angles.y) * std::cos(angles.x), -std::sin(angles.x),
                                std::cos(angles.y) * std::cos(angles.x)) * distance;
        pauseRevision = core.GetScenePauseRevision();
        active = this;
        tracePhase("flight");
        core.SetLayerType(FADER_EXECUTE, layer_type_t::execute);
        core.SetLayerType(FADER_REALIZE, layer_type_t::realize);
        core.AddToLayer(FADER_EXECUTE, GetId(), 65535);
        core.AddToLayer(FADER_REALIZE, GetId(), 65535);
        return true;
    }
    void ProcessStage(Stage stage, uint32_t) override
    {
        if (stage == Stage::execute)
        {
            const auto revision = core.GetScenePauseRevision();
            if (!seaOnly)
            {
                const auto now = Clock::now();
                const double gap = std::chrono::duration<double, std::milli>(now - previousExecute).count();
                previousExecute = now;
                if (revision == pauseRevision && core.GetTimeScale() > 0 && gap >= 50 && gap > largestGapMs)
                {
                    largestGapMs = gap;
                    tracePhase(phase);
                }
            }
            if (revision == pauseRevision && core.GetTimeScale() > 0)
            {
                const float delta = core.GetRDeltaTime() * .001f;
                flightTime += delta;
                if (ready) landingTime += delta;
            }
            pauseRevision = revision;
            if (!seaOnly && !committed && !reverse) camera(flightTime);
            else if (reverse && ready)
                camera(std::max(0.0f, flightDuration - landingTime));
            if (captured && !committed)
            {
                committed = true;
                tracePhase("commit");
                core.PostEvent(reverse ? "Wdm_SeaTransitionCommit" : "Sea_MapTransitionCommit", 0, nullptr);
            }
            if (!seaOnly && committed && !ready && AttributesPointer->GetAttributeAsDword("mapReady"))
            {
                ready = true;
                landingTime = 0;
                tracePhase("map-ready");
            }
        }
        else if (stage == Stage::realize) realize();
    }
};
