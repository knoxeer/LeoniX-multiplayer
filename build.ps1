param([switch]$Test, [switch]$Clean)
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
$cnfRoot = $PSScriptRoot
$cnfVswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$cnfVs = & $cnfVswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $cnfVs) { throw 'Install Visual Studio C++ Build Tools with Windows SDK.' }
$cnfBuild = Join-Path $cnfRoot 'build'
New-Item -ItemType Directory -Path $cnfBuild -Force | Out-Null
$cnfEnvScript = Join-Path $cnfBuild 'compiler-env.cmd'
@('@echo off', ('call "{0}\VC\Auxiliary\Build\vcvars64.bat" >nul' -f $cnfVs), 'set') | Set-Content -LiteralPath $cnfEnvScript -Encoding ascii
& $env:ComSpec /d /c $cnfEnvScript | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
}
Push-Location $cnfRoot
try {
    & python tools\prepare.py
    if ($LASTEXITCODE) { throw 'Native manifest generation failed.' }
    & cmake -S . -B build\standalone -G 'NMake Makefiles' -DCMAKE_BUILD_TYPE=Release -DTHEVILD_TESTS=ON -DCMAKE_DEPENDS_USE_COMPILER=FALSE
    if ($LASTEXITCODE) { throw 'Standalone configuration failed.' }
    if ($Clean) { & cmake --build build\standalone --clean-first --parallel 4 }
    else { & cmake --build build\standalone --parallel 4 }
    if ($LASTEXITCODE) { throw 'Standalone build failed.' }
    if ($Test) {
        & .\build\standalone\runtime-tests.exe
        if ($LASTEXITCODE) { throw 'Runtime tests failed.' }
        & .\build\standalone\sync-tests.exe --csv build\sync-bench.csv
        if ($LASTEXITCODE) { throw 'Sync bench failed.' }
        & .\build\standalone\wheel-tests.exe
        if ($LASTEXITCODE) { throw 'Wheel sync tests failed.' }
        & .\build\standalone\hot-tests.exe
        if ($LASTEXITCODE) { throw 'Hot reload tests failed.' }
    }
    New-Item -ItemType Directory -Path bin -Force | Out-Null
    Copy-Item -LiteralPath 'build\standalone\LeoniX Multiplayer.dll' -Destination 'bin\LeoniX Multiplayer.dll' -Force
    Get-FileHash -LiteralPath 'bin\LeoniX Multiplayer.dll' -Algorithm SHA256
} finally { Pop-Location }
