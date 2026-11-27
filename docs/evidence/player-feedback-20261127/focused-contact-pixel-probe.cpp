// CPU pixel proof of the exact analytic functions, without running the game.
// Extract from cluster_impact_render.hpp: from "float ciFocusedChord(" up to
// "fragment float4 cluster_impact_fs(" into focused-shader-exact.hpp. Compile
// with that folder and experiments/native-metal on the include path; the single
// argument is an existing output folder for the nine optional review frames.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "engine/src/libs/shared_headers/include/shared/sea_ai/focused_contact_art.hpp"
using storm::focused_contact_art::lifetime;
struct float3 {
    float x,y,z;
    float3(float a,float b,float c):x(a),y(b),z(c){}
    float3 operator+(float3 q)const{return {x+q.x,y+q.y,z+q.z};}
    float3 operator-(float3 q)const{return {x-q.x,y-q.y,z-q.z};}
    float3 operator*(float k)const{return {x*k,y*k,z*k};}
    float3 operator/(float k)const{return (*this)*(1.f/k);}
};
struct float4 {
    float3 color; float a;
    float4(float x):color(x,x,x),a(x){}
    float4(float3 v,float alpha):color(v),a(alpha){}
};
using std::sqrt; using std::max; using std::min;
float saturate(float t){return std::clamp(t,0.f,1.f);}
float mix(float a,float b,float t){return a+(b-a)*t;}
float smoothstep(float a,float b,float t){t=saturate((t-a)/(b-a));return t*t*(3.f-2.f*t);}
float dot(float3 a,float3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
#include "focused-shader-exact.hpp"
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    using storm::focused_contact_art::useCue;
    for(int flags=0;flags<32;++flags) for(unsigned i=0;i<3;++i){
        bool hit=flags&1,blocked=flags&2,focused=flags&4,pending=flags&8,child=flags&16;
        const bool expected=hit&&!blocked&&((child&&i==0)||(!child&&focused&&!pending));
        assert(useCue(hit,blocked,focused,pending,child,i)==expected);
    }
    // Orthographic test; x is exactly where the recorded contact and aim axis meet.
    auto sample=[](float x,float y,float t,float stop){return ciFocusedContact({x,y,4},{0,0,-1},stop,t,{1,0,0},lifetime);};
    assert(sample(0,0,0,50).a==0 && sample(0,0,lifetime,50).a==0);
    assert(sample(0,0,.03f,50).a>.75f);
    assert(sample(0,0,.03f,3.6f).a==0);
    assert(sample(-.55f,0,.03f,50).a>.7f && sample(.35f,0,.03f,50).a==0);
    assert(sample(-.55f,.08f,.03f,50).color.z>sample(-.55f,.08f,.03f,50).color.x);
    float before=1.f;
    for(float t=.055f;t<=lifetime;t+=.0005f){ float alpha=sample(0,0,t,50).a; assert(alpha<=before+.0001f); before=alpha; }
    constexpr int W=252,H=162;
    for(int frame=0;frame<9;++frame){
      char path[1024];std::snprintf(path,sizeof(path),"%s/focused-%02d.ppm",argv[1],frame);
      FILE *out=std::fopen(path,"wb");assert(out);std::fprintf(out,"P6\n%d %d\n255\n",W,H);
      int lit=0;
      for(int y=0;y<H;++y)for(int x=0;x<W;++x){
        auto p=sample((x-W*.71f)/94.f,(y-H*.55f)/94.f,lifetime*frame/8.f,50);
        auto u=[](float c,float alpha,float bg){return static_cast<unsigned char>(255*saturate(c+bg*(1.f-alpha)));};
        const unsigned char rgb[]{u(p.color.x,p.a,.062f),u(p.color.y,p.a,.072f),u(p.color.z,p.a,.092f)};
        std::fwrite(rgb,1,3,out);lit+=p.a>.02f;
      }
      std::fclose(out);std::printf("frame=%d lit_pixels=%d\n",frame,lit);
      if(frame==0||frame==8)assert(lit==0); if(frame==1)assert(lit>100);
    }
    std::puts("PASS: source cue eligibility, violet edge, anchored tip, depth occlusion, no persistent pixels");
}
