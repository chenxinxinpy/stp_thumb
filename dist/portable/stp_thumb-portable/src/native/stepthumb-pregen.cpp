// stepthumb-pregen.cpp - 后台预生成缩略图（P5）
//
//   stepthumb-pregen [--size 256] [--preview] [--limit N] [--quiet] <目录> [目录...]
//
// 对目录下每个 .stp/.step 调用 IThumbnailCache::GetThumbnail(WTS_EXTRACT)，
// 让 Windows 缩略图缓存（thumbcache_*.db）里直接有图。之后资源管理器**首次**
// 打开该文件夹就是缓存命中（10–25 ms/个），用户侧"秒开"。
//
// 建议由计划任务在空闲时调用：
//   schtasks /Create /SC ONIDLE /I 30 /TN StepThumbPregen /TR "stepthumb-pregen.exe D:\models"
#define WIN32_LEAN_AND_MEAN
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
#include <shellapi.h>
#include <shlwapi.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")

// 显式写 GUID，避免不同 SDK / 编译器下 CLSID_LocalThumbnailCache 命名不一致
static const GUID GUID_IShellItem      = {0x43826d1e,0xe718,0x42ee,{0xbc,0x55,0xa1,0xe2,0x61,0xc3,0x7b,0xfe}};
static const GUID CLSID_LocalThumbCache= {0x50ef4544,0xac9f,0x4a8e,{0xb2,0x1b,0x8a,0x26,0x18,0x0d,0xb1,0x3f}};
static const GUID IID_IThumbnailCacheD = {0xf676c15d,0x596a,0x4ce2,{0x82,0x34,0x33,0x99,0x6f,0x44,0x5d,0xb1}};

static double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static bool isStepFile(const wchar_t* name) {
    const wchar_t* dot = wcsrchr(name, L'.');
    if (!dot) return false;
    return _wcsicmp(dot, L".stp") == 0 || _wcsicmp(dot, L".step") == 0;
}

static void collect(const std::wstring& dir, std::vector<std::wstring>& out, size_t limit) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            collect(p, out, limit);
        } else if (isStepFile(fd.cFileName)) {
            out.push_back(p);
            if (limit && out.size() >= limit) break;
        }
        if (limit && out.size() >= limit) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// 返回：0 = 命中缓存已存在，1 = 新生成，-1 = 失败
static int ensureThumb(IThumbnailCache* cache, const std::wstring& path, UINT cx, bool force,
                       double* ms) {
    const double t0 = now_ms();
    IShellItem* item = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, GUID_IShellItem, (void**)&item);
    if (FAILED(hr) || !item) return -1;

    if (!force) {                     // 已有缓存就跳过，让增量运行几乎免费
        ISharedBitmap* sb = nullptr;
        WTS_CACHEFLAGS flags = WTS_DEFAULT;
        WTS_THUMBNAILID id{};
        hr = cache->GetThumbnail(item, cx, WTS_INCACHEONLY, &sb, &flags, &id);
        if (SUCCEEDED(hr) && sb) { sb->Release(); item->Release(); *ms = now_ms() - t0; return 0; }
        if (sb) sb->Release();
    }

    ISharedBitmap* sb = nullptr;
    WTS_CACHEFLAGS flags = WTS_DEFAULT;
    WTS_THUMBNAILID id{};
    hr = cache->GetThumbnail(item, cx, WTS_EXTRACT, &sb, &flags, &id);
    item->Release();
    if (sb) sb->Release();
    *ms = now_ms() - t0;
    return SUCCEEDED(hr) ? 1 : -1;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    UINT cx = 256;
    bool preview = false, quiet = false, force = false;
    size_t limit = 0;
    std::vector<std::wstring> dirs;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--size" && i + 1 < argc) cx = (UINT)_wtoi(argv[++i]);
        else if (a == L"--preview") preview = true;
        else if (a == L"--force") force = true;
        else if (a == L"--quiet") quiet = true;
        else if (a == L"--limit" && i + 1 < argc) limit = (size_t)_wtoi(argv[++i]);
        else if (a == L"--help" || a == L"-h") {
            std::printf("stepthumb-pregen [--size 256] [--preview] [--force] [--limit N] [--quiet] <目录...>\n");
            return 0;
        } else dirs.push_back(a);
    }
    if (dirs.empty()) {
        std::printf("stepthumb-pregen <目录...>\n");
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        std::printf("FAIL CoInitializeEx\n");
        return 3;
    }
    IThumbnailCache* cache = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_LocalThumbCache, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IThumbnailCacheD, (void**)&cache);
    if (FAILED(hr) || !cache) {
        std::printf("FAIL CoCreateInstance(IThumbnailCache) hr=0x%08X\n", (unsigned)hr);
        CoUninitialize();
        return 4;
    }

    std::vector<std::wstring> files;
    for (const auto& d : dirs) collect(d, files, limit);
    if (!quiet) std::printf("found %zu STEP files\n", files.size());

    size_t hit = 0, made = 0, fail = 0;
    const double t0 = now_ms();
    double worst = 0;
    std::wstring worstFile;
    for (const auto& f : files) {
        double ms = 0;
        int r = ensureThumb(cache, f, cx, force, &ms);
        if (r == 0) ++hit;
        else if (r == 1) { ++made; if (ms > worst) { worst = ms; worstFile = f; } }
        else ++fail;
        if (!quiet && r >= 0)
            std::printf("  [%s] %6.0f ms  %ls\n", r == 0 ? "hit " : "gen ", ms, f.c_str());
        if (preview) {
            double ms2 = 0;
            if (ensureThumb(cache, f, 1024, force, &ms2) == 1) ++made;
        }
    }
    const double total = now_ms() - t0;
    std::printf("\nfiles=%zu hit=%zu generated=%zu failed=%zu  total=%.0f ms (%.0f ms/file)\n",
                files.size(), hit, made, fail, total, files.empty() ? 0.0 : total / files.size());
    if (!worstFile.empty()) std::printf("slowest: %.0f ms  %ls\n", worst, worstFile.c_str());

    cache->Release();
    CoUninitialize();
    return fail && !made && !hit ? 1 : 0;
}
