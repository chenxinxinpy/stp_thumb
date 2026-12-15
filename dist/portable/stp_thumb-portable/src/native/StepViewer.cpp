// StepViewer.cpp - 原生三维查看器（P6：替换 PySide6 + VisPy + OCP）
//
// 复用 step_core / step_occt 的解析与三角化，OpenGL(固定管线 + VBO) 渲染。
// 功能对齐旧 Python 查看器：
//   打开(O/拖拽/命令行)、换色(C)、四档精度(1-4)、适配(F)、重载(R)、
//   结构边线(E)、壁厚估算(W)、信息面板、三角化磁盘缓存（热启动）
//   引擎：默认 fast（自研），E 键/E 之外的 `X` 或命令行 --exact 走 OCCT 精确路径
//
// 构建：native/build.bat（MSVC，/MT 静态 CRT）或 build-mingw.sh
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <GL/gl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "step_core.h"
#include "mesh_io.h"
#include "mesh_query.h"
#ifdef USE_OCCT
#include "step_occt.h"
#endif

// GL 1.1 头里没有这些 1.5/扩展常量（VBO + BGRA 上传）
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif

#ifndef __GNUC__
#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#endif

// ---------------------------------------------------------------- GL 扩展
typedef BOOL(WINAPI* PFN_wglChoosePixelFormatARB)(HDC, const int*, const FLOAT*, UINT, int*, UINT*);
typedef BOOL(WINAPI* PFN_wglSwapIntervalEXT)(int);
typedef void(WINAPI* PFN_glGenBuffers)(GLsizei, GLuint*);
typedef void(WINAPI* PFN_glBindBuffer)(GLenum, GLuint);
typedef void(WINAPI* PFN_glBufferData)(GLenum, long long, const void*, GLenum);
typedef void(WINAPI* PFN_glDeleteBuffers)(GLsizei, const GLuint*);

static PFN_wglSwapIntervalEXT p_wglSwapIntervalEXT = nullptr;
static PFN_glGenBuffers p_glGenBuffers = nullptr;
static PFN_glBindBuffer p_glBindBuffer = nullptr;
static PFN_glBufferData p_glBufferData = nullptr;
static PFN_glDeleteBuffers p_glDeleteBuffers = nullptr;

// ---------------------------------------------------------------- 常量
static const wchar_t* kClass = L"StepViewerWnd";
static const int kTris[4] = {300000, 1000000, 3000000, 8000000};   // 四档目标三角数
static const double kAng[4] = {0.55, 0.35, 0.25, 0.15};            // OCCT 角度偏差(rad)
static const int kArc[4] = {4, 6, 10, 16};                          // fast 引擎曲线采样段数
static const wchar_t* kTierName[4] = {L"低", L"中", L"高", L"超高(≈0.1mm)"};
static const uint32_t kColors[4] = {0x00D08A4B, 0x004A8FD0, 0x0038A05C, 0x009559D8};
static const wchar_t* kColorName[4] = {L"蓝", L"橙", L"绿", L"粉"};

// ---------------------------------------------------------------- 状态
struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC glrc = nullptr;
    int winW = 1100, winH = 760;

    step::Mesh mesh;
    std::wstring path;
    int tier = 1;          // 0..3
    int engine = 0;        // 0=fast 1=exact
    int colorIdx = 0;
    bool edgesOn = false;
    bool solid = true;

    double wall = 0.0, wallMin = 0.0;
    bool wallDone = false;
    bool wallPending = false;
    double loadMs = 0.0;
    bool fromCache = false;
    std::wstring status;

    // 相机
    float yaw = -35.f, pitch = 20.f, dist = 3.f;
    float panX = 0.f, panY = 0.f;
    float cx = 0, cy = 0, cz = 0, radius = 1;

    // GL 资源
    GLuint vbo = 0, lbo = 0, hudTex = 0;
    GLsizei vcount = 0, lcount = 0;
    std::vector<step::Line> featureLines;

    bool dragging = false;
    int lastX = 0, lastY = 0;
};
static App g;

// ---------------------------------------------------------------- 小工具
static double nowMs() {
    static LARGE_INTEGER freq = {};
    static LARGE_INTEGER t0 = {};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
}

