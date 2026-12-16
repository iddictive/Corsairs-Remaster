#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

// Transient CPU height field. Execute owns the writer; realize and WaveXZ only
// read the immutable published snapshot after execute has completed.
struct SeaShipWake {
 static constexpr int N=256; static constexpr float DX=4.f, DT=1.f/60.f, waveSpeed=16.f;
 struct Source {
  float x,z,dx,dz,length,beam,speed;
  float leftHead=0.f,rightHead=0.f,travel=0.f,pressure=std::abs(speed)/(std::abs(speed)+4.f);
 };
 struct Motion {float x,z; uint64_t lastFrame; Source patch{};};
 std::unordered_map<uint64_t,Motion> motion;
 uint64_t motionFrame=0;
 bool observe(uint64_t id,float x,float z,float seconds,float yaw,float length,float beam,Source& out) {
  const auto [it,first]=motion.try_emplace(id,Motion{x,z,motionFrame});
  const Motion prior=it->second;
  it->second={x,z,motionFrame};
  if(first || prior.lastFrame+1!=motionFrame || seconds<=0.f || seconds>.30f) return false;
  const float dx=x-prior.x,dz=z-prior.z,distance=std::hypot(dx,dz);
  if(!(distance<=std::max({25.f,beam*2.5f,360.f*seconds}))) return false;
  if(distance>=.1f*seconds) {
   const float tx=dx/distance,tz=dz/distance;
   const float forward=tx*std::sin(yaw)+tz*std::cos(yaw),cross=tx*std::cos(yaw)-tz*std::sin(yaw);
   out={x,z,tx,tz,std::hypot(length*forward,beam*cross),
       std::hypot(beam*forward,length*cross),distance/seconds};
   out.travel=distance;
  } else {
   if(prior.patch.pressure<=0.f) return false;
   // Keep the last wet footprint in place, without extrapolating motion.
   out=prior.patch;
   out.travel=out.pressure=0.f;
  }
  // A sudden loss of thrust cannot remove displaced water in one frame.
  // Unload over the time the solver needs to cross half the wet beam.
  if(prior.patch.pressure>out.pressure) {
   const float radius=std::clamp(.5f*prior.patch.beam,DX,36.f);
   out.pressure+=(prior.patch.pressure-out.pressure)*std::exp(-seconds*waveSpeed/radius);
   if(out.pressure<1.e-4f) return false;
  }
  it->second.patch=out;
  return true;
 }
 void finishObservations() {
  std::erase_if(motion,[this](const auto& entry){return entry.second.lastFrame!=motionFrame;});
 }

