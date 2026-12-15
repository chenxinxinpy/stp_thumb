@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 预生成缩略图
cd /d "%~dp0"
set "EXE=%~dp0bin\stepthumb-pregen.exe"

if "%~1"=="" (
  echo 用法：把 STEP 文件所在的文件夹拖到本 bat 上，或在命令行执行
  echo       预生成缩略图.bat "D:\models"
  echo.
  echo 作用：把该文件夹（含子目录）里所有 .stp/.step 的缩略图批量写进系统缓存，
  echo       之后在资源管理器里就是「秒开」。
  echo 前提：已经运行过 01-一键注册.bat，否则会报 CoCreateInstance 失败。
  echo.
  pause
  exit /b 2
)

if not exist "%EXE%" (
  echo [失败] 找不到 bin\stepthumb-pregen.exe。
  pause
  exit /b 3
)

echo 正在预生成："%~1"
echo 参数：--size 256（缩略图）  --preview（顺便生成 1024px 预览图）
echo.
"%EXE%" --size 256 --preview "%~1"

echo.
echo 完成后回到资源管理器按 F5，缩略图应立刻出现（命中缓存）。
echo 如需开机空闲自动执行，可用计划任务（把路径改成自己的）：
echo   schtasks /Create /SC ONIDLE /I 30 /TN StepThumbPregen /TR "\"%EXE%\" --quiet \"%~1\""
pause
exit /b 0
