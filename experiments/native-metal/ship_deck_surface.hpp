#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <simd/simd.h>
#include <span>
#include <string_view>
#include "engine/src/libs/ship/include/ship_deck_wetness.hpp"
#include "engine/src/libs/ship/include/ship_deck_catalog.hpp"
#include "authored_sea_fill.hpp"
#include "ship_wood_surface_profiles.hpp"

namespace storm_metal {

struct ShipDeckSurfaceUniform {
    simd_float4x4 fromModel;
    simd_float4 eyeRoot, sunRoot, upWorld;
    // Four pairs: (x,y,z,wet), (radius,flowX,flowZ,film).
    simd_float4 patch[8];
    simd_uint4 counts; // patch count, surface role, reserved, reserved
    simd_float4 rainGrid, rainWater, skyLight;
    float roof[storm::ship::deck_wetness::RainSurface::samples];
    simd_float4 xWorld; // W = sky yaw; Y axis is upWorld.
    uint32_t skyBins[AuthoredSeaFill::bins];
};
static_assert(offsetof(ShipDeckSurfaceUniform, patch) == 112);
static_assert(offsetof(ShipDeckSurfaceUniform, rainGrid) == 256);
static_assert(offsetof(ShipDeckSurfaceUniform, roof) == 304);
static_assert(storm::ship::deck_wetness::RainSurface::samples==216);
static_assert(offsetof(ShipDeckSurfaceUniform,xWorld)==1168 && offsetof(ShipDeckSurfaceUniform,skyBins)==1184);
static_assert(AuthoredSeaFill::around==12 && AuthoredSeaFill::high==3 && sizeof(ShipDeckSurfaceUniform)==1328);

class ShipDeckDrawScope {
    simd_float4x4 absoluteToRoot{};
    ShipDeckSurfaceUniform material{};
    std::string_view texture; // Points at the stock catalog, never a caller buffer.
    std::span<const storm_ship_wood::Surface> timber;

    static bool finite(simd_float4 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) &&
               std::isfinite(value.z) && std::isfinite(value.w);
    }

    static bool finite(simd_float4x4 matrix) {
        for (const auto &column : matrix.columns)
            if (!finite(column)) return false;
        return true;
    }

    static simd_float4 unitDirection(simd_float4 value) {
        value.w = 0.f;
        const float squared = simd_dot(value, value);
        return std::isfinite(squared) && squared > 1.e-10f ? value / std::sqrt(squared) : simd_float4{};
    }

public:
    bool begin(const float *rootWorld, const char *modelName, const storm::ship::deck_wetness::Patch *patches, uint32_t count,
               const storm::ship::deck_wetness::RainSurface *rain, bool modernHull, float waterline) {
        // Only a successfully opened scope may be ended by its caller.
        if (active() || !rootWorld || !modelName || (count && !patches)) return false;
        const auto expected = shipDeckTextureForModel(modelName);
        // Only SHIP supplies the bare root name. Walkable location GMs and
        // legacy rain draws retain the deck-only path.
        std::span<const storm_ship_wood::Surface> hull;
        if (modernHull && std::isfinite(waterline)) {
            const auto &catalog = storm_ship_wood::surfaces;
            auto first = std::find_if(std::begin(catalog),std::end(catalog),
                [&](const auto &row){ return shipDeckCaseEqual(modelName,row.model); });
            if (first != std::end(catalog)) {
                auto last = std::find_if(first+1,std::end(catalog),
                    [&](const auto &row){ return row.model != first->model; });
                hull = {first,last};
            }
        }
        if (expected.empty() && hull.empty()) return false;

        simd_float4x4 root;
        std::memcpy(&root, rootWorld, sizeof(root));
        if (!finite(root) || std::abs(root.columns[0].w) > .0001f ||
            std::abs(root.columns[1].w) > .0001f || std::abs(root.columns[2].w) > .0001f ||
            std::abs(root.columns[3].w-1.f) > .0001f) return false;
        const float determinant = simd_determinant(root);
        if (!std::isfinite(determinant) || std::abs(determinant) < .0001f) return false;
        const simd_float4x4 inverse = simd_inverse(root);
        const simd_float4 up = unitDirection(root.columns[1]);
        if (!finite(inverse) || simd_dot(up,up) < .5f) return false;

        material = {};
        material.upWorld = up;
        material.upWorld.w = hull.empty() ? 0.f : waterline;
        material.xWorld = unitDirection(root.columns[0]);
        for (uint32_t i = 0; i < std::min(count,4u); ++i) {
            const auto &p=patches[i];
            simd_float4 hit={p.x,p.y,p.z,p.wet},shape={p.radius,p.flowX,p.flowZ,p.film};
            if (!finite(hit) || !finite(shape) || hit.w <= 0.f || shape.x <= 0.f) continue;
            hit.w = std::min(hit.w,1.f);
            shape.w = std::clamp(shape.w,0.f,hit.w);
            const uint32_t index = material.counts.x++ * 2u;
            material.patch[index] = hit;
            material.patch[index+1u] = shape;
        }
        if (rain && rain->invX>0.f && rain->invZ>0.f && (rain->liquid>0.f || rain->damp>0.f)) {
            material.rainGrid={rain->x0,rain->z0,rain->invX,rain->invZ};
            material.rainWater={std::clamp(.60f*rain->liquid+.53f*rain->damp,0.f,1.f),
                                std::clamp(rain->liquid,0.f,1.f),rain->rate,rain->phase};
            std::copy(rain->roof.begin(),rain->roof.end(),material.roof);
        }
        absoluteToRoot = inverse;
        texture = expected;
        timber = hull;
        return true;
    }

