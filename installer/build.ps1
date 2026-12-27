#Requires -Version 7.0
param([string]$MakeNSIS = "$([Environment]::GetFolderPath('ProgramFilesX86'))\NSIS\makensis.exe")
$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot -Parent
$stage = Join-Path $project ('artifacts/' + [guid]::NewGuid().ToString('N'))
if (!(Test-Path -LiteralPath $MakeNSIS)) { throw "NSIS not found: $MakeNSIS" }
New-Item -ItemType Directory -Path $stage | Out-Null
Push-Location $stage
try {
    dotnet publish "$project\FlowDesk.csproj" -c Release -r win-x64 --self-contained true -p:DebugType=None -p:DebugSymbols=false -o payload
    if ($LASTEXITCODE) { throw 'Publish failed' }
    Copy-Item "$project\flow.ico", "$PSScriptRoot\FlowDesk.nsi" -Destination .
    Copy-Item -LiteralPath "$PSScriptRoot\Licenses" -Destination payload -Recurse
    $root = (Resolve-Path payload).Path
    # Remove only the files shipped in this build on uninstall.
    $remove = foreach ($file in Get-ChildItem -LiteralPath $root -Recurse -File) {
        'Delete "$INSTDIR\' + $file.FullName.Substring($root.Length + 1) + '"'
    }
    $remove += foreach ($dir in Get-ChildItem -LiteralPath $root -Recurse -Directory | Sort-Object FullName -Descending) {
        'RMDir "$INSTDIR\' + $dir.FullName.Substring($root.Length + 1) + '"'
    }
    $remove | Set-Content remove.nsh -Encoding utf8BOM
    & $MakeNSIS /V2 FlowDesk.nsi
    if ($LASTEXITCODE) { throw 'NSIS compilation failed' }
    Get-FileHash .\FlowDesk-Setup-x64.exe | Format-List Path, Hash
} finally {
    Pop-Location
}
