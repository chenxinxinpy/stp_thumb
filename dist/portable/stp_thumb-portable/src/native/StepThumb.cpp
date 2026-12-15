// StepThumb.cpp - 原生 64 位 COM 外壳扩展
//   IThumbnailProvider  : 资源管理器 .stp/.step 缩略图
//   IPreviewHandler     : 资源管理器右侧预览窗格
// 所有 STEP 解析都在异常保护内执行；任何失败只返回错误码，不拖累宿主进程。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX            // 否则 windows.h 的 min/max 宏会破坏 std::min/std::max
#include <windows.h>
#include <objbase.h>
#ifdef __GNUC__
#include <shobjidl.h>
#include <thumbcache.h>
#include <propsys.h>
#else
#include <shobjidl_core.h>
#include <thumbcache.h>
#include <propsys.h>
#endif
#include <shlwapi.h>
#include <synchapi.h>

#include <atomic>
#include <string>
#include <vector>
#include <algorithm>
#include <new>

#include "step_core.h"
#include "thumb_cache.h"
#ifdef USE_OCCT
#include "step_occt.h"
#endif

#ifndef __GNUC__
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "propsys.lib")
#endif

// {7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30} 缩略图 provider
static const CLSID CLSID_StepThumb = { 0x7c3a9e21,0x4f58,0x4b0a,{0x9c,0x71,0x2d,0x6e,0x8b,0x5f,0x1a,0x30} };
// {7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31} 预览窗格 handler
static const CLSID CLSID_StepPreview = { 0x7c3a9e21,0x4f58,0x4b0a,{0x9c,0x71,0x2d,0x6e,0x8b,0x5f,0x1a,0x31} };

// 自定义 IID（避免 __uuidof 的编译器差异，MSVC / MinGW 通用）
static const GUID GUID_IUnknown              = {0x00000000,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
static const GUID GUID_IClassFactory         = {0x00000001,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
static const GUID GUID_IThumbnailProvider    = {0xe357fccd,0xa995,0x4576,{0xb0,0x1f,0x23,0x46,0x30,0x15,0x4e,0x96}};
static const GUID GUID_IInitializeWithFile   = {0xb7d14566,0x0509,0x4cce,{0xa7,0x1f,0x0a,0x55,0x42,0x33,0xbd,0x9b}};
static const GUID GUID_IInitializeWithStream = {0xb824b49d,0x22ac,0x4161,{0xac,0x8a,0x99,0x16,0xe8,0xfa,0x3f,0x7f}};
static const GUID GUID_IPreviewHandler       = {0x8895b1c6,0xb41f,0x4c1c,{0xa5,0x62,0x0d,0x56,0x42,0x50,0x83,0x6f}};
static const GUID GUID_IPreviewHandlerVisuals= {0x196bf9a5,0xb346,0x4ef0,{0xaa,0x1e,0x5d,0xcd,0xb7,0x67,0x68,0xb1}};
static const GUID GUID_IObjectWithSite       = {0xfc4801a3,0x2ba9,0x11cf,{0xa2,0x29,0x00,0xaa,0x00,0x3d,0x73,0x52}};
static const GUID GUID_IOleWindow            = {0x00000114,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};

#ifndef WTSAT_ARGB
#define WTSAT_ARGB 2
#endif

static HINSTANCE g_hInst = nullptr;
// 引擎选择（P4）：
//   0 = fast（默认，自研解析器；26s -> ~0.2s）
//   1 = exact（OCCT 精确路径，保留完整 B-rep 能力）
//   2 = auto（先 fast，结果可疑时回退 exact）
// 环境变量 STEPTHUMB_ENGINE=native|fast|exact|occt|auto 可覆盖
static int g_engineMode = 0;
static std::atomic<LONG> g_objects(0);
static std::atomic<LONG> g_locks(0);
static SRWLOCK g_cacheLock = SRWLOCK_INIT;
static std::wstring g_cacheDir;          // 惰性初始化为 %LOCALAPPDATA%\StepThumb\cache

struct CacheEntry {
    std::wstring key;
    FILETIME ft{};
    int size = 0;
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;
};
static std::vector<CacheEntry> g_cache;

extern "C" BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = h;
        DisableThreadLibraryCalls(h);
        wchar_t buf[32]{};
        if (GetEnvironmentVariableW(L"STEPTHUMB_ENGINE", buf, 32) > 0) {
            if (_wcsicmp(buf, L"native") == 0 || _wcsicmp(buf, L"fast") == 0) g_engineMode = 0;
            else if (_wcsicmp(buf, L"exact") == 0 || _wcsicmp(buf, L"occt") == 0) g_engineMode = 1;
            else if (_wcsicmp(buf, L"auto") == 0) g_engineMode = 2;
        }
    }
    return TRUE;
}

