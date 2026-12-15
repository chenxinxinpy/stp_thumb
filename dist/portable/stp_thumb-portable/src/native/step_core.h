#pragma once
// step_core.h - STEP(AP203/214/242) B-rep -> 32bpp BGRA 位图
// 纯 C++17 标准库实现，不依赖 Windows 头、不依赖任何第三方库。
// 与 step_thumb.py 的算法完全一致（含四处修正：复合实体、有向边串联、
// 圆弧 same_sense、背面线剔除）。

#include <cstdint>
#include <string>
#include <vector>

namespace step {

struct Vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
    Vec3() = default;
    Vec3(double a, double b, double c) : x(a), y(b), z(c) {}
};

struct Tri {
    Vec3 a, b, c;
    Vec3 na, nb, nc;        // 顶点法线（仅 smooth=true 时有效）
    bool smooth = false;    // true = Gouraud 插值着色，false = 整片平面着色
};
struct Line { Vec3 a, b, ctr; };

struct Stats {
    size_t entities = 0;
    size_t faces = 0;
    size_t loops = 0;
    size_t innerBounds = 0;     // 被挖掉的内环数量（P2）
    size_t instances = 0;       // 装配实例数量（P2；非装配件为 1）
    bool assembly = false;      // 是否识别到装配结构（P2）
    double sx = 0.0, sy = 0.0, sz = 0.0;   // 原始包围盒尺寸 (mm)
    size_t facesDrawn = 0;      // 真正出了三角的面数；应等于 faces（否则就是丢面=破洞）
};

struct Options {
    int arc = 8;            // 每条曲线边的采样段数
    int maxTris = 20000;    // 三角形上限
    int maxLines = 6000;    // 边界线抽稀上限
    bool solid = false;     // false = wireframe（默认），true = 全部近似填充
    double angle = 0.30;    // 仅 OCCT 后端：相邻面片角度偏差(rad)，越大越省

    // ---- P2/P3 新增（默认值与旧行为一致或更优，见 docs 方案）----
    bool holes = true;      // 挖掉 FACE_BOUND 内环（P2）
    bool assemblies = true; // 应用 MAPPED_ITEM / 装配变换（P2）
    int  maxInstances = 512;// 装配实例上限，防递归爆炸
    int  threads = 0;       // 建网线程数；0 = 自动（上限 4），1 = 单线程（P3）
};

// 分阶段计时，仅用于基准/诊断（P0）
struct BuildStats {
    double parseMs = 0.0;
    double meshMs = 0.0;
    size_t parsedEntities = 0;   // 真正解析了参数的实体数（P1 惰性解析后 < entities）
};

struct Mesh {
    std::vector<Tri> tris;
    std::vector<Line> lines;
    Stats stats;
    bool empty() const { return tris.empty() && lines.empty(); }
    // 重心居中 + 最大边归一到 [-1,1]；成功返回 true
    bool normalize();
};

// 32bpp BGRA，自上而下逐行，alpha 恒为 255
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;
    bool empty() const { return w <= 0 || h <= 0 || bgra.empty(); }
};

// 解析 STEP 文本并构建近似网格（线程安全，无全局状态）
Mesh buildMesh(const std::string& text, const Options& opt);

// 同上，附带分阶段计时（P0 基线护栏用）
Mesh buildMeshTimed(const std::string& text, const Options& opt, BuildStats& out);

// 网格指纹：三角形/线段逐字节 FNV-1a 64。用于「新旧实现输出必须完全一致」的回归校验。
uint64_t meshHash(const Mesh& mesh);

// 解析结果的规范化文本 dump（每行 "#id KIND args..."）。
// 用于和 Python 参考实现（step_thumb.py）逐行比对，保证两边读到的值完全一致。
// parseAll=true 时连惰性跳过的曲面实体也解析，便于全量比对。
std::string dumpParse(const std::string& text, bool parseAll = true);

// z-buffer 软件光栅化；size 为输出正方形边长；bg 为 0x00RRGGBB
// edges=false 时不画边界线，纯实体着色（缩略图/预览默认用法）；
// 内部按尺寸自动超采样（≤300px 用 2×，≤1200px 用 2×，更大 1×）再做盒式降采样。
// cull=true 时剔除背面三角形（OCCT 网格朝向可靠，可消掉内部面与
// 外表共面时的深度打架网纹）；若剔除比例异常高（法线整体反了）会自动放弃。
Image render(const Mesh& mesh, int size, const uint32_t bg = 0x00FAFBFD,
             bool edges = true, bool cull = false, int ssOverride = 0);

// 读取整个文件为字符串（失败返回 false）
bool readFile(const std::wstring& path, std::string& out);

} // namespace step
