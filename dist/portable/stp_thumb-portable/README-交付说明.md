# StepThumb 便携测试包 · 交付说明

版本：**v1.1**（免安装 / 64 位 Windows）  
包内二进制：2026-12-15 重建（zig cc / clang + MinGW 头，x64，静态链接）

> **v1.1 修复**：v1.0 的缩略图会显示成「破裂的三角面片 / 碎屑」，原因是建网阶段为了压三角预算做了
> 「跳面 + 跳三角」抽样，把网格撕开了。v1.1 已彻底去掉抽样（改为只降曲线离散密度），并同步把
> 缩略图缓存版本号 +1、网格缓存版本号 +1。**换包后必须先运行 `03-清除缩略图缓存.bat`**，
> 否则资源管理器会继续显示系统 thumbcache 里的旧图。详见 `修复说明-缩略图破面.md`。

> **未验证声明**：包内四个二进制是在 Linux 上交叉编译的，**没有在真实 Windows 上运行过**。算法正确性已在 Linux 上验证（49 项断言 + 与 Python 参考实现逐行一致），但「Windows 加载 / COM 注册 / 资源管理器集成」三件事需要你按 `测试清单.md` 验证。若加载失败，按第 6 节的 D1/D3 处理，不要自己猜。

> 一句话：**解压到本地硬盘 → 右键管理员运行 `01-一键注册.bat` → 打开 `samples` 看缩略图 → 运行 `02-启动查看器.bat` → 运行 `05-采集诊断信息.bat` 回传结果**。
> 全程不需要 Visual Studio、不需要 Python、不需要联网。

---

## 1. 适用环境（先花 10 秒确认）

| 项目 | 要求 |
| --- | --- |
| 操作系统 | Windows 10（1809 及以上）或 Windows 11，**64 位 x64** |
| 权限 | 注册/反注册需要一次管理员授权（UAC 点「是」），平时使用不需要 |
| 运行库 | 无。Windows 10/11 自带 UCRT（`api-ms-win-crt-*`），**不需要装 VC++ 运行库** |
| 显卡 | 任意能在 Win10/11 下正常显示桌面的显卡；查看器用 OpenGL 1.1 固定管线 |
| 其他 | 不需要 .NET、不需要 Python、不需要联网 |

**不支持**：32 位 Windows、Windows 7/8.1（缺 UCRT）、ARM64；Windows Server 未验证。

---

## 2. 从解压到跑完测试的最短操作顺序

| 步骤 | 操作 | 看到什么算成功 |
| --- | --- | --- |
| 1 | 把 zip 解压到本地硬盘，例如 `C:\StepThumbTest`（**不要**在压缩包里直接双击运行；路径尽量短、避免超长目录） | 目录里能看到 6 个 bat + `bin` / `samples` |
| 2 | 右键 `01-一键注册.bat` → **以管理员身份运行**（直接双击也行，脚本会自己弹 UAC） | 出现 `[2/3] 注册表校验通过`，并打印出 DLL 绝对路径 |
| 3 | 脚本问「现在重启资源管理器？」，输入 `Y` 回车 | 任务栏闪一下，资源管理器重启 |
| 4 | 打开 `samples` 文件夹，把查看方式切到「大图标」或「超大图标」 | `holes.stp` / `assembly.stp` 出现等轴测缩略图（首次约 0.2–1 秒，滚动回来第二次应瞬间出现） |
| 5 | 双击 `02-启动查看器.bat` | 弹出 1100×760 窗口，左上角深色面板显示文件名/引擎/三角数/包围盒/耗时 |
| 6 | 双击 `05-采集诊断信息.bat` | 生成 `diagnostics.txt` 并把内容打印在窗口中 |
| 7 | 测完双击 `06-一键反注册.bat` | 5 行校验全部显示 `[已清除]`，文件夹可以整个删除 |

想拿耗时数据（第 3 项测试清单要求）：在步骤 6 之前双击 `04-命令行测速.bat`，会生成 `命令行测速结果.txt`。

---

## 3. 包里有什么

