// Fast unit guard for NuclearMissile state transitions and Oreshnik Stage-2 anchor invariants.
// Run: c++ -std=c++20 -O2 -Iexperiments/native-metal/engine/src/libs/ship/src \
//        -Iexperiments/native-metal/engine/src/libs/math/include \
//        -Iexperiments/native-metal/engine/src/libs/core/include \
//        -Ithird_party/apogee/include \
//        experiments/native-metal/phonk_ordnance_state_probe.cpp -o /tmp/phonk_state_probe && /tmp/phonk_state_probe
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>

using entid_t = uint64_t;
#include "phonk_ordnance.hpp"
#include "ship_hull_cleave_policy.hpp"
#include "ship_hull_damage_bridge.hpp"

int main()
{
    using namespace storm::ship::phonk;

    // 1. Coasting invariant: even if manualFlight was left set alongside coasting,
    //    ballistic coasting MUST apply gravity and air drag (never an infinite weightless ray).
    {
        NuclearMissile m{};
        m.type = missile::Type::Shtorm;
        m.active = true;
        m.coasting = true;
        m.manualFlight = true; // deliberate stale flag regression test
        m.continueVelocity = true;
        m.launch = CVECTOR(0.f, 2.f, 0.f);
        m.initialVelocity = CVECTOR(0.f, 18.f, 520.f);
        m.manualVelocity = m.initialVelocity;
        m.duration = 18.f;
        m.target = m.launch + m.initialVelocity * m.duration;

        const CVECTOR p0 = nuclearPosition(m, 0.f);
        const CVECTOR p5 = nuclearPosition(m, 5.f);
        const CVECTOR p12 = nuclearPosition(m, 12.f);
        const CVECTOR v0 = nuclearVelocity(m, 0.f);
        const CVECTOR v5 = nuclearVelocity(m, 5.f);
        // Must arc downward under gravity and lose horizontal speed to drag.
        assert(p12.y < p0.y);
        assert(v5.y < v0.y - 20.f);
        assert(v5.z < v0.z * .75f);
        assert(p5.z < m.initialVelocity.z * 5.f);
    }

    // 2. Water plunge invariant: hydrodynamic drag rapidly decelerates the submerged body.
    {
        NuclearMissile m{};
        m.type = missile::Type::Zircon;
        m.active = true;
        m.waterPlunging = true;
        m.manualFlight = true; // stale flag must not bypass water drag
        m.launch = CVECTOR(0.f, 0.f, 0.f);
        m.initialVelocity = CVECTOR(0.f, -120.f, 400.f);
        m.manualVelocity = m.initialVelocity;
        m.duration = 0.25f;

        const CVECTOR vStart = nuclearVelocity(m, 0.f);
        const CVECTOR vEnd = nuclearVelocity(m, 0.25f);
        assert(std::sqrt(~vEnd) < std::sqrt(~vStart) * 0.45f);
    }

    // 3. Damage semantics separation: waterDentHits and damageHits are distinct fields
    //    so cold-water ricochets never trigger fire charring or combat breach embers.
    {
        NuclearMissile m{};
        m.waterDentHits = 2u;
        assert(m.damageHits == 0u);
    }

    // 4. Oreshnik Stage-2 geometry lies strictly ahead of z = 0 (+4.2 .. +15.0).
    {
        const float nozzleZ = missile::oreshnikStage2NozzleZ();
        const float noseZ = missile::noseTip(missile::Type::Oreshnik);
        assert(nozzleZ > 3.5f && noseZ > nozzleZ + 6.f);
    }

    // 5. Hull cleavage single-source policy:
    //    - Conventional 20-50% HP hit on a healthy ship MUST NOT split it in half.
    //    - Catastrophic overkill (>=135% maxHP) or crippled (<=22% HP) + heavy blow splits once.
    //    - Nuclear distant edge must not split; close/direct ground-zero splits; point-blank overkill multi-splits.
    {
        using storm::ship::evaluateHullCleavage;
        // Healthy 4000 HP ship taking 25% or 50% conventional damage must stay intact.
        assert(!evaluateHullCleavage(1000.f, 4000.f, 4000.f, false, 0.f).shouldCleave);
        assert(!evaluateHullCleavage(2000.f, 4000.f, 4000.f, false, 0.f).shouldCleave);
        // Catastrophic overkill on a small 800 HP ship (>135% max HP) cleaves once, not multiSplit.
        const auto overkill = evaluateHullCleavage(1200.f, 800.f, 800.f, false, 0.f);
        assert(overkill.shouldCleave && !overkill.multiSplit);
        // Already crippled ship (<=22% HP left) taking a heavy conventional hit cleaves.
        assert(evaluateHullCleavage(1800.f, 4000.f, 2000.f, false, 0.f).shouldCleave);
        // Nuclear outer blast edge (directStrength 0.25) on healthy ship does not cleave.
        assert(!evaluateHullCleavage(1000.f, 4000.f, 4000.f, false, 0.25f).shouldCleave);
        // Nuclear close/direct hit (directStrength 0.72) cleaves cleanly.
        const auto nukeDirect = evaluateHullCleavage(4000.f, 4000.f, 4000.f, false, 0.72f);
        assert(nukeDirect.shouldCleave && !nukeDirect.multiSplit);
        // Point-blank nuclear overkill triggers multiSplit.
        const auto nukePointBlank = evaluateHullCleavage(8000.f, 4000.f, 4000.f, false, 0.92f);
        assert(nukePointBlank.shouldCleave && nukePointBlank.multiSplit);
    }

    // 6. Player manual flight parabolic gravity droop & substep invariance:
    //    - A player-controlled manual missile must experience downward parabolic droop
    //      even without WASD pitch input, and 20x 0.05s substeps must match 1x 1.0s step.
    //    - AI Patriot air-intercept (playerManualFlight == false) keeps zero droop.
    {
        NuclearMissile single{};
        single.type = missile::Type::Oreshnik;
        single.active = true;
        single.manualFlight = true;
        single.playerManualFlight = true;
        single.launch = CVECTOR(0.f, 400.f, 0.f);
        single.manualVelocity = CVECTOR(0.f, 0.f, 2000.f);
        single.duration = 10.f;
        single.target = single.launch + single.manualVelocity * single.duration;

        const CVECTOR p1s = nuclearPosition(single, 1.0f);
        const CVECTOR v1s = nuclearVelocity(single, 1.0f);
        assert(p1s.y < 400.f - 2.5f);
        assert(v1s.y < -5.0f);

        NuclearMissile stepped = single;
        for (int i = 0; i < 20; ++i) {
            const float dt = 0.05f;
            const CVECTOR before = nuclearPosition(stepped, stepped.age);
            const CVECTOR initVel = nuclearVelocity(stepped, stepped.age);
            const float spd = std::sqrt(~initVel);
            stepped.manualVelocity = steerManualMissileInertial(
                stepped.type, initVel, spd, false, CVECTOR(0.f), 0.f, 0.f,
                stepped.manualYawVel, stepped.manualPitchVel, dt);
            stepped.launch = before;
            stepped.duration -= dt;
            stepped.age = dt;
        }
        const CVECTOR pStepped = nuclearPosition(stepped, stepped.age);
        assert(std::abs(pStepped.y - p1s.y) < 0.15f);

        NuclearMissile patriotAi = single;
        patriotAi.type = missile::Type::Patriot;
        patriotAi.playerManualFlight = false;
        assert(std::abs(nuclearPosition(patriotAi, 1.0f).y - 400.f) < 1e-4f);
    }

    // 7. 2nd-order WASD rotational inertia & physical maxG caps across all 7 missile types:
    //    - Holding 'D' smoothly ramps yawVel up from 0 (no instant corner kink on frame 1).
    //    - Releasing 'D' carries angular momentum and decays exponentially toward 0.
    //    - All 7 missile types enforce positive finite manualTurnMaxG caps.
    {
        for (const auto t : {missile::Type::Kalibr, missile::Type::Kinzhal, missile::Type::Zircon,
                             missile::Type::Shtorm, missile::Type::Oreshnik,
                             missile::Type::Pantsir, missile::Type::Patriot}) {
            assert(manualTurnMaxG(t) >= 20.f && manualTurnMaxG(t) <= 100.f);
        }

        CVECTOR vel(0.f, 0.f, 900.f);
        float yawVel = 0.f, pitchVel = 0.f;
        const float dt = 0.05f;
        vel = steerManualMissileInertial(missile::Type::Shtorm, vel, 900.f, false, CVECTOR(0.f),
                                         1.f, 0.f, yawVel, pitchVel, dt);
        const float firstStepYawVel = yawVel;
        assert(firstStepYawVel > 0.02f && firstStepYawVel < 0.30f);
        for (int i = 0; i < 12; ++i) {
            vel = steerManualMissileInertial(missile::Type::Shtorm, vel, 900.f, false, CVECTOR(0.f),
                                             1.f, 0.f, yawVel, pitchVel, dt);
        }
        const float heldYawVel = yawVel;
        assert(heldYawVel > firstStepYawVel * 1.8f);
        const float yawAtRelease = std::atan2(vel.x, vel.z);

        for (int i = 0; i < 8; ++i) {
            vel = steerManualMissileInertial(missile::Type::Shtorm, vel, 900.f, false, CVECTOR(0.f),
                                             0.f, 0.f, yawVel, pitchVel, dt);
        }
        const float yawAfterCoast = std::atan2(vel.x, vel.z);
        assert(yawAfterCoast > yawAtRelease + 0.02f);
        assert(yawVel > 0.01f && yawVel < heldYawVel * 0.55f);
    }

    // 8. Laser MaxCutRecords (512 samples) beam-history compaction invariant:
    //    - Saturating 512 finite beam samples alongside permanent planar hull cleavage splits
    //      must evict oldest finite beam records while preserving planar cleavage splits intact.
    {
        struct DummyCut { std::vector<storm_hull_damage::BeamSample> beams; };
        std::vector<DummyCut> cuts;
        cuts.push_back(DummyCut{{}});
        cuts.push_back(DummyCut{{}});
        for (int i = 0; i < 60; ++i) {
            cuts.push_back(DummyCut{std::vector<storm_hull_damage::BeamSample>(8)});
        }
        assert(storm_hull_damage::cutHistoryCost(cuts) == storm_hull_damage::MaxCutRecords);
        assert(!storm_hull_damage::canAppendCut(cuts, 8));

        const unsigned incomingCost = storm_hull_damage::cutRecordCost(8);
        const unsigned targetBudget = storm_hull_damage::MaxCutRecords - incomingCost - 64u;
        while (!storm_hull_damage::canAppendCut(cuts, 8) ||
               storm_hull_damage::cutHistoryCost(cuts) > targetBudget) {
            const auto it = std::find_if(cuts.begin(), cuts.end(), [](const auto &c) { return !c.beams.empty(); });
            assert(it != cuts.end());
            cuts.erase(it);
        }
        assert(storm_hull_damage::canAppendCut(cuts, 8));
        assert(cuts.size() >= 2 && cuts[0].beams.empty() && cuts[1].beams.empty());
    }

    std::printf("All phonk_ordnance state invariants passed.\n");
    return 0;
}
