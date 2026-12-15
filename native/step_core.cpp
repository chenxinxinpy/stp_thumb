// step_core.cpp - STEP(AP203/214/242) B-rep -> 32bpp BGRA 位图
// 纯 C++17 标准库。算法与 step_thumb.py 逐行对应，便于回归对照。
#include "step_core.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <optional>
#include <stdio.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <wchar.h>

namespace step {

// ------------------------------------------------------------------ 向量工具
static inline Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
static inline Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
static inline Vec3 mul(Vec3 a, double k) { return {a.x*k, a.y*k, a.z*k}; }
static inline double dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x};
}
static inline Vec3 norm(Vec3 a) {
    double d = std::sqrt(dot(a, a));
    return d > 1e-12 ? mul(a, 1.0/d) : Vec3(0.0, 0.0, 1.0);
}
static inline double dist(Vec3 a, Vec3 b) { return std::sqrt(std::max(dot(sub(a,b), sub(a,b)), 0.0)); }
static inline bool close(Vec3 a, Vec3 b, double tol) { return dot(sub(a,b), sub(a,b)) < tol*tol; }
static inline bool validTri(const Tri& t) {
    Vec3 n = cross(sub(t.b,t.a), sub(t.c,t.a));
    return dot(n,n) > 1e-14;
}
static inline bool isSpace(char c) { return c==' '||c=='\t'||c=='\r'||c=='\n'; }

// ------------------------------------------------------------------ STEP 词法层
// P1 结构化解析：零拷贝 token + 密集 ID 表 + 参数 arena。
//   · 通道一：只扫实体边界与实体名（不碰参数），建立 id -> 边界 的索引；
//   · 通道二：从「面」和「装配根」出发做引用闭包，只为可达实体解析参数；
//     曲面类实体（*_SURFACE / PLANE）只取名字、不展开参数 —— 它们的控制点
//     对缩略图没有用，却是 B 样条文件里最大的一块开销。
// 与旧实现（STEPCORE_LAB 下保留）输出必须逐字节一致，见 tests/selftest.cpp。
enum class VT : uint8_t { Null, Ref, Num, Str, List, Enum };

struct Value {
    VT t = VT::Null;
    int32_t ref = 0;         // Ref
    double num = 0.0;        // Num
    uint32_t off = 0, len = 0;      // Str/Enum：原文区间（惰性取值/反转义）
    uint32_t begin = 0, end = 0;    // List：arena 区间 [begin,end)
};

struct Entity {
    uint32_t kindOff = 0, kindLen = 0;
    uint32_t argBegin = 0, argEnd = 0;
    bool present = false;
    bool parsed = false;
};

struct Entities {
    const char* p = nullptr;        // 指向外部文本（buildMesh 的入参，生命周期足够）
    size_t n = 0;
    size_t presentCount = 0;        // 出现的实体数（与旧实现 e.size() 口径一致）
    size_t parsedCount = 0;         // 真正解析了参数的实体数
    std::vector<Entity> ents;       // 按 id 直接索引
    std::vector<Value> arena;       // 所有实体的参数值，按解析顺序追加

    const Entity* get(int id) const {
        if (id < 0 || (size_t)id >= ents.size()) return nullptr;
        const Entity& e = ents[(size_t)id];
        return e.present ? &e : nullptr;
    }
    size_t size() const { return presentCount; }
};

// 实体名视图（不分配）
struct KindRef {
    const char* p = nullptr;
    uint32_t n = 0;
    bool empty() const { return n == 0; }
};

static inline char upc(char c) { return (char)std::toupper((unsigned char)c); }

static KindRef kindOf(const Entities& E, int id) {
    const Entity* e = E.get(id);
    if (!e) return KindRef{};
    return KindRef{E.p + e->kindOff, e->kindLen};
}

static bool kEq(KindRef k, const char* s) {
    size_t m = std::strlen(s);
    if (k.n != m) return false;
    for (size_t i = 0; i < m; ++i) if (upc(k.p[i]) != s[i]) return false;
    return true;
}

static bool kHas(KindRef k, const char* s) {
    size_t m = std::strlen(s);
    if (k.n < m) return false;
    for (size_t i = 0; i + m <= k.n; ++i) {
        size_t j = 0;
        for (; j < m; ++j) if (upc(k.p[i + j]) != s[j]) break;
        if (j == m) return true;
    }
    return false;
}

// 参数区间视图：实体参数就是 arena 里的一段
struct Args {
    const Value* p = nullptr;
    uint32_t n = 0;
    const Value& operator[](size_t i) const { return p[i]; }
    size_t size() const { return n; }
    bool empty() const { return n == 0; }
    const Value* begin() const { return p; }
    const Value* end() const { return p + n; }
};

static Args argsOf(const Entities& E, int id) {
    const Entity* e = E.get(id);
    if (!e || !e->parsed) return Args{};
    return Args{E.arena.data() + e->argBegin, e->argEnd - e->argBegin};
}

static inline bool isRef(const Value& v) { return v.t == VT::Ref; }
static inline bool isList(const Value& v) { return v.t == VT::List; }
static inline int refId(const Value& v) { return isRef(v) ? v.ref : -1; }

// List 值的子区间
static Args listOf(const Entities& E, const Value& v) {
    if (v.t != VT::List) return Args{};
    return Args{E.arena.data() + v.begin, v.end - v.begin};
}

// 惰性取文本（只有读字符串/枚举内容时才分配）
static std::string textOf(const Entities& E, const Value& v, bool unescape = false) {
    if (v.off + v.len > E.n) return std::string();
    std::string raw(E.p + v.off, v.len);
    if (!unescape) return raw;
    std::string r;
    r.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        r += raw[i];
        if (raw[i] == '\'' && i + 1 < raw.size() && raw[i + 1] == '\'') ++i;
    }
    return r;
}

static double asNum(const Entities& E, const Value& v, double def = 0.0) {
    if (v.t == VT::Num) return v.num;
    if (v.t == VT::Str || v.t == VT::Enum) {
        std::string s = textOf(E, v);
        char* end = nullptr;
        double d = std::strtod(s.c_str(), &end);
        if (end && *end == '\0') return d;
    }
    return def;
}

static bool truthy(const Entities& E, const Value& v) {
    if (v.t == VT::Str || v.t == VT::Enum) {
        std::string s = textOf(E, v);
        for (char& c : s) c = upc(c);
        return s == ".T." || s == "T" || s == "TRUE" || s == "1";
    }
    if (v.t == VT::Num) return std::to_string(v.num) == "1";
    return false;
}


// 顶层逗号切分：回调式遍历 [a,b)，不建临时数组
template <class F>
static void forEachToken(const char* s, size_t a, size_t b, F&& f) {
    size_t start = a;
    int depth = 0;
    bool instr = false;
    for (size_t i = a; i < b; ++i) {
        char c = s[i];
        if (instr) {
            if (c == '\'') {
                if (i + 1 < b && s[i+1] == '\'') { ++i; continue; }
                instr = false;
            }
        } else {
            if (c == '\'') instr = true;
            else if (c == '(') ++depth;
            else if (c == ')') --depth;
            else if (c == ',' && depth == 0) { f(start, i); start = i + 1; }
        }
    }
    f(start, b);
}

// 数值 token：from_chars 与 strtod 都是「最近可表示值」，实测逐位一致，
// 但快 2 倍（dense 语料 895k 个数值：37ms -> 17ms）。
static bool parseDoubleRange(const char* s, size_t a, size_t b, double& out) {
    if (a >= b) return false;
    const char* p0 = s + a;
    const char* p1 = s + b;
    if (*p0 == '+') { ++p0; if (p0 >= p1) return false; }
#if defined(__cpp_lib_to_chars) || defined(_MSC_VER)
    double d = 0.0;
    auto res = std::from_chars(p0, p1, d);
    if (res.ec != std::errc() || res.ptr != p1) return false;
    out = d;
    return true;
#else
    char buf[64];
    std::string big;
    const char* cstr;
    if (size_t(p1 - p0) < sizeof(buf)) {
        std::memcpy(buf, p0, (size_t)(p1 - p0));
        buf[p1 - p0] = '\0';
        cstr = buf;
    } else {
        big.assign(p0, (size_t)(p1 - p0));
        cstr = big.c_str();
    }
    char* end = nullptr;
    double d = std::strtod(cstr, &end);
    if (!end || *end != '\0') return false;
    out = d;
    return true;
#endif
}

static void parseArgsInto(Entities& E, size_t a, size_t b, uint32_t& beginOut, uint32_t& endOut);

static void parseValueInto(Entities& E, size_t a, size_t b) {
    const char* s = E.p;
    while (a < b && isSpace(s[a])) ++a;
    while (b > a && isSpace(s[b-1])) --b;
    Value v;
    if (a >= b) { E.arena.push_back(v); return; }
    if (b - a == 1 && (s[a] == '*' || s[a] == '$')) { E.arena.push_back(v); return; }
    if (s[a] == '(' && s[b-1] == ')' && b - a >= 2) {
        // 只写占位；子值由 parseArgsInto 的第二遍补齐（保证顶层参数连续）
        v.t = VT::List;
        E.arena.push_back(v);
        return;
    }
    if (s[a] == '\'' && s[b-1] == '\'' && b - a >= 2) {
        v.t = VT::Str;
        v.off = (uint32_t)(a + 1);
        v.len = (uint32_t)(b - a - 2);
        E.arena.push_back(v);
        return;
    }
    if (s[a] == '#') {
        long id = 0;
        bool ok = (a + 1 < b);
        for (size_t i = a + 1; i < b; ++i) {
            if (!std::isdigit((unsigned char)s[i])) { ok = false; break; }
            id = id * 10 + (s[i] - '0');
        }
        if (ok) { v.t = VT::Ref; v.ref = (int)id; E.arena.push_back(v); return; }
        v.t = VT::Str; v.off = (uint32_t)a; v.len = (uint32_t)(b - a);
        E.arena.push_back(v);
        return;
    }
    double d = 0.0;
    if (parseDoubleRange(s, a, b, d)) { v.t = VT::Num; v.num = d; E.arena.push_back(v); return; }
    v.t = (s[a] == '.') ? VT::Enum : VT::Str;
    v.off = (uint32_t)a;
    v.len = (uint32_t)(b - a);
    E.arena.push_back(v);
}

