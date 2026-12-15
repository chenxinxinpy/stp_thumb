@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 一键反注册（卸载）
cd /d "%~dp0"
set "DLL=%~dp0bin\StepThumb.dll"

echo ============================================================
echo   StepThumb 便携测试包 - 反注册（撤销缩略图与预览扩展）
echo ============================================================
echo.

if not exist "%DLL%" (
  echo [警告] 找不到 bin\StepThumb.dll。
  echo        如果文件夹被移动过，反注册仍会按原始注册的路径尝试清理，
  echo        下面会用 regsvr32 /u 指定的本目录 DLL，若失败请看输出。
  echo.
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
set "RS=%SystemRoot%\System32\regsvr32.exe"
if defined PROCESSOR_ARCHITEW6432 set "RS=%SystemRoot%\Sysnative\regsvr32.exe"

echo [1/4] 调用 %RS% /u
if exist "%DLL%" "%RS%" /s /u "%DLL%"
set "RC=%ERRORLEVEL%"

echo [2/4] 兜底清理本组件专属键（防止 DLL 已删除导致 regsvr32 无法反注册）
reg delete "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\StepThumb.step" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PreviewHandlers\{8895b1c6-b41f-4c1c-a562-0d564250836f}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\.step\shellex\{e357fccd-a995-4576-b01f-234630154e96}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\.stp\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\.step\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\SystemFileAssociations\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\SystemFileAssociations\.step\shellex\{e357fccd-a995-4576-b01f-234630154e96}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\SystemFileAssociations\.stp\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\SystemFileAssociations\.step\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}" /f >nul 2>&1

echo [3/4] 校验残留（每一行都应显示「已清除」）
for %%K in ("HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}" "HKLM\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}" "HKLM\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}" "HKLM\SOFTWARE\Classes\.step\shellex\{e357fccd-a995-4576-b01f-234630154e96}" "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PreviewHandlers\{8895b1c6-b41f-4c1c-a562-0d564250836f}") do (
  reg query %%K >nul 2>&1
  if errorlevel 1 (echo   [已清除] %%~K) else (echo   [残留]   %%~K)
)

echo [4/4] 说明
echo       - 反注册只动注册表，不会删除本文件夹，确认干净后可直接删掉整个目录。
echo       - 缓存目录 %LOCALAPPDATA%\StepThumb 可用 03-清除缩略图缓存.bat 清理。
echo       - 资源管理器里可能还残留旧的缩略图（系统缓存），按 F5 或注销后消失。
echo.

choice /c YN /n /m "现在重启资源管理器 + 清空缓存吗？(Y=是 / N=否) "
if errorlevel 2 goto :done
taskkill /f /im explorer.exe >nul 2>&1
timeout /t 2 /nobreak >nul
del /f /q "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.thumb" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.tmp" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\mesh\*.mesh" >nul 2>&1
start "" explorer.exe
echo 已重启资源管理器并清缓存。

:done
echo.
pause
exit /b 0
