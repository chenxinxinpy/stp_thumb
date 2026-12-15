@echo off
chcp 936 >nul
setlocal
rem 预生成缩略图：把指定文件夹（含子目录）里 STEP 文件的缩略图写进系统缓存
rem 用法：把文件夹拖到本 bat 上，或在命令行 预生成缩略图.bat D:\models
if "%~1"=="" (
  echo 用法：预生成缩略图.bat ^<文件夹^>
  echo 提示：也可以直接把文件夹拖到本文件上。
  pause
  exit /b 2
)
set "EXE=%~dp0stepthumb-pregen.exe"
if not exist "%EXE%" set "EXE=%~dp0..\native\msvc\stepthumb-pregen.exe"
if not exist "%EXE%" (
  echo 找不到 stepthumb-pregen.exe，请先运行 native\build.bat 构建。
  pause
  exit /b 3
)
echo 正在预生成："%~1"
"%EXE%" "%~1"
echo.
echo 完成后打开资源管理器即为缓存命中（秒开）。
echo 如需开机空闲自动跑，可执行（按需修改路径）：
echo   schtasks /Create /SC ONIDLE /I 30 /TN StepThumbPregen /TR "\"%EXE%\" \"%~1\""
pause
