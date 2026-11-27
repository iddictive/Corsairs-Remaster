#include <algorithm>
#include <array>
#include <thread>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#include "core.h"
#include "v_file_service.h"
#include "dx9render.h"
#include "shared/messages.h"
#include "shared/sea_observer_listener.hpp"
#define private public
#include "sound_service.h"
#include "engine/src/libs/sound/src/sound.h"
#undef private
int main(int argc,char **argv){
 auto snd=std::make_unique<SoundService>();auto config=ma_engine_config_init();config.noDevice=MA_TRUE;config.channels=2;config.sampleRate=48000;
 if(ma_engine_init(&config,&snd->engine_)!=MA_SUCCESS)return 2;
 snd->initialized_=true;snd->InitAliases();snd->SetMasterVolume(.23f,0,0);
 if(argc>1){
  auto ini=fio->OpenIniFile(argv[1]);if(!ini)return 3;
  char name[128]{};
  if(ini->GetSectionName(name,sizeof(name)))do{snd->AddAlias(*ini,name);}while(ini->GetSectionNameNext(name,sizeof(name)));
 }
 core.SetTimeScale(1.f);
 const auto now=[](){return std::chrono::steady_clock::now();};
 snd->SetCameraPosition(CVECTOR(40.f,20.f,3000.f));snd->SetCameraOrientation(CVECTOR(0.f,0.f,1.f),CVECTOR(0.f,1.f,0.f));
 SOUND receiver;receiver.soundService=snd.get();
 auto play=[&](const char *a,float x,float z){MESSAGE msg;msg.Reset("lsllllllfff",int32_t(MSG_SOUND_PLAY),std::string(a),int32_t(SOUND_WAV_3D),int32_t(VOLUME_FX),false,false,false,int32_t(0),x,20.f,z);return TSD_ID(static_cast<uint32_t>(receiver.ProcessMessage(msg)));};
 auto mix=[&](){float out[960]{};ma_uint64 frames=0;ma_engine_read_pcm_frames(&snd->engine_,out,480,&frames);double l=0,r=0;for(int n=0;n<960;n+=2){l+=out[n]*out[n];r+=out[n+1]*out[n+1];}return std::pair(l,r);};
 auto energy=[&](int n){double peak=0;for(int i=0;i<n;++i){auto [l,r]=mix();peak=std::max(peak,l+r);}return peak;};

 const auto active=[&](){return std::count_if(snd->slots_.begin(),snd->slots_.end(),[](const auto &s){return s.initialized;});};
 auto clear=[&](){for(auto &s:snd->slots_)if(s.initialized)snd->Release(s);snd->ClearAirReports();snd->ClearCinematicTails();};


 auto count = [&](const char *name, int emits, float separation, bool later=false) {
  clear();
  for (int n=0;n<emits;++n) {
   if(later && n) std::this_thread::sleep_for(std::chrono::milliseconds(130));
   play(name,40.f+(n ? separation : 0.f),3100.f);
  }
  const auto queued=snd->airReportCount_;
  snd->AdvanceAirReports(now()+std::chrono::seconds(2));
  const auto voices=active();
  const auto looped=std::count_if(snd->slots_.begin(),snd->slots_.end(),[](const auto &slot){return slot.initialized && slot.looped;});
  const double peak=energy(50);
  std::cout << name << " raw " << emits << " separation " << separation << " later " << later << " queued " << queued
    << " active " << voices << " looped " << looped << " pcm " << peak << '\n';
  return queued;
 };
 const auto single=count("ship_sink",1,false);
 const auto dupe=count("ship_sink",2,false);
 const auto sh=count("phonk_missile_impact_shtorm",2,false);
 if(single!=1||dupe!=1||sh!=1) return 13;
 snd->seaCombatScene_=true;
 auto replay=[&](const char *first,const char *second,float secondZ,bool remote=false){
  clear();
  play(first,40.f,3100.f);
  if(second)play(second,40.f,secondZ);
  if(remote)play("ship_wreck_aftershock",40.f,6000.f);
  int queued=snd->airReportCount_;
  snd->AdvanceAirReports(now()+std::chrono::seconds(3));
  auto nv=active();int routed=0,loops=0;
  for(auto &v:snd->slots_)if(v.initialized){routed+=v.impactAlias=="ship_explosion";loops+=v.looped;}
  const double signal=energy(50);
  std::cout<<first<<" + "<<(second?second:"-")<<" secondZ="<<secondZ<<" remote="<<remote<<" queued="<<queued<<" voices="<<nv<<" shared="<<routed<<" looped="<<loops<<" pcm="<<signal<<" sea_bus="<<snd->seaCombatBus_.attached_<<"\n";
  return loops==0 && nv>0 && signal>0 && routed==nv && snd->seaCombatBus_.attached_ ? int(nv) : -1;
 };
 if(replay("ship_wreck_aftershock",nullptr,0)!=1) return 14;
 if(replay("ship_wreck_aftershock","ship_wreck_aftershock",3100)!=1) return 15;
 if(replay("ship_explosion","ship_wreck_aftershock",3100)!=1) return 16;
 if(replay("ship_wreck_aftershock","ship_explosion",3100)!=1) return 17;
 if(replay("ship_explosion","ship_wreck_aftershock",2900,true)!=2) return 18;
 return 0;
}
