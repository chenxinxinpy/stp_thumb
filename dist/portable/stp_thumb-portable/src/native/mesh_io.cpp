// mesh_io.cpp - STL 读取 + 三角化缓存（P6）
#include "mesh_io.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace step {

namespace {

inline std::string narrow(const std::wstring& w) {
#ifdef _WIN32
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
#else
    return std::string(w.begin(), w.end());
#endif
}

bool writeWhole(const std::wstring& path, const std::string& data) {
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(path.c_str(), L"wb");
#else
    f = std::fopen(narrow(path).c_str(), "wb");
#endif
    if (!f) return false;
    const size_t n = std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return n == data.size();
}

bool readWhole(const std::wstring& path, std::string& out) {
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(path.c_str(), L"rb");
#else
    f = std::fopen(narrow(path).c_str(), "rb");
#endif
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (len < 0) { std::fclose(f); return false; }
    out.resize((size_t)len);
    size_t got = len ? std::fread(&out[0], 1, out.size(), f) : 0;
    std::fclose(f);
    return got == out.size();
}

bool ensureDir(const std::wstring& dir) {
#ifdef _WIN32
    std::wstring cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur += dir[i];
        if ((dir[i] == L'\\' || dir[i] == L'/') && cur.size() > 3) CreateDirectoryW(cur.c_str(), nullptr);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    DWORD a = GetFileAttributesW(dir.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    ::mkdir(narrow(dir).c_str(), 0755);
    struct stat st{};
    return ::stat(narrow(dir).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

// STL 没有拓扑统计，只补包围盒尺寸（查看器信息面板用）
void fillBBoxStats(Mesh& m) {
    if (m.tris.empty()) return;
    double mn[3] = {1e30, 1e30, 1e30}, mx[3] = {-1e30, -1e30, -1e30};
    for (const Tri& t : m.tris) {
        const Vec3* vs[3] = {&t.a, &t.b, &t.c};
        for (const Vec3* v : vs) {
            const double c[3] = {v->x, v->y, v->z};
            for (int k = 0; k < 3; ++k) {
                if (c[k] < mn[k]) mn[k] = c[k];
                if (c[k] > mx[k]) mx[k] = c[k];
            }
        }
    }
    m.stats.sx = mx[0] - mn[0];
    m.stats.sy = mx[1] - mn[1];
    m.stats.sz = mx[2] - mn[2];
    m.stats.instances = 1;
}

} // namespace

// ---------------------------------------------------------------- STL
bool loadSTL(const std::string& d, Mesh& out) {
    out.tris.clear();
    out.lines.clear();
    const size_t n = d.size();
    bool binary = false;
    if (n >= 84) {
        uint32_t cnt = 0;
        std::memcpy(&cnt, d.data() + 80, 4);
        if ((uint64_t)cnt * 50ull + 84ull == (uint64_t)n) binary = true;
    }
    if (binary) {
        uint32_t cnt = 0;
        std::memcpy(&cnt, d.data() + 80, 4);
        if (cnt == 0 || cnt > 20000000u) return false;
        out.tris.reserve(cnt);
        const char* p = d.data() + 84;
        for (uint32_t i = 0; i < cnt; ++i, p += 50) {
            float v[12];
            std::memcpy(v, p, 48);
            Tri t;
            t.a = Vec3(v[3], v[4], v[5]);
            t.b = Vec3(v[6], v[7], v[8]);
            t.c = Vec3(v[9], v[10], v[11]);
            // STL 法线常写成 0（很多导出器不填），统一按顶点重算
            const double ux = t.b.x - t.a.x, uy = t.b.y - t.a.y, uz = t.b.z - t.a.z;
            const double wx = t.c.x - t.a.x, wy = t.c.y - t.a.y, wz = t.c.z - t.a.z;
            double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
            const double L = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (L > 0) { nx /= L; ny /= L; nz /= L; }
            t.na = t.nb = t.nc = Vec3(nx, ny, nz);
            t.smooth = false;
            out.tris.push_back(t);
        }
        out.stats.faces = cnt;
        out.stats.loops = cnt * 3;
        fillBBoxStats(out);
        return !out.tris.empty();
    }

    // ASCII
    const char* s = d.data();
    const char* e = s + n;
    const char* p = s;
    Tri cur;
    int got = 0;
    bool any = false;
    while (p < e) {
        const char* line = p;
        while (p < e && *p != '\n') ++p;
        if (p < e) ++p;
        if (p - line < 4) continue;
        double v[3];
        if (std::sscanf(line, " vertex %lf %lf %lf", &v[0], &v[1], &v[2]) == 3) {
            Vec3 q(v[0], v[1], v[2]);
            if (got == 0) cur.a = q;
            else if (got == 1) cur.b = q;
            else if (got == 2) {
                cur.c = q;
                const double ux = cur.b.x - cur.a.x, uy = cur.b.y - cur.a.y, uz = cur.b.z - cur.a.z;
                const double wx = cur.c.x - cur.a.x, wy = cur.c.y - cur.a.y, wz = cur.c.z - cur.a.z;
                double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
                const double L = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (L > 0) { nx /= L; ny /= L; nz /= L; }
                cur.na = cur.nb = cur.nc = Vec3(nx, ny, nz);
                cur.smooth = false;
                out.tris.push_back(cur);
                any = true;
            }
            got = (got + 1) % 3;
        }
    }
    out.stats.faces = out.tris.size();
    out.stats.loops = out.tris.size() * 3;
    fillBBoxStats(out);
    return any;
}

bool loadSTLFile(const std::wstring& path, Mesh& out) {
    std::string data;
    if (!readWhole(path, data)) return false;
    return loadSTL(data, out);
}

// ---------------------------------------------------------------- 缓存
uint64_t meshCacheKey(const std::wstring& path, uint64_t mtime, uint64_t size,
                      int tier, int engine) {
    uint64_t h = 1469598103934665603ull;
    auto fnv = [&h](const void* p, size_t n) {
        const unsigned char* b = (const unsigned char*)p;
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    fnv(path.data(), path.size() * sizeof(wchar_t));
    fnv(&mtime, sizeof(mtime));
    fnv(&size, sizeof(size));
    int32_t t = tier, e = engine;
    unsigned ver = kMeshCacheVersion;
    fnv(&t, sizeof(t));
    fnv(&e, sizeof(e));
    fnv(&ver, sizeof(ver));
    return h;
}

namespace {

struct Head {
    char magic[4];
    uint32_t version;
    uint32_t tier;
    uint32_t engine;
    uint64_t triCount;
    uint64_t lineCount;
    uint64_t key;
    uint64_t faces, loops, inner, instances, entities;
    uint32_t assembly;
    float sx, sy, sz;
};
static_assert(sizeof(Head) == 96, "head layout changed - bump kMeshCacheVersion");

} // namespace

bool meshCacheSave(const std::wstring& dir, uint64_t key, const Mesh& mesh, int tier, int engine) {
    if (mesh.tris.empty()) return false;
    if (!ensureDir(dir)) return false;
    std::string buf;
    const size_t triBytes = mesh.tris.size() * 9 * sizeof(float);
    buf.reserve(sizeof(Head) + triBytes * 2 + mesh.tris.size() + mesh.lines.size() * 6 * sizeof(float));

    Head hd{};
    std::memcpy(hd.magic, "STVM", 4);
    hd.version = kMeshCacheVersion;
    hd.tier = (uint32_t)tier;
    hd.engine = (uint32_t)engine;
    hd.triCount = mesh.tris.size();
    hd.lineCount = mesh.lines.size();
    hd.key = key;
    hd.faces = mesh.stats.faces;
    hd.loops = mesh.stats.loops;
    hd.inner = mesh.stats.innerBounds;
    hd.instances = mesh.stats.instances;
    hd.entities = mesh.stats.entities;
    hd.assembly = mesh.stats.assembly ? 1u : 0u;
    hd.sx = (float)mesh.stats.sx;
    hd.sy = (float)mesh.stats.sy;
    hd.sz = (float)mesh.stats.sz;
    buf.append((const char*)&hd, sizeof(hd));

    std::vector<float> pos(mesh.tris.size() * 9), nrm(mesh.tris.size() * 9);
    std::vector<char> smooth(mesh.tris.size());
    for (size_t i = 0; i < mesh.tris.size(); ++i) {
        const Tri& t = mesh.tris[i];
        float* P = &pos[i * 9];
        P[0] = (float)t.a.x; P[1] = (float)t.a.y; P[2] = (float)t.a.z;
        P[3] = (float)t.b.x; P[4] = (float)t.b.y; P[5] = (float)t.b.z;
        P[6] = (float)t.c.x; P[7] = (float)t.c.y; P[8] = (float)t.c.z;
        float* N = &nrm[i * 9];
        N[0] = (float)t.na.x; N[1] = (float)t.na.y; N[2] = (float)t.na.z;
        N[3] = (float)t.nb.x; N[4] = (float)t.nb.y; N[5] = (float)t.nb.z;
        N[6] = (float)t.nc.x; N[7] = (float)t.nc.y; N[8] = (float)t.nc.z;
        smooth[i] = t.smooth ? 1 : 0;
    }
    buf.append((const char*)pos.data(), pos.size() * sizeof(float));
    buf.append((const char*)nrm.data(), nrm.size() * sizeof(float));
    buf.append(smooth.data(), smooth.size());
    for (const Line& l : mesh.lines) {
        float v[6] = {(float)l.a.x, (float)l.a.y, (float)l.a.z,
                      (float)l.b.x, (float)l.b.y, (float)l.b.z};
        buf.append((const char*)v, sizeof(v));
    }

    const std::wstring path = dir + L"/" + std::to_wstring(key) + L".mesh";
    const std::wstring tmp = path + L".tmp";
    if (!writeWhole(tmp, buf)) return false;
#ifdef _WIN32
    _wremove(path.c_str());
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(narrow(tmp).c_str(), narrow(path).c_str()) == 0;
#endif
}

bool meshCacheLoad(const std::wstring& dir, uint64_t key, Mesh& mesh) {
    const std::wstring path = dir + L"/" + std::to_wstring(key) + L".mesh";
    std::string buf;
    if (!readWhole(path, buf)) return false;
    if (buf.size() < sizeof(Head)) return false;
    Head hd{};
    std::memcpy(&hd, buf.data(), sizeof(hd));
    if (std::memcmp(hd.magic, "STVM", 4) != 0 || hd.version != kMeshCacheVersion) return false;
    if (hd.triCount == 0 || hd.triCount > 40000000ull) return false;
    const size_t tri = (size_t)hd.triCount, ln = (size_t)hd.lineCount;
    const size_t need = sizeof(Head) + tri * 9 * sizeof(float) * 2 + tri + ln * 6 * sizeof(float);
    if (buf.size() != need) return false;

    const char* p = buf.data() + sizeof(Head);
    const float* pos = (const float*)p;
    const float* nrm = (const float*)(p + tri * 9 * sizeof(float));
    const char* smooth = p + tri * 18 * sizeof(float);
    const float* lp = (const float*)(smooth + tri);

    mesh.tris.resize(tri);
    for (size_t i = 0; i < tri; ++i) {
        Tri& t = mesh.tris[i];
        const float* P = pos + i * 9;
        const float* N = nrm + i * 9;
        t.a = Vec3(P[0], P[1], P[2]);
        t.b = Vec3(P[3], P[4], P[5]);
        t.c = Vec3(P[6], P[7], P[8]);
        t.na = Vec3(N[0], N[1], N[2]);
        t.nb = Vec3(N[3], N[4], N[5]);
        t.nc = Vec3(N[6], N[7], N[8]);
        t.smooth = smooth[i] != 0;
    }
    mesh.lines.resize(ln);
    for (size_t i = 0; i < ln; ++i) {
        mesh.lines[i].a = Vec3(lp[i * 6 + 0], lp[i * 6 + 1], lp[i * 6 + 2]);
        mesh.lines[i].b = Vec3(lp[i * 6 + 3], lp[i * 6 + 4], lp[i * 6 + 5]);
    }
    mesh.stats.faces = (size_t)hd.faces;
    mesh.stats.loops = (size_t)hd.loops;
    mesh.stats.innerBounds = (size_t)hd.inner;
    mesh.stats.instances = (size_t)hd.instances;
    mesh.stats.entities = (size_t)hd.entities;
    mesh.stats.assembly = hd.assembly != 0;
    mesh.stats.sx = hd.sx;
    mesh.stats.sy = hd.sy;
    mesh.stats.sz = hd.sz;
    return true;
}

std::wstring viewerCacheDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring root = (n && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L"C:\\Temp");
    return root + L"\\StepThumb\\mesh";
#else
    const char* home = std::getenv("HOME");
    std::string p = std::string(home ? home : "/tmp") + "/.stepthumb/mesh";
    return std::wstring(p.begin(), p.end());
#endif
}

size_t meshCacheClear(const std::wstring& dir) {
    const std::wstring d = dir.empty() ? viewerCacheDir() : dir;
    size_t n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"\\*.mesh").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (DeleteFileW((d + L"\\" + fd.cFileName).c_str())) ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* dp = ::opendir(narrow(d).c_str());
    if (!dp) return 0;
    while (struct dirent* de = ::readdir(dp)) {
        std::string name = de->d_name;
        if (name.size() > 5 && name.substr(name.size() - 5) == ".mesh") {
            if (std::remove((narrow(d) + "/" + name).c_str()) == 0) ++n;
        }
    }
    ::closedir(dp);
#endif
    return n;
}

uint64_t meshCacheBytes(const std::wstring& dir) {
    const std::wstring d = dir.empty() ? viewerCacheDir() : dir;
    uint64_t total = 0;
#ifdef _WIN32
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"\\*.mesh").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        ULARGE_INTEGER u{};
        u.LowPart = fd.nFileSizeLow;
        u.HighPart = fd.nFileSizeHigh;
        total += u.QuadPart;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* dp = ::opendir(narrow(d).c_str());
    if (!dp) return 0;
    while (struct dirent* de = ::readdir(dp)) {
        std::string name = de->d_name;
        if (name.size() > 5 && name.substr(name.size() - 5) == ".mesh") {
            struct stat st{};
            if (::stat((narrow(d) + "/" + name).c_str(), &st) == 0) total += (uint64_t)st.st_size;
        }
    }
    ::closedir(dp);
#endif
    return total;
}

// ---------------------------------------------------------------- 顶点流
void buildVertexStream(const Mesh& mesh, std::vector<float>& out) {
    out.resize(mesh.tris.size() * 18);
    float* w = out.data();
    for (const Tri& t : mesh.tris) {
        *w++ = (float)t.a.x; *w++ = (float)t.a.y; *w++ = (float)t.a.z;
        *w++ = (float)t.na.x; *w++ = (float)t.na.y; *w++ = (float)t.na.z;
        *w++ = (float)t.b.x; *w++ = (float)t.b.y; *w++ = (float)t.b.z;
        *w++ = (float)t.nb.x; *w++ = (float)t.nb.y; *w++ = (float)t.nb.z;
        *w++ = (float)t.c.x; *w++ = (float)t.c.y; *w++ = (float)t.c.z;
        *w++ = (float)t.nc.x; *w++ = (float)t.nc.y; *w++ = (float)t.nc.z;
    }
}

void buildLineStream(const std::vector<Line>& lines, std::vector<float>& out) {
    out.resize(lines.size() * 6);
    float* w = out.data();
    for (const Line& l : lines) {
        *w++ = (float)l.a.x; *w++ = (float)l.a.y; *w++ = (float)l.a.z;
        *w++ = (float)l.b.x; *w++ = (float)l.b.y; *w++ = (float)l.b.z;
    }
}

} // namespace step
