#pragma once
// mesh_query.h - 网格查询：壁厚射线估算 + 结构边线（P6 原生查看器）
#include "step_core.h"

#include <cstddef>
#include <vector>

namespace step {

// 壁厚估算：在抽样三角形的重心沿 -法线 打射线，取命中距离的中位数（mm）。
// minOut 返回最小命中距离（最薄处）。没有有效命中返回 0。
// samples：最多抽样多少个三角形（默认 4000，5300 面件实测足够稳定）。
double estimateWallThickness(const Mesh& mesh, size_t samples, double* minOut = nullptr);

// 结构边线：二面角 > deg 度的公共边 + 自由边界边。
// tris 超过 maxTris 时直接返回空（与旧查看器「超大网格跳过边线提取」一致）。
std::vector<Line> buildFeatureEdges(const Mesh& mesh, double deg = 25.0,
                                    size_t maxTris = 1500000);

} // namespace step
