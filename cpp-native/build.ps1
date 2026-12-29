param(
    [string]$OutputDirectory = 'build',
    [switch]$Test,
    [switch]$Installer,
    [string]$MakeNSIS = "$([Environment]::GetFolderPath('ProgramFilesX86'))\NSIS\makensis.exe"
)
$ErrorActionPreference = 'Stop'
if ($Test -and $Installer) { throw 'Build tests and the installer separately.' }
if ($Installer -and !(Test-Path -LiteralPath $MakeNSIS -PathType Leaf)) { throw "NSIS not found: $MakeNSIS" }
$dir = $PSScriptRoot
$outDir = [IO.Path]::GetFullPath((Join-Path $dir $OutputDirectory))
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$vc = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
if (!(Test-Path $vc)) {
    $vsw = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vsw -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vc = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
}

$source = if ($Test) { 'tests.cpp' } else { 'main.cpp' }
$target = if ($Test) { 'FlowDeskTests' } else { 'FlowDeskCpp' }
$subsystem = if ($Test) { 'CONSOLE' } else { 'WINDOWS' }
$cmd = @"
call "$vc" >nul
cd /d "$dir"
rc /nologo /fo "$outDir\app.res" "$dir\app.rc"
if errorlevel 1 exit /b 1
pushd "$outDir"
cl /nologo /O2 /GL /MT /W3 /utf-8 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /c ^
  "$dir\third_party\miniz\miniz.c" "$dir\third_party\miniz\miniz_tinfl.c" "$dir\third_party\miniz\miniz_zip.c"
if errorlevel 1 exit /b 1
popd
cl /nologo /std:c++20 /O2 /GL /MT /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE /DNDEBUG ^
  "$dir\$source" "$outDir\app.res" ^
  "$outDir\miniz.obj" "$outDir\miniz_tinfl.obj" "$outDir\miniz_zip.obj" ^
  /Fo"$outDir\$target.obj" /Fe"$outDir\$target.exe" ^
  /link /SUBSYSTEM:$subsystem /LTCG /OPT:REF /OPT:ICF ^
  d2d1.lib dwrite.lib windowscodecs.lib dwmapi.lib shell32.lib ole32.lib oleaut32.lib oleacc.lib uiautomationcore.lib uuid.lib comctl32.lib user32.lib gdi32.lib shlwapi.lib uxtheme.lib
"@

$bat = Join-Path $outDir 'compile.bat'
Set-Content -Path $bat -Value $cmd -Encoding ASCII
& cmd.exe /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }

$exe = Get-Item (Join-Path $outDir "$target.exe")
if ($Test) {
    & $exe.FullName
    if ($LASTEXITCODE -ne 0) { throw "Tests failed ($LASTEXITCODE)" }
}
Write-Host ("Built: {0}  ({1:N1} KB / {2:N2} MB)" -f $exe.FullName, ($exe.Length / 1KB), ($exe.Length / 1MB))

if ($Installer) {
    & $MakeNSIS /V2 /WX '/INPUTCHARSET' 'UTF8' "/DBUILD_DIR=$outDir" "$dir\FlowDeskCpp.nsi"
    if ($LASTEXITCODE -ne 0) { throw "Installer build failed ($LASTEXITCODE)" }
    $setup = Get-Item -LiteralPath (Join-Path $outDir 'FlowDesk-Cpp-Setup-x64.exe')
    if (!$exe.VersionInfo.ProductVersion -or $setup.VersionInfo.ProductVersion -ne $exe.VersionInfo.ProductVersion) {
        throw 'The application and installer version must match.'
    }
    Write-Host ("Installer: {0}  (v{1})" -f $setup.FullName, $setup.VersionInfo.ProductVersion)
}