| 路径 | 说明 |
| --- | --- |
| `01-一键注册.bat` | 管理员运行；备份原有 .stp/.step shellex → `regsvr32` 注册 → 校验注册表 → 可选重启资源管理器 |
| `02-启动查看器.bat` | 用 `samples\assembly.stp` 打开原生查看器，并打印键位说明 |
| `03-清除缩略图缓存.bat` | 关资源管理器 → 删系统 thumbcache + StepThumb 缓存 + 查看器网格缓存 → 重启资源管理器 |
| `04-命令行测速.bat` | 不经资源管理器，直接跑 `step2png.exe`，打印分阶段耗时并写 `命令行测速结果.txt` |
| `05-采集诊断信息.bat` | 采集系统/显卡/注册表/文件/缓存状态 → `diagnostics.txt`（UTF-8） |
| `06-一键反注册.bat` | `regsvr32 /u` + 兜底删键 + 残留校验 + 可选清缓存 |
| `预生成缩略图.bat` | 把某个文件夹（含子目录）的缩略图批量写进系统缓存（先注册再跑） |
| `bin\StepThumb.dll` | 385 KB，缩略图 provider + 预览窗格 handler（x64 COM 组件） |
| `bin\StepViewer.exe` | 393 KB，原生查看器（Win32 + WGL，无 Python/Qt） |
| `bin\step2png.exe` | 365 KB，STEP → PNG 命令行工具，用于**隔离验证解析与渲染引擎**（不走 COM） |
| `bin\stepthumb-pregen.exe` | 230 KB，批量预生成缩略图 |
| `samples\holes.stp` | 15 KB，单件带内孔（检验内环是否真的挖空） |
| `samples\assembly.stp` | 14 KB，双实例装配件（检验装配变换是否生效） |
| `samples\box.stl` | 0.7 KB，12 个三角的 STL（只用于查看器，不注册 STL 缩略图） |
| `samples\dense.stp` | 20.5 MB / 5300 面 B 样条密集件（检验大文件首次耗时与缓存命中） |
| `fallback-python\` | 旧版 PySide6 查看器（`viewer.py` 等 4 个文件），仅作降级回退，见第 6 节 |
| `src\native\` | 全部原生源码 + 构建脚本（备选本机构建时用，见 `构建说明-备选MSVC.md`） |
| `测试清单.md` | 逐项操作步骤 / 预期结果 / 判定标准 / 需回传的信息 |
| `构建说明-备选MSVC.md` | 这台机器没有 MSVC 时的备选方案（本机构建 + 注册 + 卸载） |

`bin` 四个二进制合计 **1.34 MB**（旧版 Python 打包：PySide6 + OCP + OCCT 运行时约 582.8 MB）。

---

## 4. 注册了什么（技术细节，便于你自己核对）

本版 `StepThumb.dll` 新增导出 `DllRegisterServer / DllUnregisterServer`，所以**可以直接用 Windows 自带的 `regsvr32`**，不需要安装器、不需要 `reg.exe` 手写键值。

写入位置全部在 `HKLM`（全机范围），需要管理员权限：

| 位置 | 值 |
| --- | --- |
| `HKLM\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}` | `{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}`（缩略图） |
| `HKLM\SOFTWARE\Classes\.step\shellex\{e357fccd-…}` | 同上 |
| `HKLM\SOFTWARE\Classes\.stp\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}` | `{7C3A9E21-…-1A31}`（预览窗格） |
| `HKLM\SOFTWARE\Classes\.step\shellex\{8895b1c6-…}` | 同上 |
| `HKLM\SOFTWARE\Classes\SystemFileAssociations\.stp\.step\shellex\…` | 同上四项（兼容以 SystemFileAssociations 取 handler 的宿主） |
| `HKLM\SOFTWARE\Classes\StepThumb.step\shellex\…` | 独立 ProgID 兜底（**不改** .stp 默认打开方式） |
| `HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-…-1A30}\InprocServer32` | 默认值 = 本包 DLL 的绝对路径；`ThreadingModel=Apartment` |
| `HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-…-1A31}\InprocServer32` | 同上，另有 `AppID={6d2b5079-…}`（64 位 prevhost 代理） |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PreviewHandlers\{8895b1c6-…}` | `StepThumb STEP Preview Handler` |

### 32 位 / 64 位说明

- 本组件**只有 x64 版本**，所以只有 **64 位资源管理器**能用。64 位 Windows 10/11 的桌面资源管理器就是 64 位，正常情况无需关心。
- `regsvr32` 也必须用 **64 位**那个：`%SystemRoot%\System32\regsvr32.exe`。32 位控制台里 `System32` 会被重定向到 `SysWOW64`（那里的 regsvr32 是 32 位，加载 x64 DLL 必然失败），所以脚本检测到 `PROCESSOR_ARCHITEW6432` 时会自动改用 `%SystemRoot%\Sysnative\regsvr32.exe`。
- 32 位程序里的缩略图（例如某些 32 位文件管理器的缩略图视图）不会生效 —— 组件没有 32 位版本，**这是能力边界，不是缺陷**。

