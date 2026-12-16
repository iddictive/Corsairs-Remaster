#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace storm_geom_ao {

struct Vec3 {
    float x, y, z;
};

struct Triangle {
    Vec3 p0, p1, p2;
    Vec3 centroid() const {
        return {(p0.x + p1.x + p2.x) * (1.f / 3.f),
                (p0.y + p1.y + p2.y) * (1.f / 3.f),
                (p0.z + p1.z + p2.z) * (1.f / 3.f)};
    }
};

struct VertexRef {
    Vec3 pos;
    Vec3 norm;
};

namespace detail {

inline Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 normalize(Vec3 v) {
    const float len2 = dot(v, v);
    if (len2 <= 1.e-12f) return {0.f, 1.f, 0.f};
    const float inv = 1.f / std::sqrt(len2);
    return {v.x * inv, v.y * inv, v.z * inv};
}

struct AABB {
    float minX = 1.e30f, minY = 1.e30f, minZ = 1.e30f;
    float maxX = -1.e30f, maxY = -1.e30f, maxZ = -1.e30f;

    void grow(Vec3 p) {
        minX = std::min(minX, p.x); minY = std::min(minY, p.y); minZ = std::min(minZ, p.z);
        maxX = std::max(maxX, p.x); maxY = std::max(maxY, p.y); maxZ = std::max(maxZ, p.z);
    }
    void growTri(const Triangle &t) { grow(t.p0); grow(t.p1); grow(t.p2); }
    int longestAxis() const {
        const float dx = maxX - minX, dy = maxY - minY, dz = maxZ - minZ;
        if (dx >= dy && dx >= dz) return 0;
        return (dy >= dz) ? 1 : 2;
    }
    float axisValue(Vec3 v, int axis) const {
        return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
    }
};

struct BvhNode {
    AABB box;
    uint32_t leftOrFirst = 0;
    uint32_t count = 0; // > 0 => leaf, == 0 => inner (left = leftOrFirst, right = leftOrFirst + 1)
};

class MeshBvh {
  public:
    explicit MeshBvh(std::vector<Triangle> &&tris) : tris_(std::move(tris)) {
        if (tris_.empty()) return;
        indices_.resize(tris_.size());
        for (uint32_t i = 0; i < uint32_t(tris_.size()); ++i) indices_[i] = i;
        nodes_.reserve(tris_.size() * 2);
        nodes_.emplace_back();
        buildNode(0, 0, uint32_t(tris_.size()));
    }

    bool empty() const { return tris_.empty(); }

    // Returns closest hit distance in (tMin, tMax), or tMax if unoccluded.
    float traceClosest(Vec3 origin, Vec3 dir, float tMin, float tMax) const {
        if (nodes_.empty()) return tMax;
        const float invX = std::abs(dir.x) > 1.e-8f ? 1.f / dir.x : 1.e8f;
        const float invY = std::abs(dir.y) > 1.e-8f ? 1.f / dir.y : 1.e8f;
        const float invZ = std::abs(dir.z) > 1.e-8f ? 1.f / dir.z : 1.e8f;
        float closest = tMax;
        uint32_t stack[64];
        int sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const BvhNode &node = nodes_[stack[--sp]];
            if (!hitBox(node.box, origin, invX, invY, invZ, tMin, closest)) continue;
            if (node.count > 0) {
                for (uint32_t i = 0; i < node.count; ++i) {
                    const float t = hitTri(tris_[indices_[node.leftOrFirst + i]], origin, dir, tMin, closest);
                    if (t < closest) closest = t;
                }
            } else {
                const uint32_t left = node.leftOrFirst;
                const uint32_t right = left + 1;
                float tL = closest, tR = closest;
                const bool hitL = hitBoxDist(nodes_[left].box, origin, invX, invY, invZ, tMin, closest, tL);
                const bool hitR = hitBoxDist(nodes_[right].box, origin, invX, invY, invZ, tMin, closest, tR);
                if (hitL && hitR) {
                    if (tL < tR) {
                        if (sp < 64) stack[sp++] = right;
                        if (sp < 64) stack[sp++] = left;
                    } else {
                        if (sp < 64) stack[sp++] = left;
                        if (sp < 64) stack[sp++] = right;
                    }
                } else if (hitL && sp < 64) {
                    stack[sp++] = left;
                } else if (hitR && sp < 64) {
                    stack[sp++] = right;
                }
            }
        }
        return closest;
    }

  private:
    std::vector<Triangle> tris_;
    std::vector<uint32_t> indices_;
    std::vector<BvhNode> nodes_;

