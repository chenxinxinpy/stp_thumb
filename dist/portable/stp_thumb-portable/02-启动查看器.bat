@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 启动查看器
cd /d "%~dp0"

set "EXE=%~dp0bin\StepViewer.exe"
if not exist "%EXE%" (
  echo [失败] 找不到 bin\StepViewer.exe，请确认 zip 已完整解压。
  echo.
  pause
  exit /b 1
)

echo 正在打开查看器，示例模型：samples\assembly.stp
echo 也可以把任意 .stp/.step/.stl 文件直接拖到查看器窗口里。
echo.
start "" "%EXE%" "%~dp0samples\assembly.stp"
echo 键位与鼠标：
echo   左键拖动  旋转        右键拖动  平移        滚轮  缩放
echo   O         打开文件    C         换色（蓝/橙/绿/粉）
echo   1 2 3 4   精度档位    低/中/高/超高
echo   F         适配视图    R         强制重载（忽略网格缓存）
echo   E         结构边线    W         壁厚估算
echo   X         切换 fast/exact    Esc 退出
echo.
echo 说明：便携包没有链接 OCCT，按 X 不会真的切到 exact（HUD 仍显示 fast），这是预期行为。
echo       查看器的左上面板会显示文件名、引擎、三角数、档位、颜色、包围盒、面数/内孔、
echo       壁厚、本次加载耗时，以及是否命中网格缓存。
echo.
pause
exit /b 0
