#!/usr/bin/env bash
# run.sh - step_core 回归测试（Linux/CI；Windows 用 build.bat 生成 selftest.exe 后直接跑）
#
#   ./run.sh            # 生成夹具 + 编译 + 全部断言 + 基准表
#   ./run.sh --quick    # 不重跑 dense 的 20MB 基准（省时间）
set -uo pipefail
cd "$(dirname "$0")"

CXX="${CXX:-}"
if [ -z "$CXX" ]; then
  for c in "python3 -m ziglang c++" clang++ g++; do
    if $c --version >/dev/null 2>&1; then CXX="$c"; break; fi
  done
fi
if [ -z "$CXX" ]; then echo "no C++ compiler found (set CXX=...)"; exit 1; fi
echo "[INFO] CXX = $CXX"

OUT=.build
mkdir -p "$OUT"
FLAGS="-O2 -std=c++17 -I.."

echo "== [1/5] 生成夹具 =="
python3 gen_fixtures.py --dir fixtures || exit 1

echo "== [2/5] 编译 selftest / bench_step =="
$CXX $FLAGS selftest.cpp ../step_core.cpp ../thumb_cache.cpp ../mesh_io.cpp ../mesh_query.cpp -o "$OUT/selftest" -lpthread || exit 1
$CXX $FLAGS bench_step.cpp ../step_core.cpp -o "$OUT/bench_step" -lpthread || exit 1

echo "== [3/5] 功能断言 =="
"$OUT/selftest" fixtures
rc=$?

echo "== [4/5] 解析结果与 Python 参考实现逐行比对 =="
for f in holes assembly assembly_cdsr; do
  python3 dump_parse.py "fixtures/$f.stp" "$OUT/$f.py.txt" >/dev/null || { echo "  FAIL python dump $f"; rc=1; continue; }
  "$OUT/bench_step" "fixtures/$f.stp" --dump-parse "$OUT/$f.cpp.txt" >/dev/null || { echo "  FAIL cpp dump $f"; rc=1; continue; }
  if diff -q "$OUT/$f.py.txt" "$OUT/$f.cpp.txt" >/dev/null; then
    echo "  PASS  $f 与参考实现完全一致（$(wc -l < "$OUT/$f.py.txt") 个实体）"
  else
    echo "  FAIL  $f 解析结果不一致"; diff "$OUT/$f.py.txt" "$OUT/$f.cpp.txt" | head -5; rc=1
  fi
done

echo "== [5/5] 基准（20.49 MB / 5300 面 / B 样条密集） =="
[ "${1:-}" = "--quick" ] || {
  echo "--- 256px 缩略图（30k 三角, 2 线程） ---"
  "$OUT/bench_step" fixtures/dense.stp --tris 30000 --ss 2 --threads 2 | tail -3
  echo "--- 1024px 预览（150k 三角, 4 线程） ---"
  "$OUT/bench_step" fixtures/dense.stp --tris 150000 --ss 2 --size 1024 --threads 4 | tail -3
}

echo
if [ $rc -eq 0 ]; then echo "[OK] 全部通过"; else echo "[FAIL] 有失败项"; fi
exit $rc