static void parseArgsInto(Entities& E, size_t a, size_t b, uint32_t& beginOut, uint32_t& endOut) {
    // 布局约定：同一实体的「顶层参数」必须在 arena 里连续，嵌套 list 的子值追加在其后。
    // 否则 argsOf() 返回的区间会混进子值，a[2] 之类的位置就会指错。
    const size_t MAXTOP = 512;
    size_t bufA[MAXTOP], bufB[MAXTOP];
    std::vector<std::pair<size_t, size_t>> big;
    size_t cnt = 0;
    forEachToken(E.p, a, b, [&](size_t ta, size_t tb) {
        if (cnt < MAXTOP) { bufA[cnt] = ta; bufB[cnt] = tb; }
        else big.emplace_back(ta, tb);
        ++cnt;
    });
    const size_t top = std::min(cnt, MAXTOP);
    auto tokAt = [&](size_t i, size_t& ta, size_t& tb) {
        if (i < MAXTOP) { ta = bufA[i]; tb = bufB[i]; }
        else { ta = big[i - MAXTOP].first; tb = big[i - MAXTOP].second; }
    };

    beginOut = (uint32_t)E.arena.size();
    for (size_t i = 0; i < cnt; ++i) {          // 第一遍：只写顶层值
        size_t ta = 0, tb = 0;
        tokAt(i, ta, tb);
        parseValueInto(E, ta, tb);
    }
    endOut = (uint32_t)E.arena.size();          // 顶层区间到此为止（之后是子值）

    for (size_t i = 0; i < cnt; ++i) {          // 第二遍：补 list 的子值
        if (E.arena[beginOut + i].t != VT::List) continue;
        size_t ta = 0, tb = 0;
        tokAt(i, ta, tb);
        while (ta < tb && isSpace(E.p[ta])) ++ta;
        while (tb > ta && isSpace(E.p[tb-1])) --tb;
        uint32_t cb = 0, ce = 0;
        parseArgsInto(E, ta + 1, tb - 1, cb, ce);
        E.arena[beginOut + i].begin = cb;
        E.arena[beginOut + i].end = ce;
    }
}

// 曲面类实体只取名字、不展开参数（缩略图不需要曲面求值）
static bool opaqueKind(KindRef k) {
    return kHas(k, "B_SPLINE_SURFACE") || kEq(k, "RATIONAL_B_SPLINE_SURFACE") || kEq(k, "PLANE") ||
           kEq(k, "CYLINDRICAL_SURFACE") || kEq(k, "CONICAL_SURFACE") || kEq(k, "SPHERICAL_SURFACE") ||
           kEq(k, "TOROIDAL_SURFACE") || kEq(k, "SURFACE_OF_REVOLUTION") ||
           kEq(k, "SURFACE_OF_LINEAR_EXTRUSION") || kEq(k, "OFFSET_SURFACE") ||
           kEq(k, "RECTANGULAR_TRIMMED_SURFACE") || kEq(k, "CURVE_BOUNDED_SURFACE");
}

// 通道一 + 通道二。返回的 Entities 只引用入参 text，不持有拷贝。
static Entities parseEntities(const std::string& text) {
    Entities E;
    E.p = text.data();
    E.n = text.size();
    const char* s = E.p;
    const size_t n = E.n;
    E.arena.reserve(text.size() / 24);      // 经验值：1 个参数值 ≈ 24 字节原文

    struct Span { uint32_t kindOff, kindLen, argA, argB; };
    std::vector<Span> spans;                 // 下标 = 实体 id（稀疏，未出现的为 0 长度）
    int maxId = 0;
    size_t i = 0;
    while (i < n) {
        if (s[i] != '#' || i + 1 >= n || !std::isdigit((unsigned char)s[i+1])) { ++i; continue; }
        size_t j = i + 1;
        long id = 0;
        while (j < n && std::isdigit((unsigned char)s[j])) { id = id * 10 + (s[j] - '0'); ++j; }
        size_t k = j;
        while (k < n && isSpace(s[k])) ++k;
        if (k >= n || s[k] != '=') { i = j; continue; }

        // 扫到 depth==0 的分号
        size_t p = k + 1, q = p;
        int depth = 0;
        bool instr = false;
        while (q < n) {
            char c = s[q];
            if (instr) {
                if (c == '\'') {
                    if (q + 1 < n && s[q+1] == '\'') { q += 2; continue; }
                    instr = false;
                }
            } else {
                if (c == '\'') instr = true;
                else if (c == '(') ++depth;
                else if (c == ')') --depth;
                else if (c == ';' && depth == 0) break;
            }
            ++q;
        }
        size_t bs = p, be = q;
        while (bs < be && isSpace(s[bs])) ++bs;
        while (be > bs && isSpace(s[be-1])) --be;
        i = (q < n) ? q + 1 : n;
        if (bs >= be) continue;

        const bool compound = (s[bs] == '(');
        size_t nameStart = std::string::npos, nameEnd = 0, paren = std::string::npos;
        for (size_t m = bs; m < be; ++m) {
            char c = s[m];
            if (!(std::isalpha((unsigned char)c) || c == '_')) continue;
            size_t e2 = m;
            while (e2 < be && (std::isalnum((unsigned char)s[e2]) || s[e2] == '_')) ++e2;
            size_t e3 = e2;
            while (e3 < be && isSpace(s[e3])) ++e3;
            if (e3 < be && s[e3] == '(') {
                if (!compound) { nameStart = m; nameEnd = e2; paren = e3; break; }
                nameStart = m; nameEnd = e2; paren = e3;
            }
            m = e2 > m ? e2 - 1 : m;
        }
        if (nameStart == std::string::npos) continue;

        // 配对右括号：简单实体 NAME(...) 的右括号就是实体体末尾，O(1)；
        // 只有复合实体 =(A() B(...)) 才需要真正扫一遍
        size_t en = be;
        if (!compound) {
            if (s[be-1] != ')') continue;
            en = be - 1;
        } else {
            int d2 = 0;
            bool in2 = false;
            for (size_t t = paren; t < be; ++t) {
                char c = s[t];
                if (in2) {
                    if (c == '\'') { if (t + 1 < be && s[t+1] == '\'') { ++t; continue; } in2 = false; }
                } else {
                    if (c == '\'') in2 = true;
                    else if (c == '(') ++d2;
                    else if (c == ')') { --d2; if (d2 == 0) { en = t; break; } }
                }
            }
        }
        if (en <= paren) continue;

        if ((size_t)id >= spans.size()) spans.resize((size_t)id + 1, Span{0, 0, 0, 0});
        spans[(size_t)id] = Span{(uint32_t)nameStart, (uint32_t)(nameEnd - nameStart),
                                 (uint32_t)(paren + 1), (uint32_t)en};
        if ((int)id > maxId) maxId = (int)id;
    }

    E.ents.assign((size_t)maxId + 1, Entity{});
    for (size_t id = 0; id < spans.size(); ++id) {
        if (!spans[id].kindLen) continue;
        Entity& e = E.ents[id];
        e.present = true;
        e.kindOff = spans[id].kindOff;
        e.kindLen = spans[id].kindLen;
        e.argBegin = spans[id].argA;      // 解析前临时存字节区间
        e.argEnd = spans[id].argB;
        ++E.presentCount;
    }

    // 通道二：种子 = 面 + 装配结构 + 形状表示；再沿引用闭包展开
    std::vector<int> queue;
    queue.reserve(1024);
    std::vector<uint8_t> seen(E.ents.size(), 0);
    auto push = [&](int id) {
        if (id < 0 || (size_t)id >= E.ents.size() || !E.ents[id].present) return;
        if (seen[(size_t)id]) return;
        seen[(size_t)id] = 1;
        queue.push_back(id);
    };
    for (size_t id = 0; id < E.ents.size(); ++id) {
        if (!E.ents[id].present) continue;
        KindRef k = kindOf(E, (int)id);
        if (kEq(k, "ADVANCED_FACE") || kEq(k, "MAPPED_ITEM") || kEq(k, "REPRESENTATION_MAP") ||
            kEq(k, "ITEM_DEFINED_TRANSFORMATION") || kEq(k, "CONTEXT_DEPENDENT_SHAPE_REPRESENTATION") ||
            kEq(k, "MANIFOLD_SOLID_BREP") || kEq(k, "CLOSED_SHELL") || kEq(k, "OPEN_SHELL") ||
            kEq(k, "SHELL_BASED_SURFACE_MODEL") || kEq(k, "SHAPE_REPRESENTATION") ||
            kEq(k, "ADVANCED_BREP_SHAPE_REPRESENTATION") ||
            kEq(k, "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION") ||
            kEq(k, "REPRESENTATION_RELATIONSHIP") ||
            kEq(k, "CARTESIAN_TRANSFORMATION_OPERATOR_3D"))
            push((int)id);
    }

    std::function<void(const Value&)> expand = [&](const Value& v) {
        if (v.t == VT::Ref) {
            if (!opaqueKind(kindOf(E, v.ref))) push(v.ref);
        } else if (v.t == VT::List) {
            const Value* p = E.arena.data() + v.begin;
            for (uint32_t k = 0; k < v.end - v.begin; ++k) expand(p[k]);
        }
    };

    while (!queue.empty()) {
        int id = queue.back();
        queue.pop_back();
        Entity& en = E.ents[(size_t)id];
        if (en.parsed) continue;
        en.parsed = true;
        ++E.parsedCount;
        uint32_t byteA = en.argBegin, byteB = en.argEnd;   // 通道一临时存的是字节区间
        uint32_t ab = 0, ae = 0;
        parseArgsInto(E, byteA, byteB, ab, ae);
        en.argBegin = ab;
        en.argEnd = ae;
        const Value* p = E.arena.data() + ab;
        for (uint32_t k = 0; k < ae - ab; ++k) expand(p[k]);
    }
    return E;
}

