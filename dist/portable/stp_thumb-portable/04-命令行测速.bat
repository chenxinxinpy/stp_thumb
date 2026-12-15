@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 命令行测速（不经资源管理器）
cd /d "%~dp0"

set "EXE=%~dp0bin\step2png.exe"
set "OUT=命令行测速结果.txt"
if not exist "%EXE%" (
  echo [失败] 找不到 bin\step2png.exe。
  pause
  exit /b 1
)
if not exist "out" mkdir "out"
if exist "%OUT%" del /f /q "%OUT%"

echo ============================================================
echo   命令行复现：STEP -^> PNG，打印分阶段耗时
echo   这里跑出来的数字就是缩略图生成的核心耗时（不含资源管理器开销）
echo ============================================================
echo.

echo StepThumb 便携包 命令行测速> "%OUT%"
echo 机器：%COMPUTERNAME%  时间：%DATE% %TIME%>> "%OUT%"
echo.>> "%OUT%"

for %%F in (holes assembly dense) do (
  call :run samples\%%F.stp out\%%F-256.png 256 1
  call :run samples\%%F.stp out\%%F-256.png 256 2
  call :run samples\%%F.stp out\%%F-512.png 512 1
)

echo.>> "%OUT%"
echo 备注：同一文件第二次运行更快属正常现象（系统文件缓存 + 磁盘缓存）。>> "%OUT%"
echo       256px 对应资源管理器缩略图，512px 对应预览窗格。>> "%OUT%"

echo.
echo ---- 结果（同时已写入 %OUT%）----
type "%OUT%"
echo.
echo 请把这个 txt 文件一起回传，或直接截图。
pause
exit /b 0

:run
echo ---- %~1  size=%~3  第 %~4 次 ---- >> "%OUT%"
"%~dp0bin\step2png.exe" "%~1" "%~2" %~3 solid >> "%OUT%" 2>&1
if errorlevel 1 echo   [失败] 退出码 %ERRORLEVEL% >> "%OUT%"
exit /b 0