    bool active() const { return !texture.empty() || !timber.empty(); }

    void end() { texture = {}; timber = {}; }

    uint32_t role(std::string_view name) const {
        if (shipDeckTextureMatches(name,texture)) return 1;
        for (const auto &row : timber)
            if (shipDeckTextureMatches(name,row.texture)) return 2;
        if (timber.empty()) return 0;
        const auto model = timber.front().model;
        // Dedicated rail and trim draws outside the structural shell catalog.
        if (model=="manowar1" || model=="battleship1" || model=="santisima1") {
            if (shipDeckTextureMatches(name,"woodgrainu2.tga") ||
                shipDeckTextureMatches(name,model=="santisima1" ? "woodgrainu1.tga" : "woodgrainu3.tga") ||
                (model=="manowar1" && shipDeckTextureMatches(name,"wood_red.tga"))) return 2;
            if (shipDeckTextureMatches(name,"metalu2.tga") || shipDeckTextureMatches(name,"metalu5.tga")) return 3;
        }
        if ((model=="brigqeen1" && shipDeckTextureMatches(name,"d_wood.tga")) ||
            (model=="warship1" && shipDeckTextureMatches(name,"aopwood2.tga")) ||
            (model=="caracca1" && shipDeckTextureMatches(name,"woodre1.tga"))) return 2;
        // Dedicated hardware and relief atlases, not yellow pixels on paint.
        if ((model=="corvette_quest1" || model=="corvette_quest_o1") &&
            shipDeckTextureMatches(name,"metalu4.tga")) return 3;
        if ((model=="eastindiaman1" || model=="warship1") && shipDeckTextureMatches(name,"aop metal.tga")) return 3;
        if (model=="santisima1" && (shipDeckTextureMatches(name,"verziehrung.tga") ||
            shipDeckTextureMatches(name,"verziehrung2.tga") || shipDeckTextureMatches(name,"verziehrung_heck.tga"))) return 3;
        return 0;
    }

    ShipDeckSurfaceUniform uniform(const simd_float4x4 &absoluteModel, simd_float4 absoluteEye,
                                   simd_float4 worldToSun, uint32_t role) const {
        if (!active() || !finite(absoluteModel) || !finite(absoluteEye)) return {};
        auto result = material;
        result.counts.y = role;
        result.fromModel = simd_mul(absoluteToRoot,absoluteModel);
        absoluteEye.w = 1.f;
        worldToSun.w = 0.f;
        result.eyeRoot = simd_mul(absoluteToRoot,absoluteEye);
        result.sunRoot = unitDirection(simd_mul(absoluteToRoot,worldToSun));
        if (!finite(result.fromModel) || !finite(result.eyeRoot)) return {};
        return result;
    }
};