// ------------------------------------------------------------------ 解析结果 dump
// 规范化文本，用于与 Python 参考实现（step_thumb.py）做逐行比对。
static void dumpValue(const Entities& E, const Value& v, std::string& o) {
    char b[48];
    switch (v.t) {
        case VT::Null: o += '*'; break;
        case VT::Ref: o += '#'; o += std::to_string(v.ref); break;
        case VT::Num:
            std::snprintf(b, sizeof(b), "%.17g", v.num);
            o += b;
            break;
        case VT::Enum: {
            std::string s = textOf(E, v, false);
            for (char& c : s) c = upc(c);
            o += s;
            break;
        }
        case VT::Str:
            o += '\'';
            o += textOf(E, v, true);
            o += '\'';
            break;
        case VT::List: {
            o += '(';
            Args a = listOf(E, v);
            for (size_t i = 0; i < a.size(); ++i) {
                if (i) o += ',';
                dumpValue(E, a[i], o);
            }
            o += ')';
            break;
        }
    }
}

std::string dumpParse(const std::string& text, bool parseAll) {
    Entities E = parseEntities(text);
    if (parseAll) {
        for (size_t id = 0; id < E.ents.size(); ++id) {
            Entity& en = E.ents[id];
            if (!en.present || en.parsed) continue;
            en.parsed = true;
            ++E.parsedCount;
            uint32_t ab = 0, ae = 0;
            parseArgsInto(E, en.argBegin, en.argEnd, ab, ae);
            en.argBegin = ab;
            en.argEnd = ae;
        }
    }
    std::string out;
    out.reserve(text.size() / 2);
    for (size_t id = 0; id < E.ents.size(); ++id) {
        const Entity& en = E.ents[id];
        if (!en.present || !en.parsed) continue;
        out += std::to_string(id);
        out += ' ';
        out.append(E.p + en.kindOff, en.kindLen);
        Args a{E.arena.data() + en.argBegin, en.argEnd - en.argBegin};
        for (size_t i = 0; i < a.size(); ++i) {
            out += ' ';
            dumpValue(E, a[i], out);
        }
        out += '\n';
    }
    return out;
}


// ------------------------------------------------------------------ 几何实体
static std::optional<Vec3> point(const Entities& e, int r) {
    if (r < 0) return std::nullopt;
    if (!e.get(r)) return std::nullopt;
    Args a = argsOf(e, r);
    if (kEq(kindOf(e, r), "CARTESIAN_POINT") && a.size() > 1 && isList(a[1])) {
        Args L = listOf(e, a[1]);
        if (L.size() >= 3) return Vec3(asNum(e, L[0]), asNum(e, L[1]), asNum(e, L[2]));
    }
    if (kEq(kindOf(e, r), "VERTEX_POINT") && a.size() > 1) return point(e, refId(a[1]));
    return std::nullopt;
}

static std::optional<Vec3> direction(const Entities& e, int r) {
    if (r < 0) return std::nullopt;
    if (!e.get(r)) return std::nullopt;
    Args a = argsOf(e, r);
    if (a.size() > 1 && isList(a[1])) {
        Args L = listOf(e, a[1]);
        if (L.size() >= 3) return norm(Vec3(asNum(e, L[0]), asNum(e, L[1]), asNum(e, L[2])));
    }
    return std::nullopt;
}

struct Placement { Vec3 c, ax, u, v; };

static std::optional<Placement> placement(const Entities& e, int r) {
    if (r < 0) return std::nullopt;
    if (!e.get(r)) return std::nullopt;
    Args a = argsOf(e, r);
    if (a.size() < 4) return std::nullopt;
    Vec3 c  = point(e, refId(a[1])).value_or(Vec3(0.0,0.0,0.0));
    Vec3 ax = direction(e, refId(a[2])).value_or(Vec3(0.0,0.0,1.0));
    Vec3 rx = direction(e, refId(a[3])).value_or(Vec3(1.0,0.0,0.0));
    Vec3 u = sub(rx, mul(ax, dot(rx, ax)));
    if (dot(u,u) < 1e-12) u = (std::fabs(ax.z) > 0.9) ? Vec3(1,0,0) : Vec3(0,0,1);
    u = norm(u);
    return Placement{c, ax, u, norm(cross(ax,u))};
}

static const double PI = 3.14159265358979323846;
static double pyMod(double x, double m) { double r = std::fmod(x,m); if (r < 0) r += m; return r; }

// 按 EDGE_CURVE.same_sense 选圆弧方向，而不是一律取短弧
static std::vector<Vec3> arc(const Entities& e, int cid, Vec3 p1, Vec3 p2,
                             int n, double r2opt, bool hasR2, bool sense) {
    if (!e.get(cid)) return {p1,p2};
    Args a = argsOf(e, cid);
    if (a.size() < 3) return {p1,p2};
    auto pl = placement(e, refId(a[1]));
    if (!pl) return {p1,p2};
    double r1 = asNum(e, a[2], 0.0);
    double r2 = hasR2 ? r2opt : r1;
    if (r1 <= 0 || r2 <= 0) return {p1,p2};
    auto ang = [&](Vec3 p) {
        Vec3 q = sub(p, pl->c);
        return std::atan2(dot(q, pl->v)/std::max(r2,1e-9), dot(q, pl->u)/std::max(r1,1e-9));
    };
    double a1 = ang(p1), a2 = ang(p2);
    double d = a2 - a1;
    if (std::fabs(d) < 1e-7) d = 2*PI;
    else if (sense) { d = pyMod(d, 2*PI); if (d < 1e-7) d = 2*PI; }
    else { d = -pyMod(-d, 2*PI); if (d > -1e-7) d = -2*PI; }
    std::vector<Vec3> pts;
    pts.reserve(n+1);
    for (int i = 0; i <= n; ++i) {
        double t = a1 + d*i/n;
        pts.push_back(add(pl->c, add(mul(pl->u, r1*std::cos(t)), mul(pl->v, r2*std::sin(t)))));
    }
    pts.front() = p1; pts.back() = p2;
    return pts;
}

static std::vector<Vec3> bspline(const Entities& e, int cid, Vec3 p1, Vec3 p2, int n) {
    if (!e.get(cid)) return {p1,p2};
    std::vector<Vec3> ctrl;
    for (const Value& group : argsOf(e, cid)) {
        if (!isList(group)) continue;
        for (const Value& x : listOf(e, group)) {
            if (isRef(x)) { auto p = point(e, x.ref); if (p) ctrl.push_back(*p); }
        }
    }
    if (ctrl.size() < 2) return {p1,p2};
    for (int pass = 0; pass < 2; ++pass) {      // Chaikin 平滑
        std::vector<Vec3> q;
        q.push_back(ctrl.front());
        for (size_t i = 0; i+1 < ctrl.size(); ++i) {
            Vec3 A = ctrl[i], B = ctrl[i+1];
            q.push_back(Vec3(0.75*A.x+0.25*B.x, 0.75*A.y+0.25*B.y, 0.75*A.z+0.25*B.z));
            q.push_back(Vec3(0.25*A.x+0.75*B.x, 0.25*A.y+0.75*B.y, 0.25*A.z+0.75*B.z));
        }
        q.push_back(ctrl.back());
        ctrl.swap(q);
    }
    std::vector<Vec3> pts;
    pts.reserve(n+1);
    for (int i = 0; i <= n; ++i) {
        size_t k = (size_t)std::lround(i*(double)(ctrl.size()-1)/n);
        pts.push_back(ctrl[std::min(ctrl.size()-1, k)]);
    }
    pts.front() = p1; pts.back() = p2;
    return pts;
}

static std::vector<int> refsOf(Args a) {
    std::vector<int> rs;
    for (const Value& x : a) if (isRef(x)) rs.push_back(x.ref);
    return rs;
}

