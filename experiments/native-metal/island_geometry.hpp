#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <unordered_map>
#include <string>
#include <string_view>
#include <vector>

// Static render geometry only. Original vertices/BSP remain the authority for
// collision. New points follow shared PN edges; UVs never cross a face.
namespace island_geometry {
using P = std::array<float,3>;
inline std::string textureStem(std::string_view value){
    std::string stem(value);for(char&c:stem){if(c=='\\')c='/';else c=char(std::tolower(static_cast<unsigned char>(c)));}
    const auto slash=stem.find_last_of('/');if(slash!=std::string::npos)stem.erase(0,slash+1);
    for(std::string_view suffix:{".tga.tx",".tga",".tx"})if(stem.ends_with(suffix)){stem.resize(stem.size()-suffix.size());break;}
    return stem;
}
enum class Cover : uint8_t { none=0, rock=1, jungle=2 };
inline Cover terrainCover(std::string_view value,bool includeAppearanceOnly=true){
    const std::string stem=textureStem(value);
    // These are opaque continuous island surfaces.  An island GM can also
    // contain towns, reefs and alpha-tested foliage; those keep authored draws.
    if(stem=="jungle_gray" || stem=="jungle1")return Cover::jungle;
    if(stem=="rockk1" || (includeAppearanceOnly && stem=="rockk1a") || stem=="rockk2" || stem=="rockk3" ||
       stem=="rockk4" || stem=="rockk5")return Cover::rock;
    return Cover::none;
}
inline bool refinableTerrainTexture(std::string_view value){
    return terrainCover(value,false)!=Cover::none;
}
inline bool islandModelPath(std::string_view value){
    std::string path(value);for(char&c:path){if(c=='\\')c='/';else c=char(std::tolower(static_cast<unsigned char>(c)));}
    const auto seamlessAt=path.find("seamlesssea/");
    if(seamlessAt!=std::string::npos && (seamlessAt==0 || path[seamlessAt-1]=='/')){
        const auto fileBegin=seamlessAt+12;
        if(path.find('/',fileBegin)!=std::string::npos)return false;
        std::string file=path.substr(fileBegin);if(file.ends_with(".gm"))file.resize(file.size()-3);
        if(file.empty() || file.ends_with("_refl") || file.ends_with("_seabed") || file.ends_with("_locators") || file.find("_fort")!=std::string::npos)return false;
        return true;
    }
    const auto at=path.find("islands/");
    if(at==std::string::npos || (at!=0 && path[at-1]!='/'))return false;
    const auto islandBegin=at+8,islandEnd=path.find('/',islandBegin);
    if(islandEnd==std::string::npos)return false;
    const auto fileBegin=islandEnd+1,fileEnd=path.find('/',fileBegin);
    if(fileEnd!=std::string::npos)return false;
    std::string island=path.substr(islandBegin,islandEnd-islandBegin);
    std::string file=path.substr(fileBegin);if(file.ends_with(".gm"))file.resize(file.size()-3);
    // Only the primary authored island surface. Reflections, seabeds, forts,
    // locators and light helpers have independent geometry/runtime roles.
    return !island.empty() && file==island;
}
inline P add(P a,P b){return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
inline P sub(P a,P b){return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
inline P mul(P a,float s){return {a[0]*s,a[1]*s,a[2]*s};}
inline float dot(P a,P b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline float length(P a){return std::sqrt(dot(a,a));}
inline P unit(P a){float l=length(a);return l>.00001f?mul(a,1/l):P{0,1,0};}
struct Vertex {
    P p,n; uint32_t color; std::array<float,8> uv{};
};
static_assert(sizeof(Vertex)==60,"RDF static vertex prefix and UV layout");
struct Face {std::array<Vertex,3> v;int object,material;bool appearanceOnly=false;};
struct Group {P sum{},normal{};float highestNeighbor=-1.e10f;int material=-1;bool boundary=false,hard=false;};
struct Surface {
    struct KeyHash {
        size_t operator()(const P& point)const {
            // Float equality treats both signs of zero as the same seam.
            size_t hash=0;
            for(float v:point) hash=(hash ^ std::hash<float>{}(v))*0x9e3779b185ebca87ull;
            return hash^(hash>>32);
        }
        size_t operator()(const std::pair<P,P>& edge)const {
            return (*this)(edge.first)*0x9e3779b185ebca87ull ^ (*this)(edge.second);
        }
        size_t operator()(const std::array<uint32_t,15>& key)const {
            size_t hash=0;
            for(auto word:key) hash=(hash^word)*0x9e3779b185ebca87ull;
            return hash^(hash>>32);
        }
    };
    std::unordered_map<P,Group,KeyHash> groups;
    struct Edge {
        float altitude=1.e10f;
        unsigned incident=0;
        P offset{};
        unsigned samples=0; // midpoint, plus the summit quarter or both quarters
    };
    std::unordered_map<std::pair<P,P>,Edge,KeyHash> edges;

    explicit Surface(const std::vector<Face>& faces){
        groups.reserve(faces.size());
        edges.reserve(faces.size()*2);
        for(const auto&f:faces){
            float altitude=1.e10f;
            for(unsigned i=0;i<3;i++){
                const auto&v=f.v[i];
                const P a=v.p,b=f.v[(i+1)%3].p,c=f.v[(i+2)%3].p;
                auto&g=groups[a];
                g.sum=add(g.sum,unit(v.n));
                if(g.material==-1)g.material=f.material;
                else if(g.material!=f.material)g.material=-2;
                g.highestNeighbor=std::max({g.highestNeighbor,b[1],c[1]});
                const auto ac=sub(c,a),ab=unit(sub(b,a));
                altitude=std::min(altitude,length(sub(ac,mul(ab,dot(ac,ab)))));
            }
            // Only the two faces sharing an edge constrain its bend. An
            // unrelated sliver touching a summit must not flatten every ridge.
            for(unsigned i=0;i<3;i++){
                auto&edge=edges[std::minmax(f.v[i].p,f.v[(i+1)%3].p)];
                ++edge.incident;
                edge.altitude=std::min(edge.altitude,altitude);
            }
        }
        for(auto&entry:groups)entry.second.normal=unit(entry.second.sum);
        for(const auto&f:faces)for(const auto&v:f.v){
            auto&g=groups.at(v.p);
            if(dot(unit(v.n),g.normal)<.52f)g.hard=true;
        }
        for(const auto&[ends,e]:edges)if(e.incident!=2){
            groups.at(ends.first).boundary=groups.at(ends.second).boundary=true;
        }
        for(auto&[ends,e]:edges)fit(e,ends.first,ends.second);
    }
    void fit(Edge&e,P a,P b)const{
        // Keep the sea band, hard creases and object/material seams authored.
        if(a[1]<=32||b[1]<=32)return;
        const P edge=sub(b,a);
        const float extent=length(edge);
        if(extent<24)return;
        const auto&ga=groups.at(a);const auto&gb=groups.at(b);
        if(ga.boundary||gb.boundary||ga.hard||gb.hard||ga.material<0||ga.material!=gb.material)return;

        // Fit once in canonical order, including across duplicated UV vertices.
        P delta=mul(sub(mul(gb.normal,dot(edge,gb.normal)),mul(ga.normal,dot(edge,ga.normal))),.125f);
        const bool summit=a[1]>ga.highestNeighbor||b[1]>gb.highestNeighbor;
        if(summit)delta[1]=std::max(delta[1],.125f*std::abs(edge[1]));
        const float d=length(delta),limit=std::min({16.f,extent*.09f,.12f*e.altitude});
        if(d>limit)delta=mul(delta,limit/d);
        const float halfRise=.5f*std::abs(edge[1]);
        delta[1]=std::clamp(delta[1],-halfRise,halfRise);
        e.offset=delta;

        // Bound chord error on long cliffs, not just the ratio to edge length.
        // A quadratic through the PN midpoint misses each quarter by error/4.
        const float error=length(delta);
        const float tolerance=summit?std::clamp(.009f*extent,1.f,5.f):std::clamp(.025f*extent,2.f,5.f);
        if(error>=tolerance)e.samples=summit?2u:(error>=8.f?3u:1u);
    }
    static P point(P a,P b,P offset){
        P p=add(mul(add(a,b),.5f),offset);
        p[1]=std::clamp(p[1],std::min(a[1],b[1]),std::max(a[1],b[1]));
        return p;
    }
    P midpoint(const Vertex&a,const Vertex&b)const{
        auto it=edges.find(std::minmax(a.p,b.p));
        return point(a.p,b.p,it==edges.end()?P{}:it->second.offset);
    }
    bool splitEdge(const Vertex&a,const Vertex&b)const{
        auto it=edges.find(std::minmax(a.p,b.p));
        return it!=edges.end()&&it->second.samples!=0;
    }
    static Vertex sample(const Vertex&a,const Vertex&b,P offset,P normalSum){
        Vertex v{};
        v.p=point(a.p,b.p,offset);
        v.n=unit(normalSum);
        for(unsigned i=0;i<8;i++)v.uv[i]=(a.uv[i]+b.uv[i])*.5f;
        for(unsigned shift=0;shift<32;shift+=8)v.color|=(((a.color>>shift&255)+(b.color>>shift&255)+1)/2)<<shift;
        return v;
    }
    Vertex middle(const Vertex&a,const Vertex&b)const{
        return sample(a,b,edges.at(std::minmax(a.p,b.p)).offset,
                      add(groups.at(a.p).normal,groups.at(b.p).normal));
    }
    // Slots 0..2 are corners; slot 3+i is the midpoint of side i.
    template<class Emit> static void triangulate(unsigned mask,Emit emit){
        switch(mask){
        case 0:emit(0,1,2);break;
        case 1:emit(0,3,2);emit(3,1,2);break;
        case 2:emit(0,1,4);emit(0,4,2);break;
        case 3:emit(0,3,2);emit(3,4,2);emit(3,1,4);break;
        case 4:emit(0,1,5);emit(1,2,5);break;
        case 5:emit(0,3,5);emit(3,1,2);emit(3,2,5);break;
        case 6:emit(0,1,5);emit(1,4,5);emit(4,2,5);break;
        default:emit(0,3,5);emit(3,1,4);emit(5,4,2);emit(3,4,5);
        }
    }
    bool smoothsNormal(const Vertex&v)const{
        const auto it=groups.find(v.p);
        if(it==groups.end())return false;
        const auto&g=it->second;
        return !g.hard&&!g.boundary&&g.material>=0&&v.p[1]>.5f&&dot(unit(v.n),g.normal)>.55f&&length(sub(v.n,g.normal))>.0001f;
    }
    bool smoothsNormal(const Face&f)const{
        return !f.appearanceOnly&&(smoothsNormal(f.v[0])||smoothsNormal(f.v[1])||smoothsNormal(f.v[2]));
    }
    std::vector<Vertex> refine(const Face&f)const{
        if(f.appearanceOnly)return {f.v[0],f.v[1],f.v[2]};
        std::array<Vertex,6> points{f.v[0],f.v[1],f.v[2]};
        std::array<const Edge*,3> sides;
        unsigned mask=0,triangles=1;
        for(unsigned i=0;i<3;i++){
            auto&v=points[i];
            const auto&g=groups.at(v.p);
            if(smoothsNormal(v))
                v.n=g.normal;
            const auto&next=points[(i+1)%3];
            const auto&e=edges.at(std::minmax(v.p,next.p));
            sides[i]=&e;
            if(!e.samples)continue;
            mask|=1u<<i;
            triangles+=e.samples;
            points[3+i]=middle(v,next);
        }
        if(!mask)return {points[0],points[1],points[2]};
        std::vector<Vertex> result;
        result.reserve(3*triangles);
        triangulate(mask,[&](unsigned a,unsigned b,unsigned c){
            const unsigned ids[]={a,b,c};
            std::array<Vertex,6> child{points[a],points[b],points[c]};
            unsigned submask=0;
            // Only split original half-edges, never an interior diagonal.
            for(unsigned i=0;i<3;i++){
                const auto [corner,mid]=std::minmax(ids[i],ids[(i+1)%3]);
                if(corner>=3||mid<3)continue;
                const unsigned side=mid-3,next=(side+1)%3;
                if(corner!=side&&corner!=next)continue;
                const auto&e=*sides[side];
                if(e.samples<2)continue;
                // For a summit concentrate the bend on the upper half,
                // keeping the foot linear and the original peak exact.
                const bool summit=e.samples==2;
                const auto&v=points[corner];
                if(summit&&v.p[1]<points[side==corner?next:side].p[1])continue;
                child[3+i]=sample(v,points[mid],mul(e.offset,summit?.5f:.25f),
                                  add(groups.at(v.p).normal,points[mid].n));
                submask|=1u<<i;
            }
            triangulate(submask,[&](unsigned x,unsigned y,unsigned z){
                result.insert(result.end(),{child[x],child[y],child[z]});
            });
        });
        return result;
    }
};
// The GM splits ground cover into separate objects. Match their original
// positions before PN subdivision; the two authored UV sets stay untouched.
// UV2 on render chunks carries (side, distance to contact in metres).
inline void markCoverContacts(std::vector<Face>& faces,const std::vector<Cover>& objects){
    struct Contact { unsigned sides=0; float distance=1.e6f; };
    std::unordered_map<P,Contact,Surface::KeyHash> points;
    points.reserve(faces.size());
    for(const auto&f:faces)if(objects[f.object]!=Cover::none)
        for(const auto&v:f.v)points[v.p].sides|=unsigned(objects[f.object]);
    std::vector<bool> touches(objects.size());
    for(const auto&f:faces)if(objects[f.object]!=Cover::none){
        // At a two-corner contact use distance to the segment rather than
        // either endpoint. A long, thin triangle must not pinch the blend.
        Contact* c[3];
        for(unsigned i=0;i<3;i++)c[i]=&points.at(f.v[i].p);
        for(unsigned i=0;i<3;i++)if(c[i]->sides==3){
            touches[f.object]=true;
            c[i]->distance=0.f;
            unsigned j=(i+1)%3,k=(i+2)%3;
            const P a=f.v[i].p;
            if(c[j]->sides==3){
                const P edge=sub(f.v[j].p,a),d=sub(f.v[k].p,a);
                const float t=std::clamp(dot(d,edge)/std::max(dot(edge,edge),1.e-8f),0.f,1.f);
                c[k]->distance=std::min(c[k]->distance,length(sub(d,mul(edge,t))));
            }else if(c[k]->sides!=3){
                for(auto n:{j,k})c[n]->distance=std::min(c[n]->distance,length(sub(f.v[n].p,a)));
            }
        }
    }
    for(auto&f:faces)if(touches[f.object])for(auto&v:f.v){
        v.uv[4]=objects[f.object]==Cover::jungle?1.f:-1.f;
        v.uv[5]=points.at(v.p).distance;
    }
}
struct Chunk {std::vector<Vertex> vertices;std::vector<uint16_t> indices;};
inline std::vector<Chunk> chunks(const Surface&surface,const std::vector<Face>&faces,int object){
    std::vector<Chunk> result;std::unordered_map<std::array<uint32_t,15>,uint16_t,Surface::KeyHash> lookup;
    lookup.reserve(std::min<size_t>(60000,faces.size()));
    for(const auto&f:faces)if(f.object==object){auto refined=surface.refine(f);for(size_t i=0;i<refined.size();i+=3){
        if(result.empty()||result.back().vertices.size()+3>60000){result.emplace_back();lookup.clear();}
        auto&chunk=result.back();for(size_t j=i;j<i+3;j++){std::array<uint32_t,15> key;std::memcpy(key.data(),&refined[j],60);auto found=lookup.find(key);if(found==lookup.end()){uint16_t index=static_cast<uint16_t>(chunk.vertices.size());chunk.vertices.push_back(refined[j]);lookup.emplace(key,index);chunk.indices.push_back(index);}else chunk.indices.push_back(found->second);}
    }}
    return result;
}
} // namespace island_geometry
