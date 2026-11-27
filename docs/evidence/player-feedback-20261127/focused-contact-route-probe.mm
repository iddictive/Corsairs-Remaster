// Isolated fixture: include the contact-effect candidate backend, link existing support archives,
// use a hidden non-game device and the installed read-only atlas resources.
#include "backend.mm"
#include <SDL.h>
#include <unistd.h>
#include <cstdio>
#include <vector>
#include <utility>
static void need(bool b,const char*s){if(!b){fprintf(stderr,"FAIL %s\n",s);exit(1);}}
int main(){@autoreleasepool{
 need(chdir("/Applications/Corsairs Iddictive Remaster.app/Contents/Resources")==0,"resource cwd");
 need(SDL_Init(SDL_INIT_VIDEO)==0,"SDL");auto*w=SDL_CreateWindow("focused contact art fixture",0,0,160,120,SDL_WINDOW_METAL|SDL_WINDOW_HIDDEN);need(w,"window");
 storm_render::Presentation p{};p.width=160;p.height=120;p.colorFormat=storm_render::AssetFormat::A8R8G8B8;
 storm_render::Device*api=nullptr;need(storm_render::succeeded(storm_render::createMetalDevice(w,&p,&api)),"device");auto*d=static_cast<Device*>(api);
 storm_render::Matrix id{};id._11=id._22=id._33=id._44=1;storm_render::Matrix projection{};
 projection._11=1;projection._22=1.333333f;projection._33=1000.f/999.f;projection._34=1;projection._43=-1000.f/999.f;
 api->SetTransform(storm_render::TransformWorld,&id);api->SetTransform(storm_render::TransformView,&id);api->SetTransform(storm_render::TransformProjection,&projection);
 storm_render::Surface*target=nullptr,*read=nullptr;api->GetRenderTarget(&target);
 need(storm_render::succeeded(api->CreateOffscreenPlainSurface(160,120,storm_render::AssetFormat::A8R8G8B8,&read)),"readback alloc");
 auto pixels=[&](){need(storm_render::succeeded(api->GetRenderTargetData(target,read)),"readback");storm_render::LockedRect r{};
  need(storm_render::succeeded(read->LockRect(&r,nullptr,storm_render::lock::readOnly)),"lock");std::vector<unsigned>a(160*120);
  for(int y=0;y<120;y++)memcpy(a.data()+160*y,(char*)r.pBits+y*r.Pitch,640);read->UnlockRect();return a;};
 // Use the real deferred queue/camera/HUD boundary, never a gameplay actor.
 const float center[]={0,0,40},axis[]={1,-.12f,.1f};
 auto draw=[&](unsigned surface,unsigned style,float age,bool queue) {
  d->clusterImpacts.clear();d->clusterImpactFallbacks.clear();d->clusterImpactDrawn=false;
  d->missileVfxCameraValid=false;d->hudSceneSnapshotReady=false;d->clusterImpactSerial=0;
  d->missileVfxTicked=false;
  api->Clear(storm_render::clear::color|storm_render::clear::depth,0xff18232a,1);api->BeginScene();
  StormMetalMissileVfxTick(api,1,.016f);
  if(queue){
   need(StormMetalClusterImpact(api,center,axis,surface,storm::focused_contact_art::extent,style),"cue queued");
   need(d->clusterImpacts.size()==1,"exactly one decorative record");
   d->clusterImpacts.back().age=age;
   StormMetalClusterImpactCapture(api);need(d->missileVfxCameraValid,"camera captured");
  }
  storm_render::markSceneBoundary(api,storm_render::SceneBoundary::Hud);
  need(d->clusterImpactFallbacks.empty(),"no fallback during valid draw");
  return pixels();
 };
 auto different=[](const auto &a,const auto &b){size_t n=0;for(size_t i=0;i<a.size();i++)n+=a[i]!=b[i];return n;};
 for(unsigned surface:{1u,2u,3u}){
  const auto blank=draw(surface,1,0,false);
  const auto old=draw(surface,1,.075f,true);
  const auto start=draw(surface,storm_metal::focusedContactStyle,0,true);
  const auto accent=draw(surface,storm_metal::focusedContactStyle,.075f,true);
  const auto tail=draw(surface,storm_metal::focusedContactStyle,.23f,true);
  const auto gone=draw(surface,storm_metal::focusedContactStyle,storm::focused_contact_art::lifetime,true);
  need(start==blank&&gone==blank,"fully absent at both envelope ends");
  need(different(blank,old)>0&&different(old,accent)>0&&different(blank,accent)>0,"ordinary/focused pixels differ");
  need(different(blank,tail)<different(blank,accent),"glint footprint shrinks");
  need(draw(surface,1,.075f,true)==old,"ordinary pixels unchanged after focused cue");
  printf("surface=%u focused=%zu late=%zu ordinary=%zu\n",surface,different(blank,accent),different(blank,tail),different(blank,old));
 }
 d->clusterImpacts.clear();d->clusterImpactFallbacks.clear();d->clusterImpactDrawn=false;
 api->SetTransform(storm_render::TransformProjection,&id);d->missileVfxCameraValid=false;
 need(StormMetalClusterImpact(api,center,axis,2,storm::focused_contact_art::extent,storm_metal::focusedContactStyle),"admit fallback case");
 d->flushClusterImpacts();
 float result[3]{};unsigned surface=0,style=0;
 need(StormMetalClusterImpactTakeFallback(api,result,&surface,&style)&&surface==2&&style==storm_metal::focusedContactStyle&&result[2]==40,"fallback identity");
 need(!StormMetalClusterImpactTakeFallback(api,result,&surface,&style),"fallback once");
 puts("PASS: actual deferred bridge, pixel visibility/fade, ordinary unchanged, single fallback");
 read->Release();target->Release();api->Release();SDL_DestroyWindow(w);SDL_Quit();return 0;
}}
