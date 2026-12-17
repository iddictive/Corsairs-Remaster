// Unit guard for orographic windward/leeward weather weighting, sheltered bay mist,
// and seasonal Cape Verde WNW hurricane corridors + cyclonic wind swirl.
// Run: c++ -std=c++20 -O2 -Iexperiments/native-metal \
//        experiments/native-metal/weather_orography_hurricane_probe.cpp -o /tmp/weather_oro_probe && /tmp/weather_oro_probe
#include "weather_engine.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

int main()
{
    using namespace storm_weather;

    // 1. Orographic windward uplift vs leeward shelter under ESE -> WNW trade wind (-0.90, +0.43):
    {
        const float wx = -0.90f, wz = 0.43f;
        // Hispaniola Cordillera Central (95, 608): ESE windward slope (~ +185, +565) vs WNW leeward Gonave (~ +10, +625)
        const auto windwardHisp = evaluateOrography(185.f, 565.f, wx, wz, 2300.f);
        const auto leewardHisp = evaluateOrography(10.f, 625.f, wx, wz, 2300.f);
        assert(windwardHisp.windwardUplift > 0.35f);
        assert(windwardHisp.windwardUplift > leewardHisp.windwardUplift + 0.25f);
        assert(leewardHisp.leeShelter > 0.45f);
        assert(leewardHisp.bayMistRetention > 0.50f);

        // Sheltered bays: Beliz (-935, 215), Maracaibo (155, -895), Guadeloupe Basse-Terre (472, -55)
        const auto beliz = evaluateOrography(-935.f, 215.f, wx, wz, 2300.f);
        const auto maracaibo = evaluateOrography(155.f, -895.f, wx, wz, 2300.f);
        const auto guadeloupeLee = evaluateOrography(472.f, -55.f, wx, wz, 2300.f);
        assert(beliz.bayMistRetention > 0.45f);
        assert(maracaibo.bayMistRetention > 0.65f);
        assert(guadeloupeLee.bayMistRetention > 0.60f && guadeloupeLee.leeShelter > 0.50f);
    }

    // 2. Seasonal Cape Verde corridors:
    //    - Dry winter/spring (February) spawns 0 Cape Verde corridor cells.
    //    - Peak hurricane season (September) spawns ESE->WNW Cape Verde corridor cells (vx < -0.75, vz > 0.15)
    //      that enter via the eastern Caribbean (+X) and track toward the western Caribbean (-X, +Z).
    {
        Engine eng;
        eng.initialize(424242u, 2);
        eng.setWorldSize(2300.f, 2300.f);

        eng.calendarHours = Engine::calendar(1665, 2, 15, 12.f);
        unsigned winterCapeVerde = 0;
        for (unsigned d = 0; d < 20; ++d) {
            eng.calendarHours = Engine::calendar(1665, 2, 1 + d, 12.f);
            for (unsigned i = 0; i < Engine::frontCount; ++i) {
                Front f;
                if (eng.front(i, f) && f.capeVerdeCorridor) ++winterCapeVerde;
            }
        }
        assert(winterCapeVerde == 0u);

        unsigned septCapeVerde = 0;
        bool sawHurricaneCore = false;
        for (unsigned d = 0; d < 28; ++d) {
            eng.calendarHours = Engine::calendar(1665, 9, 1 + d, 12.f);
            for (unsigned i = 0; i < Engine::frontCount; ++i) {
                Front f;
                if (!eng.front(i, f) || !f.capeVerdeCorridor) continue;
                ++septCapeVerde;
                const float vx = std::sin(f.windAngle);
                const float vz = std::cos(f.windAngle);
                // Must track West-Northwest across the Caribbean
                assert(vx < -0.75f && vz > 0.15f);
                if (f.storm >= 0.45f && f.coverage > 0.35f) {
                    sawHurricaneCore = true;
                    // Verify Northern-Hemisphere CCW cyclonic wind curl around the storm center:
                    // North of center (+0.38*R in Z) blows predominantly West (sin < 0),
                    // South of center (-0.38*R in Z) deflects Eastward relative to ambient flow.
                    const auto northSide = eng.sample(f.x, f.z + 0.38f * f.radius);
                    const auto southSide = eng.sample(f.x, f.z - 0.38f * f.radius);
                    assert(std::isfinite(northSide.speed) && std::isfinite(southSide.speed));
                    assert(std::sin(northSide.angle) < std::sin(southSide.angle));
                }
            }
        }
        assert(septCapeVerde > 25u);
        assert(sawHurricaneCore);
    }

    std::puts("PASS weather orography, sheltered bay mist, and seasonal Cape Verde hurricane corridors");
    return 0;
}