static std::wstring fmt(const wchar_t* f, ...) {
    wchar_t buf[512]{};
    va_list ap;
    va_start(ap, f);
    _vsnwprintf(buf, 511, f, ap);
    va_end(ap);
    return buf;
}

static std::wstring baseName(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

static bool isSTL(const std::wstring& p) {
    size_t d = p.find_last_of(L'.');
    if (d == std::wstring::npos) return false;
    std::wstring e = p.substr(d);
    for (auto& c : e) c = (wchar_t)towlower(c);
    return e == L".stl";
}

static std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static void fileInfo(const std::wstring& path, uint64_t& mtime, uint64_t& size) {
    mtime = 0;
    size = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        mtime = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
        size = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    }
}

// ---------------------------------------------------------------- 相机
static void computeBounds() {
    if (g.mesh.tris.empty()) return;
    double mn[3] = {1e30, 1e30, 1e30}, mx[3] = {-1e30, -1e30, -1e30};
    for (const auto& t : g.mesh.tris) {
        const step::Vec3* vs[3] = {&t.a, &t.b, &t.c};
        for (const auto* v : vs) {
            const double c[3] = {v->x, v->y, v->z};
            for (int k = 0; k < 3; ++k) {
                if (c[k] < mn[k]) mn[k] = c[k];
                if (c[k] > mx[k]) mx[k] = c[k];
            }
        }
    }
    g.cx = (float)((mn[0] + mx[0]) * 0.5);
    g.cy = (float)((mn[1] + mx[1]) * 0.5);
    g.cz = (float)((mn[2] + mx[2]) * 0.5);
    const double dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
    g.radius = (float)(0.5 * std::sqrt(dx * dx + dy * dy + dz * dz));
    if (!(g.radius > 0)) g.radius = 1.f;
    g.mesh.stats.sx = dx;
    g.mesh.stats.sy = dy;
    g.mesh.stats.sz = dz;
}

static void fitView() {
    g.yaw = -35.f;
    g.pitch = 20.f;
    g.panX = g.panY = 0.f;
    const float halfFov = 35.f * 0.5f * 3.14159265f / 180.f;
    g.dist = g.radius / std::sin(halfFov) * 1.25f;
}

// ---------------------------------------------------------------- GPU
static void uploadMesh() {
    if (g.vbo && p_glDeleteBuffers) { p_glDeleteBuffers(1, &g.vbo); g.vbo = 0; }
    if (g.lbo && p_glDeleteBuffers) { p_glDeleteBuffers(1, &g.lbo); g.lbo = 0; }
    g.vcount = g.lcount = 0;

    std::vector<float> vs;
    step::buildVertexStream(g.mesh, vs);
    if (!vs.empty() && p_glGenBuffers) {
        if (!g.vbo) p_glGenBuffers(1, &g.vbo);
        p_glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        p_glBufferData(GL_ARRAY_BUFFER, (long long)(vs.size() * sizeof(float)), vs.data(),
                       GL_STATIC_DRAW);
        p_glBindBuffer(GL_ARRAY_BUFFER, 0);
        g.vcount = (GLsizei)(g.mesh.tris.size() * 3);
    }

    std::vector<float> ls;
    step::buildLineStream(g.edgesOn && !g.featureLines.empty() ? g.featureLines : g.mesh.lines, ls);
    if (!ls.empty() && p_glGenBuffers) {
        if (!g.lbo) p_glGenBuffers(1, &g.lbo);
        p_glBindBuffer(GL_ARRAY_BUFFER, g.lbo);
        p_glBufferData(GL_ARRAY_BUFFER, (long long)(ls.size() * sizeof(float)), ls.data(),
                       GL_STATIC_DRAW);
        p_glBindBuffer(GL_ARRAY_BUFFER, 0);
        g.lcount = (GLsizei)(ls.size() / 3);
    }
}