inline constexpr char shipDeckSurfaceMSL[] = R"MSL(
struct ShipDeckSurface {
    float4x4 fromModel;
    float4 eyeRoot, sunRoot, upWorld;
    float4 patch[8];
    uint4 counts;
    float4 rainGrid, rainWater, skyLight;
    float roof[216];
    float4 xWorld;
    uint skyBins[36];
};

float deckRainExposure(float3 root, constant ShipDeckSurface &s) {
    if (s.rainWater.x<=0.f) return 0.f;
    float2 uv=clamp((root.xz-s.rainGrid.xy)*s.rainGrid.zw,float2(0.f),float2(8.f,23.f));
    uint2 ij=min(uint2(uv),uint2(7,22)); float2 f=uv-float2(ij);
    uint k=ij.y*9u+ij.x;
    // Interpolate four exposure tests, not four heights: averaging a tall
    // cabin with its low neighbor would invent a diagonal roof between them.
    float4 roof=float4(s.roof[k],s.roof[k+1],s.roof[k+9],s.roof[k+10]);
    float4 open=smoothstep(-.64f,-.18f,float4(root.y)-roof);
    return mix(mix(open.x,open.y,f.x),mix(open.z,open.w,f.x),f.y);
}

float2 shipDeckWetness(float3 root, constant ShipDeckSurface &surface) {
    float2 dry = 1.f;
    for (uint i = 0; i < min(surface.counts.x, 4u); ++i) {
        float4 hit = surface.patch[i*2u], shape = surface.patch[i*2u+1u];
        if (hit.w <= 0.f || shape.x <= 0.f) continue;
        float radius = shape.x;
        // A thin level gate prevents the same XZ hit from wetting stacked
        // decks or the cabin roof. Anchor the runoff to the actual hit Y.
        float level = 1.f - smoothstep(.16f, min(.65f,.30f+radius*.12f), abs(root.y-hit.y));
        float2 delta = root.xz-hit.xz, flow = shape.yz;
        float tail = saturate(dot(delta,flow)/max(dot(flow,flow),.0001f));
        float headMask = 1.f-smoothstep(radius*.38f,radius,length(delta));
        float tailRadius = radius*mix(.62f,.19f,tail);
        float tailMask = (1.f-smoothstep(tailRadius*.28f,tailRadius,length(delta-tail*flow))) *
            smoothstep(.001f,.10f,dot(flow,flow)) * (1.f-.68f*tail);
        dry *= 1.f - saturate(float2(hit.w,shape.w) * level * max(headMask,tailMask));
    }
    return 1.f-dry;
}

// A phase in radians per world unit; fade the resolved signal before the
// Nyquist limit instead of baking visible grain into the distant mip chain.
float shipDeckFrequency(float phase) {
    return 1.f - smoothstep(.65f,2.5f,fwidth(phase));
}