// --------------------------------------------------------------- 通用工具
static std::wstring fileKey(const std::wstring& path) {
    FILETIME ft{};
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) ft = fad.ftLastWriteTime;
    return path + L"|" + std::to_wstring(ft.dwHighDateTime) + L":" + std::to_wstring(ft.dwLowDateTime);
}

// 【修复】流初始化时拿不到文件路径，缓存键必须退化成「内容哈希」。
// 原来这里用的是常量 L"#stream"，导致同一进程内所有文件共用同一条缓存：
// 第一个文件渲染完写入缓存，之后每个文件都直接命中，缩略图全部变成第一个模型的样子。
// 这正是「同一文件夹下所有模型缩略图都一样」的原因。
static std::wstring contentKey(const std::string& data) {
    uint64_t h = 1469598103934665603ull;           // FNV-1a 64 位
    for (unsigned char c : data) { h ^= c; h *= 1099511628211ull; }
    return L"#c" + std::to_wstring(h) + L"|" + std::to_wstring(data.size());
}

static bool cached(const std::wstring& key, int size, step::Image& img) {
    bool found = false;
    AcquireSRWLockShared(&g_cacheLock);
    for (const auto& c : g_cache) {
        if (c.key == key && c.size == size) {
            img.w = c.w; img.h = c.h; img.bgra = c.bgra; found = true; break;
        }
    }
    ReleaseSRWLockShared(&g_cacheLock);
    return found;
}

static void putCache(const std::wstring& key, int size, const step::Image& img) {
    AcquireSRWLockExclusive(&g_cacheLock);
    if (g_cache.size() >= 8) g_cache.erase(g_cache.begin());
    CacheEntry c;
    c.key = key; c.size = size; c.w = img.w; c.h = img.h; c.bgra = img.bgra;
    g_cache.push_back(std::move(c));
    ReleaseSRWLockExclusive(&g_cacheLock);
}

// 自动超采样倍率（与 step_core.render 的内部规则一致，必须一起写进缓存键）
static int autoSs(int size) { return (size <= 1200) ? 2 : 1; }

static const std::wstring& cacheDir() {
    if (g_cacheDir.empty()) g_cacheDir = step::defaultCacheDir();
    return g_cacheDir;
}

// 磁盘缓存键：路径 + 修改时间 + 大小 + 输出尺寸 + 超采样 + 引擎
static uint64_t diskKeyForPath(const std::wstring& path, int size, int ss, step::EngineId eng) {
    uint64_t mt = 0, sz = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        mt = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
        sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    }
    return step::cacheKey(path, mt, sz, size, ss, eng);
}

// 流初始化时没有路径，只能退化成内容哈希（同 contentKey 的思路）
static uint64_t diskKeyForContent(const std::string& data, int size, int ss, step::EngineId eng) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : data) { h ^= c; h *= 1099511628211ull; }
    return step::cacheKey(L"#content", h, data.size(), size, ss, eng);
}

