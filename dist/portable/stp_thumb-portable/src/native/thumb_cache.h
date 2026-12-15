#pragma once
// thumb_cache.h - 缩略图持久缓存（P5）
//   · 键：文件路径 + 修改时间 + 大小 + 输出尺寸 + 超采样 + 引擎版本
//   · 值：32bpp BGRA，带 16 字节头；写入用「临时文件 + 原子改名」，避免半写坏文件
//   · 序列化部分是纯标准库，可在 Linux 上单测；只有路径/目录部分带平台分支
#include "step_core.h"

#include <cstdint>
#include <string>

namespace step {

// 引擎版本号：改了渲染/解析算法就 +1，旧缓存自动失效
// v2: 修复"缩略图碎屑/破洞"（去掉三角抽稀与面抽样），旧缓存必须失效
static const uint32_t kThumbCacheVersion = 2;

enum class EngineId : uint32_t { Fast = 0, Exact = 1 };

// 缓存键（FNV-1a 64）
uint64_t cacheKey(const std::wstring& path, uint64_t mtime, uint64_t size,
                  int pixelSize, int ss, EngineId engine);

// 序列化 / 反序列化（纯内存，便于单测）
bool serializeImage(const Image& img, int ss, EngineId engine, uint64_t key, std::string& out);
bool deserializeImage(const std::string& in, Image& out, int* ssOut = nullptr,
                      EngineId* engineOut = nullptr, uint64_t* keyOut = nullptr);

// 缓存目录：Windows 为 %LOCALAPPDATA%\StepThumb\cache
std::wstring defaultCacheDir();

// 读/写；dir 为空则用 defaultCacheDir()
bool cacheLoad(const std::wstring& dir, uint64_t key, Image& out);
bool cacheSave(const std::wstring& dir, uint64_t key, const Image& img, int ss, EngineId engine);

// 清理（供「清空缩略图缓存.bat」/ 测试使用）
size_t cacheClear(const std::wstring& dir);

} // namespace step
