#pragma once
#include <cctype>
#include <cmath>
#include <string_view>

// The current MainMenu.gm contains the room, harbor ships and rigging in
// one mesh. Some exterior triangles even overlap the room's bounding box.
namespace storm_metal {
inline bool menuWindowRoomMaterial(std::string_view label) {
    if(const auto slash=label.find_last_of("/\\");slash!=std::string_view::npos)
        label.remove_prefix(slash+1);
    if(label.size()>=3 && label[label.size()-3]=='.' &&
        std::tolower(static_cast<unsigned char>(label[label.size()-2]))=='t' &&
        std::tolower(static_cast<unsigned char>(label.back()))=='x')label.remove_suffix(3);
    constexpr std::string_view receivers[]={"cabin2.tga","kapitan.tga","tavern1ins.tga","objects_tex1.tga",
        "objects_tex2.tga","objects_tex3.tga","shipyard_high.tga","shipyards_easy_tex.tga","shipyards_medium_tex.tga"};
    for(auto expected:receivers) {
        if(label.size()!=expected.size())continue;
        size_t i=0;
        for(;i<label.size()&&std::tolower(static_cast<unsigned char>(label[i]))==expected[i];++i){}
        if(i==label.size())return true;
    }
    return false;
}
}

// The light lives in the model's coordinates, independently of camera
// rebasing. The three openings, pillar positions and sill follow the
// actual curtain/frame faces (cabin2/Kapitan), not an image-space mask.
#define STORM_MENU_WINDOW_ROOM \
struct MenuWindowAxes {float u,v,depth;}; \
inline float menuWindowUnit(float x){return x<0.f?0.f:x>1.f?1.f:x;} \
inline float menuWindowRamp(float x){x=menuWindowUnit(x);return x*x*(3.f-2.f*x);} \
inline float menuWindowAbs(float x){return x<0.f?-x:x;} \
inline MenuWindowAxes menuWindowAxes(float x,float y,float z){ \
    return {.94079f*x-.07479f*y+.33063f*z, .06806f*x+.99717f*y+.03189f*z, -.33208f*x-.00750f*y+.94322f*z}; \
} \
inline MenuWindowAxes menuWindowPoint(float x,float y,float z){return menuWindowAxes(x-68.5f,y-8.1f,z-26.0343f);} \
inline float menuWindowRoomWeight(MenuWindowAxes p){return menuWindowRamp((p.depth-.04f)/.44f);} \
inline float menuWindowBand(float x,float lo,float hi,float soft){ \
    return menuWindowRamp(.5f+(x-lo)/soft)*menuWindowRamp(.5f+(hi-x)/soft); \
} \
inline float menuWindowClearBar(float x,float center,float halfWidth,float soft){ \
    return menuWindowRamp(.5f+(menuWindowAbs(x-center)-halfWidth)/soft); \
} \
inline float menuWindowTransmission(float u,float v,float soft){ \
    const float panes=u<-1.43f?menuWindowBand(u,-3.39f,-1.72f,soft)*menuWindowClearBar(u,-3.024f,.035f,soft)*menuWindowClearBar(u,-2.357f,.035f,soft): \
        u<1.07f?menuWindowBand(u,-1.15f,.788f,soft)*menuWindowClearBar(u,-.522f,.035f,soft)*menuWindowClearBar(u,.151f,.035f,soft): \
                menuWindowBand(u,1.344f,3.18f,soft)*menuWindowClearBar(u,1.979f,.035f,soft)*menuWindowClearBar(u,2.655f,.035f,soft); \
    return panes*menuWindowBand(v,-1.145f,1.091f,soft)*menuWindowClearBar(v,-.413f,.039f,soft)*menuWindowClearBar(v,.369f,.039f,soft); \
} \
inline float menuWindowDiffuseSample(MenuWindowAxes p,MenuWindowAxes n,float center,float area){ \
    const float dx=center-p.u,dy=.11f-p.v; \
    const float distanceSquared=dx*dx+dy*dy+p.depth*p.depth+.56f; \
    const float normalCos=n.u*dx+n.v*dy-n.depth*p.depth; \
    /* Rays out through the glass only receive sky above the real horizon. */ \
    /* The lower hemisphere sees harbor/timber and is only a small bounce. */ \
    const float elevation=(-.07479f*dx+.99717f*dy+.00750f*p.depth)/sqrt(distanceSquared); \
    const float sky=.07f+.93f*menuWindowRamp((elevation+.03f)/.18f); \
    return .318309886f*area*p.depth*(normalCos>0.f?normalCos:0.f)*sky/(distanceSquared*distanceSquared); \
} \
inline float menuWindowSkylight(MenuWindowAxes p,MenuWindowAxes n){ \
    /* Bounded area-light quadrature: (cos of emitter * cos of receiver)/r². */ \
    const float irradiance=menuWindowDiffuseSample(p,n,-2.51f,3.1f)+menuWindowDiffuseSample(p,n,-.181f,3.7f)+menuWindowDiffuseSample(p,n,2.25f,3.4f); \
    return .090f+.93f*sqrt(menuWindowUnit(irradiance)); \
} \
inline float menuWindowDirect(MenuWindowAxes p,MenuWindowAxes n,MenuWindowAxes toSun){ \
    /* Trace backwards to the plane before aperture testing, like the */ \
    /* existing volumetric openingBeamMask. No light from behind the room. */ \
    const float toward=-toSun.depth; \
    const float facing=n.u*toSun.u+n.v*toSun.v+n.depth*toSun.depth; \
    const float elevation=-.07479f*toSun.u+.99717f*toSun.v-.00750f*toSun.depth; \
    if(toward<=.06f||facing<=0.f||elevation<=0.f)return 0.f; \
    const float t=p.depth/toward,soft=.025f+.014f*t; \
    return .72f*facing*menuWindowRamp((toward-.06f)/.16f)*menuWindowTransmission(p.u+t*toSun.u,p.v+t*toSun.v,soft); \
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