static std::vector<Vec3> edgePoints(const Entities& e, int eid, int arc_n) {
    if (!e.get(eid) || !kEq(kindOf(e, eid), "EDGE_CURVE")) return {};
    Args a = argsOf(e, eid);
    std::vector<int> rs = refsOf(a);
    if (rs.size() < 3) return {};
    auto p1 = point(e, rs[0]), p2 = point(e, rs[1]);
    if (!p1 || !p2) return {};
    int cid = rs[2];
    bool sense = a.size() ? truthy(e, a[a.size() - 1]) : false;
    KindRef ck = kindOf(e, cid);
    Args ca = argsOf(e, cid);
    if (kHas(ck, "CIRCLE"))
        return arc(e, cid, *p1, *p2, arc_n, 0, false, sense);
    if (kHas(ck, "ELLIPSE") && ca.size() > 3)
        return arc(e, cid, *p1, *p2, arc_n, asNum(e, ca[3], 0), true, sense);
    if (kHas(ck, "B_SPLINE_CURVE"))
        return bspline(e, cid, *p1, *p2, std::min(arc_n,10));
    if (kEq(ck, "TRIMMED_CURVE")) {
        for (const Value& x : ca) {
            if (isRef(x)) {
                KindRef tk = kindOf(e, x.ref);
                if (kHas(tk, "B_SPLINE"))
                    return bspline(e, x.ref, *p1, *p2, std::min(arc_n,10));
            }
        }
    }
    return {*p1, *p2};
}

static std::vector<Vec3> orientedPoints(const Entities& e, int oid, int arc_n) {
    if (!e.get(oid)) return {};
    Args a = argsOf(e, oid);
    std::vector<int> rs = refsOf(a);
    if (rs.empty()) return {};
    std::vector<Vec3> seg = edgePoints(e, rs.back(), arc_n);
    if (!truthy(e, a[a.size() - 1])) std::reverse(seg.begin(), seg.end());
    return seg;
}


// 按端点重新串联 EDGE_LOOP 内的有向边（STEP 文件里的排列顺序并不总是首尾相接）
static bool loopData(const Entities& e, int lid, int arc_n,
                     std::vector<Vec3>& chain, std::vector<std::vector<Vec3>>& ordered) {
    if (!e.get(lid)) return false;
    Args a = argsOf(e, lid);
    if (a.size() < 2 || !isList(a[1])) return false;
    std::vector<std::vector<Vec3>> segs;
    for (const Value& x : listOf(e, a[1])) {
        if (isRef(x)) {
            auto s = orientedPoints(e, x.ref, arc_n);
            if (s.size() >= 2) segs.push_back(std::move(s));
        }
    }
    if (segs.empty()) return false;
    double mn[3] = {1e300,1e300,1e300}, mx[3] = {-1e300,-1e300,-1e300};
    for (const auto& s : segs) for (const auto& p : s) {
        double v[3] = {p.x,p.y,p.z};
        for (int i=0;i<3;++i) { mn[i]=std::min(mn[i],v[i]); mx[i]=std::max(mx[i],v[i]); }
    }
    double span = std::max(mx[0]-mn[0], std::max(mx[1]-mn[1], mx[2]-mn[2]));
    double tol = std::max(0.02, span*2e-5);
    std::vector<bool> used(segs.size(), false);
    chain = segs[0];
    ordered.push_back(segs[0]);
    used[0] = true;
    Vec3 cur = chain.back();
    for (size_t step = 0; step < segs.size(); ++step) {
        size_t pick = segs.size();
        bool rev = false;
        for (size_t k = 0; k < segs.size(); ++k) {
            if (used[k]) continue;
            if (close(segs[k].front(), cur, tol)) { pick=k; rev=false; break; }
            if (close(segs[k].back(), cur, tol))  { pick=k; rev=true;  break; }
        }
        if (pick == segs.size()) break;
        std::vector<Vec3> seg = segs[pick];
        if (rev) std::reverse(seg.begin(), seg.end());
        chain.insert(chain.end(), seg.begin()+1, seg.end());
        ordered.push_back(seg);
        used[pick] = true;
        cur = chain.back();
    }
    std::vector<Vec3> clean;
    clean.reserve(chain.size());
    for (const auto& p : chain) if (clean.empty() || !close(p, clean.back(), tol)) clean.push_back(p);
    if (clean.size() > 2 && close(clean.front(), clean.back(), tol)) clean.pop_back();
    chain.swap(clean);
    return chain.size() >= 3;
}

// ------------------------------------------------------------------ 三角化
static std::vector<Tri> fanTris(const std::vector<Vec3>& pts) {
    std::vector<Tri> out;
    if (pts.size() < 3) return out;
    Vec3 c(0,0,0);
    for (const auto& p : pts) c = add(c, p);
    c = mul(c, 1.0/pts.size());
    for (size_t i=0;i<pts.size();++i) {
        Tri t{c, pts[i], pts[(i+1)%pts.size()]};
        if (validTri(t)) out.push_back(t);
    }
    return out;
}

static std::vector<Vec3> resample(const std::vector<Vec3>& pts, int m) {
    if ((int)pts.size() == m) return pts;
    std::vector<double> cum(pts.size(), 0.0);
    for (size_t i=1;i<pts.size();++i) cum[i] = cum[i-1] + dist(pts[i-1], pts[i]);
    double total = cum.back();
    if (total <= 1e-12 || m < 2) return std::vector<Vec3>(m, pts.front());
    std::vector<Vec3> out;
    out.reserve(m);
    size_t j = 0;
    for (int k=0;k<m;++k) {
        double target = total*k/(m-1);
        while (j < cum.size()-2 && cum[j+1] < target) ++j;
        double t = (target-cum[j])/std::max(cum[j+1]-cum[j], 1e-12);
        Vec3 A=pts[j], B=pts[j+1];
        out.push_back(Vec3(A.x+(B.x-A.x)*t, A.y+(B.y-A.y)*t, A.z+(B.z-A.z)*t));
    }
    return out;
}

// 同一片面内的顶点法线平均：曲面片得到平滑过渡，平面片法线完全一致，
// 相当于自动区分"该平滑的地方"和"该出硬边的地方"。
static void smoothNormals(std::vector<Tri>& tris) {
    if (tris.size() < 2) return;
    struct VN { Vec3 p, n; };
    std::vector<VN> vs;
    vs.reserve(tris.size()*3);
    auto slot = [&](Vec3 p) -> size_t {
        for (size_t i=0;i<vs.size();++i) if (close(p, vs[i].p, 1e-9)) return i;
        vs.push_back({p, Vec3(0,0,0)});
        return vs.size()-1;
    };
    std::vector<size_t> idx(tris.size()*3);
    for (size_t i=0;i<tris.size();++i) {
        const Tri& t = tris[i];
        Vec3 fn = cross(sub(t.b,t.a), sub(t.c,t.a));   // 长度 = 2*面积，天然按面积加权
        size_t i0=slot(t.a), i1=slot(t.b), i2=slot(t.c);
        idx[i*3+0]=i0; idx[i*3+1]=i1; idx[i*3+2]=i2;
        vs[i0].n = add(vs[i0].n, fn);
        vs[i1].n = add(vs[i1].n, fn);
        vs[i2].n = add(vs[i2].n, fn);
    }
    for (auto& v : vs) v.n = norm(v.n);
    for (size_t i=0;i<tris.size();++i) {
        Tri& t = tris[i];
        t.na = vs[idx[i*3+0]].n;
        t.nb = vs[idx[i*3+1]].n;
        t.nc = vs[idx[i*3+2]].n;
        Vec3 fn = norm(cross(sub(t.b,t.a), sub(t.c,t.a)));
        t.smooth = (dot(t.na,fn) < 0.99999 || dot(t.nb,fn) < 0.99999 || dot(t.nc,fn) < 0.99999);
    }
}

