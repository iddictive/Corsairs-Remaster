// Offline visual correspondence bake for the CC0 Ground Explosion density.
// Rebuild: c++ -std=c++20 -O3 tools/rebuild_cluster_smoke_flow.cpp -o /tmp/bake-smoke
//          /tmp/bake-smoke src/assets/cluster-vfx/ground-vdb/frames /tmp/flow.bin
// Omitting the output runs leave-one-key-out validation on known source frames.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
struct V {float x,y,z;};
V operator+(V a,V b){return{a.x+b.x,a.y+b.y,a.z+b.z};} V operator-(V a,V b){return{a.x-b.x,a.y-b.y,a.z-b.z};}
V operator*(V a,float y){return{a.x*y,a.y*y,a.z*y};}
constexpr int Grid=64,Flow=16;
struct D {
 std::vector<float> data;
 explicit D(std::string name):data(Grid*Grid*Grid) {
   std::ifstream in(name,std::ios::binary);std::vector<unsigned char> b(data.size()*2);
   in.read((char*)b.data(),b.size());if(!in) throw name;
   for(int i=0;i<data.size();++i)data[i]=b[i*2]/255.f;
 }
 float at(int x,int y,int z) const{
    if(x<0||x>=Grid||y<0||y>=Grid||z<0||z>=Grid)return 0.f;
    return data[(z*Grid+y)*Grid+x];
 }
 float lin(V v)const {
   int x=floor(v.x),y=floor(v.y),z=floor(v.z);
   float xx=v.x-x,yy=v.y-y,zz=v.z-z;
   auto a=[&](int b,int c){ return std::lerp(at(x,b,c),at(x+1,b,c),xx);};
   return std::lerp(std::lerp(a(y,z),a(y+1,z),yy),std::lerp(a(y,z+1),a(y+1,z+1),yy),zz);
 }
 float coarse(int x,int y,int z)const {
    float sm=0;
    for(int k:{-1,1})for(int i:{-1,1})for(int j:{-1,1})sm+=at(x+i,y+j,z+k);
    return sm*.125f;
 }
};
struct Match{V best{};float trust{},score{};};
using Field=std::array<Match,Flow*Flow*Flow>;
int pos(int x,int y,int z){return(z*Flow+y)*Flow+x;}
Field calc(const D&a,const D&b,V prior) {
 Field out{};
 for(int z=1;z<Flow-1;z++)for(int y=1;y<Flow-1;y++)for(int x=1;x<Flow-1;x++){
   const int cx=x*4+2,cy=y*4+2,cz=z*4+2;
   int n=0;float support=0;std::array<V,27> points{};std::array<float,27> ref{};
   for(int k:{-3,0,3})for(int i:{-3,0,3})for(int j:{-3,0,3}) {
     points[n]={float(cx+i),float(cy+j),float(cz+k)};
     ref[n]=a.coarse(cx+i,cy+j,cz+k);support+=ref[n];n++;
   }
   if(support<.08f)continue;
   float best=1.e9f;V shift{};
   for(int j=int(prior.y)-6;j<=int(prior.y)+6;j+=2)for(int i=-4;i<=4;i+=2)for(int k=-4;k<=4;k+=2){
     float error=0,taken=0,ab=0,aa=0,bb=0;
     for(int t=0;t<n;t++){
       auto p=points[t];float aa0=ref[t],bb0=b.coarse(p.x+i,p.y+j,p.z+k);
       error+=std::abs(aa0-bb0);taken+=bb0;ab+=aa0*bb0;aa+=aa0*aa0;bb+=bb0*bb0;
     }
     if(taken<.02f)continue;
     // Compare local shape, softly favor a consistent upward prior and
     // retain intensity error as a tie-breaker for dissimilar fields.
     float cost=1.f-ab/std::sqrt(std::max(1.e-8f,aa*bb))+.23f*error/std::max(.05f,support+taken);
     cost+=.0018f*((i-prior.x)*(i-prior.x)+(j-prior.y)*(j-prior.y)+(k-prior.z)*(k-prior.z));
     if(cost<best){best=cost;shift={float(i),float(j),float(k)};}
   }
   auto& value=out[pos(x,y,z)];
   if(best<1.f) value={shift,std::clamp((1.f-best)*(.25f+support),.01f,1.f),best};
 }
 return out;
}
V gather(const Field& f,V v,V prior) {
 int x=int(v.x/4.f-.5f),y=int(v.y/4.f-.5f),z=int(v.z/4.f-.5f); V sm=prior*.10f;float w=.10f;
 for(int k=z-1;k<=z+1;k++)for(int j=y-1;j<=y+1;j++)for(int i=x-1;i<=x+1;i++){
   if(i<0||j<0||k<0||i>=Flow||j>=Flow||k>=Flow)continue;
   const auto&m=f[pos(i,j,k)];if(!m.trust)continue;
   auto r=v-V{float(4*i+2),float(4*j+2),float(4*k+2)};
   float wt=m.trust*std::max(0.f,1.f-(r.x*r.x+r.y*r.y+r.z*r.z)/74.f);
   w+=wt;sm=sm+m.best*wt;
 }
 return sm*(1.f/w);
}
int main(int count,char** argv){
 if(count!=2&&count!=3&&count!=4)return 2; std::string root=argv[1];
 auto load=[&](int i){char s[40];snprintf(s,sizeof s,"/%04d.rg8",i);return D(root+s);};
 if(count>=3) {
   std::ofstream out(argv[2],std::ios::binary);
   std::array<int,5> starts{30,40,50,60,75},ends{40,50,60,75,90};
   std::array<float,5> rises{2.6f,2.5f,3.1f,4.7f,1.4f};
   if(count==4){starts={30,40,50,60,75};ends={50,60,75,90,90};rises={5.f,5.f,5.f,6.f,1.4f};}
   for(int j=0;j<5;j++){
     const D a=load(starts[j]),b=load(ends[j]);
     V prior{0,rises[j],0};
     auto ab=calc(a,b,prior),ba=calc(b,a,prior*-1.f);
     for(bool rev:{false,true}){
       const auto& f=rev?ba:ab;
       for(int z=0;z<Flow;z++)for(int y=0;y<Flow;y++)for(int x=0;x<Flow;x++){
         auto q=gather(f,{float(x*4+2),float(y*4+2),float(z*4+2)},rev?prior*-1.f:prior)*.90f;
         const auto code=[](float v){return static_cast<char>(std::lround(std::clamp(v/12.f,-1.f,1.f)*127.f));};
         char encoded[4]={code(q.x),code(q.y),code(q.z),0};out.write(encoded,4);
       }
     }
   }
   return out?0:1;
 }
 for(auto triple:{std::array<int,3>{30,40,50},{40,50,60},{50,60,75},{60,75,90}}) {
   const D a=load(triple[0]),m=load(triple[1]),b=load(triple[2]);
   const float mix=float(triple[1]-triple[0])/float(triple[2]-triple[0]);
   float dy=triple[0]==60?6.f:5.f;
   auto ab=calc(a,b,V{0,dy,0}),ba=calc(b,a,V{0,-dy,0});
   std::array<double,4> total{},sq{};
   for(int z=6;z<58;z++)for(int y=4;y<57;y++)for(int x=6;x<58;x++){
     V p{float(x),float(y),float(z)};
     float expected=m.at(x,y,z);
     for(int i=0;i<4;i++){
       float value;
       if(i==0) value=std::lerp(a.at(x,y,z),b.at(x,y,z),mix);
       else {
         V va,vb;
         if(i==1){va={0,dy*.60f,0};vb={0,-dy*.60f,0};}
         else {float w=i==2?.60f:.90f;va=gather(ab,p,{0,dy,0})*w;vb=gather(ba,p,{0,-dy,0})*w;}
         const float anchor=std::clamp((p.y-5.f)/7.f,0.f,1.f);
         value=std::lerp(a.lin(p-va*(mix*anchor)),b.lin(p-vb*((1.f-mix)*anchor)),mix);
       }
       double delta=std::abs(expected-value);total[i]+=delta;sq[i]+=delta*delta;
     }
   }
   std::printf("known %d inside %d/%d, all-voxel MAE/SSE",triple[1],triple[0],triple[2]);
   for(int i=0;i<4;i++)std::printf(" %0.3f/%0.3f",total[i],sq[i]);
   std::puts("");
 }
}