// Hash one event, not every fragment of every possible neighboring ring.
uint deckEventBits(uint h) {
    h ^= h >> 16; h *= 0x7feb352du;
    h ^= h >> 15; h *= 0x846ca68bu;
    return h ^ (h >> 16);
}
float2 deckDropSlope(float2 root,float footprint,float clock,float rate,float exposure,float film) {
    // Stagger rows in hull space: no sliding as the camera moves, no aligned
    // columns of drops. Each event fits within one cell, even its outer flank.
    float2 tile=root*1.5f;
    tile.x+=fract(floor(tile.y)*.618034f);
    uint2 cell=as_type<uint2>(int2(floor(tile)));
    uint key=deckEventBits(cell.x*0x9e3779b9u ^ cell.y*0x85ebca6bu);
    float cycle=clock*2.f + float(key & 65535u)*(1.f/65536.f);
    // RainSurface's 128 s clock wraps on exactly 256 slots; events straddling
    // that boundary keep their positions. Storm intensity admits more events,
    // instead of painting brighter copies of every ring in a drizzle.
    uint e=deckEventBits(key + (uint(cycle)&255u)*0x9e3779b9u);
    float pick=(float(e & 255u)+.5f)/256.f;
    float admission=saturate((rate*exposure*.85f-pick)*18.f);
    if (admission<=0.f) return float2(0.f);
    float2 jitter=float2((e>>8)&255u,(e>>16)&255u)/255.f;
    float size=float((e>>24)&15u)/15.f, onset=float(e>>28)/15.f*.27f;
    float t=(fract(cycle)-onset)/(mix(.35f,.68f,size));
    if (t<=0.f || t>=1.f) return float2(0.f);
    // Bare damp planks absorb small impacts; a deeper film can carry a
    // wider ripple. Keep its gradient zero at birth and after dissipation.
    float reach=mix(.035f,.116f,size)*mix(.60f,1.f,film);
    float width=mix(.008f,.019f,t);
    // Use the maximum margin throughout the hit: the center cannot wander.
    float margin=(reach+3.f*.019f)*1.5f;
    float2 p=(fract(tile)-mix(float2(margin),float2(1.f-margin),jitter))/1.5f;
    float r=length(p), radius=reach*t*(2.f-t);
    float flank=(r-radius)/(width+min(footprint,.018f)*.5f);
    float pulse=flank*exp2(-2.4f*flank*flank)*smoothstep(0.f,.09f,t)*(1.f-t)*(1.f-t);
    float fade=1.f-smoothstep(reach*.35f,reach,footprint);
    return p/max(r,.001f)*(.41f*pulse*fade*admission*mix(.45f,1.f,size));
}
float3 deckSkyBin(uint k,constant ShipDeckSurface&s) {
    uint c=s.skyBins[k];return float3((c>>16)&255u,(c>>8)&255u,c&255u)/255.f;
}
float3 deckReflectedSky(float3 reflectedRoot,constant ShipDeckSurface &s) {
    if(s.skyLight.w<.5f)return s.skyLight.rgb;
    float3 zAxis=cross(s.xWorld.xyz,s.upWorld.xyz);
    float3 d=reflectedRoot.x*s.xWorld.xyz+reflectedRoot.y*s.upWorld.xyz+reflectedRoot.z*zAxis;
    // Azimuth is undefined at the pole (or a coincident eye). Collapse
    // the last patch smoothly instead of sampling twelve radial wedges.
    float radius2=dot(d.xz,d.xz);
    if(radius2<1.e-8f)return s.skyLight.rgb;
    float angle=(atan2(d.z,d.x)+s.xWorld.w)*(.5f/3.14159265f);
    float u=fract(angle)*12.f-.5f;int i=int(floor(u));float fx=fract(u);
    uint a=uint((i+12)%12), b=(a+1u)%12u;
    float v=clamp(d.y*3.f-.5f,0.f,2.f);uint lo=min(uint(v),1u)*12u;
    float3 low=mix(deckSkyBin(lo+a,s),deckSkyBin(lo+b,s),fx);
    float3 high=mix(deckSkyBin(lo+12u+a,s),deckSkyBin(lo+12u+b,s),fx);
    return mix(s.skyLight.rgb,mix(low,high,v-float(lo/12u)),smoothstep(0.f,.075f,radius2));
}

// Resolve only the fine slope from the already filtered base map. Colour
// boundaries aren't displacement: cap their tilt and fade at minification.
float3 shipTimberNormal(float3 p, float3 n, float value, float film) {
    float3 dx=dfdx(p), dy=dfdy(p);
    float3 a=cross(dy,n), b=cross(n,dx);
    float det=dot(dx,a);
    float3 gradient=(dfdx(value)*a+dfdy(value)*b)*sign(det);
    float footprint2=max(dot(dx,dx),dot(dy,dy));
    float relief=(1.f-smoothstep(.0025f,.09f,footprint2))*mix(.005f,.002f,film);
    float3 slope=gradient*relief;
    slope*=rsqrt(max(det*det+100.f*dot(slope,slope),1.e-14f));
    n-=slope;
    return n*rsqrt(max(dot(n,n),1.e-8f));
}

