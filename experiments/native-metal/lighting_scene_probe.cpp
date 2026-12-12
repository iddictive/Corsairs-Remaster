#include "lighting_scene.hpp"
#include <cstdio>
#include <cstdlib>
static void need(bool v,const char*m){if(!v){std::fprintf(stderr,"FAIL: %s\n",m);std::exit(1);}}
int main(){storm_metal::LightingScene s;auto first=s.revision();s.setDomain(storm_metal::LightingDomain::Interior);s.setAmbient(0xff203040u);storm_metal::SceneLight sun{};sun.type=3;sun.enabled=true;sun.direction={0,-.8f,.2f,0};sun.diffuse={1,.8f,.6f,1};s.setLight(0,sun);need(s.revision()==first+3,"shared revision");s.beginFrame();need(s.frameRevision()==s.revision(),"frozen frame");s.setLight(0,sun);need(s.frameRevision()==s.revision(),"stable publication");s.setEnabled(0,false);need(s.revision()==s.frameRevision()+1,"day/night invalidation");storm_metal::SceneLight lamp{};lamp.type=1;lamp.enabled=true;lamp.positionRange={4,5,6,12};s.beginAuthoredLights();need(s.appendAuthoredLight(42,lamp),"authored publication");need(s.authoredCatalog()&&s.authoredCount()==1&&s.authoredId(0)==42,"shared authored catalog");need(s.authoredLight(0).positionRange.w==12,"authored range");
    auto mainOrigin = simd_make_float3(0.f,-7.f,0.f);
    need(s.relativeLight(0,mainOrigin).positionRange.y == -2.f &&
         s.relativeLight(0,-mainOrigin).positionRange.y == 12.f &&
         s.relativeLight(0,mainOrigin).positionRange.y == -2.f &&
         s.authoredLight(0).positionRange.y == 5.f,
         "mirror pass never changes the world source or other receivers");
    auto published=s.revision();need(s.appendAuthoredLight(42,lamp),"repeated source publication");need(s.authoredCount()==1&&s.revision()==published,"stable source ID does not duplicate or invalidate");lamp.diffuse={1,0,0,1};need(s.appendAuthoredLight(42,lamp),"source update");need(s.authoredCount()==1&&s.revision()==published+1&&s.authoredLight(0).diffuse.x==1,"source changes replace the same ID");s.beginFrame();need(!s.authoredCatalog()&&!s.authoredCount(),"unpublished next-frame sources expire");s.beginAuthoredLights();need(s.appendAuthoredLight(42,lamp),"next frame republication");s.clearAuthoredLights();need(!s.authoredCatalog()&&!s.authoredCount(),"location catalog invalidation");std::puts("PASS unified lighting scene revision, source catalog, and immutable frame snapshot");}