// 平面多边形：拟合平面 + 耳切（凹多边形也正确），大环先按弧长抽稀
// slit=true 表示传入的是「外环 + 内孔桥接」后的带缝多边形：缝上会出现坐标
// 完全重复的顶点，耳切时必须把它们当作同一点跳过，否则永远找不到耳朵。
static std::vector<Tri> polygonTris(std::vector<Vec3> pts, int maxPts = 72, bool slit = false) {
    if (pts.size() < 3) return {};
    if ((int)pts.size() > maxPts) {
        std::vector<Vec3> loop = pts;
        loop.push_back(pts.front());
        pts = resample(loop, maxPts);
        if (!pts.empty()) pts.pop_back();
    }
    const int n = (int)pts.size();
    if (n < 3) return {};
    Vec3 N(0,0,0);                                  // Newell 法
    for (int i=0;i<n;++i) {
        Vec3 p = pts[i], q = pts[(i+1)%n];
        N = Vec3(N.x+(p.y-q.y)*(p.z+q.z), N.y+(p.z-q.z)*(p.x+q.x), N.z+(p.x-q.x)*(p.y+q.y));
    }
    if (dot(N,N) < 1e-12) return fanTris(pts);
    N = norm(N);
    Vec3 ref = (std::fabs(N.x) < 0.9) ? Vec3(1,0,0) : Vec3(0,1,0);
    Vec3 u = norm(sub(ref, mul(N, dot(ref,N))));
    Vec3 v = cross(N, u);
    Vec3 o = pts[0];
    std::vector<std::pair<double,double>> uv(n);
    for (int i=0;i<n;++i) { Vec3 q = sub(pts[i],o); uv[i] = {dot(q,u), dot(q,v)}; }
    double area = 0;
    for (int i=0;i<n;++i) area += uv[i].first*uv[(i+1)%n].second - uv[(i+1)%n].first*uv[i].second;
    if (area < 0) { std::reverse(uv.begin(),uv.end()); std::reverse(pts.begin(),pts.end()); }
    auto cr = [](std::pair<double,double> a, std::pair<double,double> b, std::pair<double,double> c) {
        return (b.first-a.first)*(c.second-a.second) - (b.second-a.second)*(c.first-a.first);
    };
    auto inside = [&](std::pair<double,double> p, std::pair<double,double> a,
                      std::pair<double,double> b, std::pair<double,double> c) {
        return cr(a,b,p) >= -1e-9 && cr(b,c,p) >= -1e-9 && cr(c,a,p) >= -1e-9;
    };
    std::vector<int> idx(n);
    for (int i=0;i<n;++i) idx[i]=i;
    std::vector<Tri> out;
    int guard = 0;
    while (idx.size() > 3 && guard < 4*n) {
        ++guard;
        int L = (int)idx.size();
        bool ear = false;
        for (int j=0;j<L;++j) {
            int i0=idx[(j-1+L)%L], i1=idx[j], i2=idx[(j+1)%L];
            auto a=uv[i0], b=uv[i1], c=uv[i2];
            if (cr(a,b,c) <= 1e-12) continue;
            bool bad = false;
            for (int k : idx) {
                if (k==i0||k==i1||k==i2) continue;
                if (slit) {
                    // 桥接缝上的重复顶点：与耳朵顶点重合则不算“在内部”
                    double d0 = (uv[k].first-a.first)*(uv[k].first-a.first) + (uv[k].second-a.second)*(uv[k].second-a.second);
                    double d1 = (uv[k].first-b.first)*(uv[k].first-b.first) + (uv[k].second-b.second)*(uv[k].second-b.second);
                    double d2 = (uv[k].first-c.first)*(uv[k].first-c.first) + (uv[k].second-c.second)*(uv[k].second-c.second);
                    if (d0 < 1e-12 || d1 < 1e-12 || d2 < 1e-12) continue;
                }
                if (inside(uv[k],a,b,c)) { bad=true; break; }
            }
            if (bad) continue;
            Tri t{pts[i0],pts[i1],pts[i2]};
            if (validTri(t)) out.push_back(t);
            idx.erase(idx.begin()+j);
            ear = true;
            break;
        }
        if (!ear) {
            // 耳朵切不动（投影后自交/退化）。旧实现直接 break，把这个面剩下的
            // 区域整块丢掉 —— 面一多就是"碎屑状"的洞。这里改成把剩余环扇形补齐：
            // 宁可少量重叠（不透明 z-buffer 下重叠不可见），也不要在面上留洞。
            for (size_t k = 1; k + 1 < idx.size(); ++k) {
                Tri t{pts[idx[0]], pts[idx[k]], pts[idx[k + 1]]};
                if (validTri(t)) out.push_back(t);
            }
            idx.clear();
            break;
        }
    }
    if (idx.size() == 3) {
        Tri t{pts[idx[0]],pts[idx[1]],pts[idx[2]]};
        if (validTri(t)) out.push_back(t);
    }
    return out.empty() ? fanTris(pts) : out;
}

// Newell 面积（用于在没有 FACE_OUTER_BOUND 时按大小挑外环）
static double loopArea(const std::vector<Vec3>& pts) {
    const size_t n = pts.size();
    if (n < 3) return 0.0;
    double ax = 0, ay = 0, az = 0;
    for (size_t i = 0; i < n; ++i) {
        const Vec3& p = pts[i];
        const Vec3& q = pts[(i + 1) % n];
        ax += (p.y - q.y) * (p.z + q.z);
        ay += (p.z - q.z) * (p.x + q.x);
        az += (p.x - q.x) * (p.y + q.y);
    }
    return 0.5 * std::sqrt(ax * ax + ay * ay + az * az);
}

static KindRef surfaceKind(const Entities& e, Args a) {
    if (a.size() > 2 && isRef(a[2])) return kindOf(e, a[2].ref);
    return KindRef{};
}

static std::vector<Line> thinLines(std::vector<Line> lines, int limit) {
    if ((int)lines.size() <= limit) return lines;
    std::vector<Line> out;
    out.reserve(limit);
    double stepv = (double)lines.size()/limit;
    for (int i=0;i<limit;++i) out.push_back(lines[std::min((int)lines.size()-1, (int)(i*stepv))]);
    return out;
}

// ------------------------------------------------------------------ 装配变换（P2）
// 3×4 仿射矩阵；STEP 的 AXIS2_PLACEMENT_3D 是正交基，逆矩阵用转置即可。
struct Xform {
    double m[3][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    bool id = true;
};

static inline Xform xfId() { return Xform{}; }

static inline Vec3 xfApply(const Xform& T, Vec3 p) {
    if (T.id) return p;
    return Vec3(T.m[0][0]*p.x + T.m[0][1]*p.y + T.m[0][2]*p.z + T.m[0][3],
                T.m[1][0]*p.x + T.m[1][1]*p.y + T.m[1][2]*p.z + T.m[1][3],
                T.m[2][0]*p.x + T.m[2][1]*p.y + T.m[2][2]*p.z + T.m[2][3]);
}

static Xform xfMul(const Xform& A, const Xform& B) {      // A∘B：先 B 后 A
    if (A.id) return B;
    if (B.id) return A;
    Xform C;
    C.id = false;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            C.m[i][j] = A.m[i][0]*B.m[0][j] + A.m[i][1]*B.m[1][j] + A.m[i][2]*B.m[2][j];
        C.m[i][3] = A.m[i][0]*B.m[0][3] + A.m[i][1]*B.m[1][3] + A.m[i][2]*B.m[2][3] + A.m[i][3];
    }
    return C;
}

static Xform xfInv(const Xform& T) {
    if (T.id) return T;
    Xform R;
    R.id = false;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) R.m[i][j] = T.m[j][i];     // R^T
        R.m[i][3] = -(R.m[i][0]*T.m[0][3] + R.m[i][1]*T.m[1][3] + R.m[i][2]*T.m[2][3]);
    }
    return R;
}

// AXIS2_PLACEMENT_3D -> 变换（局部坐标 -> 表示坐标）
static bool xfOfPlacement(const Entities& e, int id, Xform& out) {
    auto pl = placement(e, id);
    if (!pl) return false;
    out.id = false;
    // 列向量依次为 u / v / axis，原点为 c
    out.m[0][0] = pl->u.x;  out.m[0][1] = pl->v.x;  out.m[0][2] = pl->ax.x;  out.m[0][3] = pl->c.x;
    out.m[1][0] = pl->u.y;  out.m[1][1] = pl->v.y;  out.m[1][2] = pl->ax.y;  out.m[1][3] = pl->c.y;
    out.m[2][0] = pl->u.z;  out.m[2][1] = pl->v.z;  out.m[2][2] = pl->ax.z;  out.m[2][3] = pl->c.z;
    return true;
}

static bool xfOfTransformation(const Entities& e, int id, Xform& out) {
    KindRef k = kindOf(e, id);
    // ITEM_DEFINED_TRANSFORMATION(name, desc, item_1, item_2)
    // 约定：item_1 在父（装配）表示里，item_2 在子（零件）表示里，
    // 零件 -> 装配 的变换 = M(item_1) ∘ M(item_2)^-1
    if (kEq(k, "ITEM_DEFINED_TRANSFORMATION")) {
        Args a = argsOf(e, id);
        if (a.size() < 4 || !isRef(a[2]) || !isRef(a[3])) return false;
        Xform m1, m2;
        if (!xfOfTransformation(e, a[2].ref, m1) || !xfOfTransformation(e, a[3].ref, m2)) return false;
        out = xfMul(m1, xfInv(m2));
        return true;
    }
    // CARTESIAN_TRANSFORMATION_OPERATOR_3D(name, desc, axis1, axis2, axis3, origin, scale)
    if (kHas(k, "CARTESIAN_TRANSFORMATION_OPERATOR")) {
        Args a = argsOf(e, id);
        bool is3d = kHas(k, "_3D") || a.size() >= 7;
        size_t base = is3d ? 2 : 2;
        size_t nAx = is3d ? 3 : 2;
        if (a.size() < base + nAx + 1) return false;
        Vec3 ax[3];
        Vec3 dflt[3] = {Vec3(1,0,0), Vec3(0,1,0), Vec3(0,0,1)};
        for (size_t i = 0; i < nAx; ++i) {
            if (isRef(a[base + i])) ax[i] = direction(e, a[base + i].ref).value_or(dflt[i]);
            else ax[i] = dflt[i];
        }
        if (!is3d) ax[2] = norm(cross(ax[0], ax[1]));
        Vec3 o = Vec3(0,0,0);
        if (isRef(a[base + nAx])) o = point(e, a[base + nAx].ref).value_or(o);
        double sc = 1.0;
        if (a.size() > base + nAx + 1) sc = asNum(e, a[base + nAx + 1], 1.0);
        if (sc == 0.0) sc = 1.0;
        out.id = false;
        for (int i = 0; i < 3; ++i) {          // 列向量 = 三个轴
            out.m[0][i] = ax[i].x * sc;
            out.m[1][i] = ax[i].y * sc;
            out.m[2][i] = ax[i].z * sc;
        }
        out.m[0][3] = o.x; out.m[1][3] = o.y; out.m[2][3] = o.z;
        return true;
    }
    // 其它（多半就是 AXIS2_PLACEMENT_3D）
    return xfOfPlacement(e, id, out);
}

// ------------------------------------------------------------------ 内孔（P2）
static Vec3 polyNormal(const std::vector<Vec3>& pts) {
    Vec3 N(0,0,0);
    const size_t n = pts.size();
    for (size_t i = 0; i < n; ++i) {
        Vec3 p = pts[i], q = pts[(i+1)%n];
        N = Vec3(N.x+(p.y-q.y)*(p.z+q.z), N.y+(p.z-q.z)*(p.x+q.x), N.z+(p.x-q.x)*(p.y+q.y));
    }
    return N;
}