// ---------------------------------------------------------------- HUD
static void buildHud() {
    const int W = 520, H = 258;
    HDC dc = CreateCompatibleDC(g.hdc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); return; }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    const uint32_t bg = 0x00201E1C;    // BGRA 深灰
    uint32_t* px = (uint32_t*)bits;
    for (int i = 0; i < W * H; ++i) px[i] = bg;

    SetBkMode(dc, TRANSPARENT);
    HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Microsoft YaHei");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetTextColor(dc, RGB(232, 236, 240));

    std::wstring body;
    body += fmt(L"文件  %s\n", baseName(g.path).c_str());
    body += fmt(L"格式  %s · 引擎 %s\n", isSTL(g.path) ? L"STL" : L"STEP",
                g.engine ? L"OCCT(exact)" : L"fast(自研)");
    body += fmt(L"三角  %lld   档位 %s   颜色 %s\n", (long long)g.mesh.tris.size(),
                kTierName[g.tier], kColorName[g.colorIdx]);
    body += fmt(L"包围盒  %.2f × %.2f × %.2f mm\n", g.mesh.stats.sx, g.mesh.stats.sy,
                g.mesh.stats.sz);
    if (g.mesh.stats.assembly)
        body += fmt(L"装配  实例 %zu   内孔 %zu\n", g.mesh.stats.instances, g.mesh.stats.innerBounds);
    else
        body += fmt(L"面数  %zu   内孔 %zu\n", g.mesh.stats.faces, g.mesh.stats.innerBounds);
    if (g.wallDone && g.wall > 0)
        body += fmt(L"壁厚  %.2f mm（射线估算，最薄 %.2f）\n", g.wall, g.wallMin);
    else if (g.wallPending)
        body += L"壁厚  --（按 W 计算）\n";
    else
        body += L"壁厚  计算中…\n";
    body += fmt(L"耗时  %.0f ms%s\n", g.loadMs, g.fromCache ? L"（缓存秒开）" : L"（已算并缓存）");
    if (!g.status.empty()) body += L"状态  " + g.status + L"\n";
    body += L"左键旋转 · 右键平移 · 滚轮缩放\n"
            L"O 打开 · C 换色 · 1-4 档位 · F 适配 · R 重载\n"
            L"E 结构边线 · W 壁厚 · X 切换 fast/exact";

    RECT r{14, 10, W - 10, H - 6};
    DrawTextW(dc, body.c_str(), -1, &r, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOCLIP);

    // 把与底色相同的像素做成半透明，文字保持不透明
    for (int i = 0; i < W * H; ++i)
        px[i] = (px[i] == bg) ? (bg | 0xB0000000u) : (px[i] | 0xFF000000u);

    SelectObject(dc, oldFont);
    DeleteObject(font);

    if (!g.hudTex) glGenTextures(1, &g.hudTex);
    glBindTexture(GL_TEXTURE_2D, g.hudTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bits);
    glBindTexture(GL_TEXTURE_2D, 0);

    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---------------------------------------------------------------- 渲染
