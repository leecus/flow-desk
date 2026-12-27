$ErrorActionPreference = 'Stop'
$dir = $PSScriptRoot
$outDir = Join-Path $dir 'build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$vc = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
if (!(Test-Path $vc)) {
    $vsw = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vsw -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vc = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
}

$cmd = @"
call "$vc" >nul
rc /nologo /fo "$outDir\app.res" "$dir\app.rc"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /O2 /GL /MT /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE /DNDEBUG ^
  "$dir\main.cpp" "$outDir\app.res" ^
  /Fo"$outDir\main.obj" /Fe"$outDir\FlowDeskCpp.exe" ^
  /link /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF ^
  d2d1.lib dwrite.lib windowscodecs.lib dwmapi.lib shell32.lib ole32.lib user32.lib gdi32.lib shlwapi.lib uxtheme.lib
"@

$bat = Join-Path $outDir 'compile.bat'
Set-Content -Path $bat -Value $cmd -Encoding ASCII
& cmd.exe /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }

$exe = Get-Item (Join-Path $outDir 'FlowDeskCpp.exe')
Write-Host ("Built: {0}  ({1:N1} KB / {2:N2} MB)" -f $exe.FullName, ($exe.Length / 1KB), ($exe.Length / 1MB))