// 以 N 为法线的投影面积（>0 表示与 N 同向）
static double polyArea2(const std::vector<Vec3>& pts, Vec3 N) {
    if (dot(N,N) < 1e-18) return 0.0;
    N = norm(N);
    Vec3 ref = (std::fabs(N.x) < 0.9) ? Vec3(1,0,0) : Vec3(0,1,0);
    Vec3 u = norm(sub(ref, mul(N, dot(ref,N))));
    Vec3 v = cross(N, u);
    Vec3 o = pts[0];
    double a = 0;
    const size_t n = pts.size();
    for (size_t i = 0; i < n; ++i) {
        Vec3 p = sub(pts[i], o), q = sub(pts[(i+1)%n], o);
        a += dot(p,u)*dot(q,v) - dot(q,u)*dot(p,v);
    }
    return a * 0.5;
}

// 把内环用「桥」缝进外环，形成一条可耳切的带缝多边形
static std::vector<Vec3> bridgeHoles(std::vector<Vec3> outer,
                                     const std::vector<std::vector<Vec3>>& inners) {
    if (outer.size() < 3) return outer;
    Vec3 N = polyNormal(outer);
    if (dot(N,N) < 1e-18) return outer;
    if (polyArea2(outer, N) < 0) std::reverse(outer.begin(), outer.end());
    for (const auto& hole0 : inners) {
        if (hole0.size() < 3) continue;
        std::vector<Vec3> hole = hole0;
        if (polyArea2(hole, N) > 0) std::reverse(hole.begin(), hole.end());   // 内环与外环反向
        size_t bi = 0, bj = 0;
        double best = 1e300;
        for (size_t i = 0; i < outer.size(); ++i)
            for (size_t j = 0; j < hole.size(); ++j) {
                double d = dot(sub(outer[i], hole[j]), sub(outer[i], hole[j]));
                if (d < best) { best = d; bi = i; bj = j; }
            }
        std::vector<Vec3> merged;
        merged.reserve(outer.size() + hole.size() + 2);
        for (size_t i = 0; i <= bi; ++i) merged.push_back(outer[i]);
        for (size_t k = 0; k <= hole.size(); ++k) merged.push_back(hole[(bj + k) % hole.size()]);
        merged.push_back(outer[bi]);
        for (size_t i = bi + 1; i < outer.size(); ++i) merged.push_back(outer[i]);
        outer.swap(merged);
    }
    return outer;
}

static std::vector<Tri> polygonTrisWithHoles(const std::vector<Vec3>& outer,
                                             const std::vector<std::vector<Vec3>>& inners) {
    std::vector<Vec3> merged = bridgeHoles(outer, inners);
    if (merged.size() < 3) return {};
    // 不再抽稀（抽稀会破坏缝的拓扑），上限放到 merged 的点数
    return polygonTris(merged, (int)merged.size(), true);
}

// ------------------------------------------------------------------ 单面提取
struct Emit {
    std::vector<Tri> tris;
    std::vector<Line> lines;
    size_t loops = 0;
    size_t inner = 0;
    size_t drawn = 0;
};

static void emitFace(const Entities& e, int fid, int arc_n, const Xform& T, bool solid,
                     bool punch, Emit& out) {
    Args fa = argsOf(e, fid);
    if (fa.size() < 2 || !isList(fa[1])) return;
    KindRef surf = surfaceKind(e, fa);
    int outerLoop = -1;
    std::vector<int> innerLoops;
    for (const Value& b : listOf(e, fa[1])) {
        if (!isRef(b)) continue;
        KindRef bk = kindOf(e, b.ref);
        Args ba = argsOf(e, b.ref);
        int lid = -1;
        for (const Value& x : ba) if (isRef(x)) { lid = x.ref; break; }
        if (lid < 0) continue;
        if (kEq(bk, "FACE_OUTER_BOUND")) { if (outerLoop < 0) outerLoop = lid; }
        else if (kEq(bk, "FACE_BOUND")) innerLoops.push_back(lid);
    }
    if (outerLoop < 0) {
        // 有些导出器把外环也标成 FACE_BOUND（没有 FACE_OUTER_BOUND）。
        // 旧实现直接 return，整个面就没了 —— 在大模型上看就是"面片之间的空洞"。
        // 这里按环面积挑最大的当外环，其余仍按内孔处理。
        if (innerLoops.empty()) return;
        int best = -1;
        double bestA = -1.0;
        for (int lid : innerLoops) {
            std::vector<Vec3> lp;
            std::vector<std::vector<Vec3>> ls;
            if (!loopData(e, lid, 2, lp, ls)) continue;
            const double a = loopArea(lp);
            if (a > bestA) { bestA = a; best = lid; }
        }
        if (best < 0) return;
        outerLoop = best;
        innerLoops.erase(std::remove(innerLoops.begin(), innerLoops.end(), best), innerLoops.end());
    }

    std::vector<Vec3> pts;
    std::vector<std::vector<Vec3>> segs;
    if (!loopData(e, outerLoop, arc_n, pts, segs)) return;
    if (T.id == false) {
        for (auto& p : pts) p = xfApply(T, p);
        for (auto& s : segs) for (auto& p : s) p = xfApply(T, p);
    }
    ++out.loops;
    Vec3 ctr(0,0,0);
    for (const auto& p : pts) ctr = add(ctr,p);
    ctr = mul(ctr, 1.0/pts.size());
    for (const auto& s : segs)
        for (size_t i=0;i+1<s.size();++i) out.lines.push_back({s[i], s[i+1], ctr});

    if (solid) {
        std::vector<std::vector<Vec3>> holes;
        if (punch) {
            for (int lid : innerLoops) {
                std::vector<Vec3> ip;
                std::vector<std::vector<Vec3>> iseg;
                if (!loopData(e, lid, arc_n, ip, iseg)) continue;
                if (!T.id) for (auto& p : ip) p = xfApply(T, p);
                if (ip.size() >= 3) { holes.push_back(std::move(ip)); ++out.inner; }
            }
        }
        // 缩略图是固定视角的一次成像：把面边界环在最佳拟合平面上耳切填满，
        // 顶点保留真实 3D 坐标，由 z-buffer 插值出曲率。有内孔时先桥接再耳切。
        std::vector<Tri> t = holes.empty() ? polygonTris(pts, 48)
                                           : polygonTrisWithHoles(pts, holes);
        if (!t.empty()) ++out.drawn;
        smoothNormals(t);
        out.tris.insert(out.tris.end(), t.begin(), t.end());
    } else if (kEq(surf, "PLANE") && pts.size() <= 80) {
        std::vector<Tri> t = polygonTris(pts);
        if (!t.empty()) ++out.drawn;
        out.tris.insert(out.tris.end(), t.begin(), t.end());
    }
}

// 递归收集 item（实体 / 壳）下的所有面
static void collectFaces(const Entities& e, int id, std::vector<int>& out, int depth) {
    if (depth > 4) return;
    KindRef k = kindOf(e, id);
    if (kEq(k, "ADVANCED_FACE")) { out.push_back(id); return; }
    Args a = argsOf(e, id);
    if (a.size() < 2) return;
    if (isList(a[1])) {
        for (const Value& v : listOf(e, a[1])) if (isRef(v)) collectFaces(e, v.ref, out, depth + 1);
    } else if (isRef(a[1])) {
        collectFaces(e, a[1].ref, out, depth + 1);
    }
}

// ------------------------------------------------------------------ 构建网格
struct FaceTask { int face; Xform T; };

