#!/usr/bin/env bash
# 无 MSVC 环境下的交叉编译：zig cc（clang + MinGW 头/库）产出 x64 Windows 二进制。
# 产物只包含自研 fast 引擎；OCCT 精确路径需要 OCCT SDK，见 build-msvc-dll.sh。
# 用法：pip install ziglang && ./build-zig.sh [输出目录]
set -euo pipefail
cd "$(dirname "$0")"
OUT="${1:-_out-zig}"
ZIG=(python3 -m ziglang c++)
FLAGS=(-target x86_64-windows-gnu -O2 -std=c++17 -DUNICODE -D_UNICODE
       -D_WIN32_WINNT=0x0A00 -I. -static -s)
LIBS=(-lole32 -luser32 -lgdi32 -lcomdlg32 -lshell32 -lshlwapi -lopengl32 -lpropsys -luuid)
mkdir -p "$OUT"

echo "[1/3] 目标文件"
"${ZIG[@]}" "${FLAGS[@]}" -c step_core.cpp   -o "$OUT/step_core.o"
"${ZIG[@]}" "${FLAGS[@]}" -c thumb_cache.cpp -o "$OUT/thumb_cache.o"
"${ZIG[@]}" "${FLAGS[@]}" -c mesh_io.cpp     -o "$OUT/mesh_io.o"
"${ZIG[@]}" "${FLAGS[@]}" -c mesh_query.cpp  -o "$OUT/mesh_query.o"

echo "[2/3] 缩略图 COM 组件（导出 DllGetClassObject / DllRegisterServer 等）"
"${ZIG[@]}" "${FLAGS[@]}" -shared StepThumb.cpp "$OUT/step_core.o" "$OUT/thumb_cache.o" \
  -o "$OUT/StepThumb.dll" "${LIBS[@]}"

echo "[3/3] 可执行程序"
"${ZIG[@]}" "${FLAGS[@]}" step2png.cpp "$OUT/step_core.o" "$OUT/thumb_cache.o" \
  -o "$OUT/step2png.exe" -municode "${LIBS[@]}"
"${ZIG[@]}" "${FLAGS[@]}" StepViewer.cpp "$OUT/step_core.o" "$OUT/mesh_io.o" "$OUT/mesh_query.o" \
  -o "$OUT/StepViewer.exe" -municode "${LIBS[@]}"
"${ZIG[@]}" "${FLAGS[@]}" stepthumb-pregen.cpp \
  -o "$OUT/stepthumb-pregen.exe" -municode "${LIBS[@]}"

ls -l "$OUT"/StepThumb.dll "$OUT"/StepViewer.exe "$OUT"/step2png.exe "$OUT"/stepthumb-pregen.exe
