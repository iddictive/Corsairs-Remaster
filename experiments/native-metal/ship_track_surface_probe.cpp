#include "engine/src/libs/ship/src/ship_track_surface.hpp"
#include "engine/src/libs/ship/src/ship_track_mesh.hpp"
#include "engine/src/libs/sea/src/sea_geomorph.h"
#include "engine/src/libs/sea/src/sea_ship_wake.hpp"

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

void checkStop(float speed, unsigned fps, float yaw)
{
    SeaShipWake wake;
    auto tick = [&](float distance) {
        ++wake.motionFrame;
        SeaShipWake::Source s{};
        std::vector<SeaShipWake::Source> sources;
        if (wake.observe(7, distance*std::sin(yaw), distance*std::cos(yaw),
                         1.f/fps, yaw, 58.f, 16.f, s)) sources.push_back(s);
        wake.finishObservations();
        wake.advance(1.f/fps, 0, 0, sources);
    };
    tick(-speed);
    check(!wake.snapshot, "spawn must not create a wake");
    for (unsigned i = 1; i <= fps; ++i) tick(speed*(float(i)/fps-1.f));
    const auto moving = wake.snapshot;
    check(moving && moving->heightBound > .05f, "moving hull produces pressure");
    tick(0.f);
    const auto stopped = wake.snapshot;
    check(bool(stopped), "stopping must not clear the water");
    float jump = 0.f;
    for (size_t i = 0; i < stopped->h.size(); ++i)
        jump = std::max(jump, std::abs(stopped->h[i]-moving->h[i]));
    std::printf("%.1f m/s at %u Hz: height %.3f m, stop jump %.3f m\n",speed,fps,moving->heightBound,jump);
    check(jump < .22f*moving->heightBound, "no one-frame collapse of the bow wave");
    check(SeaShipWake::maxAbs(stopped->turb) > .8f*SeaShipWake::maxAbs(moving->turb),
          "foam survives the stop");
    for (unsigned i = 1; i < 4*fps; ++i) tick(0.f);
    check(!wake.snapshot || wake.snapshot->heightBound < .35f*moving->heightBound,
          "no permanent standing wave after stopping");
    wake.clear();
    tick(0.f);
    tick(150.f);
    tick(150.f);
    check(!wake.snapshot, "teleport and stationary poses do not emit");
}

void checkContact()
{
    // A sharp crest lies on the x=0 seam of the real morph lattice. Shearing
    // the surface horizontally gives an independent inverse for the oracle.
    const auto height = [](float x, float z) { return 2.7f-.3f*std::abs(x)+.15f*z; };
    const auto area = [](auto a, auto b, auto c) {
        return .5f*std::abs((b.x-a.x)*(c.z-a.z)-(c.x-a.x)*(b.z-a.z));
    };
    for (float range : {30.f,280.f,800.f})
    {
        const int level = range < 100 ? 4 : range < 400 ? 7 : 8;
        const float step = .081f*(1<<level);
        SeaFoamMesh mesh;
        std::vector<uint16_t> indices;
        constexpr int side = 33;
        for (int j=0; j<side; ++j)
            for (int i=0; i<side; ++i)
            {
                float x = (i-side/2)*step, z = (j-side/2)*step;
                SeaMorphGrid(x,z,0.f,8.f,range,level,.081f,.399f);
                const float y = height(x,z);
                mesh.vertices.push_back({x,z,x+.53f*y,y,z-.21f*y,.2f});
                const int k = j*side+i;
                if (i && j)
                    for (int v : {k,k-side,k-side-1,k-1,k,k-side-1}) indices.push_back(uint16_t(v));
            }
        mesh.index(indices.data(),unsigned(indices.size()/3));
        unsigned interiors = 0;
        float worst = 0.f;
        for (float yaw : {0.f,.73f,1.57f})
            for (float width : {4.f,18.f})
                for (float turn : {0.f,.03f})
                    for (float age : {0.f,1.2f,3.5f})
                    {
                        const auto edge = [&](float d) {
                            const float w = .5f*evolveWidth(width,width < 5 ? -.3f : 1.f,age+d*.05f,7.f);
                            const float x = .27f+d*std::sin(yaw), z = .13f+d*std::cos(yaw);
                            const float dx = w*std::cos(yaw+d*turn), dz = -w*std::sin(yaw+d*turn);
                            return Edge{{x-dx,z-dz},{x+dx,z+dz}};
                        };
                        const auto a = edge(0), b = edge(1);
                        const float expected = area(a.left,a.right,b.left)+area(b.right,b.left,a.right);
                        float covered = 0.f;
                        projectStrip(mesh,a,b,[&](const Contact *p, unsigned count) {
                            const auto material = [](Contact v) { return Edge::Point{v.x-.53f*v.y,v.z+.21f*v.y}; };
                            for (unsigned i=2; i<count; ++i)
                            {
                                covered += area(material(p[0]),material(p[i-1]),material(p[i]));
                                const float y = (p[0].y+p[i-1].y+p[i].y)/3.f;
                                const float x = (p[0].x+p[i-1].x+p[i].x)/3.f-.53f*y;
                                const float z = (p[0].z+p[i-1].z+p[i].z)/3.f+.21f*y;
                                worst = std::max(worst,std::abs(y-height(x,z)));
                                ++interiors;
                            }
                        });
                        check(std::abs(covered-expected)<.0002f*expected,"clipping covers both ribbons through turns and decay");
                    }
        std::printf("%.0f m: %u displaced triangle interiors, worst contact error %.6f m\n",range,interiors,worst);
        check(interiors && worst < .0001f && contactLift(range) <= .02f,"crest contact without hovering");
        mesh.clear();
        mesh.query({-10,-10,10,10},[](auto,auto,auto){check(false,"stale sea geometry after clear");});
    }
}

int main()
{
    checkContact();
    for (unsigned columns : {9u,17u}) {
        for (float range : {30.f,280.f,800.f}) {
            unsigned emitted=0, samples=0;
            const auto profile = [&](float u) {
                return .4f*u + (range<100.f ? .6f*std::sin(6.28f*u) : 0.f);
            };
            projectRow(columns,18.f,range,[&](float u){ ++samples; return profile(u); },
                [](float a,float b,float t){return std::lerp(a,b,t);},
                [&](unsigned column,float u,float height) {
                    check(column < columns && !(emitted & (1u<<column)), "each column emitted once");
                    emitted |= 1u<<column;
                    check(std::abs(profile(u)-height)<1.e-5f, "row follows nearby crest and distant slope");
                });
            check(emitted==(1u<<columns)-1, "complete foam strip");
            check(range<100.f || samples<columns, "far samples coarsen");
        }
    }
    for (unsigned fps : {30u,60u,120u}) {
        checkStop(4.f, fps, 0.f);
        checkStop(250.f, fps, .64f);
    }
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