static Mesh buildMeshImpl(const std::string& text, const Options& opt, BuildStats* bst) {
    auto t0 = std::chrono::steady_clock::now();
    Mesh mesh;
    Entities e = parseEntities(text);
    mesh.stats.entities = e.size();
    auto t1 = std::chrono::steady_clock::now();
    if (bst) bst->parsedEntities = e.parsedCount;

    // 1) 面清单（按 id 排序，保证可复现）
    std::vector<int> allFaces;
    allFaces.reserve(4096);
    for (size_t id = 0; id < e.ents.size(); ++id)
        if (e.ents[id].present && kEq(kindOf(e, (int)id), "ADVANCED_FACE")) allFaces.push_back((int)id);
    std::sort(allFaces.begin(), allFaces.end());
    mesh.stats.faces = allFaces.size();

    // 2) 形状表示（SHAPE_REPRESENTATION 等）及其 items
    std::vector<int> reps;
    std::vector<std::vector<int>> repItems;
    std::unordered_map<int, size_t> repIndex;
    for (size_t id = 0; id < e.ents.size(); ++id) {
        if (!e.ents[id].present) continue;
        KindRef k = kindOf(e, (int)id);
        if (!kHas(k, "REPRESENTATION") || kHas(k, "RELATIONSHIP") || kHas(k, "CONTEXT")) continue;
        if (kEq(k, "REPRESENTATION_MAP") || kEq(k, "REPRESENTATION_ITEM")) continue;
        Args a = argsOf(e, (int)id);
        if (a.size() < 2 || !isList(a[1])) continue;
        std::vector<int> items;
        for (const Value& v : listOf(e, a[1])) if (isRef(v)) items.push_back(v.ref);
        repIndex.emplace((int)id, reps.size());
        reps.push_back((int)id);
        repItems.push_back(std::move(items));
    }

    // 3) 实例链接：MAPPED_ITEM（表示内）+ REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION
    struct Link { int parent, child; Xform T; };
    std::vector<Link> links;
    std::vector<uint8_t> isChild(e.ents.size(), 0);
    if (opt.assemblies) {
        for (size_t ri = 0; ri < reps.size(); ++ri) {
            for (int item : repItems[ri]) {
                if (!kEq(kindOf(e, item), "MAPPED_ITEM")) continue;
                Args ma = argsOf(e, item);
                if (ma.size() < 3 || !isRef(ma[1]) || !isRef(ma[2])) continue;
                Args mp = argsOf(e, ma[1].ref);          // REPRESENTATION_MAP(origin, mapped_rep)
                if (mp.size() < 2 || !isRef(mp[0]) || !isRef(mp[1])) continue;
                Xform org, tgt;
                if (!xfOfPlacement(e, mp[0].ref, org) || !xfOfPlacement(e, ma[2].ref, tgt)) continue;
                links.push_back({reps[ri], mp[1].ref, xfMul(tgt, xfInv(org))});
                if (mp[1].ref >= 0 && (size_t)mp[1].ref < isChild.size()) isChild[mp[1].ref] = 1;
            }
        }
        for (size_t id = 0; id < e.ents.size(); ++id) {
            if (!e.ents[id].present) continue;
            if (!kEq(kindOf(e, (int)id), "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION")) continue;
            Args a = argsOf(e, (int)id);
            if (a.size() < 5 || !isRef(a[2]) || !isRef(a[3]) || !isRef(a[4])) continue;
            Xform T;
            if (!xfOfTransformation(e, a[4].ref, T)) continue;
            links.push_back({a[2].ref, a[3].ref, T});
            if (a[3].ref >= 0 && (size_t)a[3].ref < isChild.size()) isChild[a[3].ref] = 1;
        }
    }

    // 4) 从根表示展开实例
    struct Node { size_t ri; Xform T; };
    std::vector<Node> stack, nodes;
    for (size_t ri = 0; ri < reps.size(); ++ri)
        if (!isChild[reps[ri]] || !opt.assemblies) stack.push_back({ri, xfId()});
    const size_t maxInst = opt.assemblies ? (size_t)std::max(1, opt.maxInstances) : 1;
    size_t guard = 0;
    while (!stack.empty() && nodes.size() < maxInst && guard++ < 200000) {
        Node cur = stack.back();
        stack.pop_back();
        nodes.push_back(cur);
        if (!opt.assemblies) continue;
        for (const Link& l : links)
            if (l.parent == reps[cur.ri]) {
                auto it = repIndex.find(l.child);
                if (it != repIndex.end()) stack.push_back({it->second, xfMul(cur.T, l.T)});
            }
    }

    // 5) 生成任务（面 + 变换）
    std::vector<FaceTask> tasks;
    std::vector<uint8_t> owned(e.ents.size(), 0);
    std::vector<int> tmpFaces;
    size_t instCount = 0;
    for (const Node& nd : nodes) {
        const size_t before = tasks.size();
        for (int item : repItems[nd.ri]) {
            if (kEq(kindOf(e, item), "MAPPED_ITEM")) continue;
            tmpFaces.clear();
            collectFaces(e, item, tmpFaces, 0);
            for (int f : tmpFaces) {
                tasks.push_back({f, nd.T});
                if (f >= 0 && (size_t)f < owned.size()) owned[f] = 1;
            }
        }
        if (tasks.size() > before) ++instCount;      // 只统计真正出图的实例
    }
    // 没有被任何表示引用的面（裸 AP203/214 文件）：按单位矩阵直接渲染
    for (int f : allFaces)
        if (!owned[(size_t)f]) tasks.push_back({f, xfId()});

    mesh.stats.assembly = !links.empty();
    mesh.stats.instances = instCount ? instCount : (tasks.empty() ? 0 : 1);

    // 6) 建网：所有面全建，绝不按步长抽样面或三角。
    //    旧实现（P3）为了压预算做了两层抽样：先按 stride 跳面、再把三角按
    //    等距抽稀，结果相邻三角不共边、整片整片地丢面，缩略图呈"碎屑/破洞"
    //    状（5300 面的件只剩 1/5 的面）。三角数改用"曲线离散密度"控制：
    //    超预算时先按比例降 arc 重建一次，仍超就按实际数量交付（宁可多几万
    //    三角也不破坏网格连续）。
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    unsigned nt = opt.threads > 0 ? (unsigned)opt.threads : std::min(4u, hw);
    if (tasks.size() < 400) nt = 1;

    auto buildAll = [&](int arcN) {
        mesh.tris.clear();
        mesh.lines.clear();
        mesh.stats.loops = 0;
        mesh.stats.innerBounds = 0;
        mesh.stats.facesDrawn = 0;
        std::vector<Emit> perTask(tasks.size());
        auto work = [&](unsigned t) {
            for (size_t i = t; i < tasks.size(); i += nt)
                emitFace(e, tasks[i].face, arcN, tasks[i].T, opt.solid, opt.holes, perTask[i]);
        };
        if (nt <= 1) {
            work(0);
        } else {
            std::vector<std::thread> th;
            th.reserve(nt);
            for (unsigned t = 1; t < nt; ++t) th.emplace_back(work, t);
            work(0);
            for (auto& t : th) t.join();
        }
        for (auto& p : perTask) {
            mesh.tris.insert(mesh.tris.end(), p.tris.begin(), p.tris.end());
            mesh.lines.insert(mesh.lines.end(), p.lines.begin(), p.lines.end());
            mesh.stats.loops += p.loops;
            mesh.stats.innerBounds += p.inner;
            mesh.stats.facesDrawn += p.drawn;
        }
    };

    const size_t budget = (size_t)std::max(0, opt.maxTris);
    int arcN = std::max(2, opt.arc);
    buildAll(arcN);
    // 预算只当"内存/时间护栏"用：实测重建一次要 20-100ms，而 256px 下
    // 45 万三角只多 60ms 渲染，所以只在真的爆炸（超护栏）时才降 arc 重建。
    if (budget && mesh.tris.size() > budget && arcN > 2) {
        // 三角数大致随每条边的采样点数线性变化，按比例反推一次即可
        const double k = (double)budget / (double)mesh.tris.size();
        int a2 = (int)std::floor((double)arcN * k);
        if (a2 < 2) a2 = 2;
        if (a2 > arcN - 1) a2 = arcN - 1;
        arcN = a2;
        buildAll(arcN);
    }
    mesh.lines = thinLines(std::move(mesh.lines), opt.maxLines);
    if (bst) {
        bst->parseMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        bst->meshMs = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t1).count();
    }
    return mesh;
}

Mesh buildMesh(const std::string& text, const Options& opt) {
    return buildMeshImpl(text, opt, nullptr);
}

Mesh buildMeshTimed(const std::string& text, const Options& opt, BuildStats& out) {
    return buildMeshImpl(text, opt, &out);
}

