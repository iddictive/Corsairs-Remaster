#include "engine/src/libs/ship/src/ship_track_surface.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace ship_track_surface;

void check(bool pass, const char *message)
{
    if (!pass)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

struct Emission
{
    double distance, age;
};

std::vector<Emission> simulate(double speed, unsigned fps)
{
    constexpr double duration = 9.;
    const double dt = 1./fps;
    const double movement = speed * dt;
    double carry = 0., traveled = 0.;
    std::vector<Emission> marks;
    for (unsigned frame = 0; frame < duration*fps; ++frame)
    {
        const auto batch = stations(carry, movement, 1.);
        for (unsigned i = 0; i < batch.count; ++i)
        {
            const double along = batch.first + i;
            check(along > 0. && along <= movement+1.e-8, "each station is visited within its true frame span");
            marks.push_back({traveled + along, duration - (frame*dt + dt*along/movement)});
        }
        carry = batch.remainder;
        traveled += movement;
    }
    for (size_t i=0; i<marks.size(); ++i)
    {
        check(std::abs(marks[i].distance - (i+1)) < 1.e-7, "constant metre spacing");
        check(std::abs(marks[i].age - (duration - (i+1)/speed)) < 1.e-7, "birth time interpolated along frame travel");
    }
    return marks;
}

int main()
{
    const auto paused = stations(.3, 0., 1.);
    check(paused.count == 0 && paused.remainder == .3, "a paused ship preserves its station phase");
    constexpr double boosted = 516.4 * 1853. / 3600.;
    for (double speed : {2.1, 12.3, 114.3, boosted})
    {
        const auto low = simulate(speed, 30);
        const auto mid = simulate(speed, 60);
        const auto fast = simulate(speed, 120);
        check(low.size() == mid.size() && mid.size() == fast.size(), "30/60/120 Hz produce the same stations");
        std::printf("%.1f m/s: %zu stationary world markers at each of 30/60/120 Hz\n", speed, low.size());
    }
    check(lifetimeScale(12.3f) == 1.f, "ordinary sailing retains authored foam persistence");
    const float fast = lifetimeScale(114.3f);
    check(fast > .62f && fast < .65f, "very fast foam disperses faster without suppressing wake");
    check(evolveWidth(2.f, 1.f, 2.f, 9.f) > 3.f, "outer foam still spreads");
    check(evolveWidth(2.f, -1.f, 5.f, 7.f) == .1f, "keel foam has positive width as it contracts");

    // At boost the hull can pass a station faster than the nominal outer
    // spread can clear a 16–18 m wide keel wash.
    const auto outer = release(boosted, .8f*58.f, 7.f, 16.f);
    const float stern = .8f*58.f / boosted;
    check(outer.widthGain(0.f) == 0.f && outer.onset(0.f) == 0.f, "no abrupt crossbar at birth");
    check(outer.onset(stern) == 1.f && 7.f+outer.widthGain(stern) > 18.f, "outer shoulders clear the wash at the stern");
    check(release(12.3f, 46.f, 7.f, 16.f).widthGain(3.f) == 0.f, "sailing keeps the authored spread");
    check(release(boosted, 20.f).widthGain(3.f) == 0.f, "keel does not flare");
    check(ribbonCoverage(0.f) == 1.f && ribbonCoverage(1.f) > .25f && ribbonCoverage(1.f) < .5f,
          "aerated water retains a subdued but connected texture");

    for (double period : {20., 10./3.})
    {
        unsigned differentCoverage = 0, differentPhase = 0;
        constexpr uint32_t seed = 946121u;
        for (unsigned i = 1; i <= 1000; ++i)
        {
            const auto older = foam(i-1., period, 0., .65f, seed);
            const auto row = foam(i, period, 0., .65f, seed);
            for (float u : {0.f, .17f, .5f, .83f, 1.f})
            {
                const auto a = row.at(u);
                const auto b = foam(i+period, period, 1., .65f, seed).at(u);
                const auto c = foam(i, period, 1., .65f, seed).at(u);
                const float advance = a.v-older.at(u).v;
                check(advance >= .2/period && advance <= 1.8/period, "phase stays forward and bounded");
                check(a.u >= 0.f && a.u <= 1.f && a.coverage >= 0.f && a.coverage <= 1.f, "texture and coverage bounds");
                check(std::abs((a.v-c.v)-1.f) < .00005f, "whole-period rebasing never scrolls old foam");
                if (std::abs(a.coverage-b.coverage) > .03f) ++differentCoverage;
                if (std::abs(a.v-b.v) > .05f) ++differentPhase;
            }
        }
        check(differentCoverage > 2200 && differentPhase > 1900, "coverage and texture phase no longer repeat at atlas interval");
        std::printf("%.2f m legacy tile: %u/5000 changed coverage, %u/5000 changed phase\n",
            period, differentCoverage, differentPhase);
    }
    return 0;
}
