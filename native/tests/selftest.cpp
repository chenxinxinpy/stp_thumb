// selftest.cpp - step_core 回归自测（P0~P5 验收）
//
//   selftest <fixtures 目录>
//
// 断言：
//   dense.stp          5300 面、预算内三角数、包围盒不变、惰性解析确实跳过实体
//   assembly.stp       2 实例、包围盒 400×80×40（旧实现只能到 100×80×40）
//   assembly_cdsr.stp  同上（CDSR + ITEM_DEFINED_TRANSFORMATION 表达）
//   holes.stp          内环被识别、孔区域内没有三角形（真的挖空了）
//   并行确定性          threads=1 与 threads=4 的 meshHash 必须相同
//
// 退出码：0 全通过；1 有失败。
#include "../step_core.h"
#include "../thumb_cache.h"
#include "../mesh_io.h"
#include "../mesh_query.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

static int g_fail = 0;
static int g_pass = 0;

static void check(bool ok, const char* what, const std::string& detail = "") {
    if (ok) { ++g_pass; std::printf("  PASS  %s %s\n", what, detail.c_str()); }
    else { ++g_fail; std::printf("  FAIL  %s %s\n", what, detail.c_str()); }
}

static bool loadFile(const std::string& path, std::string& out) {
    return step::readFile(std::wstring(path.begin(), path.end()), out) && !out.empty();
}

static step::Options baseOpt(int tris, int threads = 0, bool holes = true) {
    step::Options opt;
    opt.maxTris = tris;
    opt.solid = true;
    opt.arc = 8;
    opt.maxLines = 1280;
    opt.holes = holes;
    opt.threads = threads;
    return opt;
}

// 顶面（z 恒定）上是否存在覆盖点 (x,y) 的三角形
static bool topFaceContains(const step::Mesh& m, double z, double x, double y) {
    for (const auto& t : m.tris) {
        if (std::fabs(t.a.z - z) > 1e-6 || std::fabs(t.b.z - z) > 1e-6 || std::fabs(t.c.z - z) > 1e-6)
            continue;
        double d = (t.b.y - t.c.y) * (t.a.x - t.c.x) + (t.c.x - t.b.x) * (t.a.y - t.c.y);
        if (std::fabs(d) < 1e-12) continue;
        double w0 = ((t.b.y - t.c.y) * (x - t.c.x) + (t.c.x - t.b.x) * (y - t.c.y)) / d;
        double w1 = ((t.c.y - t.a.y) * (x - t.c.x) + (t.a.x - t.c.x) * (y - t.c.y)) / d;
        double w2 = 1.0 - w0 - w1;
        if (w0 >= -1e-6 && w1 >= -1e-6 && w2 >= -1e-6) return true;
    }
    return false;
}

