@echo off
chcp 936 >nul
echo 清空 Windows 缩略图缓存 + StepThumb 磁盘缓存（改引擎/换版本后必须做一次）...
taskkill /f /im explorer.exe >nul 2>&1
timeout /t 1 /nobreak >nul
del /f /q "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" >nul 2>&1
del /f /q "%LOCALAPPDATA%\Microsoft\Windows\Explorer\iconcache_*.db" >nul 2>&1
rem P5：StepThumb 自己的持久缓存
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.thumb" >nul 2>&1
del /f /q "%LOCALAPPDATA%\StepThumb\cache\*.tmp" >nul 2>&1
start explorer.exe
echo 完成。在 STEP 文件所在文件夹按 F5 刷新即可看到新的实测缩略图。
pause
