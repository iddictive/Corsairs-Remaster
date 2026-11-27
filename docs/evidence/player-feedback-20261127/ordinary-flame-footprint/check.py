#!/usr/bin/env python3
"""Rehearse ordinary decorative flame/soot arithmetic without Metal or the game.

Usage: python3 flame-cpu-contrast.py BASELINE_HEADER CANDIDATE_HEADER
The baseline must have the exact installed ciSurfaceBody, the candidate must
add only the final render-radius input. Output is a CPU comparison, never QA
for MetalFX, actual color output, or the live effect's provenance.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ABI = r"""
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
using uint=std::uint32_t;
using float2=float __attribute__((ext_vector_type(2)));
using float3=float __attribute__((ext_vector_type(3)));
using float4=float __attribute__((ext_vector_type(4)));
using uint3=uint __attribute__((ext_vector_type(3)));
using int3=int __attribute__((ext_vector_type(3)));
static float2 v2(float x,float y){return {x,y};}
static float3 v3(float x,float y,float z){return {x,y,z};}
static float3 v3(float x){return {x,x,x};}
static float4 v4(float x,float y,float z,float w){return {x,y,z,w};}
static float4 v4(float3 v,float w){return {v.x,v.y,v.z,w};}
static float4 v4(float x){return {x,x,x,x};}
static int3 i3(float3 v){return __builtin_convertvector(v,int3);}
static float3 floor(float3 v){return {std::floor(v.x),std::floor(v.y),std::floor(v.z)};}
static float3 fract(float3 v){return v-floor(v);}
static float dot(float3 a,float3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static float min(float a,float b){return std::min(a,b);}
static float max(float a,float b){return std::max(a,b);}
static float3 min(float3 a,float3 b){return {min(a.x,b.x),min(a.y,b.y),min(a.z,b.z)};}
static float3 max(float3 a,float3 b){return {max(a.x,b.x),max(a.y,b.y),max(a.z,b.z)};}
static float clamp(float x,float a,float b){return std::clamp(x,a,b);}
static float saturate(float x){return clamp(x,0.f,1.f);}
static float mix(float a,float b,float t){return (b-a)*t+a;}
static float3 mix(float3 a,float3 b,float t){return (b-a)*t+a;}
static float smoothstep(float a,float b,float x){float t=saturate((x-a)/(b-a));return t*t*(3.f-2.f*t);}
template<typename T,typename U> static T as_type(U u){return std::bit_cast<T>(u);}
#define float2(...) v2(__VA_ARGS__)
#define float3(...) v3(__VA_ARGS__)
#define float4(...) v4(__VA_ARGS__)
#define int3(...) i3(__VA_ARGS__)
#define thread
"""
RUNNER = r"""
int main(){
  unsigned cases=0, stable=0;
  for (bool water:{true,false}) for(float distance:{3.1f,7.7f,15.3f})
  for(float radius:{3.9f,8.4f,13.0f}) {
    const float3 eye={.11f,1.20f,distance},origin=eye/radius;
    const float projected=.85f*radius/distance;
    for(float age:{.037f,.11f,.138f,.27f,.43f,.68f,.93f,1.4f,2.35f,3.4f}) {
      std::array<unsigned,2> lit{};
      unsigned diff=0;
      for (int y=0;y<64;y++)for(int x=0;x<92;x++) {
        const float3 point={(float(x)-46.f)*.63f*distance/46.f,(float(y)-18.f)*.51f*distance/46.f+.20f,0.f};
        float3 ray=point-eye;
        ray/=std::sqrt(dot(ray,ray));
        float3 safe=ray;
        for(int i=0;i<3;i++)if(std::abs(ray[i])<1e-6) safe[i]=ray[i]<0?-1e-6f:1e-6f;
        float t=ray.y<0?min(200.f,-origin.y/ray.y):200.f;
        float4 a=before::ciSurfaceBody(origin,ray,safe,t,age,.97f,.243f,water,projected);
        float4 b=after::ciSurfaceBody(origin,ray,safe,t,age,.97f,.243f,water,projected,radius);
        for(int i=0;i<4;i++) assert(std::isfinite(a[i])&&std::isfinite(b[i]));
        assert(a.w>=0.f&&a.w<=1.f&&b.w>=0.f&&b.w<=1.f);
        diff+=std::memcmp(&a,&b,sizeof(a))!=0;
        for(int k=0;k<2;k++){float4 c=k?a:b;lit[k]+=c.r>0.018f&&c.r>1.8f*c.b&&c.r>1.14f*c.g;}
      }
      if(radius==3.9f||age>=.93f){ assert(diff==0); ++stable; }
      if(radius>=8.4f&&age==.138f){ assert(diff>0&&lit[0]<lit[1]&&lit[0]>0); }
      if(age==.138f||age==1.4f) printf("shape %s d=%.1f r=%.1f age=%.3f lit_before=%u lit_candidate=%u changed=%u\n",
        water?"water":"land",distance,radius,age,lit[1],lit[0],diff);
      cases++;
    }
  }
  printf("PORTABLE_VISUAL_CANDIDATE cases=%u exact_ordinary_or_smoke_only=%u pixels_per_case=5888\n",cases,stable);
}
"""

def field(path):
    text=Path(path).read_text()
    bits=re.search(r"uint ciBits\([\s\S]*?\}",text).group()
    first=text.index("float ciFrontNoise(float3 p)")
    last=text.index("fragment float4 cluster_surface_fs(",first)
    return bits+"\n"+text[first:last]

if __name__=='__main__':
    if len(sys.argv)!=3:
        raise SystemExit(__doc__)
    with tempfile.TemporaryDirectory(prefix="corsairs-visual-cpu-only-") as td:
        td=Path(td)
        source=td/'compare.cpp'
        source.write_text(ABI+'\nnamespace before{\n'+field(sys.argv[1])+'}\nnamespace after{\n'+field(sys.argv[2])+'}\n'+RUNNER)
        binary=td/'compare'
        subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O2','-ffp-contract=off',source,'-o',binary],check=True,timeout=20)
        subprocess.run([binary],check=True,timeout=15)
