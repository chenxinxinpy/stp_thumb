@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 一键注册
cd /d "%~dp0"
set "DLL=%~dp0bin\StepThumb.dll"

echo ============================================================
echo   StepThumb 便携测试包 - 注册 STEP 缩略图与预览窗格
echo ============================================================
echo.

rem ---------- 1. 系统架构检查 ----------
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" if not defined PROCESSOR_ARCHITEW6432 (
  echo [失败] 这是一台 32 位 Windows。
  echo        本组件只提供 64 位版本，32 位资源管理器无法加载它。
  echo        请在 64 位 Windows 10 / 11 上测试。
  echo.
  pause
  exit /b 1
)

rem ---------- 2. 文件完整性检查 ----------
if not exist "%DLL%" (
  echo [失败] 找不到 bin\StepThumb.dll。
  echo        请把 zip 完整解压到本地硬盘后再运行，不要在压缩包里直接双击。
  echo.
  pause
  exit /b 1
)

rem ---------- 管理员权限检查 ----------
rem 用 whoami 的高完整性 SID 判断是否已提权：不依赖 Server/筛选器服务，比 net session 可靠。
rem 提权后的新窗口带 /elevated 参数，用它兜底防「提权失败 - 反复弹窗」的死循环。
whoami /groups 2>nul | findstr /c:"S-1-16-12288" >nul 2>&1
if not errorlevel 1 goto :elevated
if /i "%~1"=="/elevated" (
  echo [失败] 已经请求过提权，但当前仍不是管理员（UAC 被拒绝或被组策略限制）。
  echo        请右键本文件，选择「以管理员身份运行」。
  echo.
  pause
  exit /b 1
)
echo 需要管理员权限写入注册表，正在弹出 UAC 确认框，请点「是」...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -ArgumentList '/elevated' -Verb RunAs"
if errorlevel 1 (
  echo.
  echo [提示] 提权被取消或失败，本次没有做任何修改。
  pause
  exit /b 1
)
exit /b

:elevated
rem ---------- 4. 选择 64 位 regsvr32 ----------
rem 本 DLL 是 x64，必须由 System32 下的 64 位 regsvr32 注册。
rem 如果本窗口是 32 位进程（从 32 位程序里打开命令行），System32 会被重定向到
rem SysWOW64，那里是 32 位 regsvr32，加载 x64 DLL 必然失败；此时改用 Sysnative 绕开重定向。
set "RS=%SystemRoot%\System32\regsvr32.exe"
if defined PROCESSOR_ARCHITEW6432 set "RS=%SystemRoot%\Sysnative\regsvr32.exe"

echo [0/3] 备份现有注册（存在就备份成 reg 文件，便于还原）
reg export "HKLM\SOFTWARE\Classes\.stp\shellex" "%~dp0backup-stp.reg" /y >nul 2>&1
reg export "HKLM\SOFTWARE\Classes\.step\shellex" "%~dp0backup-step.reg" /y >nul 2>&1
reg export "HKLM\SOFTWARE\Classes\SystemFileAssociations\.stp\shellex" "%~dp0backup-sfa-stp.reg" /y >nul 2>&1
reg export "HKLM\SOFTWARE\Classes\SystemFileAssociations\.step\shellex" "%~dp0backup-sfa-step.reg" /y >nul 2>&1
echo.
echo [1/3] 调用 %RS%
echo       注册 %DLL%
"%RS%" /s "%DLL%"
set "RC=%ERRORLEVEL%"

rem regsvr32 /s 在某些系统上即使失败也返回 0，所以直接查注册表确认
set "KEY=HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}\InprocServer32"
reg query "%KEY%" /ve >nul 2>&1
if errorlevel 1 (
  echo.
  echo [失败] 注册没有生效，regsvr32 返回 %RC%。
  echo        常见原因：
  echo          1. UAC 弹窗点了「否」，或没有以管理员身份运行
  echo          2. 安全软件拦截了未签名的 DLL
  echo          3. 解压不完整，或 DLL 被杀软删除/隔离
  echo        请执行 05-采集诊断信息.bat，把诊断信息.txt 和本窗口截图一起回传。
  echo.
  pause
  exit /b 1
)

echo [2/3] 注册表校验通过，当前登记的 DLL 路径：
reg query "%KEY%" /ve
echo.
reg query "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}\InprocServer32" /ve
echo.
reg query "HKLM\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}" /ve
echo.
echo [3/3] 说明：
echo       本 DLL 是「就地注册」，注册的是当前文件夹的绝对路径。
echo       注册后请不要移动、改名或删除本文件夹，否则缩略图会失效。
echo       卸载请运行 06-一键反注册.bat。
echo.
echo 适用范围：64 位 Windows 10 / 11 的 64 位资源管理器。
echo           32 位资源管理器不会加载本组件（组件没有 32 位版本）。
echo.

choice /c YN /n /m "现在重启资源管理器让缩略图立即生效吗？(Y=重启 / N=稍后手动) "
if errorlevel 2 goto :done
taskkill /f /im explorer.exe >nul 2>&1
timeout /t 2 /nobreak >nul
start "" explorer.exe
echo 资源管理器已重启。

:done
echo.
echo 下一步：
echo   1. 打开本包 samples 文件夹
echo   2. 资源管理器「查看」切换为「大图标」或「超大图标」
echo   3. 首次显示缩略图需要 0.2-1 秒，第二次应为瞬间（缓存命中）
echo.
pause
exit /b 0