    void buildNode(uint32_t nodeIdx, uint32_t begin, uint32_t end) {
        BvhNode &node = nodes_[nodeIdx];
        AABB bounds, cBounds;
        for (uint32_t i = begin; i < end; ++i) {
            const Triangle &t = tris_[indices_[i]];
            bounds.growTri(t);
            cBounds.grow(t.centroid());
        }
        node.box = bounds;
        const uint32_t n = end - begin;
        if (n <= 4) {
            node.leftOrFirst = begin;
            node.count = n;
            return;
        }
        const int axis = cBounds.longestAxis();
        const float mid = 0.5f * (bounds.axisValue({cBounds.minX, cBounds.minY, cBounds.minZ}, axis) +
                                  bounds.axisValue({cBounds.maxX, cBounds.maxY, cBounds.maxZ}, axis));
        auto it = std::partition(indices_.begin() + begin, indices_.begin() + end, [&](uint32_t idx) {
            return cBounds.axisValue(tris_[idx].centroid(), axis) < mid;
        });
        uint32_t split = uint32_t(it - indices_.begin());
        if (split == begin || split == end) {
            split = begin + n / 2;
            std::nth_element(indices_.begin() + begin, indices_.begin() + split, indices_.begin() + end,
                             [&](uint32_t a, uint32_t b) {
                                 return cBounds.axisValue(tris_[a].centroid(), axis) <
                                        cBounds.axisValue(tris_[b].centroid(), axis);
                             });
        }
        const uint32_t leftIdx = uint32_t(nodes_.size());
        nodes_.emplace_back();
        nodes_.emplace_back();
        nodes_[nodeIdx].leftOrFirst = leftIdx;
        nodes_[nodeIdx].count = 0;
        buildNode(leftIdx, begin, split);
        buildNode(leftIdx + 1, split, end);
    }

    static bool hitBox(const AABB &b, Vec3 o, float ix, float iy, float iz, float tMin, float tMax) {
        float dummy = tMin;
        return hitBoxDist(b, o, ix, iy, iz, tMin, tMax, dummy);
    }

    static bool hitBoxDist(const AABB &b, Vec3 o, float ix, float iy, float iz, float tMin, float tMax, float &outT) {
        float tx1 = (b.minX - o.x) * ix, tx2 = (b.maxX - o.x) * ix;
        float tmin = std::min(tx1, tx2), tmax = std::max(tx1, tx2);
        float ty1 = (b.minY - o.y) * iy, ty2 = (b.maxY - o.y) * iy;
        tmin = std::max(tmin, std::min(ty1, ty2));
        tmax = std::min(tmax, std::max(ty1, ty2));
        float tz1 = (b.minZ - o.z) * iz, tz2 = (b.maxZ - o.z) * iz;
        tmin = std::max(tmin, std::min(tz1, tz2));
        tmax = std::min(tmax, std::max(tz1, tz2));
        if (tmax >= std::max(tmin, tMin) && tmin < tMax) {
            outT = tmin;
            return true;
        }
        return false;
    }

    static float hitTri(const Triangle &tri, Vec3 orig, Vec3 dir, float tMin, float tMax) {
        const Vec3 e1 = sub(tri.p1, tri.p0);
        const Vec3 e2 = sub(tri.p2, tri.p0);
        const Vec3 h = cross(dir, e2);
        const float a = dot(e1, h);
        if (std::abs(a) < 1.e-8f) return tMax;
        const float f = 1.f / a;
        const Vec3 s = sub(orig, tri.p0);
        const float u = f * dot(s, h);
        if (u < 0.f || u > 1.f) return tMax;
        const Vec3 q = cross(s, e1);
        const float v = f * dot(dir, q);
        if (v < 0.f || u + v > 1.f) return tMax;
        const float t = f * dot(e2, q);
        return (t > tMin && t < tMax) ? t : tMax;
    }
};

} // namespace detail

