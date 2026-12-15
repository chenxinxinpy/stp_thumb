@echo off
chcp 936 >nul
setlocal
title StepThumb 便携包 - 采集诊断信息
cd /d "%~dp0"

echo ============================================================
echo   采集本机诊断信息（用于回传失败项）
echo   结果写到当前目录的 diagnostics.txt
echo ============================================================
echo.

rem 说明：这里把 PowerShell 脚本逐行 echo 到 %TEMP% 再执行。
rem 不用 powershell -Command 单行拼接，是为了避开 cmd 对引号/续行的解析差异；
rem 脚本内容全部是 ASCII，不存在编码问题。
set "PS=%TEMP%\stepthumb_diag.ps1"
if exist "%PS%" del /f /q "%PS%" >nul 2>&1

echo $ErrorActionPreference = 'SilentlyContinue' >> "%PS%"
echo $o = Join-Path (Get-Location) 'diagnostics.txt' >> "%PS%"
echo $L = New-Object System.Collections.ArrayList >> "%PS%"
echo [void]$L.Add('== StepThumb portable diagnostics ==') >> "%PS%"
echo [void]$L.Add('Time: ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')) >> "%PS%"
echo $os = Get-CimInstance Win32_OperatingSystem >> "%PS%"
echo [void]$L.Add('OS: ' + $os.Caption + ' build ' + $os.BuildNumber + ' ' + $os.OSArchitecture) >> "%PS%"
echo [void]$L.Add('Arch: ' + $env:PROCESSOR_ARCHITECTURE + ' WOW64=' + $env:PROCESSOR_ARCHITEW6432 + ' 64bitOS=' + [Environment]::Is64BitOperatingSystem) >> "%PS%"
echo [void]$L.Add('Session: ' + $env:SESSIONNAME) >> "%PS%"
echo [void]$L.Add('CPU: ' + ((Get-CimInstance Win32_Processor).Name -join ' / ')) >> "%PS%"
echo [void]$L.Add('RAM_GB: ' + [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory/1GB,1)) >> "%PS%"
echo [void]$L.Add('GPU: ' + ((Get-CimInstance Win32_VideoController).Name -join ' / ')) >> "%PS%"
echo [void]$L.Add('GPU_Driver: ' + ((Get-CimInstance Win32_VideoController).DriverVersion -join ' / ')) >> "%PS%"
echo [void]$L.Add('Explorer: ' + (Get-Process explorer).Path) >> "%PS%"
echo [void]$L.Add('Explorer_ver: ' + (Get-Item (Join-Path $env:windir 'explorer.exe')).VersionInfo.FileVersion) >> "%PS%"
echo $keys = @('HKLM:\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A30}\InprocServer32','HKLM:\SOFTWARE\Classes\CLSID\{7C3A9E21-4F58-4B0A-9C71-2D6E8B5F1A31}\InprocServer32','HKLM:\SOFTWARE\Classes\.stp\shellex\{e357fccd-a995-4576-b01f-234630154e96}','HKLM:\SOFTWARE\Classes\.step\shellex\{e357fccd-a995-4576-b01f-234630154e96}','HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\PreviewHandlers\{8895b1c6-b41f-4c1c-a562-0d564250836f}') >> "%PS%"
echo foreach($k in $keys){ $v = '(missing)'; if(Test-Path $k){ $d = (Get-ItemProperty -Path $k).'(default)'; if($d){ $v = $d } else { $v = '(empty)' } }; [void]$L.Add('REG ' + $k + ' :: ' + $v) } >> "%PS%"
echo foreach($f in @('bin\StepThumb.dll','bin\StepViewer.exe','bin\step2png.exe','bin\stepthumb-pregen.exe')){ if(Test-Path $f){ $i = Get-Item $f; [void]$L.Add('FILE ' + $f + ' ' + $i.Length + ' bytes  ' + $i.LastWriteTime) } else { [void]$L.Add('FILE ' + $f + ' MISSING') } } >> "%PS%"
echo [void]$L.Add('MOTW(Zone.Identifier): ' + (Test-Path 'bin\StepThumb.dll:Zone.Identifier')) >> "%PS%"
echo $c = Join-Path $env:LOCALAPPDATA 'StepThumb' >> "%PS%"
echo [void]$L.Add('CACHE_DIR ' + $c + ' exists=' + (Test-Path $c)) >> "%PS%"
echo if(Test-Path $c){ [void]$L.Add('CACHE_FILE_COUNT ' + (Get-ChildItem $c -Recurse -File).Count) } >> "%PS%"
echo $t = Join-Path $env:LOCALAPPDATA 'Microsoft\Windows\Explorer' >> "%PS%"
echo if(Test-Path $t){ [void]$L.Add('THUMBCACHE_DB_COUNT ' + (Get-ChildItem $t -Filter 'thumbcache_*.db' -File).Count) } >> "%PS%"
echo Set-Content -Path $o -Value $L -Encoding UTF8 >> "%PS%"
echo Write-Host ('saved: ' + $o) >> "%PS%"

powershell -NoProfile -ExecutionPolicy Bypass -File "%PS%"
set "RC=%ERRORLEVEL%"
del /f /q "%PS%" >nul 2>&1

if not "%RC%"=="0" (
  echo.
  echo [失败] 采集脚本退出码 %RC%，请手动回传以下信息：
  echo        winver 截图、显卡型号、任务管理器性能页
  echo        以及 reg query "HKLM\SOFTWARE\Classes\CLSID\StepThumb" 的结果
  echo.
  pause
  exit /b 1
)

if exist diagnostics.txt (
  echo.
  echo ---- diagnostics.txt 内容 ----
  type diagnostics.txt
  echo.
  echo 请把 diagnostics.txt 一起回传（UTF-8 编码，记事本直接打开即可）。
) else (
  echo [警告] 没有生成 diagnostics.txt，请检查 PowerShell 是否被组策略禁用。
)
echo.
pause
exit /b 0
