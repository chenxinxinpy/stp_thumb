# 备选路径：本机 MSVC 一键构建 + 安装

> **先说明**：这条路径**不是主路径**。你的机器只有 Python，没有 Visual Studio，所以正常测试请直接用 `README-交付说明.md` 里的免安装包。
> 本文只在两种情况下用得上：① 免安装包的交叉编译产物在 Windows 上跑不起来（R1）；② 你需要 OCCT 精确解析（`exact`），而免安装包没有这一能力（D3）。

---

## 1. 需要装什么

| 组件 | 版本 | 用途 | 是否必需 |
| --- | --- | --- | --- |
| Visual Studio 2022 **Build Tools** | 17.x（免费） | 提供 `cl.exe` / `rc.exe` / Windows SDK | 必需（安装时勾选工作负载「使用 C++ 的桌面开发」） |
| CMake / Ninja | — | — | **不需要**，`build.bat` 直接调 `cl` |
| Python 3 | 3.9+ | 只用来生成测试夹具（`tests\gen_fixtures.py`） | 已有，可选 |
| OpenCASCADE SDK | 7.8.x x64 | 只有 `exact`（OCCT）路径需要 | 默认不需要 |

安装 Build Tools 时**务必勾选**：  
「使用 C++ 的桌面开发」→ 右侧至少包含 *MSVC v143 生成工具* 和 *Windows 10/11 SDK*。

安装完成后不需要配置环境变量，`build.bat` 会自己找 `vcvarsall.bat`（按 VS 2022 BuildTools / Community / Professional / Enterprise 的顺序探测）。

---

## 2. 一键构建

源码就在本包的 `src\native\`（与仓库 `native/` 完全一致），也可以直接用仓库里的。

```bat
cd /d <本包目录>\src\native
build.bat
```

- 默认把产物输出到当前目录（`src\native\`）。
- 想产物集中到子目录：`build.bat msvc`，产物在 `src\native\msvc\`。
- 12 个步骤，全部成功最后会打印每个文件的字节数。

产物：

| 文件 | 说明 |
| --- | --- |
| `StepThumb.dll` | 缩略图 + 预览 COM 组件（已导出 `DllGetClassObject / DllCanUnloadNow / DllRegisterServer / DllUnregisterServer`） |
| `StepViewer.exe` | 原生查看器 |
| `step2png.exe` | 命令行 STEP → PNG |
| `stepthumb-pregen.exe` | 批量预生成缩略图 |
| `StepThumbSetup.exe` | 单文件安装器（内嵌上面三个，自带 UAC 清单） |
| `selftest.exe` / `bench_step.exe` | 自测与基准 |

常见失败：

| 报错 | 原因 / 处理 |
| --- | --- |
| `vcvarsall.bat not found` | 没装 Build Tools 或没勾「使用 C++ 的桌面开发」 |
| `crtdbg.h not found` | Windows SDK 探测失败（常见于注册表被策略限制），重开命令行再跑一次 |
| `fatal error C1083: 无法打开源文件` | 没有在 `src\native` 目录下执行 |
| `rc : 无法打开 ... .dll` | 检查第 8 步：`build.bat` 会把 `setup.rc` 复制到产物目录再编译，产物目录里必须已经有 `StepThumb.dll` |

---

## 3. 注册与卸载（两种，任选）

**A. 注册到当前目录（推荐，便于随时删除）**

```bat
:: 以管理员身份打开命令行
"%SystemRoot%\System32\regsvr32.exe" /s "<本包目录>\src\native\StepThumb.dll"
:: 反注册
"%SystemRoot%\System32\regsvr32.exe" /s /u "<本包目录>\src\native\StepThumb.dll"
```

注册的键与免安装包**完全相同**（见 `README-交付说明.md` 第 4 节），两者可以互相覆盖/卸载。

**B. 用安装器（会复制到 `C:\Program Files\StepThumb`，并写「应用和功能」里的卸载项）**

```bat
StepThumbSetup.exe            :: 图形确认，自动提权
StepThumbSetup.exe /silent    :: 静默安装
StepThumbSetup.exe /uninstall /silent
```

安装器还会：解压 `step2png.exe` 和 `StepViewer.exe`、创建开始菜单快捷方式「STP Viewer」、把同级 `runtime\*.dll`（OCCT 运行时）一起复制、写 `install-manifest.txt` 以便精确回滚。

---

## 4. 需要 OCCT 精确解析（exact）时

1. 下载 OpenCASCADE 7.8.x 的 **x64 MSVC 预编译包**，解压后得到 `include/opencascade` 与 `lib`。
2. 编辑 `src\native\build-msvc-dll.sh` 顶部的 `ROOT` / `OCCT_WIN` 两个变量，指向你本机的 OCCT 目录（脚本里保留的是原作者机器路径，**必须改**）。
3. 在 **Git Bash** 里执行：
   ```bash
   cd src/native
   ./build-msvc-dll.sh      # 产物在 src/native/msvc-occt/
   ```
   它会带 `-DUSE_OCCT` 编译 `StepThumb.dll` / `step2png.exe` / `StepViewer.exe`，并链接 `TKDESTEP / TKXSBase / TKMesh / TKBRep ...` 等 OCCT 库。
4. 把 OCCT 的运行时 DLL（`TKDESTEP.dll`、`TKernel.dll` 等）放到与 `StepThumb.dll` 同目录，或用安装器的 `runtime\` 目录机制。
5. 验证：`StepViewer.exe model.stp --exact`，面板「引擎」应显示 `OCCT(exact)`。

> 这一步**完全没有在 Windows 上验证过**（当前环境没有 MSVC 也没有 OCCT）。时间与风险请预留。

---

## 5. 自测（可选）

```bat
cd src\native\tests
python gen_fixtures.py --dir fixtures
cd ..
:: 用 build.bat 产出的 selftest.exe 跑 48 项断言
selftest.exe tests\fixtures
```

预期最后一行：`== 48 passed, 0 failed ==`。  
这一步只验证引擎算法（与 Linux 上已验证的结果应完全一致），不验证 COM 注册与资源管理器集成。

---

## 6. 目录对应关系

| 本包 | 仓库 | 说明 |
| --- | --- | --- |
| `src\native\` | `native/` | 原生源码 + 构建脚本（`build.bat` / `build-zig.sh` / `build-msvc-dll.sh`） |
| `src\native\tests\` | `native/tests/` | 夹具生成、48 项断言、基准、与 Python 参考实现的解析比对 |
| `fallback-python\` | 仓库根目录 | P6 之前的 PySide6 查看器（回退用） |

`build-zig.sh` 是本次免安装包的实际构建脚本（Linux 上 `pip install ziglang` 后执行），产物即 `bin\` 里的四个文件，可用于复现/对比。
