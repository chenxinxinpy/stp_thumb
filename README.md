# 三维模型查看器 · GPU 渲染版

支持 STL / STP / STEP 的 GPU 三维模型查看器。

## 运行

原生版（推荐，单文件 0.39 MB，无需 Python）：

```bat
native\build.bat            rem 生成 StepViewer.exe
StepViewer.exe 模型.stp      rem 或直接双击后按 O 打开
```

Python 版（保留作为回退/二次开发参考）：

```bash
pip install PySide6 numpy trimesh cadquery-ocp vispy
python viewer.py [模型文件]
```

两者都可把模型文件直接拖到窗口。

## 架构（Python 版）

| 文件 | 职责 |
|---|---|
| `viewer.py` | 主程序：VisPy 单窗口、交互、信息叠加 |
| `model_loader.py` | STL（trimesh）/ STEP（OCCT）读取与三角化 |
| `analysis.py` | 包围盒精确计算；壁厚射线估算 |
| `gl_widget.py` | 可复用 VisPy 渲染组件（供二次开发嵌入） |

**渲染后端**：VisPy + OpenGL（RTX 4060 实测 66 万面创建 0.02 秒，Blinn-Phong 平滑着色，MSAA 抗锯齿）。

**为什么是单窗口**：实测把 VisPy 原生 widget 嵌入 PySide6 的 QMainWindow / QSplitter 后，OpenGL 不合成（全白）。故采用 SceneCanvas 作为唯一顶级窗口。旧 VTK 方案及其 DPI workaround 已完全移除。

## 操作

| 按键 | 功能 |
|---|---|
| O | 打开文件 |
| C | 切换颜色（蓝 / 橙 / 绿 / 粉） |
| 1 / 2 / 3 / 4 | 分辨率档位（低 / 中 / 高 / 超高，见下） |
| F | 适配视图 |
| R | 重新加载 |
| E | 切换结构边线（暗面勾边，看清孔/槽/台阶） |

鼠标：左键旋转 · 右键平移 · 滚轮缩放。

## 信息面板

左上角叠加显示：文件名、格式、三角面数、分辨率档位、包围盒长宽高、壁厚估算。
左下角常驻操作提示。中文字体使用系统「黑体」。

## 精度与缓存

**精度统一为 0.1mm / 1°**（用户要求不降精度）。实测 500406.stp 产生 583 万面。

| 场景 | 耗时 |
|---|---|
| 首次打开（三角化+写缓存） | 约 200 秒 |
| 再次打开（命中缓存） | **2.2 秒** |

缓存位置：`%LOCALAPPDATA%\Programs\STPViewer\cache\`，按「文件路径+大小+修改时间+精度」做 key。
文件改动后自动失效重算。信息栏显示 `[缓存秒开]` 或 `[已算并缓存]`。

不采用 0.01mm：实测推算 5.8 亿面、内存 20GB+，超出机器可用内存会崩。

## 暗面结构显示

- 环境光强度 0.75（默认 VisPy 0.25 太暗），保留漫反射/高光层次
- `E` 键切换深色特征边线（二面角 >25°），勾出孔、槽、台阶轮廓，暗面也看得清
- 超大网格（>300 万面）自动跳过边线提取，避免卡顿

**壁厚口径**：STEP 用 OCCT 射线测内壁-外壁间距，标注「射线估算」；STL 无实体拓扑，给「网格近似（低置信度）」。

---

## 原生查看器 `StepViewer.exe`

复用 `native/` 的解析与三角化，OpenGL 渲染，功能与 Python 版对齐：

| 按键 | 功能 |
|---|---|
| O | 打开文件（也支持拖拽） |
| C | 换色（蓝/橙/绿/粉） |
| 1-4 | 精度档：低 / 中（默认）/ 高 / 超高(≈0.1mm) |
| F / R / E / W | 适配视图 / 重载(忽略缓存) / 结构边线 / 壁厚估算 |
| X | 切换引擎 fast ⇄ exact(OCCT) |

命令行：`StepViewer.exe 模型.stp [--exact|--fast] [--tier 1-4]`

三角化缓存在 `%LOCALAPPDATA%\StepThumb\mesh\`（float32，键含档位与引擎），
大模型二次打开走缓存而不是重算。体积与验收数据见 `docs/P6-原生查看器-验收报告.md`。

## 资源管理器缩略图（原生扩展 `native/`）

`native/` 是独立的 C++17 组件（不依赖 Python；`fast` 路径连 OCCT 都不依赖）：

| 文件 | 职责 |
|---|---|
| `step_core.cpp` | STEP 解析 + 近似网格 + 软件光栅化（自研 **fast** 路径） |
| `step_occt.cpp` | B-rep 精确三角化（编译时 `USE_OCCT` 打开，**exact** 路径） |
| `StepThumb.cpp` | `IThumbnailProvider` / `IPreviewHandler` |
| `thumb_cache.cpp` | 缩略图持久缓存：`%LOCALAPPDATA%\StepThumb\cache\*.thumb` |
| `stepthumb-pregen.cpp` | 后台预生成：把缩略图写进 Windows 缩略图缓存 |
| `tests/` | 夹具生成、自测断言、基准工具 |

**引擎开关**（环境变量，进程启动时读取）：

| 值 | 行为 |
|---|---|
| `fast`（默认） | 自研解析器，15 MB / 5300 面约 0.15 s |
| `exact` | OCCT 精确路径（保留完整 B-rep 能力，慢） |
| `auto` | 先 fast；结果可疑（无面/无三角）时回退 exact |

```bat
set STEPTHUMB_ENGINE=exact
rem 改完记得清缓存：dist\清空缩略图缓存.bat
```

构建与自测：`native\build.bat`（产物含 `StepThumb.dll`、`step2png.exe`、`stepthumb-pregen.exe`、`selftest.exe`），
然后 `python native\tests\gen_fixtures.py && native\selftest.exe native\tests\fixtures`。