// 解析 + 渲染，绝不抛异常到 COM 边界；used 返回实际使用的引擎（写缓存用）
static bool makeImage(const std::string& text, int size, step::Image& img, step::EngineId& used) {
    try {
        if (text.size() > 64u*1024u*1024u) return false;
        step::Options opt;
        // 三角上限/角度偏差按输出尺寸分档：缩略图 256 用 30k 已经肉眼看不出折面，
        // 预览窗格（~900px）给到 15 万才能撑住大图细节。
        // 三角预算只当内存/时间护栏，超了降曲线密度重建一次，绝不再删三角（删了就是破面）。
        // 实测 5300 面 / 15.9 万三角在 256px 下只多 ~20ms 渲染，所以护栏给得比旧版宽松得多。
        opt.maxTris = (size <= 300) ? 800000 : (size <= 700 ? 1500000 : 2000000);
        opt.angle   = (size <= 300) ? 0.45 : (size <= 700 ? 0.30 : 0.22);
        opt.solid = true;                       // 实体着色（与 stl-thumb 观感一致）
        opt.maxLines = std::max(600, std::min(3000, size*5));
        opt.holes = true;                       // P2：挖掉 FACE_BOUND 内环
        opt.assemblies = true;                  // P2：应用 MAPPED_ITEM / 装配变换
        // dllhost 可能并发处理多个文件，单次建网不要把核数吃满
        opt.threads = (size <= 300) ? 2 : 4;

        step::Mesh mesh;
        bool occt = false;
        const int mode = g_engineMode;
#ifdef USE_OCCT
        if (mode == 1) occt = step::buildMeshOCCT(text, opt, mesh);
#endif
        if (!occt) mesh = step::buildMesh(text, opt);
#ifdef USE_OCCT
        // auto：自研结果可疑（没有面/没有三角）时回退精确路径
        if (!occt && mode == 2 && (mesh.tris.empty() || mesh.stats.faces == 0)) {
            if (step::buildMeshOCCT(text, opt, mesh)) occt = true;
        }
#endif
        used = occt ? step::EngineId::Exact : step::EngineId::Fast;
        if (mesh.empty()) return false;
        mesh.normalize();
        // 三角化失败（无有效闭环）时退回线框，避免出现空白图
        img = mesh.tris.empty() ? step::render(mesh, size, 0x00FAFBFD, true)
                                : step::render(mesh, size, 0x00FAFBFD, false, occt);
        return !img.empty();
    } catch (...) { return false; }
}

static bool readStream(IStream* st, std::string& out) {
    if (!st) return false;
    STATSTG stg{};
    if (FAILED(st->Stat(&stg, STATFLAG_NONAME))) return false;
    LARGE_INTEGER zero{};
    if (FAILED(st->Seek(zero, STREAM_SEEK_SET, nullptr))) return false;
    ULONGLONG total = (ULONGLONG)stg.cbSize.QuadPart;
    if (total == 0 || total > 64ull*1024ull*1024ull) return false;
    out.resize((size_t)total);
    ULONG got = 0, done = 0;
    HRESULT hr = st->Read(&out[0], (ULONG)total, &got);
    done = got;
    while (SUCCEEDED(hr) && done < total) {
        got = 0;
        hr = st->Read(&out[done], (ULONG)(total-done), &got);
        if (got == 0) break;
        done += got;
    }
    out.resize(done);
    return done > 0;
}

// 由 32bpp BGRA 生成 HBITMAP（top-down DIB）
static HBITMAP makeBitmap(const step::Image& img) {
    if (img.empty()) return nullptr;
    BITMAPINFOHEADER bh{};
    bh.biSize = sizeof(BITMAPINFOHEADER);
    bh.biWidth = img.w;
    bh.biHeight = -img.h;              // 负 = top-down
    bh.biPlanes = 1;
    bh.biBitCount = 32;
    bh.biCompression = BI_RGB;
    BITMAPINFO bi{};
    bi.bmiHeader = bh;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP hb = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!hb || !bits) return hb;
    memcpy(bits, img.bgra.data(), img.bgra.size());
    return hb;
}

