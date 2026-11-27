// CPU-only observation of the production emitter. Expose the existing pool
// in a scratch copy of its header; the emitter, texture and capacity logic
// are never replaced. Build with no SDL, AppKit or running game.
#include "observed-candidate.hpp"
#include "missile_trail_timing.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <utility>

static std::pair<size_t,float> observed(unsigned subdivisions)
{
    storm_metal::MissileTrailVfx fx;
    constexpr float step=.016f, displacement=.8f;
    for(unsigned frame=0;frame<180;++frame) {
        fx.beginFrame(step);
        const float x=float(frame)*displacement;
        for(unsigned i=0;i<subdivisions;++i) {
            const float lo=float(i)/subdivisions,hi=float(i+1)/subdivisions;
            const auto span=storm_metal::observedTrailSpan(step,subdivisions,i,1.f);
            fx.emitSegment({x+lo*displacement,0,0},{x+hi*displacement,0,0},
                           span.duration,storm_metal::MissileVfxType::Kinzhal,span.endLag);
        }
    }
    auto points=fx.qaOrigins();
    std::sort(points.begin(),points.end());
    float maxGap=0;
    for(size_t i=1;i<points.size();++i) maxGap=std::max(maxGap,points[i]-points[i-1]);
    return {points.size(),maxGap};
}

int main()
{
    const auto [reference,gap]=observed(1);
    printf("steps 1: %zu samples, largest observed gap %.2f\n",reference,gap);
    assert(reference==28 && gap<6.f);
    for(unsigned n:{2,4}) {
        const auto [seen,largest]=observed(n);
        printf("steps %u: %zu samples, largest observed gap %.2f\n",n,seen,largest);
        assert(seen==reference && largest<6.f);
    }
    const auto prior=storm_metal::observedTrailSpan(.16f,4,1,1.f);
    const auto following=storm_metal::observedTrailSpan(.16f,4,2,1.f);
    assert(std::abs(prior.endLag-following.endLag-following.duration)<1e-6f);
    const auto clipped=storm_metal::observedTrailSpan(.16f,4,3,.25f);
    assert(std::abs(clipped.duration-.01f)<1e-6f && std::abs(clipped.endLag-.03f)<1e-6f);
    storm_metal::MissileTrailVfx idle;
    idle.beginFrame(.12f);
    idle.emitSegment({0,0,0},{0,0,0},.04f,storm_metal::MissileVfxType::Kinzhal,.08f);
    assert(idle.storedCount()==0);
    idle.emitSegment({0,0,0},{10000,0,0},.16f,storm_metal::MissileVfxType::Kinzhal);
    assert(idle.storedCount()==24); // cap and no replay of distant samples
    idle.beginFrame(9.f);
    assert(idle.storedCount()==0);
}
