// Standalone (no game/GUI): clang++ -std=c++20 -I experiments/native-metal/engine/src/libs/sea_cameras/src follow-dolly-retention.cpp
#include "phonk_spectator_camera.hpp"
#include <cassert>
#include <cmath>

int main()
{
    using namespace storm::spectator_camera;
    const auto near = [](float a, float b) { return std::abs(a - b) < .0001f; };
    Dolly zoom;
    int keys = 0;
    const auto tick = [&](bool closer, bool farther, float seconds, float wheel=0.f) {
        zoom.advance(keyboardLogDelta(closer,farther,seconds,keys),wheel,seconds);
    };
    const auto newView = [&] {
        keys = 0;
        zoom.beginView();
    };
    newView();
    assert(near(zoom.displayed, 0.f));
    tick(true,false,0.f);             // Z tap on the view's first frame
    tick(true,false,.025f);
    tick(false,false,.025f);
    const float saved = zoom.chosen;
    assert(saved < 0.f && !near(saved, zoom.displayed));
    newView();                        // new shot while prior view was still easing
    assert(near(zoom.chosen,saved) && near(zoom.displayed,saved));
    const float closeDistance = orbitRadius(70.f,zoom.displayed,0.f,6000.f);
    keys = 0;                         // exit clears transient input
    newView();                        // re-enter with no new keyboard/wheel input
    assert(near(closeDistance,orbitRadius(70.f,zoom.displayed,0.f,6000.f)));
    assert(near(closeDistance/70.f,orbitRadius(600.f,zoom.displayed,0.f,6000.f)/600.f));
    tick(false,true,.025f);
    assert(zoom.chosen>saved && zoom.displayed>saved);
    tick(false,false,.025f,3.f);
    const float savedOut=zoom.chosen;
    assert(savedOut>0.f);
    tick(false,false,0.f);
    newView();
    assert(near(zoom.chosen,savedOut) && near(zoom.displayed,savedOut));
    assert(!near(orbitRadius(70.f,zoom.displayed,0.f,6000.f),closeDistance));
    tick(false,false,.05f,500.f);
    newView();
    assert(near(zoom.displayed,1.25f));
    tick(true,true,.05f);
    assert(near(zoom.displayed,1.25f));
    tick(false,false,.05f,-500.f);
    newView();
    assert(near(zoom.displayed,-1.25f));
}
