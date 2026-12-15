@echo off
rem StepThumb native build (MSVC x64 / static CRT / no runtime dependency)
rem Usage: build.bat [outdir]
rem   build.bat         -> output in current dir (overwrites MinGW binaries)
rem   build.bat msvc    -> output in msvc\ (side-by-side comparison, no overwrite)
rem NOTE: keep this file pure ASCII; cmd.exe parses batch files in the OEM code page.
setlocal enabledelayedexpansion
cd /d "%~dp0"

set "OUT=%~1"
if "%OUT%"=="" set "OUT=."
if not exist "%OUT%" mkdir "%OUT%"
for %%D in ("%OUT%") do set "OUTABS=%%~fD"
echo [INFO] Output: !OUTABS!

set "VCVARS="
for %%V in (
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
  "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\Community"
  "C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
  "C:\Program Files\Microsoft Visual Studio\2022\Professional"
) do if exist "%%~V\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=%%~V\VC\Auxiliary\Build\vcvarsall.bat"

if "%VCVARS%"=="" (
  echo [ERROR] vcvarsall.bat not found. Install VS Build Tools VCTools workload.
  exit /b 1
)
echo [INFO] Using %VCVARS%
rem vcvarsall.bat queries the registry for the Windows SDK path; if reg.exe is
rem blocked by a security policy, INCLUDE will lack the UCRT folder and cl will
rem fail with "crtdbg.h not found". Resolve that policy first, then re-run.
call "%VCVARS%" x64
if errorlevel 1 ( echo [ERROR] vcvarsall init failed & exit /b 1 )
if "%WindowsSdkDir%"=="" echo [WARN] WindowsSdkDir unset - SDK detection may have failed

rem /utf-8: source files contain UTF-8 Chinese comments; without it cl uses CP936
set "CLFLAGS=/nologo /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /D_CRT_SECURE_NO_WARNINGS /W3"
set "SYSLIBS=ole32.lib user32.lib gdi32.lib shlwapi.lib shell32.lib advapi32.lib propsys.lib uuid.lib"

echo [1/12] step_core.obj
cl %CLFLAGS% /c step_core.cpp "/Fo!OUTABS!\step_core.obj" || goto :fail

echo [2/12] thumb_cache.obj
cl %CLFLAGS% /c thumb_cache.cpp "/Fo!OUTABS!\thumb_cache.obj" || goto :fail

echo [3/12] StepThumb.dll
rem ST_EXPORT 在 MSVC 下为空，四个导出必须由链接器声明（否则 DLL 无法被 COM 加载）
set "DLLEXPORTS=/EXPORT:DllGetClassObject /EXPORT:DllCanUnloadNow /EXPORT:DllRegisterServer /EXPORT:DllUnregisterServer"
cl %CLFLAGS% /LD StepThumb.cpp "!OUTABS!\step_core.obj" "!OUTABS!\thumb_cache.obj" "/Fe!OUTABS!\StepThumb.dll" /link /MACHINE:X64 %DLLEXPORTS% || goto :fail

echo [4/12] mesh_io.obj + mesh_query.obj
cl %CLFLAGS% /c mesh_io.cpp "/Fo!OUTABS!\mesh_io.obj" || goto :fail
cl %CLFLAGS% /c mesh_query.cpp "/Fo!OUTABS!\mesh_query.obj" || goto :fail

echo [5/12] step2png.exe
cl %CLFLAGS% step2png.cpp "!OUTABS!\step_core.obj" "!OUTABS!\thumb_cache.obj" "/Fe!OUTABS!\step2png.exe" /link /MACHINE:X64 || goto :fail

echo [6/12] StepViewer.exe (native viewer, P6)
cl %CLFLAGS% StepViewer.cpp "!OUTABS!\step_core.obj" "!OUTABS!\mesh_io.obj" "!OUTABS!\mesh_query.obj" "/Fe!OUTABS!\StepViewer.exe" /link /MACHINE:X64 /SUBSYSTEM:WINDOWS comdlg32.lib opengl32.lib || goto :fail

echo [7/12] stepthumb-pregen.exe (background pre-generation, P5)
cl %CLFLAGS% stepthumb-pregen.cpp "/Fe!OUTABS!\stepthumb-pregen.exe" /link /MACHINE:X64 || goto :fail

echo [8/12] resources (embed DLL + CLI)
rem setup.rc 里的资源路径是相对 rc 文件所在目录解析的，所以把它复制到产物目录再编，
rem 这样无论 OUT 是 . 还是 msvc 都能内嵌到本次刚构建的二进制。
copy /y setup.rc "!OUTABS!\setup_gen.rc" >nul || goto :fail
rc /nologo "/fo!OUTABS!\setup.res" "!OUTABS!\setup_gen.rc" || goto :fail
del /q "!OUTABS!\setup_gen.rc" >nul 2>&1

echo [9/12] StepThumbSetup.exe (UAC via /MANIFESTUAC)
cl %CLFLAGS% Setup.cpp "!OUTABS!\setup.res" "/Fe!OUTABS!\StepThumbSetup.exe" /link /MACHINE:X64 || goto :fail

echo [10/12] verify_com.exe
cl %CLFLAGS% verify_com.cpp "/Fe!OUTABS!\verify_com.exe" /link /MACHINE:X64 || goto :fail

echo [11/12] tests: selftest.exe + bench_step.exe
cl %CLFLAGS% /I. tests\selftest.cpp step_core.cpp thumb_cache.cpp mesh_io.cpp mesh_query.cpp "/Fe!OUTABS!\selftest.exe" /link /MACHINE:X64 || goto :fail
cl %CLFLAGS% /I. tests\bench_step.cpp step_core.cpp "/Fe!OUTABS!\bench_step.exe" /link /MACHINE:X64 || goto :fail

echo [12/12] verify_integration.exe
cl %CLFLAGS% verify_integration.cpp "/Fe!OUTABS!\verify_integration.exe" /link /MACHINE:X64 %SYSLIBS% || goto :fail

echo.
echo [OK] MSVC build finished:
for %%F in (StepThumb.dll StepViewer.exe step2png.exe stepthumb-pregen.exe StepThumbSetup.exe selftest.exe bench_step.exe) do (
  if exist "!OUTABS!\%%F" for %%A in ("!OUTABS!\%%F") do echo       %%~nxA  %%~zA bytes
)
echo.
echo   Verify: "!OUTABS!\step2png.exe" "path\to\part.step" out.png 512
echo   Tests:  python tests\gen_fixtures.py ^&^& "!OUTABS!\selftest.exe" "%~dp0tests\fixtures"
echo   Pregen: "!OUTABS!\stepthumb-pregen.exe" "D:\models"
echo   Install: "!OUTABS!\StepThumbSetup.exe" /silent
echo   Uninstall: "!OUTABS!\StepThumbSetup.exe" /uninstall /silent
exit /b 0

:fail
echo [ERROR] Build failed. Check compiler output above.
exit /b 2
