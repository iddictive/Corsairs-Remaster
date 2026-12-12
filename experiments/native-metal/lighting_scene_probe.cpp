#include "lighting_scene.hpp"
#include "visual_light_frame.hpp"
#include <cstdio>
#include <cstdlib>
static void need(bool v,const char*m){if(!v){std::fprintf(stderr,"FAIL: %s\n",m);std::exit(1);}}

static void stableStageLights(){
    using namespace storm_metal;
    VisualLightFrame lights;
    auto give=[&](uint64_t id,float age,float distance=1.f){
        lights.offer(id,{distance,2,0},10.f,age,1.f,{});
    };
    auto publish=[&](const char* budget,unsigned n) {
        lights.beginLights(visualEffectBudget(budget));
        for(unsigned j=1;j<=n;++j)give(j,.2f,float(j*2));
        lights.flashes.publish();
    };
    publish("1",4);
    need(lights.flashes.size()==4,"normal four-light stage");
    const float old=lights.flashes[0].source.diffuse.x;
    lights.beginLights(visualEffectBudget("1"));
    give(5,0.f);
    for(unsigned id=4;id;--id)give(id,.8f,float(2*id));
    give(1,0.f); // duplicate pass must not restart the fade
    lights.flashes.publish();
    need(lights.flashes.size()==4,"full finite tier refuses the newcomer");
    for(unsigned i=0;i<4;++i)
        need(lights.flashes[i].id==i+1 && lights.flashes[i].source.diffuse.x<old,
             "a nearby bright newcomer cannot replace live dimming lights");
    lights.beginLights(visualEffectBudget("1"));
    give(5,.1f);give(2,1.f);give(1,.9f);give(4,.9f);give(3,.9f);
    lights.flashes.publish();
    need(lights.flashes.size()==4 && lights.flashes[0].id==1 && lights.flashes[1].id==3 &&
         lights.flashes[2].id==4 && lights.flashes[3].id==5,"expiry leaves exactly one opening");
    lights.beginLights(visualEffectBudget("1"));lights.flashes.publish();
    need(!lights.flashes.size(),"no ghost after the last publication");
    publish("0",9);need(lights.flashes.size()==2,"low light tier");
    publish("2",9);need(lights.flashes.size()==8,"high light tier");
    publish("3",96);need(lights.flashes.size()==96,"unlimited is not the shadow or uniform limit");
    lights.beginLights(visualEffectBudget("3"));
    for(unsigned i=192;i;--i)give(i,.5f);
    lights.flashes.publish();
    need(lights.flashes.size()==192,"all valid unlimited events retained");
    LightingScene receiver;
    receiver.beginAuthoredLights();
    for(unsigned j=0;j<lights.flashes.size();++j){
        if(j<96)need(lights.flashes[j].id==j+1,"previous lights retain publication order");
        if(!receiver.appendAuthoredLight(lights.flashes[j].id,lights.flashes[j].source))break;
    }
    need(receiver.authoredCount()==64 && lights.flashes.size()==192,
         "a full receiver does not delete the rest of the visible sequence");
    lights.beginLights(visualEffectBudget("3")); // no publication on this frame
    lights.beginLights(visualEffectBudget("3"));
    give(400,.3f);give(0,.2f);give(5,-1.f);
    lights.flashes.publish();
    need(lights.flashes.size()==1 && lights.flashes[0].id==400,"skip and invalid source control");
    std::puts("PASS decorative lights: 4/4 survive, fade/expiry, 2/4/8/unlimited, 192 events vs 64 receiver slots");
}

int main(){stableStageLights();storm_metal::LightingScene s;auto first=s.revision();s.setDomain(storm_metal::LightingDomain::Interior);s.setAmbient(0xff203040u);storm_metal::SceneLight sun{};sun.type=3;sun.enabled=true;sun.direction={0,-.8f,.2f,0};sun.diffuse={1,.8f,.6f,1};s.setLight(0,sun);need(s.revision()==first+3,"shared revision");s.beginFrame();need(s.frameRevision()==s.revision(),"frozen frame");s.setLight(0,sun);need(s.frameRevision()==s.revision(),"stable publication");s.setEnabled(0,false);need(s.revision()==s.frameRevision()+1,"day/night invalidation");storm_metal::SceneLight lamp{};lamp.type=1;lamp.enabled=true;lamp.positionRange={4,5,6,12};s.beginAuthoredLights();need(s.appendAuthoredLight(42,lamp),"authored publication");need(s.authoredCatalog()&&s.authoredCount()==1&&s.authoredId(0)==42,"shared authored catalog");need(s.authoredLight(0).positionRange.w==12,"authored range");
    auto mainOrigin = simd_make_float3(0.f,-7.f,0.f);
    need(s.relativeLight(0,mainOrigin).positionRange.y == -2.f &&
         s.relativeLight(0,-mainOrigin).positionRange.y == 12.f &&
         s.relativeLight(0,mainOrigin).positionRange.y == -2.f &&
         s.authoredLight(0).positionRange.y == 5.f,
         "mirror pass never changes the world source or other receivers");
    auto published=s.revision();need(s.appendAuthoredLight(42,lamp),"repeated source publication");need(s.authoredCount()==1&&s.revision()==published,"stable source ID does not duplicate or invalidate");lamp.diffuse={1,0,0,1};need(s.appendAuthoredLight(42,lamp),"source update");need(s.authoredCount()==1&&s.revision()==published+1&&s.authoredLight(0).diffuse.x==1,"source changes replace the same ID");s.beginFrame();need(!s.authoredCatalog()&&!s.authoredCount(),"unpublished next-frame sources expire");s.beginAuthoredLights();need(s.appendAuthoredLight(42,lamp),"next frame republication");s.clearAuthoredLights();need(!s.authoredCatalog()&&!s.authoredCount(),"location catalog invalidation");std::puts("PASS unified lighting scene revision, source catalog, and immutable frame snapshot");}
