#pragma once
// mesh_io.h - STL 读取 + 三角化缓存 + 渲染顶点流（P6 原生查看器）
// 纯 C++17；只有文件路径部分带平台分支，序列化可在 Linux 上单测。
#include "step_core.h"

#include <cstdint>
#include <string>
#include <vector>

namespace step {

// ---------------------------------------------------------------- STL
// 自动识别二进制 / ASCII；失败返回 false
bool loadSTL(const std::string& data, Mesh& out);
bool loadSTLFile(const std::wstring& path, Mesh& out);

// ---------------------------------------------------------------- 缓存
// 键：路径 + 修改时间 + 大小 + 精度档 + 引擎 + 版本号（改算法就 +1，旧缓存自动失效）
// v2: 建网不再抽样/抽稀（修复破面），网格内容与 v1 不同
static const unsigned kMeshCacheVersion = 2;
uint64_t meshCacheKey(const std::wstring& path, uint64_t mtime, uint64_t size,
                      int tier, int engine);

// 保存为 float32 三角汤（与 VBO 同构，加载后可直接上传显卡）
bool meshCacheSave(const std::wstring& dir, uint64_t key, const Mesh& mesh, int tier, int engine);
bool meshCacheLoad(const std::wstring& dir, uint64_t key, Mesh& mesh);
std::wstring viewerCacheDir();
size_t meshCacheClear(const std::wstring& dir);
// 缓存文件字节数（占用提示用）
uint64_t meshCacheBytes(const std::wstring& dir);

// ---------------------------------------------------------------- 顶点流
// 交错布局 [px,py,pz,nx,ny,nz] float32，直接喂 glDrawArrays(GL_TRIANGLES)
void buildVertexStream(const Mesh& mesh, std::vector<float>& out);
// 结构线：[ax,ay,az,bx,by,bz] float32
void buildLineStream(const std::vector<Line>& lines, std::vector<float>& out);

} // namespace step