### 就地注册

注册表里写的是**当前文件夹的绝对路径**。注册后：
- 不要移动 / 改名 / 删除这个文件夹，否则缩略图立刻失效；
- 想换位置：先 `06-一键反注册.bat`，移动后再 `01-一键注册.bat`。

### 注册时会覆盖别人吗？

会。`.stp/.step` 的缩略图/预览 handler 只有一个位置，本包注册后指向本包 DLL。`01-一键注册.bat` 在注册前会把现有的 4 个 shellex 子树导出为 `backup-*.reg`（存在才导出），需要还原时双击导入即可。

---

## 5. 已知未验证项与风险（单独一节，请先读）

**本包所有二进制都是 Linux 上交叉编译的产物，从未在真实 Windows 上运行过。** 同一份源码在 Linux 上的引擎回归测试全部通过（48 项断言 + 与 Python 参考实现逐行一致），但这只能证明**算法**对，不能证明**Windows 打包/注册/资源管理器加载**对。下面每一条都给了判定方法与降级方案。

| # | 风险 | 影响 | 怎么判断 | 怎么办 |
| --- | --- | --- | --- | --- |
| R1 | 交叉编译产物的 PE 结构/依赖未被 Windows 实际加载过 | `regsvr32` 报 0x8007007E / 0xc000007b，或资源管理器不显示缩略图 | `01` 脚本的注册表校验是否通过；双击 `bin\step2png.exe` 有无「不是有效的 Win32 应用」提示 | 走 D1 / D2 降级；必要时本机构建（`构建说明-备选MSVC.md`） |
| R2 | DLL 未签名 + 从网络下载（带 Mark-of-the-Web） | Defender/SmartScreen 拦截或静默隔离 | 看 `bin` 里 DLL 是否还在；`05` 脚本会打印 `MOTW` 与文件大小 | 右键 zip → 属性 → 勾选「解除锁定」→ 重新解压；或把文件夹加入杀软白名单 |
| R3 | 资源管理器加载未签名 shell 扩展 | 缩略图空白、资源管理器重启后仍空白 | 事件查看器 → Windows 日志 → 应用程序，找 `Explorer.EXE` / `Application Error` | 回传事件日志截图；走 D1 证明引擎可用 |
| R4 | fast 引擎对圆柱/圆锥/自由曲面是**边界环近似**（本包没有 OCCT） | 圆柱看起来是多边形棱柱，圆角不圆滑，个别曲面片可能有缺口 | 与 `samples\holes.stp` 的孔壁对比：孔是贯通挖空的，但孔壁是折线 | **预期行为**，不算缺陷；需要真曲面 → D3（本机构建 OCCT 版） |
| R5 | 本包不含 OCCT，`exact / OCCT` 精确路径不可用 | 查看器按 `X` 不会真的切换（HUD 仍显示 `fast(自研)`）；`STEPTHUMB_ENGINE=exact` 静默回退 fast | 按 `X` 后看 HUD「引擎」字段 | 预期行为；需要 exact → D3 |
| R6 | 预览窗格（`IPreviewHandler` + prevhost 代理）路径未验证 | 资源管理器「预览窗格」可能空白或提示无法预览 | 选中 .stp 文件 → 查看 → 预览窗格 | 缩略图正常但预览空白时，优先判定为 R6，回传截图 |
| R7 | 高 DPI（125%/150%/200%）与多显示器未验证 | 缩略图可能模糊（系统会按需放大），查看器 HUD 文字可能偏小 | 在 150% 缩放的屏幕上复测 | 记录缩放比例回传；不影响功能判定 |
| R8 | 远程桌面 / 虚拟机里 OpenGL 常是软件实现 | 查看器黑屏、卡顿、帧率很低 | `05` 脚本会打印 `Session:`；远程桌面会话名通常含 `RDP` | 换本机桌面复测；或只用 `04` 命令行的 PNG 结果判定引擎 |
| R9 | 大文件耗时只有 Linux 实测值 | `dense.stp`（20.5 MB / 5300 面）256px 首次在 Linux 上 152 ms（parse 129 + mesh 22 + render 4），Windows 上未验证 | `04-命令行测速.bat` 的 `PHASE` 行 | 把数字回传；明显高于 152 ms 的量级（例如 > 1 s）时我们按性能问题处理 |
| R10 | 反注册后资源管理器可能仍显示旧缩略图 | 看起来「卸载没干净」 | 按 F5 / 注销后是否消失 | 属系统 thumbcache 行为；用 `03` 或 `06` 里的清缓存选项 |
| R11 | `.stl` 没有注册缩略图/预览（本包只注册 `.stp/.step`） | STL 在资源管理器里仍是默认图标 | 这是设计如此 | STL 只用查看器打开（`box.stl`） |
| R12 | 与已安装的其它 STEP 缩略图工具冲突 | 两个都注册时只有一个生效 | `01` 会备份原注册到 `backup-*.reg` | 测试前先卸载其它同类工具；测完导入 backup 还原 |

