#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// The submitted water triangles, including geomorph, shared seams and cutouts.
// Clip decals in the water's material coordinates (x,z), then interpolate
// displaced positions, not the other way around: steep crests can fold in XZ.
struct SeaFoamMesh
{
    struct Vertex
    {
        float x, z;
        float px, y, pz, turbulence;
    };
    struct Bounds
    {
        float left, top, right, bottom;
        bool overlaps(const Bounds &b) const
        {
            return left <= b.right && b.left <= right && top <= b.bottom && b.top <= bottom;
        }
        void include(const Bounds &b)
        {
            left = std::min(left,b.left); top = std::min(top,b.top);
            right = std::max(right,b.right); bottom = std::max(bottom,b.bottom);
        }
    };
    // Keep displaced positions in the sea draw's rebased coordinate frame.
    float originX = 0.f, originZ = 0.f;
    std::vector<Vertex> vertices;

    void clear()
    {
        vertices.clear();
        indices.clear();
        nodes.clear();
    }

    // The index buffer is locked only during submission. Keep its final
    // order (spatially coherent quadtree blocks) and index it once per frame.
    template<class Index>
    void index(const Index *first, unsigned triangles)
    {
        indices.assign(first, first + triangles*3);
        nodes.clear();
        if (triangles) build(0, triangles);
    }

    template<class Visit>
    void query(const Bounds &box, Visit visit) const
    {
        for (unsigned n = 0; n < nodes.size();)
        {
            const auto &node = nodes[n];
            if (!box.overlaps(node.box)) { n = node.end; continue; }
            ++n;
            for (unsigned i = node.first; i < node.last; i += 3)
                visit(vertices[indices[i]], vertices[indices[i+1]], vertices[indices[i+2]]);
        }
    }

  private:
    struct Node { Bounds box; unsigned first, last, end; };
    std::vector<Node> nodes;
    std::vector<uint32_t> indices;

    Bounds build(unsigned first, unsigned last)
    {
        const auto n = nodes.size();
        nodes.emplace_back();
        Bounds box;
        if (last - first > 8)
        {
            const auto mid = (first + last)/2;
            box = build(first,mid);
            box.include(build(mid,last));
            nodes[n] = {box,0,0,unsigned(nodes.size())};
        }
        else
        {
            const auto &a = vertices[indices[first*3]];
            box = {a.x,a.z,a.x,a.z};
            for (unsigned i = first*3+1; i < last*3; ++i)
            {
                const auto &p = vertices[indices[i]];
                box.include({p.x,p.z,p.x,p.z});
            }
            nodes[n] = {box,first*3,last*3,unsigned(nodes.size())};
        }
        return box;
    }
};