static void render() {
    if (!g.glrc) return;
    glViewport(0, 0, g.winW, g.winH);
    glClearColor(0.09f, 0.10f, 0.11f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // 背景渐变
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glBegin(GL_QUADS);
    glColor3f(0.09f, 0.10f, 0.11f); glVertex2f(-1, 1); glVertex2f(1, 1);
    glColor3f(0.20f, 0.22f, 0.25f); glVertex2f(1, -1); glVertex2f(-1, -1);
    glEnd();

    if (g.vcount > 0) {
        glEnable(GL_DEPTH_TEST);
        const float aspect = (float)g.winW / (float)(g.winH > 0 ? g.winH : 1);
        const float nearP = std::max(1e-3f, g.dist - g.radius * 2.5f);
        const float farP = g.dist + g.radius * 4.f + 1.f;
        const float halfH = nearP * std::tan(35.f * 0.5f * 3.14159265f / 180.f);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glFrustum(-halfH * aspect, halfH * aspect, -halfH, halfH, nearP, farP);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glTranslatef(g.panX, g.panY, -g.dist);
        glRotatef(g.pitch, 1.f, 0.f, 0.f);
        glRotatef(g.yaw, 0.f, 1.f, 0.f);
        glTranslatef(-g.cx, -g.cy, -g.cz);

        // 光照：相机方向的三光源近似（主光 + 补光 + 背光）
        glEnable(GL_LIGHTING);
        glEnable(GL_LIGHT0);
        glEnable(GL_LIGHT1);
        glEnable(GL_COLOR_MATERIAL);
        glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
        glShadeModel(GL_SMOOTH);
        glEnable(GL_NORMALIZE);
        const float l0[4] = {0.45f, 0.75f, 0.9f, 0.f};
        const float l1[4] = {-0.7f, -0.4f, 0.5f, 0.f};
        const float white[4] = {1.f, 1.f, 1.f, 1.f};
        const float dim[4] = {0.35f, 0.38f, 0.42f, 1.f};
        const float amb[4] = {0.30f, 0.31f, 0.33f, 1.f};
        const float spec[4] = {0.35f, 0.35f, 0.35f, 1.f};
        glLightfv(GL_LIGHT0, GL_POSITION, l0);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, white);
        glLightfv(GL_LIGHT1, GL_POSITION, l1);
        glLightfv(GL_LIGHT1, GL_DIFFUSE, dim);
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
        glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, spec);
        glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 28.f);

        const uint32_t c = kColors[g.colorIdx];
        glColor3f(((c >> 16) & 0xFF) / 255.f, ((c >> 8) & 0xFF) / 255.f, (c & 0xFF) / 255.f);

        if (g.solid) {
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            glEnableClientState(GL_VERTEX_ARRAY);
            glEnableClientState(GL_NORMAL_ARRAY);
            p_glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
            glVertexPointer(3, GL_FLOAT, 6 * sizeof(float), (const void*)0);
            glNormalPointer(GL_FLOAT, 6 * sizeof(float), (const void*)(3 * sizeof(float)));
            glDrawArrays(GL_TRIANGLES, 0, g.vcount);
            p_glBindBuffer(GL_ARRAY_BUFFER, 0);
            glDisableClientState(GL_NORMAL_ARRAY);
            glDisableClientState(GL_VERTEX_ARRAY);
        }

        // 结构边线 / 线框
        glDisable(GL_LIGHTING);
        glDisable(GL_COLOR_MATERIAL);
        if (!g.solid && g.vcount > 0) {
            glColor3f(0.80f, 0.86f, 0.92f);
            glEnableClientState(GL_VERTEX_ARRAY);
            p_glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
            glVertexPointer(3, GL_FLOAT, 6 * sizeof(float), (const void*)0);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            glDrawArrays(GL_TRIANGLES, 0, g.vcount);
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            p_glBindBuffer(GL_ARRAY_BUFFER, 0);
            glDisableClientState(GL_VERTEX_ARRAY);
        }
        if (g.edgesOn && g.lcount > 0) {
            glColor3f(0.06f, 0.07f, 0.08f);
            glEnableClientState(GL_VERTEX_ARRAY);
            p_glBindBuffer(GL_ARRAY_BUFFER, g.lbo);
            glVertexPointer(3, GL_FLOAT, 3 * sizeof(float), (const void*)0);
            glDrawArrays(GL_LINES, 0, g.lcount);
            p_glBindBuffer(GL_ARRAY_BUFFER, 0);
            glDisableClientState(GL_VERTEX_ARRAY);
        }
    }

    // HUD
    if (g.hudTex) {
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(1, 1, 1, 1);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0, g.winW, g.winH, 0, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glBindTexture(GL_TEXTURE_2D, g.hudTex);
        const float w = 520.f, h = 258.f;
        glBegin(GL_QUADS);
        glTexCoord2f(0, 0); glVertex2f(0, 0);
        glTexCoord2f(1, 0); glVertex2f(w, 0);
        glTexCoord2f(1, 1); glVertex2f(w, h);
        glTexCoord2f(0, 1); glVertex2f(0, h);
        glEnd();
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_BLEND);
        glDisable(GL_TEXTURE_2D);
    }

    SwapBuffers(g.hdc);
}

// ---------------------------------------------------------------- 加载
static step::Options tierOptions(int tier) {
    step::Options o;
    o.maxTris = kTris[tier];
    o.angle = kAng[tier];
    o.arc = kArc[tier];
    o.maxLines = 20000;
    o.solid = true;
    o.holes = true;
    o.assemblies = true;
    o.threads = 0;
    return o;
}

static void rebuildHudAndTitle();

