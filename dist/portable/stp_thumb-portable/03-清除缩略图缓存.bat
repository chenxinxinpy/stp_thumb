@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 清除缩略图缓存
cd /d "%~dp0"

echo ============================================================
echo   清除三类缓存
echo     1. 系统缩略图缓存 thumbcache_*.db
echo     2. StepThumb 自己的缩略图缓存（.thumb）
echo     3. 查看器网格缓存（.mesh）
echo ============================================================
echo.
echo 改动引擎、重新注册、或怀疑「看到的是旧图」时，必须先跑一次本脚本。
echo.
echo 说明：本脚本不需要管理员权限（缓存在当前用户目录下）。
echo.

echo [1/4] 关闭资源管理器...
taskkill /f /im explorer.exe >nul 2>&1
timeout /t 2 /nobreak >nul

echo [2/4] 删除系统缩略图缓存...
del /f /q "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" >nul 2>&1
del /f /q "%LOCALAPPDATA%\Microsoft\Windows\Explorer\iconcache_*.db" >nul 2>&1

echo [3/4] 删除 StepThumb 缓存...
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.thumb" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.tmp" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\mesh\*.mesh" >nul 2>&1

echo [4/4] 重启资源管理器...
start "" explorer.exe
timeout /t 2 /nobreak >nul

echo.
echo 剩余缓存文件（若下面还有 .db 文件，说明被占用没删掉，请注销后重跑）：
dir /b "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" 2>nul
if exist "%LOCALAPPDATA%\StepThumb\cache" dir /b "%LOCALAPPDATA%\StepThumb\cache" 2>nul
if exist "%LOCALAPPDATA%\StepThumb\mesh" dir /b "%LOCALAPPDATA%\StepThumb\mesh" 2>nul
echo.
echo 完成。回到 STEP 文件所在文件夹按 F5 刷新即可看到重新生成的缩略图。
pause
exit /b 0
