// mesh_query.cpp - 壁厚射线估算 + 结构边线（P6）
#include "mesh_query.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace step {

namespace {

inline Vec3 operator-(const Vec3& a, const Vec3& b) { return Vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3 operator+(const Vec3& a, const Vec3& b) { return Vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vec3 operator*(const Vec3& a, double s) { return Vec3(a.x * s, a.y * s, a.z * s); }
inline double dot3(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross3(const Vec3& a, const Vec3& b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
inline Vec3 unit3(const Vec3& v) {
    const double L = std::sqrt(dot3(v, v));
    return L > 0 ? Vec3(v.x / L, v.y / L, v.z / L) : Vec3(0, 0, 1);
}

// ---------------------------------------------------------------- BVH
struct Node {
    float mn[3], mx[3];
    int32_t left = -1, right = -1;
    uint32_t start = 0, count = 0;
};

struct BVH {
    const Mesh* mesh = nullptr;
    std::vector<Node> nodes;
    std::vector<uint32_t> order;

    void build(const Mesh& m) {
        mesh = &m;
        order.resize(m.tris.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = (uint32_t)i;
        nodes.clear();
        nodes.reserve(m.tris.size() * 2 + 8);
        if (!order.empty()) buildRec(0, (uint32_t)order.size());
    }

    int32_t buildRec(uint32_t start, uint32_t count) {
        const int32_t idx = (int32_t)nodes.size();
        nodes.push_back(Node{});
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t i = start; i < start + count; ++i) {
            const Tri& t = mesh->tris[order[i]];
            const Vec3* vs[3] = {&t.a, &t.b, &t.c};
            for (const Vec3* v : vs) {
                const double c[3] = {v->x, v->y, v->z};
                for (int k = 0; k < 3; ++k) {
                    if (c[k] < mn[k]) mn[k] = (float)c[k];
                    if (c[k] > mx[k]) mx[k] = (float)c[k];
                }
            }
        }
        Node& n = nodes[(size_t)idx];
        std::copy(mn, mn + 3, n.mn);
        std::copy(mx, mx + 3, n.mx);
        n.start = start;
        n.count = count;
        if (count <= 8) return idx;

        int axis = 0;
        for (int k = 1; k < 3; ++k) if (mx[k] - mn[k] > mx[axis] - mn[axis]) axis = k;
        const uint32_t mid = count / 2;
        std::nth_element(order.begin() + start, order.begin() + start + mid,
                         order.begin() + start + count, [&](uint32_t ia, uint32_t ib) {
                             const Tri& a = mesh->tris[ia];
                             const Tri& b = mesh->tris[ib];
                             const double ca = (&a.a.x)[axis] + (&a.b.x)[axis] + (&a.c.x)[axis];
                             const double cb = (&b.a.x)[axis] + (&b.b.x)[axis] + (&b.c.x)[axis];
                             return ca < cb;
                         });
        const int32_t l = buildRec(start, mid);
        const int32_t r = buildRec(start + mid, count - mid);
        nodes[(size_t)idx].left = l;
        nodes[(size_t)idx].right = r;
        return idx;
    }

    // Möller–Trumbore；命中返回 true 并给出最近 t
    bool raycast(const Vec3& o, const Vec3& d, double tmin, double tmax, double& tHit) const {
        bool hit = false;
        tHit = tmax;
        if (nodes.empty()) return false;
        int32_t stack[128];
        int sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& n = nodes[(size_t)stack[--sp]];
            if (!slabHit(n, o, d, tHit)) continue;
            if (n.left < 0) {
                for (uint32_t i = n.start; i < n.start + n.count; ++i) {
                    double t = 0;
                    if (triHit(mesh->tris[order[i]], o, d, tmin, tHit, t)) {
                        tHit = t;
                        hit = true;
                    }
                }
            } else if (sp + 2 <= 128) {
                stack[sp++] = n.left;
                stack[sp++] = n.right;
            }
        }
        return hit;
    }

    static bool slabHit(const Node& n, const Vec3& o, const Vec3& d, double tmax) {
        double t0 = 0.0, t1 = tmax;
        const double org[3] = {o.x, o.y, o.z};
        const double dir[3] = {d.x, d.y, d.z};
        for (int k = 0; k < 3; ++k) {
            if (std::fabs(dir[k]) < 1e-12) {
                if (org[k] < n.mn[k] || org[k] > n.mx[k]) return false;
                continue;
            }
            const double inv = 1.0 / dir[k];
            double ta = (n.mn[k] - org[k]) * inv;
            double tb = (n.mx[k] - org[k]) * inv;
            if (ta > tb) std::swap(ta, tb);
            if (ta > t0) t0 = ta;
            if (tb < t1) t1 = tb;
            if (t0 > t1) return false;
        }
        return true;
    }

    static bool triHit(const Tri& t, const Vec3& o, const Vec3& d, double tmin, double tmax,
                       double& tOut) {
        const Vec3 e1 = t.b - t.a, e2 = t.c - t.a;
        const Vec3 p = cross3(d, e2);
        const double det = dot3(e1, p);
        if (std::fabs(det) < 1e-12) return false;
        const double inv = 1.0 / det;
        const Vec3 tv = o - t.a;
        const double u = dot3(tv, p) * inv;
        if (u < -1e-9 || u > 1.0 + 1e-9) return false;
        const Vec3 q = cross3(tv, e1);
        const double v = dot3(d, q) * inv;
        if (v < -1e-9 || u + v > 1.0 + 1e-9) return false;
        const double t0 = dot3(e2, q) * inv;
        if (t0 < tmin || t0 > tmax) return false;
        tOut = t0;
        return true;
    }
};

// 顶点量化（0.01 mm 网格）用于边归并
inline uint64_t vertKey(const Vec3& v) {
    auto q = [](double x) -> int64_t { return (int64_t)std::llround(x * 100.0); };
    const uint64_t a = (uint64_t)(q(v.x) & 0x1FFFFF);
    const uint64_t b = (uint64_t)(q(v.y) & 0x1FFFFF);
    const uint64_t c = (uint64_t)(q(v.z) & 0x1FFFFF);
    return (a << 42) ^ (b << 21) ^ c;
}
inline uint64_t edgeKey(uint64_t a, uint64_t b) {
    if (a > b) std::swap(a, b);
    uint64_t h = a * 0x9E3779B97F4A7C15ull ^ (b + 0x165667B19E3779F9ull);
    h ^= h >> 29;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 32;
    return h;
}

} // namespace

double estimateWallThickness(const Mesh& mesh, size_t samples, double* minOut) {
    if (minOut) *minOut = 0.0;
    if (mesh.tris.size() < 8) return 0.0;

    BVH bvh;
    bvh.build(mesh);

    // 采样步长：均匀铺满整个模型
    const size_t N = mesh.tris.size();
    const size_t want = samples ? samples : 4000;
    const size_t stride = N > want ? (N + want - 1) / want : 1;
    const double eps = 1e-4;

    std::vector<double> hits;
    hits.reserve(want);
    double minHit = 1e30;
    for (size_t i = 0; i < N; i += stride) {
        const Tri& t = mesh.tris[i];
        const Vec3 c = (t.a + t.b + t.c) * (1.0 / 3.0);
        Vec3 n = unit3(cross3(t.b - t.a, t.c - t.a));
        if (!(n.x == n.x)) continue;
        // 法线朝向不定，两个方向都打，取较近的有效命中
        double best = 1e30;
        for (int s = 0; s < 2; ++s) {
            const Vec3 dir = s == 0 ? Vec3(-n.x, -n.y, -n.z) : n;
            double tHit = 0;
            if (bvh.raycast(c + dir * eps, dir, eps * 10.0, 1e9, tHit) && tHit < best) best = tHit;
        }
        if (best < 1e29) {
            hits.push_back(best);
            if (best < minHit) minHit = best;
        }
    }
    if (hits.empty()) return 0.0;
    std::sort(hits.begin(), hits.end());
    if (minOut && minHit < 1e29) *minOut = minHit;
    // 取 25% 分位：比中位数更能代表「壁厚」，又不被极薄尖角带偏
    return hits[hits.size() / 4];
}

std::vector<Line> buildFeatureEdges(const Mesh& mesh, double deg, size_t maxTris) {
    std::vector<Line> out;
    if (mesh.tris.size() > maxTris) return out;
    const double cosLim = std::cos(deg * 3.14159265358979323846 / 180.0);

    struct Rec { Vec3 n; uint32_t count; };
    std::unordered_map<uint64_t, Rec> emap;
    emap.reserve(mesh.tris.size() * 3);

    for (const Tri& t : mesh.tris) {
        Vec3 n = unit3(cross3(t.b - t.a, t.c - t.a));
        const uint64_t ka = vertKey(t.a), kb = vertKey(t.b), kc = vertKey(t.c);
        const uint64_t keys[3][2] = {{ka, kb}, {kb, kc}, {kc, ka}};
        const Vec3* pts[3][2] = {{&t.a, &t.b}, {&t.b, &t.c}, {&t.c, &t.a}};
        for (int e = 0; e < 3; ++e) {
            const uint64_t k = edgeKey(keys[e][0], keys[e][1]);
            auto it = emap.find(k);
            if (it == emap.end()) {
                emap.emplace(k, Rec{n, 1});
            } else {
                const double d = dot3(it->second.n, n);
                if (it->second.count == 1 && d < cosLim) {
                    Line l;
                    l.a = *pts[e][0];
                    l.b = *pts[e][1];
                    l.ctr = (l.a + l.b) * 0.5;
                    out.push_back(l);
                }
                it->second.count = 2;
            }
        }
    }
    return out;
}

} // namespace step