uint64_t meshHash(const Mesh& mesh) {
    uint64_t h = 1469598103934665603ull;      // FNV-1a 64
    auto mix = [&h](const void* p, size_t n) {
        const unsigned char* b = (const unsigned char*)p;
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    auto mixVec = [&mix](const Vec3& v) { double d[3] = {v.x, v.y, v.z}; mix(d, sizeof(d)); };
    size_t nt = mesh.tris.size(), nl = mesh.lines.size();
    mix(&nt, sizeof(nt));
    mix(&nl, sizeof(nl));
    for (const auto& t : mesh.tris) {
        mixVec(t.a); mixVec(t.b); mixVec(t.c);
        mixVec(t.na); mixVec(t.nb); mixVec(t.nc);
        mix(&t.smooth, sizeof(t.smooth));
    }
    for (const auto& l : mesh.lines) { mixVec(l.a); mixVec(l.b); mixVec(l.ctr); }
    return h;
}

bool Mesh::normalize() {
    std::vector<Vec3> ps;
    ps.reserve(tris.size()*3 + lines.size()*3);
    for (const auto& t : tris) { ps.push_back(t.a); ps.push_back(t.b); ps.push_back(t.c); }
    for (const auto& l : lines) { ps.push_back(l.a); ps.push_back(l.b); ps.push_back(l.ctr); }
    if (ps.empty()) return false;
    double lo[3]={1e300,1e300,1e300}, hi[3]={-1e300,-1e300,-1e300};
    for (const auto& p : ps) {
        double v[3]={p.x,p.y,p.z};
        for (int i=0;i<3;++i) { lo[i]=std::min(lo[i],v[i]); hi[i]=std::max(hi[i],v[i]); }
    }
    stats.sx=hi[0]-lo[0]; stats.sy=hi[1]-lo[1]; stats.sz=hi[2]-lo[2];
    double ctr[3]={(lo[0]+hi[0])/2,(lo[1]+hi[1])/2,(lo[2]+hi[2])/2};
    double scale = std::max(stats.sx, std::max(stats.sy, stats.sz))/2.0;
    if (scale <= 0) scale = 1.0;
    auto n = [&](Vec3 p) { return Vec3((p.x-ctr[0])/scale,(p.y-ctr[1])/scale,(p.z-ctr[2])/scale); };
    for (auto& t : tris) { t.a=n(t.a); t.b=n(t.b); t.c=n(t.c); }
    for (auto& l : lines) { l.a=n(l.a); l.b=n(l.b); l.ctr=n(l.ctr); }
    return true;
}

// ------------------------------------------------------------------ 光栅化

// 实体面着色色带：深蓝 -> 中蓝 -> 浅蓝 -> 冷白（R,G,B）
static inline void shadeRamp(double s, uint8_t out[3]) {
    static const double pos[4]  = {0.00, 0.45, 0.75, 1.00};
    static const double stop[4][3] = {
        { 16,  54, 108},
        { 56, 130, 205},
        {148, 205, 246},
        {238, 249, 255}
    };
    if (s <= pos[0]) { out[0]=(uint8_t)stop[0][0]; out[1]=(uint8_t)stop[0][1]; out[2]=(uint8_t)stop[0][2]; return; }
    if (s >= pos[3]) { out[0]=(uint8_t)stop[3][0]; out[1]=(uint8_t)stop[3][1]; out[2]=(uint8_t)stop[3][2]; return; }
    for (int k=0;k<3;++k) {
        if (s <= pos[k+1]) {
            double t = (s-pos[k])/(pos[k+1]-pos[k]);
            for (int i=0;i<3;++i) out[i] = (uint8_t)(stop[k][i] + (stop[k+1][i]-stop[k][i])*t + 0.5);
            return;
        }
    }
}

Image render(const Mesh& mesh, int size, uint32_t bg, bool edges, bool cull, int ssOverride) {
    Image img;
    if (size < 16) size = 16;
    if (size > 2048) size = 2048;

    // 超采样倍率：小图多超采样，大图省时间（P3：256px 由 3× 降到 2×）
    const int ss = ssOverride > 0 ? ssOverride
                                  : ((size <= 300) ? 2 : (size <= 1200 ? 2 : 1));
    const int W = size*ss, H = size*ss;

    std::vector<float> zbuf((size_t)W*H, 1e30f);
    std::vector<uint8_t> rgb((size_t)W*H*3);
    const uint8_t bgB=(uint8_t)(bg & 0xFF), bgG=(uint8_t)((bg>>8)&0xFF), bgR=(uint8_t)((bg>>16)&0xFF);
    for (size_t i=0;i<(size_t)W*H;++i) { rgb[i*3]=bgR; rgb[i*3+1]=bgG; rgb[i*3+2]=bgB; }

    const double cy=std::cos(0.62), sy=std::sin(0.62), cp=std::cos(0.48), sp=std::sin(0.48);
    // 主光：左上前方；补光：右前方。只有主光时，正对镜头的大平面会落在
    // 明暗交界处变成一片死黑；补光负责把侧面亮度拉回可见范围。
    const Vec3 keyLight  = norm(Vec3(-0.38, 0.78, -0.50));
    const Vec3 fillLight = norm(Vec3( 0.62,-0.10, -0.78));
    const double scale = W*0.42;
    auto rot = [&](Vec3 p) {
        double x1=p.x*cy+p.z*sy, z1=-p.x*sy+p.z*cy;
        return Vec3(x1, p.y*cp-z1*sp, p.y*sp+z1*cp);
    };
    auto scr = [&](Vec3 p) { Vec3 q=rot(p); return Vec3(W/2.0+q.x*scale, H/2.0-q.y*scale, q.z); };

    // 相机在 -z 方向：可见面的法线应指向 -z。若朝 +z 说明看到的是内壁/背面，
    // 用翻转法线着色但整体压暗，给壳体类零件一点厚度感。
    auto shade = [&](Vec3 n, uint8_t out[3]) {
        bool inner = (n.z > 0);
        if (inner) n = mul(n, -1.0);
        double dk = std::max(0.0, dot(n, keyLight));
        double df = std::max(0.0, dot(n, fillLight));
        double sh = 0.12 + 0.76*dk + 0.20*df;
        if (inner) sh *= 0.74;
        if (sh > 1.0) sh = 1.0;
        shadeRamp(sh, out);
    };

    // 背面剔除前的合理性检查：闭合实体应有一半左右正面朝相机。
    if (cull) {
        size_t front = 0;
        for (const auto& t : mesh.tris) {
            Vec3 a=rot(t.a), b=rot(t.b), c3=rot(t.c);
            if (cross(sub(b,a), sub(c3,a)).z < 0.0) ++front;
        }
        if (mesh.tris.empty() || front * 100 < mesh.tris.size() * 42) cull = false;
    }

    for (const auto& t : mesh.tris) {
        Vec3 q[3] = {rot(t.a), rot(t.b), rot(t.c)};
        Vec3 gq = cross(sub(q[1],q[0]), sub(q[2],q[0]));
        if (cull && gq.z >= 0.0) continue;      // 朝向远方 = 背面，跳过
        uint8_t colFlat[3] = {0,0,0};
        Vec3 nq[3];
        if (t.smooth) {
            nq[0] = rot(t.na); nq[1] = rot(t.nb); nq[2] = rot(t.nc);
        } else {
            shade(norm(gq), colFlat);
        }
        double xs[3], ys[3], zs[3];
        for (int k=0;k<3;++k) { xs[k]=W/2.0+q[k].x*scale; ys[k]=H/2.0-q[k].y*scale; zs[k]=q[k].z; }
        double area = (xs[1]-xs[0])*(ys[2]-ys[0]) - (xs[2]-xs[0])*(ys[1]-ys[0]);
        if (std::fabs(area) < 1e-9) continue;
        int xa = std::max(0, (int)std::floor(std::min({xs[0],xs[1],xs[2]})));
        int xb = std::min(W-1, (int)std::ceil(std::max({xs[0],xs[1],xs[2]})));
        int ya = std::max(0, (int)std::floor(std::min({ys[0],ys[1],ys[2]})));
        int yb = std::min(H-1, (int)std::ceil(std::max({ys[0],ys[1],ys[2]})));
        for (int py=ya; py<=yb; ++py) {
            double fy=py+0.5;
            for (int px=xa; px<=xb; ++px) {
                double fx=px+0.5;
                double w0=((xs[1]-fx)*(ys[2]-fy)-(xs[2]-fx)*(ys[1]-fy))/area;
                double w1=((xs[2]-fx)*(ys[0]-fy)-(xs[0]-fx)*(ys[2]-fy))/area;
                double w2=1.0-w0-w1;
                if (w0<-1e-6||w1<-1e-6||w2<-1e-6) continue;
                float z=(float)(w0*zs[0]+w1*zs[1]+w2*zs[2]);
                size_t idx=(size_t)py*W+px;
                if (z < zbuf[idx]) {
                    zbuf[idx]=z;
                    if (t.smooth) {                       // Gouraud：法线按重心坐标插值
                        Vec3 nn = Vec3(nq[0].x*w0+nq[1].x*w1+nq[2].x*w2,
                                       nq[0].y*w0+nq[1].y*w1+nq[2].y*w2,
                                       nq[0].z*w0+nq[1].z*w1+nq[2].z*w2);
                        uint8_t col[3];
                        shade(norm(nn), col);
                        rgb[idx*3]=col[0]; rgb[idx*3+1]=col[1]; rgb[idx*3+2]=col[2];
                    } else {
                        rgb[idx*3]=colFlat[0]; rgb[idx*3+1]=colFlat[1]; rgb[idx*3+2]=colFlat[2];
                    }
                }
            }
        }
    }

    if (edges && !mesh.lines.empty()) {
        const uint8_t linecol[3] = {148,74,28};   // B,G,R of (28,74,148)
        for (const auto& l : mesh.lines) {
            if (rot(l.ctr).z > 0.12) continue;     // 背面线剔除
            Vec3 s0=scr(l.a), s1=scr(l.b);
            int steps = std::max(1, (int)std::max(std::fabs(s1.x-s0.x), std::fabs(s1.y-s0.y)));
            if (steps > 4096) continue;
            for (int k=0;k<=steps;++k) {
                double t=(double)k/steps;
                double x=s0.x+(s1.x-s0.x)*t, y=s0.y+(s1.y-s0.y)*t, z=s0.z+(s1.z-s0.z)*t;
                int px=(int)x, py=(int)y;
                if (px<0||px>=W||py<0||py>=H) continue;
                size_t idx=(size_t)py*W+px;
                if (z <= (double)zbuf[idx]+0.02) {
                    zbuf[idx]=std::min(zbuf[idx],(float)(z-0.001));
                    rgb[idx*3]=linecol[2]; rgb[idx*3+1]=linecol[1]; rgb[idx*3+2]=linecol[0];
                }
            }
        }
    }

    // 盒式降采样到目标尺寸（超采样即抗锯齿）
    img.w=size; img.h=size;
    img.bgra.assign((size_t)size*size*4, 255);
    const int n = ss*ss;
    for (int y=0;y<size;++y) {
        for (int x=0;x<size;++x) {
            int r=0,g=0,b=0;
            for (int j=0;j<ss;++j) {
                const uint8_t* row = &rgb[(size_t)(y*ss+j)*W*3 + (size_t)x*ss*3];
                for (int i=0;i<ss;++i) { r+=row[i*3]; g+=row[i*3+1]; b+=row[i*3+2]; }
            }
            size_t o=((size_t)y*size+x)*4;
            img.bgra[o+0]=(uint8_t)(b/n);
            img.bgra[o+1]=(uint8_t)(g/n);
            img.bgra[o+2]=(uint8_t)(r/n);
            img.bgra[o+3]=255;
        }
    }
    return img;
}

bool readFile(const std::wstring& path, std::string& out) {
#ifdef _WIN32
    // _wfopen 在 MSVC 与 MinGW 均可用，避免 std::ifstream(wstring) 的编译器差异
    FILE* f = _wfopen(path.c_str(), L"rb");
#else
    // 非 Windows 仅用于基准/回归测试（Linux CI 直接跑同一份解析器）
    std::string narrow(path.begin(), path.end());
    FILE* f = std::fopen(narrow.c_str(), "rb");
#endif
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long len = ftell(f);
    if (len < 0 || len > 512L*1024L*1024L) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)len);
    size_t got = len ? fread(&out[0], 1, (size_t)len, f) : 0;
    fclose(f);
    out.resize(got);
    return true;
}

} // namespace step