---

## 6. 降级路径（不用自己判断，按顺序走）

**D1：缩略图不显示，但怀疑是引擎问题**  
双击 `04-命令行测速.bat`。它会用 `step2png.exe` 把 `samples` 里的 STEP 直接渲染成 PNG（`out\*.png`），并打印 `PHASE mesh=… render=…`。
- 能出正确 PNG → 解析/渲染引擎没问题，问题在 **COM 注册或资源管理器侧**（R1/R2/R3/R6），把 `diagnostics.txt` + 事件日志一起回传。
- 直接报错/崩溃 → 引擎或二进制本身的问题，回传报错文本与 `diagnostics.txt`。

**D2：查看器打不开**  
1. 先用 D1 的 `step2png.exe` 出图确认几何正确（这一步不依赖 OpenGL 窗口）。
2. 再用 Python 回退版查看器（你机器有 Python）：
   ```
   cd fallback-python
   python -m pip install numpy vispy PySide6 trimesh cadquery-ocp
   python viewer.py
   ```
   说明：这是 P6 之前的实现（PySide6 + VisPy + OCP），依赖重（cadquery-ocp 约 200 MB），STEP 首次加载按原设计可能很慢（有磁盘缓存，第二次才快）。它是**能用的回退**，但不是本次交付的主路径，本包内未验证。
3. 两者都不行 → 只看 `04` 的 PNG + 耗时数据，图形界面问题单独回传。

**D3：需要 OCCT 精确路径（真曲面 / 平滑圆柱 / 严格 B-rep）**  
本包内**没有**这个能力，命令行 `--exact`、`STEPTHUMB_ENGINE=exact`、查看器 `X` 键都会回退 fast。要 exact 必须本机构建（需要 MSVC + OCCT SDK），流程见 `构建说明-备选MSVC.md` 第 4 节。

**D4：全部失败**  
只需回传两样东西，我们就能定位：`diagnostics.txt` + `命令行测速结果.txt`（外加失败截图）。

---

## 7. 卸载与「无残留」检查

1. 双击 `06-一键反注册.bat`（会自动弹 UAC），选择 `Y` 顺手清缓存。
2. 脚本会逐项校验 5 个位置，**每一行都应是 `[已清除]`**；出现 `[残留]` 说明被权限或安全软件拦住，请回传截图。
3. 手工核对（可选，`regedit` 里搜 `7C3A9E21`，应查不到本组件条目）：
   ```
   reg query "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}"
   reg query "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}"
   reg query "HKLM\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}"
   reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PreviewHandlers\{8895b1c6-b41f-4c1c-a562-0d564250836f}"
   ```
4. 删除整个文件夹；缓存目录 `%LOCALAPPDATA%\StepThumb` 可直接删（`03` 脚本已清）。
5. 本组件**不安装服务、不装驱动、不写启动项、不建计划任务**（`预生成缩略图.bat` 里给的 `schtasks` 示例是手动可选项，默认不执行）。所以反注册 + 删文件夹 = 完全干净。

---

## 8. 参考数据（Linux 实测，供你对比 Windows 上的结果）

| 项目 | 数值 |
| --- | --- |
| `dense.stp` 256px 缩略图（30k 三角） | parse 129 ms + mesh 22 ms + teardown 1.6 ms + render 3.7 ms ≈ **152 ms** |
| `dense.stp` 1024px 预览（150k 三角） | parse 138 + mesh 47 + render 121 ≈ **187 ms** |
| 同一文件第二次（磁盘缓存命中） | 预期 < 10 ms（命中即直接读 `.thumb`） |
| 引擎回归测试 | 48/48 断言通过；`holes/assembly/assembly_cdsr` 解析结果与 Python 参考实现逐行一致 |
| 包内二进制体积 | 1.34 MB（旧版 Python 打包约 582.8 MB） |

Windows 上的真实数字以你 `04-命令行测速.bat` 的结果为准。
