#pragma once
#include <cmath>

// Actual MainMenu.gm room geometry and visible facade, not a world-light rule.
// Scalar core is shared by the CPU-expanded and resident Metal mesh paths.
#define STORM_MENU_WINDOW_ROOM \
inline float menuWindowRoomPlane(){return 25.8f;} \
inline float menuWindowRoomSunCutoff(float mode){return mode==menuWindowRoomPlane()?22.f:mode;} \
inline float menuWindowRoomUnit(float x){return x<0.f?0.f:x>1.f?1.f:x;} \
inline float menuWindowRoomRamp(float x){x=menuWindowRoomUnit(x);return x*x*(3.f-2.f*x);} \
inline bool menuWindowRoomReceiver(float mode,float z){return mode==menuWindowRoomPlane()&&z>=menuWindowRoomPlane();} \
inline float menuWindowRoomWeight(float z){return menuWindowRoomRamp((z-menuWindowRoomPlane())/.85f);} \
inline float menuWindowRoomFill(float x,float y,float z,float nx,float ny,float nz){ \
    /* Wide opening faces into the room from the harbor facade. A minimum */ \
    /* distance models its area, avoiding a bright point on the sill. */ \
    const float dx=(x<65.35f?65.35f:x>71.45f?71.45f:x)-x; \
    const float dy=(y<7.18f?7.18f:y>9.55f?9.55f:y)-y; \
    const float dz=menuWindowRoomPlane()-z-1.75f; \
    const float d2=dx*dx+dy*dy+dz*dz; \
    const float facing=menuWindowRoomUnit((nx*dx+ny*dy+nz*dz)/sqrt(d2)); \
    const float depth=z-menuWindowRoomPlane(); \
    /* Retain the hit around the opening; take the broad window column and */ \
    /* indirect floor bounce out of the timbers deeper in the room. */ \
    const float penetration=1.f-.44f*menuWindowRoomRamp((depth-2.5f)/5.f); \
    const float window=facing*menuWindowRoomRamp(-dz/4.f)/(1.f+.125f*d2); \
    const float bounce=(.16f+.84f*menuWindowRoomUnit(-ny))/(1.f+.085f*d2); \
    return .038f+penetration*(.78f*window+.10f*bounce); \
}

namespace storm_metal {
using std::sqrt;
STORM_MENU_WINDOW_ROOM
#define STORM_MENU_WINDOW_STRING_(...) #__VA_ARGS__
#define STORM_MENU_WINDOW_STRING(...) STORM_MENU_WINDOW_STRING_(__VA_ARGS__)
inline constexpr const char* menuWindowRoomMSL=STORM_MENU_WINDOW_STRING(STORM_MENU_WINDOW_ROOM);
#undef STORM_MENU_WINDOW_STRING
#undef STORM_MENU_WINDOW_STRING_
}
#undef STORM_MENU_WINDOW_ROOM