float3 shipSurfaceNormal(float3 world, constant ShipDeckSurface &s) {
    float3 n=float3(dot(world,s.xWorld.xyz),dot(world,s.upWorld.xyz),dot(world,cross(s.xWorld.xyz,s.upWorld.xyz)));
    return n*rsqrt(max(dot(n,n),1.e-8f));
}

float shipSurfaceVariance(float3 n) {
    // Differentiate the geometric normal, never the gradient-derived relief.
    float3 dx=dfdx(n), dy=dfdy(n);
    return min(.20f,.25f*(dot(dx,dx)+dot(dy,dy)));
}

// Integrate the rough sea return over the fraction of the surface's
// cosine lobe below the horizon. Photo SH already includes a 12% bounce.
constant float3 shipSeaReflectance=float3(.24f,.37f,.52f);
float3 shipSeaBounce(float3 overhead,float up,bool photo) {
    float3 fraction=shipSeaReflectance*saturate(.5f-.5f*up);
    return overhead*max(fraction-(photo?.12f/1.12f:0.f),0.f);
}

float3 shipSurfaceLight(float3 diffuse,float3 f0,float roughness,float variance,float film,bool deck,
                        float3 n,float3 geometric,float3 eye,float3 directSun,float visibility,
                        constant ShipDeckSurface &s) {
    float nv=saturate(dot(n,eye));
    float alpha=roughness*roughness;
    float alpha2=min(1.f,alpha*alpha+variance);
    alpha=sqrt(alpha2);
    float3 ray=reflect(-eye,n);
    float elevation=ray.x*s.xWorld.y+ray.y*s.upWorld.y+ray.z*cross(s.xWorld.xyz,s.upWorld.xyz).y;
    float3 sky=deckReflectedSky(ray,s);
    // Broader lobes see less directional contrast, not a second sky below
    // the water. Keep the horizon soft even in the sharpest liquid film.
    float horizon=smoothstep(-.13f-alpha,.10f+alpha,elevation);
    // Below the horizon a glancing reflection sees almost the same sky
    // reflected in water, not the colour of the depths at normal incidence.
    float seaMirror=deck ? 0.f : powr(1.f-saturate(-elevation),5.f);
    float3 env=mix(sky,s.skyLight.rgb,alpha)*mix(shipSeaReflectance,float3(1.f),mix(horizon,1.f,seaMirror));
    float3 edge=max(float3(1.f-sqrt(alpha)),f0);
    float3 fresnel=f0+(edge-f0)*powr(1.f-nv,5.f);
    float3 light=diffuse*diffuse*(1.f-fresnel)+env*env*fresnel;

    float nl=saturate(dot(n,s.sunRoot.xyz));
    if (nl>0.f && nv>0.f && visibility>0.f && any(directSun>0.f)) {
        // Light 0 also represents moonlight and diffuse storm light. In
        // those presets broaden the source rather than putting the entire
        // weather key into a pinprick. Its footprint stretches at grazing.
        float cosine=max(.22f,dot(geometric,s.sunRoot.xyz));
        float3 sun=max(directSun,float3(0.f));
        float key=dot(sun,float3(.2126f,.7152f,.0722f))/cosine;
        float spread=mix(.045f,.0025f,smoothstep(.10f,.45f,key));
        alpha2=min(1.f,alpha2+spread/cosine);
        float3 h=eye+s.sunRoot.xyz;
        h*=rsqrt(max(dot(h,h),1.e-8f));
        float nh=saturate(dot(n,h));
        float d=1.f+nh*nh*(alpha2-1.f);
        if (deck) {
            // Wider across the fibres than along them. Reciprocal axis
            // scales preserve the projected GGX lobe's integrated energy.
            float3 across=normalize(float3(n.y,-n.x,0.f));
            float2 slope=float2(dot(h,across),dot(h,cross(across,n)));
            float stretch=mix(1.9f,1.16f,film);
            d=nh*nh*alpha2+dot(slope*slope,float2(1.f/stretch,stretch));
        }
        float ggx=alpha2/(3.14159265f*d*d);
        float gv=nl*sqrt(nv*nv*(1.f-alpha2)+alpha2);
        float gl=nv*sqrt(nl*nl*(1.f-alpha2)+alpha2);
        float smith=.5f/max(.001f,gv+gl);
        float3 spec=f0+(1.f-f0)*powr(1.f-saturate(dot(h,eye)),5.f);
        // directSun is the encoded FFP diffuse contribution, already
        // multiplied by the vertex cosine. Remove one copy on squaring
        // and apply shadow visibility once in linear light. Preserve HDR.
        light+=sun*sun*spec*(saturate(visibility)*ggx*smith*min(1.f,nl/cosine)/cosine);
    }
    return sqrt(light);
}

