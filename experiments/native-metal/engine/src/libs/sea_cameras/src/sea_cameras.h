#pragma once

#include "common_camera.h"
#include "dart_view_borrower.h"
#include "camera_borrower.h"
#include "phonk_spectator_camera.hpp"

#include <vector>
#include <chrono>

class VDX9RENDER;

class SEA_CAMERAS : public Entity
{
    friend bool storm_dart_view::ReferencesCharacter(int index);
    friend bool storm_sea_cameras::ReferencesCharacter(int index);
    friend bool storm_sea_cameras::FollowOwnsZoomKeys();
    friend bool storm_sea_cameras::FollowActive();
    std::vector<COMMON_CAMERA *> CamerasArray;
    bool bActive;
    VDX9RENDER *render = nullptr;
#ifdef STORM_METAL_RENDERER_CONSUMERS
    // Ordinary sailing owns its view depth. Restore the renderer's previous
    // policy for shore/map scenes; retain explicit non-shipped clip settings.
    static constexpr float shippedFar = 32000.f, sailingFar = 40000.f;
    bool extendedSeaFar = false;
#endif
    bool dartViewPending = false, dartViewActive = false, dartViewApplied = false;
    uint32_t dartSequence = 0, dartHits = 0, dartCancel = 0;
    uint64_t dartPauseRevision = 0;
    entid_t dartSource = 0, dartPlayer = 0;
    CVECTOR returnPosition, returnAngles, dartDirection, dartPosition;
    uint32_t benchmarkFlightFrame = 0;
    CVECTOR benchmarkFlightAnchor = CVECTOR(0.f), benchmarkFleet = CVECTOR(0.f);
    float benchmarkTurn = 0.f;
    bool benchmarkFleetReady = false;
    CVECTOR dartInputAngles;
    float dartInputDistance = 1.f;
    float returnPerspective = 1.f, returnMagnification = 1.f;
    float dartPerspective = 1.f;
    uint32_t missileViewSequence = 0;
    uint32_t missileExpiredSequence = 0;
    std::chrono::steady_clock::time_point missileLastFlight{};
    bool missileManual = false;
    bool missileFireReleased = false;
    bool missileFireWasHeld = false;
    bool missileReleaseWasHeld = false;
    bool missileMouseCaptured = false;
    CVECTOR missileInputAngles;
    float missileInputDistance = 1.f;
    COMMON_CAMERA *missileInputCamera = nullptr;
    CVECTOR missileOrbitOffset = CVECTOR(0.f);
    float missileZoom = 1.f;
    storm::spectator_camera::Dolly spectatorDolly;
    int spectatorKeyDirection = 0;
    bool spectatorOwnsZoomKeys = false;
    bool missileControlView = false;
    CVECTOR missileSmoothFocus = CVECTOR(0.f);
    float missileSmoothRadius = 220.f;
    bool missileClusterSeen = false;
    std::chrono::steady_clock::time_point missileSmoothTime{};
    std::chrono::steady_clock::time_point dartStarted{}, dartLastHit{};

    struct MissileViewContext;
    bool QueryMissileView(MissileViewContext &ctx) const;
    bool IsMissileViewActive() const;
    void RestoreDartView();
    void CancelDartView();
    void ClearMissileControl();
    void RealizeDartView();
    bool RealizeMissileView();

  public:
    SEA_CAMERAS();
    ~SEA_CAMERAS() override;

    void ProcessMessage(uint32_t iMsg, uint32_t wParam, uint32_t lParam);
    uint64_t ProcessMessage(MESSAGE &message) override;

    bool Init() override;

    void ProcessStage(Stage stage, uint32_t delta) override;
};
