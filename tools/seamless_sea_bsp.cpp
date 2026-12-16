// Offline O(N log N) spatial k-d + radial-fan + triangle-plane BSP builder for Storm GEOM.
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Vec3 {
    float x, y, z;
    float& operator[](int i) { return i == 0 ? x : (i == 1 ? y : z); }
    float operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

struct TriData {
    Vec3 p[3];
    Vec3 n;
    float pd;
    float lo[3], hi[3], mid[3];
};

struct Node {
    Vec3 n{0.f, 1.f, 0.f};
    float pd = 0.f;
    std::vector<uint32_t> faces;
    std::unique_ptr<Node> left;
    std::unique_ptr<Node> right;
};

constexpr size_t kMaxBspFaces = 262000;   // GEOM trgclip capacity is 65536 * 4 = 262144
constexpr size_t kClipFaceBudget = 220000; // Leave headroom for planar leaf splits
constexpr int kMaxBspDepth = 215;          // GEOM _stack / VOL capacity is 256

struct Builder {
    std::vector<TriData> tris;

    int add_tri(const Vec3& p0, const Vec3& p1, const Vec3& p2) {
        const double ux = double(p1.x) - p0.x, uy = double(p1.y) - p0.y, uz = double(p1.z) - p0.z;
        const double vx = double(p2.x) - p0.x, vy = double(p2.y) - p0.y, vz = double(p2.z) - p0.z;
        const double nx = uy * vz - uz * vy;
        const double ny = uz * vx - ux * vz;
        const double nz = ux * vy - uy * vx;
        const double l2 = nx * nx + ny * ny + nz * nz;
        if (l2 < 1e-12) return -1;
        if (tris.size() >= kMaxBspFaces) {
            throw std::runtime_error("BSP face count exceeds GEOM trgclip capacity (" + std::to_string(tris.size()) + ")");
        }
        const double inv = 1.0 / std::sqrt(l2);
        TriData t{};
        t.p[0] = p0; t.p[1] = p1; t.p[2] = p2;
        t.n = {float(nx * inv), float(ny * inv), float(nz * inv)};
        const double nl = std::sqrt(double(t.n.x) * t.n.x + double(t.n.y) * t.n.y + double(t.n.z) * t.n.z);
        if (nl > 1e-9) {
            t.n.x = float(t.n.x / nl);
            t.n.y = float(t.n.y / nl);
            t.n.z = float(t.n.z / nl);
        }
        const double cx = (double(p0.x) + p1.x + p2.x) / 3.0;
        const double cy = (double(p0.y) + p1.y + p2.y) / 3.0;
        const double cz = (double(p0.z) + p1.z + p2.z) / 3.0;
        t.pd = float(double(t.n.x) * cx + double(t.n.y) * cy + double(t.n.z) * cz);
        for (int ax = 0; ax < 3; ++ax) {
            t.lo[ax] = std::min({p0[ax], p1[ax], p2[ax]});
            t.hi[ax] = std::max({p0[ax], p1[ax], p2[ax]});
            t.mid[ax] = 0.5f * (t.lo[ax] + t.hi[ax]);
        }
        const int idx = int(tris.size());
        tris.push_back(t);
        return idx;
    }

    static std::vector<Vec3> clip_poly(const TriData& tri, const Vec3& n, float pd, double tol, bool keep_pos) {
        std::vector<Vec3> out;
        out.reserve(4);
        double d[3];
        for (int i = 0; i < 3; ++i)
            d[i] = double(n.x) * tri.p[i].x + double(n.y) * tri.p[i].y + double(n.z) * tri.p[i].z - double(pd);
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            const Vec3& a = tri.p[i];
            const Vec3& b = tri.p[j];
            const double da = d[i], db = d[j];
            if (keep_pos ? (da >= -tol) : (da <= tol)) out.push_back(a);
            if ((da > tol && db < -tol) || (da < -tol && db > tol)) {
                const double k = da / (da - db);
                Vec3 q{float(a.x + k * (b.x - a.x)),
                       float(a.y + k * (b.y - a.y)),
                       float(a.z + k * (b.z - a.z))};
                if (n.x == 1.f && n.y == 0.f && n.z == 0.f) q.x = pd;
                else if (n.x == 0.f && n.y == 1.f && n.z == 0.f) q.y = pd;
                else if (n.x == 0.f && n.y == 0.f && n.z == 1.f) q.z = pd;
                out.push_back(q);
            }
        }
        return out;
    }

    void split_tri(uint32_t face, const Vec3& n, float pd, double tol,
                   std::vector<uint32_t>& left_out, std::vector<uint32_t>& right_out) {
        const TriData copy = tris[face];
        for (int side = 0; side < 2; ++side) {
            const auto poly = clip_poly(copy, n, pd, tol, side == 1);
            auto& dst = (side == 0) ? left_out : right_out;
            for (size_t i = 1; i + 1 < poly.size(); ++i) {
                const int idx = add_tri(poly[0], poly[i], poly[i + 1]);
                if (idx >= 0) dst.push_back(uint32_t(idx));
            }
        }
    }

    std::unique_ptr<Node> chain_coplanar(const Vec3& n, float pd, const std::vector<uint32_t>& cop,
                                         size_t off, std::unique_ptr<Node> l, std::unique_ptr<Node> r, int depth) {
        if (depth >= kMaxBspDepth) throw std::runtime_error("BSP coplanar chain depth exceeds GEOM stack capacity");
        auto node = std::make_unique<Node>();
        node->n = n; node->pd = pd;
        if (cop.size() - off <= 15) {
            node->faces.assign(cop.begin() + off, cop.end());
            node->left = std::move(l);
            node->right = std::move(r);
            return node;
        }
        node->faces.assign(cop.begin() + off, cop.begin() + off + 15);
        node->left = chain_coplanar(n, pd, cop, off + 15, std::move(l), nullptr, depth + 1);
        node->right = std::move(r);
        return node;
    }

    std::unique_ptr<Node> build_planar_leaf(const std::vector<uint32_t>& ids, int depth) {
        if (ids.empty()) return nullptr;
        if (depth >= kMaxBspDepth) throw std::runtime_error("BSP planar depth exceeds GEOM stack capacity");
        const size_t n_ids = ids.size();
        if (n_ids == 1) {
            auto leaf = std::make_unique<Node>();
            leaf->n = tris[ids[0]].n;
            leaf->pd = tris[ids[0]].pd;
            leaf->faces = ids;
            return leaf;
        }
        double coord_mag = 1.0;
        for (uint32_t f : ids) {
            for (int ax = 0; ax < 3; ++ax) {
                coord_mag = std::max(coord_mag, std::fabs(double(tris[f].lo[ax])));
                coord_mag = std::max(coord_mag, std::fabs(double(tris[f].hi[ax])));
            }
        }
        std::vector<uint32_t> choices;
        if (n_ids <= 12) choices = ids;
        else for (int j = 0; j < 12; ++j) choices.push_back(ids[(j * (n_ids - 1) + 5) / 11]);

        double best_score = 1e30;
        Vec3 best_n{}; float best_pd = 0.f; double best_tol = 1e-4;
        std::vector<uint32_t> bl, br, bm, bstrad;
        for (uint32_t cand : choices) {
            const Vec3 n = tris[cand].n;
            const float pd = tris[cand].pd;
            const double tol = std::max(1e-4, 32.0 * double(FLT_EPSILON) * (coord_mag + std::fabs(double(pd))));
            std::vector<uint32_t> l, r, m, strad;
            for (uint32_t f : ids) {
                if (f == cand) { m.push_back(f); continue; }
                const auto& t = tris[f];
                double lo = 1e30, hi = -1e30;
                for (int k = 0; k < 3; ++k) {
                    const double d = double(n.x)*t.p[k].x + double(n.y)*t.p[k].y + double(n.z)*t.p[k].z - double(pd);
                    if (d < lo) lo = d;
                    if (d > hi) hi = d;
                }
                if (lo >= -tol && hi <= tol) m.push_back(f);
                else if (hi <= tol) l.push_back(f);
                else if (lo >= -tol) r.push_back(f);
                else strad.push_back(f);
            }
            const double score = 4.0 * double(strad.size()) + std::abs(double(l.size()) - double(r.size())) - 0.5 * double(m.size());
            if (score < best_score) {
                best_score = score; best_n = n; best_pd = pd; best_tol = tol;
                bl = std::move(l); br = std::move(r); bm = std::move(m); bstrad = std::move(strad);
            }
        }
        if (!bstrad.empty()) {
            if (n_ids <= 4) {
                for (uint32_t f : bstrad) { bl.push_back(f); br.push_back(f); }
            } else {
                for (uint32_t f : bstrad) split_tri(f, best_n, best_pd, best_tol, bl, br);
            }
        }
        auto ln = bl.empty() ? nullptr : build_planar_leaf(bl, depth + 1);
        auto rn = br.empty() ? nullptr : build_planar_leaf(br, depth + 1);
        return chain_coplanar(best_n, best_pd, bm, 0, std::move(ln), std::move(rn), depth);
    }

    static std::vector<float> cands(const std::vector<float>& ord, float box_lo, float box_hi) {
        std::vector<float> out;
        out.push_back(0.5f * (box_lo + box_hi));
        const size_t n = ord.size();
        for (double q : {0.5, 0.35, 0.65, 0.2, 0.8}) {
            const size_t idx = std::min(n - 1, size_t(double(n) * q));
            const float v = ord[idx];
            size_t j = idx; while (j > 0 && ord[j] == v) --j;
            if (ord[j] < v) out.push_back(0.5f * (ord[j] + v));
            size_t k = idx; while (k + 1 < n && ord[k] == v) ++k;
            if (ord[k] > v) out.push_back(0.5f * (v + ord[k]));
            out.push_back(v);
        }
        std::vector<float> dedup;
        for (float v : out) {
            bool s = false;
            for (float u : dedup) if (u == v) { s = true; break; }
            if (!s) dedup.push_back(v);
        }
        return dedup;
    }

    std::unique_ptr<Node> build_kd(const std::vector<uint32_t>& ids, int depth) {
        const size_t n_ids = ids.size();
        if (n_ids <= 3 || depth >= 56) return build_planar_leaf(ids, depth);

        float box_lo[3] = {1e30f, 1e30f, 1e30f}, box_hi[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t f : ids) {
            for (int ax = 0; ax < 3; ++ax) {
                if (tris[f].lo[ax] < box_lo[ax]) box_lo[ax] = tris[f].lo[ax];
                if (tris[f].hi[ax] > box_hi[ax]) box_hi[ax] = tris[f].hi[ax];
            }
        }
        const double coord_mag = std::max({std::fabs(double(box_lo[0])), std::fabs(double(box_hi[0])),
                                           std::fabs(double(box_lo[1])), std::fabs(double(box_hi[1])),
                                           std::fabs(double(box_lo[2])), std::fabs(double(box_hi[2])), 1.0});
        const double min_span = std::max(1e-3, 128.0 * double(FLT_EPSILON) * coord_mag);

        struct AS { float span; int ax; };
        std::array<AS, 3> spans = {{{box_hi[0] - box_lo[0], 0}, {box_hi[2] - box_lo[2], 2}, {box_hi[1] - box_lo[1], 1}}};
        std::sort(spans.begin(), spans.end(), [](const AS& a, const AS& b) { return a.span > b.span; });
        static const Vec3 kAx[3] = {{1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}};

        bool has_best = false; double best_cost = 1e30;
        Vec3 best_n{}; float best_pd = 0.f;
        std::vector<uint32_t> bl, br, bc;

        const double max_sum = (n_ids > 512) ? (double(n_ids) * 1.14 + 4.0)
                             : ((n_ids > 64) ? (double(n_ids) * 1.25 + 4.0) : (double(n_ids) * 1.45 + 4.0));
        const size_t max_child = std::min<size_t>(n_ids - 1, std::max<size_t>(2, size_t(double(n_ids) * 0.88 + 1)));

        auto eval = [&](const Vec3& n, float pd) {
            const double tol = std::max(1e-4, 32.0 * double(FLT_EPSILON) * (coord_mag + std::fabs(double(pd))));
            std::vector<uint32_t> l, r, cop;
            size_t strad = 0;
            for (uint32_t f : ids) {
                const auto& t = tris[f];
                double lo = 1e30, hi = -1e30;
                for (int k = 0; k < 3; ++k) {
                    const double d = double(n.x)*t.p[k].x + double(n.y)*t.p[k].y + double(n.z)*t.p[k].z - double(pd);
                    if (d < lo) lo = d;
                    if (d > hi) hi = d;
                }
                if (lo >= -tol && hi <= tol) cop.push_back(f);
                else if (hi <= tol) l.push_back(f);
                else if (lo >= -tol) r.push_back(f);
                else { l.push_back(f); r.push_back(f); ++strad; }
            }
            if (!cop.empty() && l.empty() && r.empty()) {
                has_best = true; best_cost = -1e9; best_n = n; best_pd = pd;
                bl.clear(); br.clear(); bc = std::move(cop);
                return;
            }
            const size_t mx = std::max(l.size(), r.size());
            if ((l.empty() && cop.empty()) || (r.empty() && cop.empty())) return;
            if (mx > max_child || double(l.size() + r.size()) > max_sum) return;
            const double cost = double(mx) + 1.8 * double(strad) - 0.5 * double(cop.size());
            if (!has_best || cost < best_cost) {
                has_best = true; best_cost = cost; best_n = n; best_pd = pd;
                bl = std::move(l); br = std::move(r); bc = std::move(cop);
            }
        };

        std::vector<float> ord; ord.reserve(n_ids);
        for (const auto& sp : spans) {
            if (double(sp.span) <= min_span) continue;
            ord.clear();
            for (uint32_t f : ids) ord.push_back(tris[f].mid[sp.ax]);
            std::sort(ord.begin(), ord.end());
            for (float sv : cands(ord, box_lo[sp.ax], box_hi[sp.ax])) {
                eval(kAx[sp.ax], sv);
                if (has_best && best_cost <= double(n_ids) * 0.53) break;
            }
            if (has_best && best_cost <= double(n_ids) * 0.53) break;
        }
        // Star/fan apex radial split detector for ear-clipped triangulation fans.
        if (!has_best) {
            const double quant = 1.0 / std::max(1e-3, 64.0 * double(FLT_EPSILON) * coord_mag);
            std::map<std::pair<int64_t, int64_t>, std::pair<int, Vec3>> deg;
            const size_t step = std::max<size_t>(1, n_ids / 64);
            for (size_t i = 0; i < n_ids; i += step) {
                for (int k = 0; k < 3; ++k) {
                    const Vec3 p = tris[ids[i]].p[k];
                    const auto key = std::make_pair(int64_t(std::llround(double(p.x) * quant)),
                                                    int64_t(std::llround(double(p.z) * quant)));
                    auto& slot = deg[key];
                    slot.first += 1;
                    slot.second = p;
                }
            }
            Vec3 apex{0.f, 0.f, 0.f};
            int best_deg = 0;
            for (const auto& kv : deg) {
                if (kv.second.first > best_deg) {
                    best_deg = kv.second.first;
                    apex = kv.second.second;
                }
            }
            if (best_deg >= 2) {
                std::vector<double> angs;
                angs.reserve(n_ids);
                for (uint32_t f : ids) {
                    const double cx = (double(tris[f].p[0].x) + tris[f].p[1].x + tris[f].p[2].x) / 3.0 - apex.x;
                    const double cz = (double(tris[f].p[0].z) + tris[f].p[1].z + tris[f].p[2].z) / 3.0 - apex.z;
                    if (cx * cx + cz * cz > min_span * min_span) angs.push_back(std::atan2(cz, cx));
                }
                if (angs.size() >= 2) {
                    std::sort(angs.begin(), angs.end());
                    for (double q : {0.5, 0.35, 0.65, 0.25, 0.75}) {
                        const double th = angs[std::min(angs.size() - 1, size_t(double(angs.size()) * q))];
                        Vec3 nu{float(-std::sin(th)), 0.f, float(std::cos(th))};
                        const float nl = std::sqrt(nu.x * nu.x + nu.z * nu.z);
                        nu.x /= nl; nu.z /= nl;
                        const float pd = float(double(nu.x) * apex.x + double(nu.z) * apex.z);
                        eval(nu, pd);
                        if (has_best && best_cost <= double(n_ids) * 0.55) break;
                    }
                }
            }
        }
        if (has_best) {
            auto ln = bl.empty() ? nullptr : build_kd(bl, depth + 1);
            auto rn = br.empty() ? nullptr : build_kd(br, depth + 1);
            return chain_coplanar(best_n, best_pd, bc, 0, std::move(ln), std::move(rn), depth);
        }
        if (double(spans[0].span) <= min_span * 2.0 || tris.size() + 2 * n_ids >= kClipFaceBudget)
            return build_planar_leaf(ids, depth);

        const int ax = spans[0].ax;
        const float sv = 0.5f * (box_lo[ax] + box_hi[ax]);
        const Vec3 n = kAx[ax];
        const double tol = std::max(1e-4, 32.0 * double(FLT_EPSILON) * (coord_mag + std::fabs(double(sv))));
        std::vector<uint32_t> l, r, cop;
        for (uint32_t f : ids) {
            const float lo = tris[f].lo[ax], hi = tris[f].hi[ax];
            if (lo >= sv - tol && hi <= sv + tol) cop.push_back(f);
            else if (hi <= sv + tol) l.push_back(f);
            else if (lo >= sv - tol) r.push_back(f);
            else split_tri(f, n, sv, tol, l, r);
        }
        auto ln = l.empty() ? nullptr : build_kd(l, depth + 1);
        auto rn = r.empty() ? nullptr : build_kd(r, depth + 1);
        return chain_coplanar(n, sv, cop, 0, std::move(ln), std::move(rn), depth);
    }
};