float3 shipHullShade(float3 rgb,float3 base,float3 root,float3 worldNormal,float3 directSun,
                     float visibility,float charred,constant ShipDeckSurface &s) {
    float3 geometric=shipSurfaceNormal(worldNormal,s);
    float3 eye=s.eyeRoot.xyz-root;
    eye*=rsqrt(max(dot(eye,eye),1.e-8f));
    const bool metal=s.counts.y==3u;
    float value=dot(base,float3(.2126f,.7152f,.0722f));
    // The salt-wet belt follows the loaded draft, not the camera, the
    // instantaneous wave crest or a fixed horizontal plane in world space.
    float above=root.y-s.upWorld.w;
    float belt=1.f-smoothstep(-.12f,1.35f,above);
    float exposed=smoothstep(-.56f,.32f,geometric.y);
    float film=mix(belt,1.f,s.rainWater.y*exposed);
    float damp=max(belt,s.rainWater.x*exposed);
    float variance=shipSurfaceVariance(geometric);
    float3 n=shipTimberNormal(root,geometric,value,metal ? .55f : film);
    // Dark pigment absorbs diffuse light but not the finish's sky reflection.
    // Keep atlas voids black without masking the sheen on tarred boards.
    float mask=smoothstep(.0f,.12f,dot(geometric,eye))*smoothstep(.006f,.065f,value)*
               smoothstep(-1.5f,-.12f,above)*(1.f-saturate(charred));
    if(mask<=0.f)return rgb;

    // The hardware atlases include rough oxides and burnished edges. Keep
    // their coloured reflection under rain; only the finish gets smoother.
    float polish=smoothstep(.09f,.76f,value);
    float roughness=metal ? mix(.52f,.34f,polish)-.05f*film : mix(.66f-.10f*polish,.285f,film);
    float3 f0=metal ? mix(float3(.043f),base*base,polish) : float3(mix(.035f,.022f,film));
    float worldUp=dot(n,shipSurfaceNormal(float3(0,1,0),s));
    float3 bounce=shipSeaBounce(s.skyLight.rgb,worldUp,s.skyLight.w>.5f);
    float3 diffuse=(rgb+base*bounce)*(metal ? mix(.94f,.49f,polish) : 1.f-.22f*damp);
    float3 lit=shipSurfaceLight(diffuse,f0,roughness,variance,film,false,n,geometric,eye,directSun,visibility,s);
    return mix(rgb,lit,mask);
}