// --------------------------------------------------------------- 缩略图 provider
class ThumbProvider : public IThumbnailProvider,
                      public IInitializeWithFile,
                      public IInitializeWithStream {
    std::atomic<LONG> ref_{1};
    std::wstring path_;
    std::string content_;
public:
    ThumbProvider() { ++g_objects; }
    virtual ~ThumbProvider() { --g_objects; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, GUID_IUnknown) || IsEqualIID(riid, GUID_IThumbnailProvider))
            *ppv = static_cast<IThumbnailProvider*>(this);
        else if (IsEqualIID(riid, GUID_IInitializeWithFile))
            *ppv = static_cast<IInitializeWithFile*>(this);
        else if (IsEqualIID(riid, GUID_IInitializeWithStream))
            *ppv = static_cast<IInitializeWithStream*>(this);
        if (!*ppv) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --ref_;
        if (!r) delete this;
        return (ULONG)r;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR pszFilePath, DWORD) override {
        if (!pszFilePath) return E_INVALIDARG;
        try { path_ = pszFilePath; content_.clear(); return S_OK; }
        catch (...) { return E_OUTOFMEMORY; }
    }
    HRESULT STDMETHODCALLTYPE Initialize(IStream* pstream, DWORD) override {
        try { return readStream(pstream, content_) ? S_OK : E_FAIL; }
        catch (...) { return E_FAIL; }
    }

    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_POINTER;
        *phbmp = nullptr;
        *pdwAlpha = (WTS_ALPHATYPE)WTSAT_ARGB;
        try {
            int size = (int)cx;
            if (size < 16) size = 16;
            if (size > 1024) size = 1024;
            step::Image img;
            // 【修复】原来：path_.empty() ? L"#stream" : fileKey(path_)
            // 常量键会让流初始化的所有文件串台，改为内容哈希。
            std::wstring key = !path_.empty() ? fileKey(path_) : contentKey(content_);
            if (!cached(key, size, img)) {
                std::string text = content_;
                if (text.empty() && !path_.empty()) step::readFile(path_, text);
                if (text.empty()) return E_FAIL;
                const int ss = autoSs(size);
                auto keyFor = [&](step::EngineId eng) {
                    return !path_.empty() ? diskKeyForPath(path_, size, ss, eng)
                                          : diskKeyForContent(text, size, ss, eng);
                };
                // 先查磁盘缓存：跨进程有效，进程被回收也不丢
                uint64_t dk = keyFor(g_engineMode == 1 ? step::EngineId::Exact : step::EngineId::Fast);
                bool diskHit = step::cacheLoad(cacheDir(), dk, img);
#ifdef USE_OCCT
                if (!diskHit && g_engineMode == 2) {
                    dk = keyFor(step::EngineId::Exact);
                    diskHit = step::cacheLoad(cacheDir(), dk, img);
                }
#endif
                if (!diskHit) {
                    step::EngineId used = step::EngineId::Fast;
                    if (!makeImage(text, size, img, used)) return E_FAIL;
                    step::cacheSave(cacheDir(), keyFor(used), img, ss, used);
                }
                putCache(key, size, img);
            }
            HBITMAP hb = makeBitmap(img);
            if (!hb) return E_FAIL;
            *phbmp = hb;
            return S_OK;
        } catch (...) { return E_FAIL; }
    }
};

// --------------------------------------------------------------- 预览窗格
static const wchar_t* kWndClass = L"StepThumbPreviewWnd";
static bool g_classReady = false;
class PreviewHandler;
static LRESULT CALLBACK PreviewWndProc(HWND, UINT, WPARAM, LPARAM);

static void ensureClass() {
    if (g_classReady) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = PreviewWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kWndClass;
    wc.hbrBackground = nullptr;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (RegisterClassW(&wc)) g_classReady = true;
}