// Computes per-vertex 3D hemisphere ambient occlusion over the static mesh BVH
// so recessed fort embrasures, arches, and island ravines retain physical shadow
// depth without any baked .col files.
inline std::vector<float> computeVertexSkyVisibility(std::vector<Triangle> &&tris,
                                                     const std::vector<VertexRef> &verts,
                                                     float modelRadius) {
    std::vector<float> vis(verts.size(), 1.f);
    if (tris.empty() || verts.empty()) return vis;

    detail::MeshBvh bvh(std::move(tris));
    const float maxDist = std::clamp(modelRadius * 0.14f, 8.0f, 85.0f);
    const float localFullDist = std::min(4.0f, maxDist * 0.45f);
    const float originEps = std::clamp(modelRadius * 0.0004f, 0.025f, 0.06f);
    constexpr float tMin = 0.015f;
    constexpr unsigned kRays = 16;

    // Cosine-weighted Fibonacci hemisphere directions in local tangent space (n = +Z).
    Vec3 localDirs[kRays];
    for (unsigned r = 0; r < kRays; ++r) {
        const float z = std::sqrt((float(r) + 0.5f) / float(kRays));
        const float sinTheta = std::sqrt(std::max(0.f, 1.f - z * z));
        const float phi = float(r) * 2.39996323f;
        localDirs[r] = {sinTheta * std::cos(phi), sinTheta * std::sin(phi), z};
    }

    auto evalRange = [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            const Vec3 n = detail::normalize(verts[i].norm);
            const Vec3 up = std::abs(n.y) < 0.99f ? Vec3{0.f, 1.f, 0.f} : Vec3{1.f, 0.f, 0.f};
            const Vec3 tangent = detail::normalize(detail::cross(up, n));
            const Vec3 bitangent = detail::cross(n, tangent);
            const Vec3 origin = {verts[i].pos.x + n.x * originEps,
                                 verts[i].pos.y + n.y * originEps,
                                 verts[i].pos.z + n.z * originEps};
            float blocked = 0.f;
            for (unsigned r = 0; r < kRays; ++r) {
                const Vec3 ld = localDirs[r];
                const Vec3 dir = {tangent.x * ld.x + bitangent.x * ld.y + n.x * ld.z,
                                  tangent.y * ld.x + bitangent.y * ld.y + n.y * ld.z,
                                  tangent.z * ld.x + bitangent.z * ld.y + n.z * ld.z};
                const float t = bvh.traceClosest(origin, dir, tMin, maxDist);
                if (t < maxDist) {
                    if (t <= localFullDist) {
                        blocked += 1.f;
                    } else {
                        const float farFrac = (t - localFullDist) / std::max(maxDist - localFullDist, 0.001f);
                        blocked += 0.80f * (1.f - farFrac);
                    }
                }
            }
            const float raw = std::clamp(1.f - blocked / float(kRays), 0.02f, 1.f);
            vis[i] = std::pow(raw, 1.32f);
        }
    };

    const unsigned hw = std::thread::hardware_concurrency();
    const unsigned threads = verts.size() >= 2048 ? std::min(hw ? hw : 4u, 8u) : 1u;
    if (threads <= 1) {
        evalRange(0, verts.size());
    } else {
        std::vector<std::thread> workers;
        workers.reserve(threads);
        const size_t chunk = (verts.size() + threads - 1) / threads;
        for (unsigned t = 0; t < threads; ++t) {
            const size_t b = size_t(t) * chunk;
            if (b >= verts.size()) break;
            const size_t e = std::min(verts.size(), b + chunk);
            workers.emplace_back(evalRange, b, e);
        }
        for (auto &w : workers) w.join();
    }

    // Weld sky visibility across coincident split-normal terrain facets and UV seams
    // while preserving crisp architectural ~90-degree creases on forts and walls.
    struct QuantPos {
        int32_t x, y, z;
        bool operator==(const QuantPos &o) const { return x == o.x && y == o.y && z == o.z; }
    };
    struct QuantHash {
        size_t operator()(const QuantPos &p) const {
            size_t h = uint32_t(p.x) * 0x9e3779b1u;
            h ^= uint32_t(p.y) + 0x85ebca6bu + (h << 6) + (h >> 2);
            h ^= uint32_t(p.z) + 0xc2b2ae35u + (h << 6) + (h >> 2);
            return h;
        }
    };
    struct PosAccum {
        Vec3 normalSum{0.f, 0.f, 0.f};
        float visSum = 0.f;
        uint32_t count = 0;
    };
    auto quantize = [](Vec3 p) -> QuantPos {
        return {static_cast<int32_t>(std::lround(double(p.x) * 1000.0)),
                static_cast<int32_t>(std::lround(double(p.y) * 1000.0)),
                static_cast<int32_t>(std::lround(double(p.z) * 1000.0))};
    };
    std::unordered_map<QuantPos, PosAccum, QuantHash> groups;
    groups.reserve(verts.size());
    for (size_t i = 0; i < verts.size(); ++i) {
        auto &g = groups[quantize(verts[i].pos)];
        const Vec3 n = detail::normalize(verts[i].norm);
        g.normalSum = {g.normalSum.x + n.x, g.normalSum.y + n.y, g.normalSum.z + n.z};
        g.visSum += vis[i];
        ++g.count;
    }
    for (size_t i = 0; i < verts.size(); ++i) {
        const auto it = groups.find(quantize(verts[i].pos));
        if (it == groups.end() || it->second.count <= 1) continue;
        const Vec3 meanN = detail::normalize(it->second.normalSum);
        const Vec3 n = detail::normalize(verts[i].norm);
        if (detail::dot(n, meanN) > 0.48f) {
            vis[i] = it->second.visSum / float(it->second.count);
        }
    }
    return vis;
}

} // namespace storm_geom_ao