float3 shipSurfaceShade(float3 rgb, float3 base, float3 localPosition, float3 worldNormal,
                        float3 directSun, float sunVisibility, float charred, constant ShipDeckSurface &surface) {
    float3 root = (surface.fromModel * float4(localPosition,1.f)).xyz;
    if (surface.counts.y >= 2u)
        return shipHullShade(rgb,base,root,worldNormal,directSun,sunVisibility,charred,surface);
    if (surface.counts.y != 1u) return rgb;
    // Root-up rotates with the hull; a same-texture rail stays unaffected.
    float3 geometric=shipSurfaceNormal(worldNormal,surface);
    float facing=smoothstep(.58f,.90f,geometric.y);
    float variance=shipSurfaceVariance(geometric);
    float value=dot(base,float3(.2126f,.7152f,.0722f));
    float3 relief=shipTimberNormal(root,geometric,value,0.f);

    // The ship's long axis is Z. These wavelengths describe grain groups
    // (about 15 cm and 4 cm across), not a second set of painted board seams.
    // A slow along-grain bend interrupts ruler-straight parallel stripes.
    float bend = sin(root.z*1.9f)*1.25f + sin(root.z*.57f+root.x*3.2f)*.65f;
    float bandPhase = root.x*42.f + bend + root.z*.65f;
    float porePhase = root.x*153.f + bend*2.3f + root.z*2.4f;
    float bandFade = shipDeckFrequency(bandPhase), poreFade = shipDeckFrequency(porePhase);
    float band = sin(bandPhase)*bandFade, pores = sin(porePhase)*poreFade;
    float footprint=max(fwidth(root.x),fwidth(root.z));
    if (facing <= 0.f || charred>=1.f) return rgb;

    float2 wave = shipDeckWetness(root,surface);
    float open=deckRainExposure(root,surface);
    float2 rain = surface.rainWater.xy * open;
    float2 ripple=(surface.rainWater.z>0.f && open>0.f && footprint<.12f) ?
        deckDropSlope(root.xz,footprint,surface.rainWater.w,surface.rainWater.z,open,rain.y) : float2(0.f);
    float2 wetAndFilm = (1.f-(1.f-wave)*(1.f-rain))*facing;
    // Moisture retained in timber and a separate surface film are intentionally
    // different. Low parts of the grain hold a stronger sheen, but neither
    // detail nor Fresnel can add a film where splash and exposed rain are absent.
    float moisture = wetAndFilm.x;
    float film = wetAndFilm.y;
    // Wet pores spread broadly, while clearer films collect in elongated,
    // hull-anchored hollows large enough to survive a normal gameplay view.
    float hollow=.5f+.28f*sin(root.x*2.9f+sin(root.z*.65f))+.22f*sin(root.x*6.4f+root.z*.27f);
    // Dry ridges break up the reflection before a continuous sheet forms.
    float pooling=smoothstep(.24f,.84f,hollow+.36f*film-.025f*band-.015f*pores);
    float channel=film*mix(.12f,1.f,pooling);
    float wood = 1.f + facing*((.044f + .024f*moisture)*band + .022f*pores);
    // Absorbed rain still reads as timber between shallow rivulets, rather
    // than multiplying the whole ship by the dark tone of a soaked wave hit.
    // Localized wave impacts retain the previous deep soak response.
    float rainStain=rain.x*mix(.50f,.96f,hollow);
    float stain=(1.f-(1.f-wave.x)*(1.f-rainStain))*facing;
    float3 result = rgb * wood * mix(float3(1.f),float3(.45f,.50f,.55f),stain);

    // The sampled board relief and dry fibres follow the actual camber.
    // Pooled water levels the high-frequency relief but retains drop slopes.
    float3 delta=surface.eyeRoot.xyz-root;
    float3 eye=delta*rsqrt(max(dot(delta,delta),1.e-8f));
    float groove=.045f*cos(bandPhase)*bandFade+.018f*cos(porePhase)*poreFade;
    float3 dry=relief+float3(groove,0.f,0.f);
    float3 pool=mix(geometric,relief,.4f)+float3(ripple.x,0.f,ripple.y);
    float3 n=normalize(mix(dry,pool,channel));
    float filmRoughness=.265f+.10f*saturate(11.f*length(relief-geometric));
    float roughness=mix(.68f-.075f*moisture+.04f*band,filmRoughness,channel);
    float3 f0=float3(mix(.035f,.022f,channel));
    float coverage=facing*smoothstep(.015f,.13f,value);
    if (coverage>0.f) {
        float3 lit=shipSurfaceLight(result,f0,roughness,variance,channel,true,n,geometric,eye,
                                    directSun,sunVisibility,surface);
        result=mix(result,lit,coverage);
    }
    return mix(rgb,result,(1.f-saturate(charred))*smoothstep(0.f,.10f,dot(eye,geometric)));
}
)MSL";

} // namespace storm_metal