struct Slot { uint8_t bytes[24]{}; };

uint32_t reserve_node(const Node* node, std::vector<Slot>& slots) {
    const uint32_t index = uint32_t(slots.size());
    const int face_bytes = int(node->faces.size()) * 3;
    const int extra = face_bytes > 4 ? (face_bytes - 4 + 23) / 24 : 0;
    slots.resize(slots.size() + 1 + size_t(extra));
    return index;
}

void store_node(uint32_t index, const Node* node, std::vector<Slot>& slots) {
    const bool has_left = (node->left != nullptr);
    const bool has_right = (node->right != nullptr);
    const uint32_t li = has_left ? reserve_node(node->left.get(), slots) : 0;
    const uint32_t ri = has_right ? reserve_node(node->right.get(), slots) : 0;
    const uint32_t base = has_left ? li : (has_right ? (ri - 1) : 0);
    const uint32_t right_delta = has_right ? (ri - base) : 0;
    if (right_delta > 3) throw std::runtime_error("Native BSP child offset overflow");
    if (node->faces.size() > 15) throw std::runtime_error("Native BSP node face count > 15");
    if (base >= (1u << 22)) {
        throw std::runtime_error("Native BSP 22-bit child index overflow (slots=" + std::to_string(slots.size()) + ")");
    }

    const uint32_t bits = base | (uint32_t(has_left) << 23) | (uint32_t(node->faces.size()) << 24) | (right_delta << 28);
    std::memcpy(slots[index].bytes + 0, &node->n.x, 4);
    std::memcpy(slots[index].bytes + 4, &node->n.y, 4);
    std::memcpy(slots[index].bytes + 8, &node->n.z, 4);
    std::memcpy(slots[index].bytes + 12, &node->pd, 4);
    std::memcpy(slots[index].bytes + 16, &bits, 4);

    if (!node->faces.empty()) {
        std::vector<uint8_t> payload;
        payload.reserve(node->faces.size() * 3);
        for (uint32_t f : node->faces) {
            payload.push_back(uint8_t(f & 0xff));
            payload.push_back(uint8_t((f >> 8) & 0xff));
            payload.push_back(uint8_t((f >> 16) & 0xff));
        }
        const size_t head_len = std::min<size_t>(4, payload.size());
        std::memcpy(slots[index].bytes + 20, payload.data(), head_len);
        for (size_t off = 4; off < payload.size(); ++off)
            slots[index + 1 + (off - 4) / 24].bytes[(off - 4) % 24] = payload[off];
    }
    if (has_left) store_node(li, node->left.get(), slots);
    if (has_right) store_node(ri, node->right.get(), slots);
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Usage: seamless_sea_bsp <input.bin> <output.bin>");
        std::ifstream in(argv[1], std::ios::binary);
        if (!in) throw std::runtime_error("Cannot open BSP input");
        uint32_t count = 0;
        in.read(reinterpret_cast<char*>(&count), 4);
        if (!in || count == 0) throw std::runtime_error("Empty BSP input");
        std::vector<float> raw(size_t(count) * 9);
        in.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size() * sizeof(float)));
        if (!in) throw std::runtime_error("Truncated BSP input");

        Builder builder;
        builder.tris.reserve(std::min<size_t>(kMaxBspFaces, size_t(count) * 2));
        for (uint32_t i = 0; i < count; ++i) {
            const float* p = &raw[size_t(i) * 9];
            builder.add_tri({p[0], p[1], p[2]}, {p[3], p[4], p[5]}, {p[6], p[7], p[8]});
        }
        if (builder.tris.empty()) throw std::runtime_error("No non-degenerate collision triangles");

        std::vector<uint32_t> root_ids(builder.tris.size());
        for (size_t i = 0; i < root_ids.size(); ++i) root_ids[i] = uint32_t(i);
        auto tree = builder.build_kd(root_ids, 0);

        std::vector<Slot> slots;
        slots.reserve(builder.tris.size() * 2);
        const uint32_t root_idx = reserve_node(tree.get(), slots);
        store_node(root_idx, tree.get(), slots);
        if (slots.size() >= (1u << 22)) {
            throw std::runtime_error("BSP node count exceeds 22-bit capacity (" + std::to_string(slots.size()) + ")");
        }

        const int32_t nnodes = int32_t(slots.size());
        const int32_t ntris = int32_t(builder.tris.size());
        const int32_t nverts = ntris * 3;

        std::ofstream out(argv[2], std::ios::binary);
        if (!out) throw std::runtime_error("Cannot open BSP output");
        out.write(reinterpret_cast<const char*>(&nnodes), 4);
        out.write(reinterpret_cast<const char*>(&nverts), 4);
        out.write(reinterpret_cast<const char*>(&ntris), 4);
        out.write(reinterpret_cast<const char*>(slots.data()), std::streamsize(slots.size() * sizeof(Slot)));
        for (const auto& t : builder.tris)
            out.write(reinterpret_cast<const char*>(t.p), 3 * sizeof(Vec3));
        std::vector<uint8_t> indices(size_t(nverts) * 3);
        for (uint32_t i = 0; i < uint32_t(nverts); ++i) {
            indices[size_t(i) * 3 + 0] = uint8_t(i & 0xff);
            indices[size_t(i) * 3 + 1] = uint8_t((i >> 8) & 0xff);
            indices[size_t(i) * 3 + 2] = uint8_t((i >> 16) & 0xff);
        }
        out.write(reinterpret_cast<const char*>(indices.data()), std::streamsize(indices.size()));
        if (!out) throw std::runtime_error("BSP output write failed");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