class PreviewHandler : public IPreviewHandler,
                       public IPreviewHandlerVisuals,
                       public IObjectWithSite,
                       public IOleWindow,
                       public IInitializeWithFile,
                       public IInitializeWithStream {
    std::atomic<LONG> ref_{1};
    std::wstring path_;
    std::string content_;
    HWND parent_ = nullptr, hwnd_ = nullptr;
    RECT rect_{};
    IUnknown* site_ = nullptr;
    step::Image img_;
    bool loaded_ = false;
public:
    PreviewHandler() { ++g_objects; }
    virtual ~PreviewHandler() { Unload(); if (site_) { site_->Release(); site_ = nullptr; } --g_objects; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, GUID_IUnknown) || IsEqualIID(riid, GUID_IPreviewHandler))
            *ppv = static_cast<IPreviewHandler*>(this);
        else if (IsEqualIID(riid, GUID_IPreviewHandlerVisuals))
            *ppv = static_cast<IPreviewHandlerVisuals*>(this);
        else if (IsEqualIID(riid, GUID_IObjectWithSite))
            *ppv = static_cast<IObjectWithSite*>(this);
        else if (IsEqualIID(riid, GUID_IOleWindow))
            *ppv = static_cast<IOleWindow*>(this);
        else if (IsEqualIID(riid, GUID_IInitializeWithFile))
            *ppv = static_cast<IInitializeWithFile*>(this);
        else if (IsEqualIID(riid, GUID_IInitializeWithStream))
            *ppv = static_cast<IInitializeWithStream*>(this);
        if (!*ppv) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --ref_;
        if (!r) delete this;
        return (ULONG)r;
    }

    void Paint(HDC dc) {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        HBRUSH br = CreateSolidBrush(RGB(250,251,253));
        FillRect(dc, &rc, br);
        DeleteObject(br);
        if (img_.empty()) return;
        int cw = rc.right-rc.left, ch = rc.bottom-rc.top;
        if (cw <= 0 || ch <= 0) return;
        int side = (int)(std::min(cw,ch)*0.92);
        if (side < 16) return;
        int x = (cw-side)/2, y = (ch-side)/2;
        BITMAPINFOHEADER bh{};
        bh.biSize = sizeof(BITMAPINFOHEADER);
        bh.biWidth = img_.w;
        bh.biHeight = -img_.h;
        bh.biPlanes = 1;
        bh.biBitCount = 32;
        bh.biCompression = BI_RGB;
        BITMAPINFO bi{}; bi.bmiHeader = bh;
        StretchDIBits(dc, x,y,side,side, 0,0,img_.w,img_.h,
                      img_.bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }

    // IInitializeWith*
    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR pszFilePath, DWORD) override {
        if (!pszFilePath) return E_INVALIDARG;
        try { path_ = pszFilePath; content_.clear(); return S_OK; }
        catch (...) { return E_OUTOFMEMORY; }
    }
    HRESULT STDMETHODCALLTYPE Initialize(IStream* pstream, DWORD) override {
        try { return readStream(pstream, content_) ? S_OK : E_FAIL; }
        catch (...) { return E_FAIL; }
    }

    // IPreviewHandler
    HRESULT STDMETHODCALLTYPE SetWindow(HWND hwnd, const RECT* prc) override {
        parent_ = hwnd;
        if (prc) rect_ = *prc;
        if (hwnd_) {
            SetParent(hwnd_, parent_);
            MoveWindow(hwnd_, rect_.left, rect_.top,
                       rect_.right-rect_.left, rect_.bottom-rect_.top, TRUE);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRect(const RECT* prc) override {
        if (!prc) return E_INVALIDARG;
        rect_ = *prc;
        if (hwnd_) MoveWindow(hwnd_, rect_.left, rect_.top,
                              rect_.right-rect_.left, rect_.bottom-rect_.top, TRUE);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DoPreview() override {
        try {
            if (!parent_) return E_FAIL;
            ensureClass();
            if (!g_classReady) return E_FAIL;
            if (!hwnd_) {
                hwnd_ = CreateWindowExW(0, kWndClass, L"", WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN,
                    rect_.left, rect_.top,
                    std::max(1L,rect_.right-rect_.left), std::max(1L,rect_.bottom-rect_.top),
                    parent_, nullptr, g_hInst, nullptr);
                if (!hwnd_) return E_FAIL;
                SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
            }
            int size = std::min(rect_.right-rect_.left, rect_.bottom-rect_.top);
            if (size < 64) size = 512;
            if (size > 1024) size = 1024;
            std::string text = content_;
            if (text.empty() && !path_.empty()) step::readFile(path_, text);
            if (text.empty()) return E_FAIL;
            // 预览窗格同样先查磁盘缓存（1024px 一次渲染要 100ms 级）
            const int ss = autoSs(size);
            auto keyFor = [&](step::EngineId eng) {
                return !path_.empty() ? diskKeyForPath(path_, size, ss, eng)
                                      : diskKeyForContent(text, size, ss, eng);
            };
            bool hit = step::cacheLoad(cacheDir(),
                                       keyFor(g_engineMode == 1 ? step::EngineId::Exact
                                                                : step::EngineId::Fast), img_);
            if (!hit) {
                step::EngineId used = step::EngineId::Fast;
                if (!makeImage(text, size, img_, used)) return E_FAIL;
                step::cacheSave(cacheDir(), keyFor(used), img_, ss, used);
            }
            loaded_ = true;
            InvalidateRect(hwnd_, nullptr, TRUE);
            return S_OK;
        } catch (...) { return E_FAIL; }
    }
    HRESULT STDMETHODCALLTYPE Unload() override {
        if (hwnd_) { SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0); DestroyWindow(hwnd_); hwnd_ = nullptr; }
        img_ = step::Image();
        content_.clear();
        loaded_ = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        if (hwnd_) ::SetFocus(hwnd_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryFocus(HWND* phwnd) override {
        if (!phwnd) return E_POINTER;
        *phwnd = hwnd_ ? hwnd_ : GetFocus();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE TranslateAccelerator(MSG*) override { return S_FALSE; }

    // IPreviewHandlerVisuals
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(COLORREF) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetFont(const LOGFONTW*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTextColor(COLORREF) override { return S_OK; }

    // IObjectWithSite
    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* pSite) override {
        if (site_) { site_->Release(); site_ = nullptr; }
        site_ = pSite;
        if (site_) site_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSite(REFIID riid, void** ppvSite) override {
        if (!ppvSite) return E_POINTER;
        *ppvSite = nullptr;
        return site_ ? site_->QueryInterface(riid, ppvSite) : E_FAIL;
    }

    // IOleWindow
    HRESULT STDMETHODCALLTYPE GetWindow(HWND* phwnd) override {
        if (!phwnd) return E_POINTER;
        *phwnd = hwnd_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
};

static LRESULT CALLBACK PreviewWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        auto* self = (PreviewHandler*)GetWindowLongPtrW(h, GWLP_USERDATA);
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (self) self->Paint(dc);
        else FillRect(dc, &ps.rcPaint, (HBRUSH)(COLOR_WINDOW+1));
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcW(h, m, w, l);
}

// --------------------------------------------------------------- 类厂
class ClassFactory : public IClassFactory {
    std::atomic<LONG> ref_{1};
    CLSID clsid_;
public:
    explicit ClassFactory(CLSID c) : clsid_(c) { ++g_objects; }
    virtual ~ClassFactory() { --g_objects; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, GUID_IUnknown) || IsEqualIID(riid, GUID_IClassFactory))
            *ppv = static_cast<IClassFactory*>(this);
        if (!*ppv) return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --ref_; if (!r) delete this; return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        try {
            if (IsEqualCLSID(clsid_, CLSID_StepThumb)) {
                ThumbProvider* p = new ThumbProvider();
                HRESULT hr = p->QueryInterface(riid, ppv);
                p->Release();
                return hr;
            }
            if (IsEqualCLSID(clsid_, CLSID_StepPreview)) {
                PreviewHandler* p = new PreviewHandler();
                HRESULT hr = p->QueryInterface(riid, ppv);
                p->Release();
                return hr;
            }
        } catch (...) { return E_OUTOFMEMORY; }
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) ++g_locks; else --g_locks;
        return S_OK;
    }
};

#ifdef _MSC_VER
#define ST_EXPORT          // MSVC 用链接器 /EXPORT 导出，避免与 combaseapi.h 声明冲突
#else
#define ST_EXPORT __declspec(dllexport)
#endif

extern "C" ST_EXPORT HRESULT STDMETHODCALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, CLSID_StepThumb) && !IsEqualCLSID(rclsid, CLSID_StepPreview))
        return CLASS_E_CLASSNOTAVAILABLE;
    if (!IsEqualIID(riid, GUID_IClassFactory) && !IsEqualIID(riid, GUID_IUnknown))
        return E_NOINTERFACE;
    try {
        ClassFactory* f = new ClassFactory(rclsid);
        HRESULT hr = f->QueryInterface(riid, ppv);
        f->Release();
        return hr;
    } catch (...) { return E_OUTOFMEMORY; }
}

