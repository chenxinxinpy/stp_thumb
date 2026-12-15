// bench_step.cpp - step_core 基准/回归工具（P0 基线护栏）
//
//   bench_step <file.stp> [选项]
//     --tris N        三角形上限（默认 30000，模拟 256px 缩略图）
//     --arc N         曲线边采样段数（默认 8）
//     --size N        渲染边长（默认 256）
//     --ss N          超采样倍率（默认 0=按尺寸自动）
//     --edges         渲染时画边界线
//     --repeat N      重复次数，取最优（默认 3）
//     --json PATH     结果写 JSON
//     --raw PATH      渲染结果写裸 BGRA（前 8 字节为 int32 w,h）
//
// 退出码：0 成功。解析/建网失败（mesh 为空）返回 2，供脚本断言。
#include "../step_core.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: bench_step <file.stp> [--tris N] [--arc N] [--size N] [--ss N]\n"
                    "                  [--edges] [--repeat N] [--json PATH] [--raw PATH]\n");
        return 1;
    }
    const char* path = argv[1];
    step::Options opt;
    opt.maxTris = 30000;
    opt.arc = 8;
    opt.solid = true;
    opt.angle = 0.45;
    opt.maxLines = 1280;
    int size = 256, ss = 0, repeat = 3;
    bool edges = false;
    const char* json = nullptr;
    const char* raw = nullptr;
    const char* dumpParse = nullptr;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { return (i + 1 < argc) ? argv[++i] : ""; };
        if (a == "--tris") opt.maxTris = std::atoi(next());
        else if (a == "--arc") opt.arc = std::atoi(next());
        else if (a == "--size") size = std::atoi(next());
        else if (a == "--ss") ss = std::atoi(next());
        else if (a == "--threads") opt.threads = std::atoi(next());
        else if (a == "--repeat") repeat = std::max(1, std::atoi(next()));
        else if (a == "--edges") edges = true;
        else if (a == "--json") json = next();
        else if (a == "--raw") raw = next();
        else if (a == "--dump-parse") dumpParse = next();
        else { std::printf("unknown arg: %s\n", a.c_str()); return 1; }
    }

    std::string text;
    double tRead0 = now_ms();
    if (!step::readFile(std::wstring(path, path + std::strlen(path)), text) || text.empty()) {
        std::printf("cannot read %s\n", path);
        return 1;
    }
    double readMs = now_ms() - tRead0;

    step::Mesh mesh;
    step::BuildStats bs;
    double bestTotal = 1e9, bestParse = 0, bestMesh = 0;
    for (int r = 0; r < repeat; ++r) {
        step::BuildStats cur;
        double t0 = now_ms();
        mesh = step::buildMeshTimed(text, opt, cur);
        double dt = now_ms() - t0;
        if (dt < bestTotal) { bestTotal = dt; bestParse = cur.parseMs; bestMesh = cur.meshMs; bs = cur; }
    }
    const bool ok = !mesh.empty();
    mesh.normalize();
    const uint64_t hash = step::meshHash(mesh);

    double bestRender = 1e9;
    step::Image img;
    for (int r = 0; r < repeat; ++r) {
        double t0 = now_ms();
        step::Image cur = step::render(mesh, size, 0x00FAFBFD, edges, false, ss);
        double dt = now_ms() - t0;
        if (dt < bestRender) { bestRender = dt; img = std::move(cur); }
    }

    // 统计前景像素（用于画质/覆盖度断言）
    size_t ink = 0;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const uint8_t* p = &img.bgra[(size_t)(y * img.w + x) * 4];
            if (!(p[0] == 0xFD && p[1] == 0xFB && p[2] == 0xFA)) ++ink;
        }

    std::printf("file=%s bytes=%zu read=%.1fms\n", path, text.size(), readMs);
    std::printf("entities=%zu faces=%zu loops=%zu inner=%zu instances=%zu assembly=%d\n",
                mesh.stats.entities, mesh.stats.faces, mesh.stats.loops, mesh.stats.innerBounds,
                mesh.stats.instances, mesh.stats.assembly ? 1 : 0);
    std::printf("tris=%zu lines=%zu bbox=%.2f x %.2f x %.2f\n", mesh.tris.size(), mesh.lines.size(),
                mesh.stats.sx, mesh.stats.sy, mesh.stats.sz);
    std::printf("parse=%.1fms mesh=%.1fms teardown=%.1fms total=%.1fms render=%.1fms(%dpx ss=%d ink=%zu)\n",
                bestParse, bestMesh, bestTotal - bestParse - bestMesh, bestTotal, bestRender, size, ss, ink);
    std::printf("hash=%016llx\n", (unsigned long long)hash);

    if (dumpParse) {                       // 与 Python 参考实现比对用
        std::string d = step::dumpParse(text, true);
        FILE* f = std::fopen(dumpParse, "wb");
        if (f) { std::fwrite(d.data(), 1, d.size(), f); std::fclose(f); }
        std::printf("dump-parse=%s (%zu bytes)\n", dumpParse, d.size());
    }

    if (json) {
        FILE* f = std::fopen(json, "wb");
        if (f) {
            std::fprintf(f,
                "{\"file\":\"%s\",\"bytes\":%zu,\"readMs\":%.2f,\"entities\":%zu,\"faces\":%zu,"
                "\"loops\":%zu,\"inner\":%zu,\"instances\":%zu,\"assembly\":%d,\"tris\":%zu,"
                "\"lines\":%zu,\"bbox\":[%.4f,%.4f,%.4f],\"parseMs\":%.2f,\"meshMs\":%.2f,"
                "\"totalMs\":%.2f,\"renderMs\":%.2f,\"size\":%d,\"ss\":%d,\"ink\":%zu,"
                "\"hash\":\"%016llx\"}\n",
                path, text.size(), readMs, mesh.stats.entities, mesh.stats.faces, mesh.stats.loops,
                mesh.stats.innerBounds, mesh.stats.instances, mesh.stats.assembly ? 1 : 0,
                mesh.tris.size(), mesh.lines.size(), mesh.stats.sx, mesh.stats.sy, mesh.stats.sz,
                bestParse, bestMesh, bestTotal, bestRender, size, ss, ink,
                (unsigned long long)hash);
            std::fclose(f);
        }
    }
    if (raw && img.w > 0) {
        FILE* f = std::fopen(raw, "wb");
        if (f) {
            int32_t wh[2] = {img.w, img.h};
            std::fwrite(wh, sizeof(wh), 1, f);
            std::fwrite(img.bgra.data(), 1, img.bgra.size(), f);
            std::fclose(f);
        }
    }
    return ok ? 0 : 2;
}
