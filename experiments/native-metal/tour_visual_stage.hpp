#pragma once

#include "visual_light_frame.hpp"
#include <array>
#include <bitset>
#include <cstdio>
#include <cstring>
#include <vector>

namespace storm_metal {

// Optional last land chapter of the silent passage. Positions are specified
// in camera space, then unprojected into the real scene. The same IDs feed
// the production light admission policy and the normal billboard pipeline.
template<class Quad> struct PortFestival {
    static constexpr uint64_t firstId = 0x706f727400000000ull;
    static constexpr unsigned seed = 73421;
    static constexpr int endTick = 480;
    enum class Variant { off, clear, mist };
    static Variant variant() {
        static const Variant setting=[] {
            const auto* mode=std::getenv("STORM_TOUR_PORT_LIGHTS");
            if (!mode || !storm::perf::passage || !std::getenv("STORM_BENCH_OFFSCREEN")) return Variant::off;
            if (std::strcmp(mode,"control")==0) return Variant::clear;
            if (std::strcmp(mode,"overlap")==0) return Variant::mist;
            return Variant::off;
        }();
        return setting;
    }
    static int tick() {
        return variant()==Variant::off ? 0 : storm::perf::seaTimeMs/16;
    }

    VisualLightFrame lights;
    std::vector<Quad> glows,streamers,clouds;
    storm_render::Texture* texture=nullptr;
    int prepared=0;
    unsigned catalog=0;
    mutable std::bitset<192> receivers;

    static float noise(unsigned n) {
        n=(n+seed)*747796405u+2891336453u;
        n=((n>>((n>>28u)+4u))^n)*277803737u;
        return float(((n>>22u)^n)&0xffffu)/65535.f;
    }
    static float curve(float a,float b,float value) {
        const float t=std::clamp((value-a)/(b-a),0.f,1.f);
        return t*t*(3.f-2.f*t);
    }
    static uint32_t rgba(uint32_t rgb,float alpha) {
        return rgb|(uint32_t(std::clamp(alpha,0.f,1.f)*255.f+.5f)<<24);
    }

    // Three hand-authored cells in a private procedural atlas, created once
    // during warm-up. No game textures, player files or random state change.
    template<class D> bool atlas(D& device) {
        if (texture) return true;
        if (storm_render::failed(device.CreateTexture(512,512,1,0,storm_render::AssetFormat::A8R8G8B8,&texture))) return false;
        storm_render::LockedRect lock{};
        if (storm_render::failed(texture->LockRect(0,&lock,nullptr,0))) {
            texture->Release(); texture=nullptr; return false;
        }
        std::memset(lock.pBits,0,512*lock.Pitch);
        for (int cell=0;cell<3;cell++) for(int y=0;y<64;y++) for(int x=0;x<64;x++) {
            float u=(x-31.5f)/31.5f,v=(y-31.5f)/31.5f,r=u*u+v*v;
            float a=0.f;
            if (cell==0) {
                a=(std::exp(-50.f*r)+.38f*std::exp(-5.f*r))*(1.f-curve(.6f,1.f,r));
            } else {
                float w=cell*1.7f;
                float n=.36f*std::sin(8.f*u+3.f*std::sin(4.f*v+w))+.15f*std::sin(19.f*v+5.f*u-w)
                      +.07f*std::sin(37.f*u-23.f*v+w);
                a=(1.f-curve(.07f,.93f,r+.16f*n))*(.62f+.55f*n);
            }
            int px=x+(cell?192+cell*64:0),py=y+(cell?64:0);
            auto* row=reinterpret_cast<uint32_t*>(static_cast<unsigned char*>(lock.pBits)+py*lock.Pitch);
            row[px]=rgba(0xffffff,a);
        }
        return !storm_render::failed(texture->UnlockRect(0));
    }

    static Quad quad(simd_float3 center,float w,float h,float angle,uint32_t color,bool mist=false) {
        Quad q{};
        for(int i=0;i<3;i++) q.center[i]=center[i];
        q.halfWidth=w; q.halfHeight=h; q.angle=angle; q.color=color;
        q.addPower=mist ? 1.f : .18f; q.frameBlend=1.f; q.closeSmokeDetail=mist;
        q.uv0[0]=mist?.5f:0.f; q.uv0[1]=mist?.125f:0.f;
        q.uv0[2]=q.uv0[0]+.125f; q.uv0[3]=q.uv0[1]+.125f;
        std::memcpy(q.uv1,q.uv0,sizeof(q.uv0));
        if (mist) {q.uv1[0]+=.125f; q.uv1[2]+=.125f;}
        return q;
    }

    template<class D> void prepare(D& device,int t) {
        if(t<=0 || t>=endTick || t==prepared) return;
        prepared=t; catalog=0; receivers.reset();
        glows.clear(); streamers.clear(); clouds.clear();
        const auto inverse=simd_inverse(device.worldBillboardView());
        const auto projection=device.physicalProjection();
        auto at=[&](float x,float y,float z) -> simd_float3 {
            auto p=simd_make_float4(z*x/projection.columns[0].x,z*y/projection.columns[1].y,z,1.f);
            return simd_mul(inverse,p).xyz;
        };
        const float close=curve(90,210,t)*(1.f-curve(300,435,t));
        // Four recurring lights arrive first. Subsequent decorations are
        // deliberately offered in reverse order; incumbents must survive.
        lights.beginLights(activeVisualEffectBudget());
        for(int i=191;i>=0;--i) {
            const int born=i<4 ? 1 : 96+(i-4)/3;
            if (t<born) continue;
            float x,y;
            if (i<4) {
                x=(i-1.5f)*.39f;
                y=.52f+.045f*std::sin(.022f*t+float(i));
            } else {
                const float k=float((i-4)%47)/46.f;
                x=1.78f*(k-.5f)+.022f*std::sin(i+.024f*t);
                y=.25f-.19f*((i-4)/47)+.098f*std::sin(6.28f*k+.018f*t+i/47);
            }
            const auto pos=at(x,y,4.3f-1.6f*close+.25f*noise(i));
            const int lifetime=i<4 ? 437 : 560-born;
            lights.offer(firstId+i,pos,.5f,float(t-born),float(lifetime),{});
        }
        lights.flashes.publish();
        static constexpr uint32_t hues[]={0xffaf4c,0x79eeff,0xff7865,0xffde82};
        for(size_t n=0;n<lights.flashes.size();++n) {
            const auto& entry=lights.flashes[n];
            const unsigned i=unsigned(entry.id-firstId);
            auto source=entry.source;
            const float fade=source.diffuse.x/1.25f;
            const float flare=std::pow(std::max(0.f,std::cos(.107f*(t-240.f)+i*1.57f)),12.f);
            const float pulse=.57f+.28f*std::cos(.045f*t+i)+.45f*flare;
            const float radius=(i<4?.29f:.044f+.021f*noise(i))*(1.f+.15f*pulse);
            glows.push_back(quad(source.positionRange.xyz,radius,radius,0,
                rgba(hues[i%4],std::sqrt(fade)*(.82f+.18f*pulse))));
            if (i<4) {
                const float ray=(.35f+1.06f*flare)*radius;
                for(int k=0;k<2;k++) streamers.push_back(quad(source.positionRange.xyz,
                    ray,.018f+.021f*flare,.4f+.006f*t+k*1.5707963f,
                    rgba(hues[i%4],std::sqrt(fade)*(.31f+.69f*flare))));
            }
            // Only the leading eight are physical lamps. Other decorations
            // are emissive sprites, not claims of unbounded local shading.
            if (n<8) {
                source.type=uint32_t(storm_render::LightKind::Point);
                source.diffuse.xyz*=.12f*pulse;
                if (device.lightingScene.appendAuthoredLight(entry.id,source)) ++catalog;
            }
        }
        for(int i=0;i<240;i++) {
            const float u=float(i%60)/59.f;
            const float x=(-.86f+1.72f*u);
            const float y=-.55f+.08f*(i/60)+.09f*std::sin(u*7.f+.023f*t+float(i/60));
            streamers.push_back(quad(at(x,y,3.f),.082f,.009f,.29f*std::cos(u*7.f+.023f*t+float(i/60)),
                rgba(hues[i/60],.42f+.22f*std::sin(25.f*u-.06f*t))));
        }
        if (variant()==Variant::mist) for(int i=0;i<72;i++) {
            const float x=(noise(11*i)-.5f)*1.74f+.10f*std::sin(.017f*t+i);
            const float y=(noise(11*i+1)-.5f)*.89f-.095f+.15f*std::sin(.011f*t+i);
            const float depth=4.5f-2.65f*close+.29f*noise(i+1);
            const float size=(.26f+.7f*close)*(.7f+.3f*noise(11*i+2));
            auto q=quad(at(x,y,depth),1.25f*size,size,.005f*t+i,
                        rgba(i%2 ? 0xffba86 : 0x739bbf,.04f+.048f*close),true);
            q.frameBlend=.5f+.5f*std::sin(.015f*t+i);
            clouds.push_back(q);
        }
    }
    void receiver(uint64_t light) const {
        if (light>=firstId && light<firstId+192) receivers.set(light-firstId);
    }
    template<class D> void draw(D& device,int t) {
        if (t>=endTick) { if(texture){texture->Release(); texture=nullptr;} return; }
        if (t<=0 || t!=prepared || !atlas(device)) return;
        using namespace storm_render;
        const unsigned states[]={RenderBlend,RenderDepthWrite,RenderDepthTest,RenderAlphaTest,RenderFog,
            RenderSourceBlend,RenderDestinationBlend,RenderCullMode,RenderSeparateAlphaBlend};
        const unsigned values[]={1,0,0,0,0,BlendOne,BlendInverseSourceAlpha,CullNone,0};
        unsigned saved[std::size(states)]{};
        for(size_t i=0;i<std::size(states);++i) { saved[i]=device.rs[states[i]]; device.rs[states[i]]=values[i]; }
        BaseTexture* old[2]={};
        for(unsigned i=0;i<2;i++) {device.GetTexture(i,&old[i]); device.SetTexture(i,texture);}
        const auto start=device.profile.vertices;
        device.drawAdvancedBillboards(streamers.data(),streamers.size(),1);
        device.drawAdvancedBillboards(clouds.data(),clouds.size(),1);
        const auto before=device.profile.vertices;
        device.drawAdvancedBillboards(glows.data(),glows.size(),1);
        const auto submitted=device.profile.vertices;
        for(unsigned i=0;i<2;i++) {device.SetTexture(i,old[i]); if (old[i]) old[i]->Release();}
        for(size_t i=0;i<std::size(states);++i) device.rs[states[i]]=saved[i];
        unsigned held=0;
        for(size_t i=0;i<lights.flashes.size();i++) held+=lights.flashes[i].id<firstId+4;
        std::fprintf(stderr,"[PortFestival] t=%d perf=%zu trace=%llu active=%zu held=%u quads=%llu layers=%llu catalog=%u receivers=%u\n",
            t,storm::perf::State().frameMs.size(),(unsigned long long)device.profile.trace.sequence,
            glows.size(),held,(unsigned long long)(submitted-before)/6,(unsigned long long)(before-start)/6,catalog,unsigned(receivers.count()));
    }
};
}