extern "C" ST_EXPORT HRESULT STDMETHODCALLTYPE DllCanUnloadNow() {
    return (g_objects.load() == 0 && g_locks.load() == 0) ? S_OK : S_FALSE;
}

// ------------------------------------------------------- 自注册（regsvr32 用）
// 便携包不跑安装器，直接用系统自带 regsvr32 注册/反注册本 DLL。
// 写入的键与安装器（Setup.cpp doInstall）完全一致，二者可互相覆盖/卸载。
// 目标位置是 HKLM，需要管理员权限；regsvr32 由管理员命令行启动即可。
extern "C" void WINAPI SHChangeNotify(LONG wEventId, UINT uFlags, const void* item1, const void* item2);

static const wchar_t* RS_THUMB   = L"{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}";
static const wchar_t* RS_PREVIEW = L"{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}";
static const wchar_t* RS_IID_THUMB   = L"{e357fccd-a995-4576-b01f-234630154e96}";
static const wchar_t* RS_IID_PREVIEW = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
// 64 位 prevhost.exe surrogate（同 MSDN: How to Register a Preview Handler）
static const wchar_t* RS_APPID = L"{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}";
static const wchar_t* RS_CLASSES = L"SOFTWARE\\Classes\\";

static LONG rsGet(const std::wstring& sub, const wchar_t* name, std::wstring& out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, sub.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &k)
        != ERROR_SUCCESS) return ERROR_FILE_NOT_FOUND;
    wchar_t buf[2048]{};
    DWORD sz = sizeof(buf), type = 0;
    LONG r = RegQueryValueExW(k, name, nullptr, &type, (BYTE*)buf, &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return r;
    out = buf;
    return ERROR_SUCCESS;
}