 struct Sample {float h=0, sx=0, sz=0, turbulence=0;};
 struct Snapshot {
  int ox=0,oz=0; float heightBound=0.f; std::vector<float> h, turb;
  Sample sample(float x,float z,bool gradients=true) const {
   const float gx=x/DX-float(ox),gz=z/DX-float(oz);
   if (!(gx>=1.f && gz>=1.f && gx<float(N-2) && gz<float(N-2))) return {};
   const int ix=int(gx),iz=int(gz);const float u=gx-ix,v=gz-iz;
   const float a=h[iz*N+ix],b=h[iz*N+ix+1],c=h[(iz+1)*N+ix],d=h[(iz+1)*N+ix+1];
   Sample r{(a+(b-a)*u)*(1-v)+(c+(d-c)*u)*v,0.f,0.f,0.f};
   if(!turb.empty()){
    const float ta=turb[iz*N+ix],tb=turb[iz*N+ix+1],tc=turb[(iz+1)*N+ix],td=turb[(iz+1)*N+ix+1];
    r.turbulence=std::clamp((ta+(tb-ta)*u)*(1-v)+(tc+(td-tc)*u)*v,0.f,1.f);
   }
   if(gradients){
    // Lattice-centred slopes are shared by neighbouring cells. Differentiating
    // each bilinear patch independently snapped normals and lateral displacement.
    const int i=iz*N+ix;
    auto slope=[&](int step){
     const float a=h[i+step]-h[i-step], b=h[i+1+step]-h[i+1-step];
     const float c=h[i+N+step]-h[i+N-step], d=h[i+N+1+step]-h[i+N+1-step];
     return ((a+(b-a)*u)*(1-v)+(c+(d-c)*u)*v)*(.5f/DX);
    };
    r.sx=slope(1); r.sz=slope(N);
   }
   if(gx<13.f||gz<13.f||gx>float(N-14)||gz>float(N-14)){
    auto taper=[gradients](float q,float& derivative){float d=std::min(q-1.f,float(N-2)-q);if(d>=12.f){derivative=0.f;return 1.f;}float t=std::clamp(d/12.f,0.f,1.f);derivative=gradients?(q<float(N)*.5f?1.f:-1.f)*(6.f*t*(1.f-t))/(12.f*DX):0.f;return t*t*(3.f-2.f*t);};
    float dx,dz,wx=taper(gx,dx),wz=taper(gz,dz);if(gradients){r.sx=r.sx*wx*wz+r.h*dx*wz;r.sz=r.sz*wx*wz+r.h*dz*wx;}r.h*=wx*wz;r.turbulence*=wx*wz;
   }
   return r;
  }
 };
 std::vector<float> prev=std::vector<float>(N*N),cur=prev,next=prev,turb=prev,turbNext=prev;
 std::shared_ptr<const Snapshot> snapshot;
 int ox=0,oz=0; float accumulator=0; bool positioned=false;
 static float maxAbs(const std::vector<float>& values) {
#if defined(__ARM_NEON)
  float32x4_t maxv=vdupq_n_f32(0.f);size_t i=0;for(;i+4<=values.size();i+=4)maxv=vmaxq_f32(maxv,vabsq_f32(vld1q_f32(values.data()+i)));float result=vmaxvq_f32(maxv);for(;i<values.size();i++)result=std::max(result,std::abs(values[i]));return result;
#else
  float result=0.f;for(float x:values)result=std::max(result,std::abs(x));return result;
#endif
 }
 static float maxMotion(const std::vector<float>& a,const std::vector<float>& b) {
#if defined(__ARM_NEON)
  float32x4_t m=vdupq_n_f32(0.f);size_t i=0;for(;i+4<=a.size();i+=4){auto x=vld1q_f32(a.data()+i),y=vld1q_f32(b.data()+i);m=vmaxq_f32(m,vmaxq_f32(vabsq_f32(x),vabsq_f32(vsubq_f32(x,y))));}float result=vmaxvq_f32(m);for(;i<a.size();i++)result=std::max({result,std::abs(a[i]),std::abs(a[i]-b[i])});return result;
#else
  float result=0.f;for(size_t i=0;i<a.size();i++)result=std::max({result,std::abs(a[i]),std::abs(a[i]-b[i])});return result;
#endif
 }
 void clear(){std::fill(prev.begin(),prev.end(),0.f);std::fill(cur.begin(),cur.end(),0.f);std::fill(next.begin(),next.end(),0.f);std::fill(turb.begin(),turb.end(),0.f);std::fill(turbNext.begin(),turbNext.end(),0.f);snapshot.reset();positioned=false;accumulator=0;motion.clear();}
 void recenter(float x,float z){
  int nx=int(std::floor(x/DX))-N/2,nz=int(std::floor(z/DX))-N/2;
  if(!positioned){ox=nx;oz=nz;positioned=true;return;}
  if(std::abs(nx-ox)<16 && std::abs(nz-oz)<16)return;
  const int sx=nx-ox,sz=nz-oz;if(!sx&&!sz)return;
  auto move=[&](std::vector<float>&a){std::fill(next.begin(),next.end(),0.f);const int x0=std::max(1,1-sx),x1=std::min(N-1,N-1-sx),z0=std::max(1,1-sz),z1=std::min(N-1,N-1-sz);if(x0<x1&&z0<z1)for(int z=z0;z<z1;z++)std::copy_n(a.data()+(z+sz)*N+x0+sx,x1-x0,next.data()+z*N+x0);a.swap(next);};
  move(cur);move(prev);move(turb);ox=nx;oz=nz;
 }
 // Sparse, moving waterline pressure patch. Its bound wave travels with the hull;
 // the same patch excites free waves in the existing world-space height solver.
 // No extra render pass and no per-vertex ship search.
 struct HullCell { int i; float h; float turb; };
 std::vector<HullCell> hullCells;
 static float bump(float x) {
  const float t=std::max(0.f,1.f-x*x);
  return t*t;
 }
 void gatherHullCells(const std::vector<Source>& sources,float lag=0.f) {
  hullCells.clear();
  for(auto s:sources) {
   if(!std::isfinite(s.x)||!std::isfinite(s.z)||!std::isfinite(s.dx)||!std::isfinite(s.dz)||
      !std::isfinite(s.length)||!std::isfinite(s.beam)||!std::isfinite(s.speed)||
      !std::isfinite(s.leftHead)||!std::isfinite(s.rightHead)||!std::isfinite(s.pressure)) continue;
   const float speed=std::abs(s.speed);
   if(speed<.1f) continue;
   // Backtrack only along a validated, observed segment; never extrapolate
   // through a teleport, missing observation or synthetic stationary source.
   const float offset=std::min(s.travel,speed*lag);
   s.x-=s.dx*offset; s.z-=s.dz*offset;
   const float length=std::clamp(.5f*s.length,1.8f*DX,80.f);
   const float beam=std::clamp(.5f*s.beam,.65f*DX,36.f);
   // A pressure peak crossing a cell per tick needs a wider support than a
   // slow displacement hull. Keep the original footprint at sailing speeds.
   const float travelPerTick=std::clamp(speed*DT/DX,0.f,1.f);
   const float width=std::clamp(.46f*beam,(1.25f+.75f*travelPerTick*travelPerTick)*DX,10.f);
   // Slender hulls still displace water; increasing speed cannot create
   // unbounded waves or apply a growing torque to the ship sampling WaveXZ.
   const float speedFactor=s.pressure;
   const float gain=speedFactor*std::min(1.15f,.36f+.06f*beam);
   const float along=1.35f*length,across=1.65f*beam+width;
   const float rx=along*std::abs(s.dx)+across*std::abs(s.dz);
   const float rz=along*std::abs(s.dz)+across*std::abs(s.dx);
   if(s.x+rx<(ox+2)*DX||s.x-rx>(ox+N-3)*DX||
      s.z+rz<(oz+2)*DX||s.z-rz>(oz+N-3)*DX) continue;
   const int x0=std::max(2,int(std::floor((s.x-rx)/DX))-ox);
   const int x1=std::min(N-3,int(std::ceil((s.x+rx)/DX))-ox);
   const int z0=std::max(2,int(std::floor((s.z-rz)/DX))-oz);
   const int z1=std::min(N-3,int(std::ceil((s.z+rz)/DX))-oz);
   for(int z=z0;z<=z1;++z) for(int x=x0;x<=x1;++x) {
    const float px=(ox+x)*DX-s.x,pz=(oz+z)*DX-s.z;
    const float u=(px*s.dx+pz*s.dz)/length, side=-px*s.dz+pz*s.dx;
    if(std::abs(u)>=1.35f) continue;
    // A joined bow crest opens along both shoulders toward the stern.
    // The central drawdown behind the bow leaves two crests, not one ridge.
    const float reach=std::clamp((1.12f-u)*.81f,0.f,1.65f)*beam;
    const float head=std::lerp(s.leftHead,s.rightHead,
                               std::clamp(.5f+.5f*side/width,0.f,1.f));
    const float crest=bump((u-.17f)/1.18f)*bump((std::abs(side)-reach)/width);
    const float trough=bump((u+.24f)/.96f)*bump(side/(beam+DX));
    const float h=gain*((1.f+head)*crest-.36f*trough);
    // Bow shoulder compression + stern keel/prop wash turbulence [0..1].
    const float hullCollar=bump(u/1.05f)*bump(side/(beam*.72f+DX*.8f));
    const float bowWash=std::max(crest,hullCollar*.65f)*speedFactor*(.55f+.35f*std::max(0.f,head));
    const float sternWash=bump((u+.78f)/.60f)*bump(side/(.38f*beam+.35f*DX))*speedFactor*.78f;
    const float t=std::clamp(bowWash+sternWash,0.f,1.f);
    if(h!=0.f||t>0.f) hullCells.push_back({z*N+x,h,t});
   }
  }
 }
 void step(){
  constexpr float k=(waveSpeed*DT/DX)*(waveSpeed*DT/DX);
  for(int z=1;z<N-1;z++)for(int x=1;x<N-1;x++){
   int i=z*N+x;
   const int edge=std::min({x,z,N-1-x,N-1-z});
   const float edgeDamp=std::min(1.f,edge/12.f);
   const float damp=.994f*edgeDamp;
   const float lap=cur[i-1]+cur[i+1]+cur[i-N]+cur[i+N]-4.f*cur[i];
   next[i]=cur[i]+damp*(cur[i]-prev[i])+k*lap;
   // Aerated turbulence persists behind the stern and receives Kelvin crest curvature.
   const float tAvg=.25f*(turb[i-1]+turb[i+1]+turb[i-N]+turb[i+N]);
   const float waveCrest=std::max(0.f,-lap*.45f)+std::max(0.f,cur[i]-prev[i])*.35f;
   turbNext[i]=std::clamp((.982f*turb[i]+.004f*tAvg+waveCrest*.032f)*edgeDamp,0.f,1.f);
  }
  // A localized pressure gradient exchanges height with neighbouring cells;
  // its five-point sum is zero, so a fleet cannot pump up the whole sea.
  for(const auto& cell:hullCells) {
   const float q=.34f*k*cell.h;
   next[cell.i]-=4.f*q;
   next[cell.i-1]+=q; next[cell.i+1]+=q; next[cell.i-N]+=q; next[cell.i+N]+=q;
   turbNext[cell.i]=std::max(turbNext[cell.i],cell.turb);
  }
  prev.swap(cur);cur.swap(next);turb.swap(turbNext);
 }
 void advance(float seconds,float cameraX,float cameraZ,const std::vector<Source>& sources){
  if(!std::isfinite(cameraX)||!std::isfinite(cameraZ)||std::abs(cameraX)>1.e7f||std::abs(cameraZ)>1.e7f||!std::isfinite(seconds)||seconds<=0)return;
  if(sources.empty()&&!snapshot)return;
  recenter(cameraX,cameraZ);
  accumulator+=std::min(seconds,4*DT);
  // Deposit free waves at fixed tick positions. The bound wave follows the
  // render-frame hull even between ticks (notably at 84/120 Hz).
  bool atHull=false,active=bool(snapshot);
  for(int count=0;accumulator>=DT && count<4;++count){
   accumulator-=DT;
   gatherHullCells(sources,accumulator);
   active=active||!hullCells.empty();
   if(active)step();
   atHull=accumulator==0.f;
  }
  if(!atHull)gatherHullCells(sources);
  if(hullCells.empty()&&!active)return;
  if(hullCells.empty() && maxMotion(cur,prev)<1.e-5f && maxAbs(turb)<1.e-3f){clear();return;}
  auto s=std::make_shared<Snapshot>();
  s->ox=ox; s->oz=oz; s->h=cur; s->turb=turb;
  for(const auto& cell:hullCells) { s->h[cell.i]+=cell.h; s->turb[cell.i]=std::max(s->turb[cell.i],cell.turb); }
  s->heightBound=maxAbs(s->h);
  snapshot=std::move(s);
 }
};