// 未归一化网格的包围盒尺寸
static void rawBBox(const step::Mesh& m, double& sx, double& sy, double& sz) {
    double lo[3] = {1e300,1e300,1e300}, hi[3] = {-1e300,-1e300,-1e300};
    for (const auto& t : m.tris) {
        const step::Vec3* ps[3] = {&t.a, &t.b, &t.c};
        for (const step::Vec3* p : ps) {
            double v[3] = {p->x, p->y, p->z};
            for (int i = 0; i < 3; ++i) { lo[i] = std::min(lo[i], v[i]); hi[i] = std::max(hi[i], v[i]); }
        }
    }
    sx = hi[0] - lo[0]; sy = hi[1] - lo[1]; sz = hi[2] - lo[2];
}

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "fixtures";
    std::printf("== step_core selftest (dir=%s) ==\n", dir.c_str());

    // ---------------- dense ----------------
    {
        std::printf("[dense]\n");
        std::string text;
        if (!loadFile(dir + "/dense.stp", text)) { std::printf("  FAIL  cannot read dense.stp\n"); return 1; }
        step::BuildStats bs;
        step::Mesh m = step::buildMeshTimed(text, baseOpt(30000), bs);
        m.normalize();
        std::printf("  parse=%.1fms mesh=%.1fms entities=%zu parsed=%zu faces=%zu loops=%zu tris=%zu\n",
                    bs.parseMs, bs.meshMs, m.stats.entities, bs.parsedEntities, m.stats.faces,
                    m.stats.loops, m.tris.size());
        check(m.stats.faces == 5300, "faces==5300", std::to_string(m.stats.faces));
        check(!m.tris.empty(), "mesh not empty", std::to_string(m.tris.size()) + " tris");
        // 预算已改成"软目标"：超了只降曲线离散密度，不再删三角。
        // 这里守住真正重要的不变量：每个面都出了三角（不丢面=不留洞）。
        check(m.stats.facesDrawn == m.stats.faces, "every face tessellated",
              std::to_string(m.stats.facesDrawn) + "/" + std::to_string(m.stats.faces));
        check(m.tris.size() <= 30000 * 2, "tris<=2x soft budget", std::to_string(m.tris.size()));
        check(std::fabs(m.stats.sx - 874.0) < 1.0 && std::fabs(m.stats.sy - 682.0) < 1.0,
              "bbox 874x682", std::to_string(m.stats.sx) + "x" + std::to_string(m.stats.sy));
        check(bs.parsedEntities > 0 && bs.parsedEntities < m.stats.entities,
              "lazy parse skips surface entities",
              std::to_string(bs.parsedEntities) + "/" + std::to_string(m.stats.entities));
    }

    // ---------------- 装配 ----------------
    for (const char* name : {"assembly.stp", "assembly_cdsr.stp"}) {
        std::printf("[%s]\n", name);
        std::string text;
        if (!loadFile(dir + "/" + name, text)) { std::printf("  FAIL  cannot read\n"); return 1; }
        step::Mesh m = step::buildMesh(text, baseOpt(30000));
        m.normalize();
        std::printf("  instances=%zu assembly=%d bbox=%.2f x %.2f x %.2f tris=%zu\n", m.stats.instances,
                    m.stats.assembly ? 1 : 0, m.stats.sx, m.stats.sy, m.stats.sz, m.tris.size());
        check(m.stats.assembly, "assembly detected");
        check(m.stats.instances == 2, "instances==2", std::to_string(m.stats.instances));
        check(std::fabs(m.stats.sx - 400.0) < 1.0, "bbox.x==400", std::to_string(m.stats.sx));
        check(std::fabs(m.stats.sy - 80.0) < 1.0, "bbox.y==80", std::to_string(m.stats.sy));
        check(std::fabs(m.stats.sz - 40.0) < 1.0, "bbox.z==40", std::to_string(m.stats.sz));
    }

    // ---------------- 内孔 ----------------
    {
        std::printf("[holes]\n");
        std::string text;
        if (!loadFile(dir + "/holes.stp", text)) { std::printf("  FAIL  cannot read\n"); return 1; }
        step::Mesh raw = step::buildMesh(text, baseOpt(30000));       // 不归一化，便于用 mm 断言
        std::printf("  faces=%zu inner=%zu tris=%zu\n", raw.stats.faces, raw.stats.innerBounds,
                    raw.tris.size());
        check(raw.stats.innerBounds >= 2, "inner bounds found", std::to_string(raw.stats.innerBounds));
        // 孔心 (100,50) 顶面 z=10；孔半径 20，用 15 作判据（留出三角化误差）
        check(!topFaceContains(raw, 10.0, 100.0, 50.0), "hole center open");
        check(!topFaceContains(raw, 10.0, 100.0 + 12.0, 50.0), "hole +X open");
        check(!topFaceContains(raw, 10.0, 100.0, 50.0 - 12.0), "hole -Y open");
        // 反向对照：板上其余区域必须被覆盖，避免“网格是空的”也能通过
        check(topFaceContains(raw, 10.0, 20.0, 20.0), "plate still filled (20,20)");
        check(topFaceContains(raw, 10.0, 180.0, 80.0), "plate still filled (180,80)");
        check(topFaceContains(raw, 10.0, 100.0, 95.0), "plate still filled above hole");
        double sx = 0, sy = 0, sz = 0;
        rawBBox(raw, sx, sy, sz);
        check(std::fabs(sx - 200.0) < 1.0 && std::fabs(sy - 100.0) < 1.0,
              "bbox 200x100", std::to_string(sx) + "x" + std::to_string(sy));
    }

    // ---------------- 持久缓存（P5） ----------------
    {
        std::printf("[thumb cache]\n");
        step::Image img;
        img.w = 256; img.h = 256;
        img.bgra.assign((size_t)img.w * img.h * 4, 0x7F);
        const uint64_t key = step::cacheKey(L"C:\\models\\a.stp", 12345, 6789, 256, 2,
                                            step::EngineId::Fast);
        const uint64_t key2 = step::cacheKey(L"C:\\models\\a.stp", 12346, 6789, 256, 2,
                                             step::EngineId::Fast);
        check(key != key2, "key changes with mtime", "");

        std::string blob;
        check(step::serializeImage(img, 2, step::EngineId::Fast, key, blob), "serialize", "");
        step::Image back;
        int ss = -1;
        step::EngineId eng = step::EngineId::Exact;
        uint64_t k = 0;
        bool ok = step::deserializeImage(blob, back, &ss, &eng, &k);
        check(ok && back.w == 256 && back.h == 256 && ss == 2 && eng == step::EngineId::Fast && k == key,
              "roundtrip", "");
        check(back.bgra == img.bgra, "pixels identical", "");

        std::string bad = blob;
        bad[0] = 'X';
        step::Image dummy;
        check(!step::deserializeImage(bad, dummy), "rejects bad magic", "");
        bad = blob.substr(0, blob.size() - 4);
        check(!step::deserializeImage(bad, dummy), "rejects truncated", "");

        // 落盘 + 命中 + 清理（用临时目录，不碰用户缓存）
        std::wstring dir = L"sftp_test_cache";
        step::cacheClear(dir);
        check(step::cacheSave(dir, key, img, 2, step::EngineId::Fast), "cacheSave", "");
        step::Image fromDisk;
        check(step::cacheLoad(dir, key, fromDisk) && fromDisk.bgra == img.bgra, "cacheLoad hit", "");
        const uint64_t missKey = step::cacheKey(L"C:\\models\\b.stp", 1, 2, 256, 2,
                                                step::EngineId::Exact);
        check(!step::cacheLoad(dir, missKey, fromDisk), "cacheLoad miss", "");
        check(step::cacheClear(dir) == 1, "cacheClear", "");
    }

    // ---------------- P6：STL / 网格缓存 / 查询 ----------------
    {
        std::printf("[p6 mesh io]\n");
        step::Mesh box;
        check(step::loadSTLFile(L"fixtures/box.stl", box), "STL 二进制读取", "");
        check(box.tris.size() == 12, "STL 三角数 = 12", std::to_string(box.tris.size()));
        check(std::fabs(box.stats.sx - 100.0) < 0.01 && std::fabs(box.stats.sz - 10.0) < 0.01,
              "STL 尺寸 100x100x10", std::to_string(box.stats.sx) + "x" + std::to_string(box.stats.sz));

        // 顶点流：每三角 3 顶点 × 6 float
        std::vector<float> vbo;
        step::buildVertexStream(box, vbo);
        check(vbo.size() == box.tris.size() * 18, "顶点流长度", std::to_string(vbo.size()));

        // 缓存往返：float32 会带来 <1e-4 mm 的量化误差
        const std::wstring dir = L"p6_cache_dir";
        step::meshCacheClear(dir);
        const uint64_t key = step::meshCacheKey(L"C:\\m\\box.stl", 42, 684, 1, 0);
        check(step::meshCacheSave(dir, key, box, 1, 0), "meshCacheSave", "");
        step::Mesh back;
        check(step::meshCacheLoad(dir, key, back), "meshCacheLoad", "");
        bool close = back.tris.size() == box.tris.size();
        double maxErr = 0;
        if (close) {
            for (size_t i = 0; i < back.tris.size(); ++i) {
                const step::Vec3* A[3] = {&box.tris[i].a, &box.tris[i].b, &box.tris[i].c};
                const step::Vec3* B[3] = {&back.tris[i].a, &back.tris[i].b, &back.tris[i].c};
                for (int k = 0; k < 3; ++k) {
                    maxErr = std::max(maxErr, std::fabs(A[k]->x - B[k]->x));
                    maxErr = std::max(maxErr, std::fabs(A[k]->y - B[k]->y));
                    maxErr = std::max(maxErr, std::fabs(A[k]->z - B[k]->z));
                }
            }
        }
        check(close && maxErr < 1e-3, "缓存往返坐标误差 < 1e-3",
              std::to_string(maxErr));
        check(back.stats.sx > 99.0 && back.stats.sz > 9.0, "缓存保留统计", "");
        step::Mesh junk;
        check(!step::meshCacheLoad(dir, key + 1, junk), "未命中返回 false", "");

        // 壁厚：100x100x10 的实心块 → 10 mm
        double wmin = 0;
        const double wall = step::estimateWallThickness(box, 4000, &wmin);
        check(std::fabs(wall - 10.0) < 0.6, "壁厚 ≈ 10 mm", std::to_string(wall));

        // 结构边线：长方体 12 条棱（90° > 25°）
        const auto edges = step::buildFeatureEdges(box, 25.0);
        check(edges.size() == 12, "结构边线 = 12", std::to_string(edges.size()));
        check(step::buildFeatureEdges(box, 25.0, 4).empty(), "超上限跳过边线提取", "");
        check(step::meshCacheClear(dir) == 1, "meshCacheClear", "");
    }

    // ---------------- 并行确定性 ----------------
    {
        std::printf("[parallel determinism]\n");
        std::string text;
        if (loadFile(dir + "/dense.stp", text)) {
            step::Mesh a = step::buildMesh(text, baseOpt(30000, 1));
            step::Mesh b = step::buildMesh(text, baseOpt(30000, 4));
            check(step::meshHash(a) == step::meshHash(b), "threads=1 == threads=4",
                  std::to_string(a.tris.size()) + "/" + std::to_string(b.tris.size()) + " tris");
            step::Mesh c = step::buildMesh(text, baseOpt(30000, 1));
            check(step::meshHash(a) == step::meshHash(c), "repeatable", "");
        }
    }

    std::printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
