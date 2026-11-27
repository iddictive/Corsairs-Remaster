#include "engine/src/libs/ship/src/ship_reactive_landing.hpp"
#include <cstdio>
#include <cstdlib>

using storm::ship::phonk::ReactiveLanding;

static void need(bool value, const char *message)
{
    if (!value) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

static bool frame(ReactiveLanding &landing, float support, bool held)
{
    landing.observeKey(held);
    return landing.advance(support, -1.f, 0.f, 1.f, 0.f, .016f, landing.powered(held), held);
}

static ReactiveLanding brush()
{
    ReactiveLanding landing;
    need(landing.powered(true), "initial takeoff input was denied");
    for (int i = 0; i < 5; ++i) need(!frame(landing, 0.f, true), "dry flight completed a landing");
    need(landing.airborne, "ordinary dry flight did not arm");
    need(!frame(landing, .12f, true) && landing.powered(true), "shallow splash stole flight input");
    need(!frame(landing, .23f, true) && landing.captured && !landing.powered(true), "wet entry did not acquire contact");
    return landing;
}

int main()
{
    auto held = brush();
    for (int i = 0; i < 4; ++i) need(!frame(held, 0.f, true) && held.captured, "a transient dry frame prematurely released capture");
    need(!frame(held, .23f, true) && held.captured, "wet reassertion did not reset dry time");
    for (int i = 0; i < 5; ++i) need(!frame(held, 0.f, true), "dry return ended the rigid flight owner");
    need(!held.captured && !held.powered(true), "release of dry capture reactivated a held key");
    need(!frame(held, 0.f, false) && !held.powered(false), "release alone powered the ship");
    need(held.powered(true), "an explicit new press after dry return was blocked");

    auto requested = brush();
    need(!frame(requested, 0.f, false), "release during brief contact ended the body");
    for (int i = 0; i < 4; ++i) need(!frame(requested, 0.f, true), "new press fabricated a landing");
    need(!requested.captured && requested.powered(true), "deliberate re-press before dry confirmation was lost");

    auto wet = brush();
    for (int i = 0; i < 8; ++i) need(!frame(wet, .5f, true) && wet.captured, "wet handoff ended too soon");
    need(frame(wet, .5f, true), "a confirmed landing did not hand off");
    wet.complete(true);
    need(!wet.airborne && !wet.captured && !wet.powered(true), "landing retained flight or rearmed a held key");
    wet.observeKey(false);
    need(!wet.powered(false) && wet.powered(true), "explicit next takeoff after sustained landing was blocked");
    std::puts("PASS: brief contact, wet reassertion, dry handoff, no automatic thrust, sustained landing, explicit next activation");
}
