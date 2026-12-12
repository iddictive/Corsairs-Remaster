#!/usr/bin/env python3
"""Replay the a1e13f0e CPU surface/foam mismatch on the fallback strip.
For the displaced render mesh use the ship track mesh probe instead.
Frozen test inputs: first atlas frame for both layers, no advection, wind +Z,
unit wave-height gain. This measures geometry risk, not visible pixel counts.
The sampled functions come from the checked-out build sources."""
import subprocess
import tempfile
from pathlib import Path

root = Path("experiments/native-metal").resolve()
sea = root / "engine/src/libs/sea/src"
ship = root / "engine/src/libs/ship/src"
source = (sea / "sea.cpp").read_text()
start = source.index("void SEA::SampleOrdinaryWaves(")
sampler = source[start:source.index("\n}", start)+2]
harness = r'''
#include "sea_swell.hpp"
#include "sea_lattice.hpp"
#include "ship_track_surface.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>

struct CVECTOR { float x,y,z; explicit CVECTOR(float v=0): x(v),y(v),z(v) {} };
struct SEA {
    struct WeatherWaveSample { float scale1,scale2,amp1,amp2,weight,bumpScale,foamUV; };
    static constexpr int XWIDTH=128,YWIDTH=128,weatherWaveSampleCount=1;
    WeatherWaveSample weatherWaveSamples[1];
    float heights[128*128];
    const float *pSeaFrame1=heights,*pSeaFrame2=heights;
    const float *pSeaNormalsFrame1=nullptr,*pSeaNormalsFrame2=nullptr;
    CVECTOR vMove1,vMove2;
    SeaSwell swell;
    float waveWindDirX=0,waveWindDirZ=1,fScale1=0,fScale2=0,fAmp1=0,fAmp2=0,fBumpScale=0,fFoamUV=0;
    static int ffloor(float x){return int(std::floor(x));}
    void SampleOrdinaryWaves(float,float,float&,CVECTOR*,float) const;
    float operator()(float x,float z) const {
        float h;
        SampleOrdinaryWaves(x,z,h,nullptr,.081f);
        return h;
    }
};
''' + sampler + r'''
// Cross-section through the shared diagonal of each pair of track triangles.
// Vertical clearance only: no horizontal displacement, impacts, or depth raster.
void measure(const SEA &water,unsigned n,float width,float yaw) {
    const float c=std::cos(yaw),s=std::sin(yaw);
    const float lift=std::clamp(std::lerp(.2f,.9f,30.f/1200.f)*.45f,.025f,.12f);
    unsigned cells=0,buried=0; float worst=0;
    for(int i=0;i<4096;++i) {
        const float x=2.19f*(i%64),z=2.31f*(i/64);
        const auto h=[&](float u,float v){
            const float a=(u-.5f)*width;
            return water(x+a*c+v*s,z-a*s+v*c);
        };
        float rows[2][17];
        for(int j=0;j<2;++j)
            ship_track_surface::projectRow(n,width,30.f,[&](float u){return h(u,j);},
                [](float a,float b,float t){return std::lerp(a,b,t);},
                [&](unsigned k,float,float y){rows[j][k]=y+lift;});
        for(unsigned k=0;k+1<n;++k) {
            const float gap=h((k+.5f)/(n-1),.5f)-.5f*(rows[1][k]+rows[0][k+1]);
            worst=std::max(worst,gap);
            ++cells;
            if(gap>0) ++buried;
        }
    }
    std::printf("  %u cols / %.0fm / yaw %.2f: %u/%u below crest, max %.3fm\n",n,width,yaw,buried,cells,worst);
}
// Correlation of height slopes along a layer axis, with neighbouring lags as controls.
double correlation(const SEA &wave,float dx,float dz) {
    double sum=0,other=0,sq=0,sqOther=0,cross=0;
    constexpr int count=128*128;
    for(int i=0;i<count;++i) {
        const float x=1.93f*(i%128),z=1.81f*(i/128);
        const auto slope=[&](float a,float b){return wave(a+.2f,b)-wave(a-.2f,b);};
        const double a=slope(x,z),b=slope(x+dx,z+dz);
        sum+=a; other+=b; sq+=a*a; sqOther+=b*b; cross+=a*b;
    }
    return (count*cross-sum*other)/std::sqrt((count*sq-sum*sum)*(count*sqOther-other*other));
}
int main(int argc,char**argv) {
    SEA water;
    if(argc!=2) return 2;
    std::ifstream frame(argv[1],std::ios::binary);
    unsigned char header[18];
    if (!frame.read((char*)header,18) || header[2]!=2 || header[0]!=0 || header[1]!=0 ||
        header[12]!=128 || header[13]!=0 || header[15]!=0 ||
        header[14]!=128 || header[16]!=32) return 2;
    for(auto &h:water.heights) {
        unsigned char p[4];
        if(!frame.read((char*)p,4)) return 2;
        h=p[0]/255.f;
    }
    // Flat control, then WhrSeaPresets.c calm (wind 0), light breeze (5), storm.
    for(const auto &preset : {SEA::WeatherWaveSample{0,0,0,0,1},
                              SEA::WeatherWaveSample{1.25,2,1,1.25,1},
                              SEA::WeatherWaveSample{.6,1.5,3,2,1},
                              SEA::WeatherWaveSample{.075,.36,64,6.5,1}}) {
        water.weatherWaveSamples[0]=preset;
        std::printf("amplitudes %.2f/%.2f, scales %.3f/%.3f\n",preset.amp1,preset.amp2,preset.scale1,preset.scale2);
        for(int layer=0; layer<2 && preset.scale1>0; ++layer) {
            const float period=128.f/(layer?preset.scale2:preset.scale1);
            std::printf("  layer %d period %.1fm, slope correlation at -8/0/+8m:",layer,period);
            for(float lag:{period-8,period,period+8})
                std::printf(" %.3f",correlation(water,lag*(layer ? .79863551f : 1.f),lag*(layer ? -.60181502f : 0.f)));
            std::puts("");
        }
        for(float yaw:{0.f,.73f}) {
            measure(water,9,4,yaw);
            measure(water,17,18,yaw);
        }
    }
}
'''
with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory) / "sample"
    subprocess.run(["clang++", "-std=c++20", "-O2", "-I", sea, "-I", ship,
                    "-x", "c++", "-", "-o", exe], input=harness, text=True, check=True)
    subprocess.run([exe, root / ".cache/runtime/RESOURCE/sea/sea0000.tga"], check=True)