static void loadFile(const std::wstring& path, bool forceRecompute) {
    const double t0 = nowMs();
    g.path = path;
    g.fromCache = false;
    g.wallDone = false;
    g.wallPending = false;
    g.wall = 0;
    g.featureLines.clear();
    g.mesh = step::Mesh();
    g.status = L"加载中…";
    rebuildHudAndTitle();
    render();

    if (isSTL(path)) {
        step::loadSTLFile(path, g.mesh);
        g.engine = 0;
    } else {
        uint64_t mt = 0, sz = 0;
        fileInfo(path, mt, sz);
        const uint64_t key = step::meshCacheKey(path, mt, sz, g.tier, g.engine);
        const std::wstring dir = step::viewerCacheDir();
        if (!forceRecompute && step::meshCacheLoad(dir, key, g.mesh)) {
            g.fromCache = true;
        } else {
            std::string text;
            if (step::readFile(path, text)) {
                step::Options opt = tierOptions(g.tier);
                bool ok = false;
#ifdef USE_OCCT
                if (g.engine == 1) ok = step::buildMeshOCCT(text, opt, g.mesh);
#endif
                if (!ok) {
                    g.mesh = step::buildMesh(text, opt);
                    if (g.engine == 1) g.engine = 0;      // OCCT 不可用时退回 fast
                }
            }
            if (!g.mesh.empty()) step::meshCacheSave(dir, key, g.mesh, g.tier, g.engine);
        }
    }

    g.loadMs = nowMs() - t0;
    g.status.clear();
    if (g.mesh.tris.empty()) {
        g.status = L"无法解析该文件";
        rebuildHudAndTitle();
        render();
        return;
    }

    computeBounds();
    fitView();
    uploadMesh();

    // 壁厚：中/小模型同步算（<150 万面），超大模型等用户按 W
    if (g.mesh.tris.size() <= 1500000) {
        g.wall = step::estimateWallThickness(g.mesh, 4000, &g.wallMin);
        g.wallDone = true;
    } else {
        g.wallPending = true;
    }
    rebuildHudAndTitle();
    render();
}

static void rebuildHudAndTitle() {
    buildHud();
    std::wstring title = fmt(L"STP Viewer — %s  [%s · %s · %lld 三角]",
                             baseName(g.path).c_str(), isSTL(g.path) ? L"STL" : L"STEP",
                             g.engine ? L"exact" : L"fast", (long long)g.mesh.tris.size());
    SetWindowTextW(g.hwnd, title.c_str());
}

static void openDialog() {
    wchar_t file[1024]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"三维模型 (*.stp;*.step;*.stl)\0*.stp;*.step;*.STP;*.STEP;*.stl;*.STL\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) loadFile(file, false);
}

static void toggleEdges() {
    g.edgesOn = !g.edgesOn;
    if (g.edgesOn && g.mesh.lines.empty()) {
        // OCCT 网格没有现成结构线：按二面角现场提取（超大网格自动跳过）
        g.featureLines = step::buildFeatureEdges(g.mesh, 25.0, 1500000);
    }
    uploadMesh();
    rebuildHudAndTitle();
    render();
}