static LONG rsSet(const std::wstring& sub, const wchar_t* name, const std::wstring& val) {
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, sub.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                             KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) return r;
    r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val.c_str(),
                       (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r;
}

// 卸载时只删自己写的值；默认值已被别的程序接管则保留
static bool rsOurs(const std::wstring& sub, const wchar_t* expected) {
    std::wstring cur;
    if (rsGet(sub, nullptr, cur) != ERROR_SUCCESS) return true;
    return cur.empty() || _wcsicmp(cur.c_str(), expected) == 0;
}

static HRESULT rsApply(bool install) {
    if (!g_hInst) return E_UNEXPECTED;      // 没有模块句柄就无法确定要登记的 DLL 路径
    wchar_t me[MAX_PATH]{};
    if (!GetModuleFileNameW(g_hInst, me, MAX_PATH)) return HRESULT_FROM_WIN32(GetLastError());
    const std::wstring dll = me;

    LONG err = ERROR_SUCCESS;
    auto put = [&](const std::wstring& sub, const wchar_t* name, const std::wstring& val) {
        if (err != ERROR_SUCCESS) return;
        LONG r = rsSet(sub, name, val);
        if (r != ERROR_SUCCESS) err = r;
    };
    auto delIfOurs = [&](const std::wstring& sub, const wchar_t* expected) {
        if (rsOurs(sub, expected)) RegDeleteTreeW(HKEY_LOCAL_MACHINE, sub.c_str());
    };

    const std::wstring cls = RS_CLASSES;
    const std::wstring sfa = cls + L"SystemFileAssociations\\";
    const wchar_t* exts[2] = { L".stp", L".step" };

    if (install) {
        // 1) 扩展名直挂 + SystemFileAssociations（不动已有 ProgID / 打开方式）
        for (int i = 0; i < 2; ++i) {
            const std::wstring e = exts[i];
            put(cls + e + L"\\shellex\\" + RS_IID_THUMB, nullptr, RS_THUMB);
            put(sfa + e + L"\\shellex\\" + RS_IID_THUMB, nullptr, RS_THUMB);
            put(cls + e + L"\\shellex\\" + RS_IID_PREVIEW, nullptr, RS_PREVIEW);
            put(sfa + e + L"\\shellex\\" + RS_IID_PREVIEW, nullptr, RS_PREVIEW);
        }
        // 2) 独立 ProgID 兜底（不设为 .stp 默认值，避免改变双击打开方式）
        put(cls + L"StepThumb.step\\shellex\\" + RS_IID_THUMB, nullptr, RS_THUMB);
        put(cls + L"StepThumb.step\\shellex\\" + RS_IID_PREVIEW, nullptr, RS_PREVIEW);
        // 3) COM 类注册
        put(cls + L"CLSID\\" + RS_THUMB, nullptr, L"StepThumb STEP Thumbnail Provider");
        put(cls + L"CLSID\\" + RS_THUMB + L"\\InprocServer32", nullptr, dll);
        put(cls + L"CLSID\\" + RS_THUMB + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
        put(cls + L"CLSID\\" + RS_PREVIEW, nullptr, L"StepThumb STEP Preview Handler");
        put(cls + L"CLSID\\" + RS_PREVIEW, L"AppID", RS_APPID);
        put(cls + L"CLSID\\" + RS_PREVIEW + L"\\InprocServer32", nullptr, dll);
        put(cls + L"CLSID\\" + RS_PREVIEW + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
        // 4) 预览窗格清单
        put(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers\\" + std::wstring(RS_PREVIEW),
            nullptr, L"StepThumb STEP Preview Handler");
    } else {
        for (int i = 0; i < 2; ++i) {
            const std::wstring e = exts[i];
            delIfOurs(cls + e + L"\\shellex\\" + RS_IID_THUMB, RS_THUMB);
            delIfOurs(sfa + e + L"\\shellex\\" + RS_IID_THUMB, RS_THUMB);
            delIfOurs(cls + e + L"\\shellex\\" + RS_IID_PREVIEW, RS_PREVIEW);
            delIfOurs(sfa + e + L"\\shellex\\" + RS_IID_PREVIEW, RS_PREVIEW);
        }
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, (cls + L"CLSID\\" + RS_THUMB).c_str());
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, (cls + L"CLSID\\" + RS_PREVIEW).c_str());
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, (cls + L"StepThumb.step").c_str());
        RegDeleteTreeW(HKEY_LOCAL_MACHINE,
            (L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers\\" +
             std::wstring(RS_PREVIEW)).c_str());
    }

    if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);
    SHChangeNotify(0x08000000L /*SHCNE_ASSOCCHANGED*/, 0 /*SHCNF_IDLIST*/, nullptr, nullptr);
    return S_OK;
}

// MSVC 构建用链接器 /EXPORT 导出（见 build.bat），MinGW/zig 走 __declspec(dllexport)
extern "C" ST_EXPORT HRESULT STDMETHODCALLTYPE DllRegisterServer() {
    return rsApply(true);
}

extern "C" ST_EXPORT HRESULT STDMETHODCALLTYPE DllUnregisterServer() {
    return rsApply(false);
}
