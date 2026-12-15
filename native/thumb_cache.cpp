// thumb_cache.cpp - 缩略图持久缓存（P5）
#include "thumb_cache.h"

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace step {

namespace {

const char kMagic[4] = {'S', 'T', 'P', 'C'};

struct Head {
    char magic[4];
    uint32_t version;
    uint32_t engine;
    int32_t pixel;     // 输出边长
    int32_t ss;        // 超采样倍率
    int32_t w, h;
    uint64_t key;
};
static_assert(sizeof(Head) == 40, "cache head must stay 40 bytes");

inline void fnv(uint64_t& h, const void* p, size_t n) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
}

} // namespace

uint64_t cacheKey(const std::wstring& path, uint64_t mtime, uint64_t size,
                  int pixelSize, int ss, EngineId engine) {
    uint64_t h = 1469598103934665603ull;
    fnv(h, path.data(), path.size() * sizeof(wchar_t));
    fnv(h, &mtime, sizeof(mtime));
    fnv(h, &size, sizeof(size));
    int32_t px = pixelSize, s = ss;
    uint32_t en = (uint32_t)engine, ver = kThumbCacheVersion;
    fnv(h, &px, sizeof(px));
    fnv(h, &s, sizeof(s));
    fnv(h, &en, sizeof(en));
    fnv(h, &ver, sizeof(ver));
    return h;
}

bool serializeImage(const Image& img, int ss, EngineId engine, uint64_t key, std::string& out) {
    if (img.empty()) return false;
    Head hd{};
    std::memcpy(hd.magic, kMagic, 4);
    hd.version = kThumbCacheVersion;
    hd.engine = (uint32_t)engine;
    hd.pixel = img.w;
    hd.ss = ss;
    hd.w = img.w;
    hd.h = img.h;
    hd.key = key;
    out.assign((const char*)&hd, sizeof(hd));
    out.append((const char*)img.bgra.data(), img.bgra.size());
    return true;
}

bool deserializeImage(const std::string& in, Image& out, int* ssOut, EngineId* engineOut,
                      uint64_t* keyOut) {
    if (in.size() < sizeof(Head)) return false;
    Head hd{};
    std::memcpy(&hd, in.data(), sizeof(hd));
    if (std::memcmp(hd.magic, kMagic, 4) != 0) return false;
    if (hd.version != kThumbCacheVersion) return false;
    if (hd.w <= 0 || hd.h <= 0 || hd.w > 4096 || hd.h > 4096) return false;
    const size_t need = (size_t)hd.w * (size_t)hd.h * 4;
    if (in.size() != sizeof(Head) + need) return false;
    out.w = hd.w;
    out.h = hd.h;
    out.bgra.assign((const uint8_t*)in.data() + sizeof(Head),
                    (const uint8_t*)in.data() + sizeof(Head) + need);
    if (ssOut) *ssOut = hd.ss;
    if (engineOut) *engineOut = (EngineId)hd.engine;
    if (keyOut) *keyOut = hd.key;
    return true;
}

std::wstring defaultCacheDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring root = (n && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L"C:\\Temp");
    return root + L"\\StepThumb\\cache";
#else
    const char* home = std::getenv("HOME");
    std::string p = std::string(home ? home : "/tmp") + "/.steppthumb/cache";
    return std::wstring(p.begin(), p.end());
#endif
}

namespace {

std::string narrow(const std::wstring& w) {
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

std::wstring widen(const std::string& s) {
#ifdef _WIN32
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
#else
    return std::wstring(s.begin(), s.end());
#endif
}

bool ensureDir(const std::wstring& dir) {
#ifdef _WIN32
    std::wstring cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur += dir[i];
        if (dir[i] == L'\\' || dir[i] == L'/') {
            if (cur.size() > 3) CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    DWORD attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    ::mkdir(narrow(dir).c_str(), 0755);
    struct stat st{};
    return ::stat(narrow(dir).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

std::wstring fileFor(const std::wstring& dir, uint64_t key) {
    wchar_t name[32]{};
    std::swprintf(name, 32, L"%016llx.thumb", (unsigned long long)key);
    return dir + L"/" + name;
}

} // namespace

bool cacheLoad(const std::wstring& dir, uint64_t key, Image& out) {
    const std::wstring path = fileFor(dir.empty() ? defaultCacheDir() : dir, key);
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(path.c_str(), L"rb");
#else
    f = std::fopen(narrow(path).c_str(), "rb");
#endif
    if (!f) return false;
    std::string buf;
    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (len <= (long)sizeof(Head) || len > 64L * 1024L * 1024L) { std::fclose(f); return false; }
    buf.resize((size_t)len);
    size_t got = std::fread(&buf[0], 1, buf.size(), f);
    std::fclose(f);
    if (got != buf.size()) return false;
    return deserializeImage(buf, out);
}

bool cacheSave(const std::wstring& dir, uint64_t key, const Image& img, int ss, EngineId engine) {
    if (img.empty()) return false;
    const std::wstring d = dir.empty() ? defaultCacheDir() : dir;
    if (!ensureDir(d)) return false;
    std::string buf;
    if (!serializeImage(img, ss, engine, key, buf)) return false;
    const std::wstring path = fileFor(d, key);
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(tmp.c_str(), L"wb");
#else
    f = std::fopen(narrow(tmp).c_str(), "wb");
#endif
    if (!f) return false;
    size_t wr = std::fwrite(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (wr != buf.size()) {
#ifdef _WIN32
        _wremove(tmp.c_str());
#else
        std::remove(narrow(tmp).c_str());
#endif
        return false;
    }
#ifdef _WIN32
    _wremove(path.c_str());                       // rename 不覆盖，先删旧文件
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(narrow(tmp).c_str(), narrow(path).c_str()) == 0;
#endif
}

size_t cacheClear(const std::wstring& dir) {
    const std::wstring d = dir.empty() ? defaultCacheDir() : dir;
    size_t n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"\\*.thumb").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        std::wstring p = d + L"\\" + fd.cFileName;
        if (DeleteFileW(p.c_str())) ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* dp = ::opendir(narrow(d).c_str());
    if (!dp) return 0;
    while (struct dirent* de = ::readdir(dp)) {
        std::string name = de->d_name;
        if (name.size() > 6 && name.substr(name.size() - 6) == ".thumb") {
            if (std::remove((narrow(d) + "/" + name).c_str()) == 0) ++n;
        }
    }
    ::closedir(dp);
#endif
    return n;
}

} // namespace step