// ---------------------------------------------------------------- 窗口
static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_SIZE:
            g.winW = LOWORD(lp);
            g.winH = HIWORD(lp);
            render();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            render();
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            g.dragging = true;
            g.lastX = GET_X_LPARAM(lp);
            g.lastY = GET_Y_LPARAM(lp);
            SetCapture(h);
            return 0;
        case WM_LBUTTONUP:
            g.dragging = false;
            ReleaseCapture();
            return 0;
        case WM_RBUTTONDOWN:
            g.dragging = true;
            g.lastX = GET_X_LPARAM(lp);
            g.lastY = GET_Y_LPARAM(lp);
            SetCapture(h);
            return 0;
        case WM_RBUTTONUP:
            g.dragging = false;
            ReleaseCapture();
            return 0;
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            if (g.dragging) {
                const int dx = x - g.lastX, dy = y - g.lastY;
                g.lastX = x;
                g.lastY = y;
                if (wp & MK_RBUTTON) {
                    const float k = g.dist * 0.0016f;
                    g.panX -= dx * k;
                    g.panY += dy * k;
                } else {
                    g.yaw += dx * 0.42f;
                    g.pitch += dy * 0.42f;
                    if (g.pitch > 89.f) g.pitch = 89.f;
                    if (g.pitch < -89.f) g.pitch = -89.f;
                }
                render();
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            g.dist *= (d > 0 ? 0.86f : 1.16f);
            if (g.dist < g.radius * 0.02f) g.dist = g.radius * 0.02f;
            if (g.dist > g.radius * 200.f) g.dist = g.radius * 200.f;
            render();
            return 0;
        }
        case WM_DROPFILES: {
            HDROP drop = (HDROP)wp;
            wchar_t file[MAX_PATH]{};
            if (DragQueryFileW(drop, 0, file, MAX_PATH)) loadFile(file, false);
            DragFinish(drop);
            return 0;
        }
        case WM_KEYDOWN:
            switch (wp) {
                case 'O': openDialog(); return 0;
                case 'C':
                    g.colorIdx = (g.colorIdx + 1) % 4;
                    rebuildHudAndTitle();
                    render();
                    return 0;
                case '1': case '2': case '3': case '4':
                    g.tier = (int)(wp - '1');
                    if (!g.path.empty()) loadFile(g.path, false);
                    return 0;
                case 'F': fitView(); render(); return 0;
                case 'R':
                    if (!g.path.empty()) loadFile(g.path, true);
                    return 0;
                case 'E': toggleEdges(); return 0;
                case 'W':
                    if (!g.mesh.tris.empty() && !g.wallDone) {
                        g.wall = step::estimateWallThickness(g.mesh, 4000, &g.wallMin);
                        g.wallDone = true;
                        g.wallPending = false;
                        rebuildHudAndTitle();
                        render();
                    }
                    return 0;
                case 'X':
                    g.engine = g.engine ? 0 : 1;
                    if (!g.path.empty()) loadFile(g.path, false);
                    return 0;
                case VK_ESCAPE:
                    PostMessageW(h, WM_CLOSE, 0, 0);
                    return 0;
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static bool initGL(HWND hwnd) {
    g.hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int pf = ChoosePixelFormat(g.hdc, &pfd);
    if (!pf || !SetPixelFormat(g.hdc, pf, &pfd)) return false;
    g.glrc = wglCreateContext(g.hdc);
    if (!g.glrc || !wglMakeCurrent(g.hdc, g.glrc)) return false;
    p_wglSwapIntervalEXT = (PFN_wglSwapIntervalEXT)wglGetProcAddress("wglSwapIntervalEXT");
    if (p_wglSwapIntervalEXT) p_wglSwapIntervalEXT(0);
    p_glGenBuffers = (PFN_glGenBuffers)wglGetProcAddress("glGenBuffers");
    p_glBindBuffer = (PFN_glBindBuffer)wglGetProcAddress("glBindBuffer");
    p_glBufferData = (PFN_glBufferData)wglGetProcAddress("glBufferData");
    p_glDeleteBuffers = (PFN_glDeleteBuffers)wglGetProcAddress("glDeleteBuffers");
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);          // 装配镜像件可能反向，双面渲染更稳
    return true;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g.inst = inst;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClass;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    if (!RegisterClassExW(&wc)) return 1;

    g.hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"STP Viewer",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             1100, 760, nullptr, nullptr, inst, nullptr);
    if (!g.hwnd) return 2;
    DragAcceptFiles(g.hwnd, TRUE);
    if (!initGL(g.hwnd)) {
        MessageBoxW(g.hwnd, L"OpenGL 初始化失败（需要显卡驱动支持 OpenGL）", L"STP Viewer", MB_ICONERROR);
        return 3;
    }
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    g.winW = rc.right;
    g.winH = rc.bottom;

    // 命令行参数：StepViewer.exe model.stp [--exact] [--tier N]
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--exact") g.engine = 1;
            else if (a == L"--fast") g.engine = 0;
            else if (a == L"--tier" && i + 1 < argc) {
                int t = _wtoi(argv[++i]);
                if (t >= 1 && t <= 4) g.tier = t - 1;
            } else if (!a.empty() && a[0] != L'-') {
                g.path = a;
            }
        }
        LocalFree(argv);
    }

    ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    if (!g.path.empty()) loadFile(g.path, false);
    else { buildHud(); render(); }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g.glrc) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(g.glrc);
    }
    return 0;
}
