# Imports the MSVC x64 developer environment into the current PowerShell session
# and sets the project's toolchain locations. Dot-source it:
#     . .\scripts\dev_env.ps1
# Override locations with EDA_TOOLS_ROOT / EDA_QT_ROOT / EDA_VCPKG_ROOT beforehand.

$ErrorActionPreference = 'Stop'

if (-not $env:VSCMD_VER) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'MSVC (VS 2022 Build Tools with the C++ workload) not found.' }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    # Run vcvars in cmd and copy the resulting environment into this session.
    cmd /c "`"$vcvars`" >nul 2>nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
}

# Applied AFTER vcvars on purpose: vcvars64.bat sets VCPKG_ROOT to the copy of
# vcpkg bundled with Visual Studio, which is not the pinned project toolchain.
if (-not $env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT = (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }  # scripts/tools_root.ps1
if (-not $env:EDA_VCPKG_ROOT) { $env:EDA_VCPKG_ROOT = "$env:EDA_TOOLS_ROOT/vcpkg" }
if (-not $env:EDA_QT_ROOT)    { $env:EDA_QT_ROOT    = "$env:EDA_TOOLS_ROOT/Qt/6.11.3/msvc2022_64" }
$env:VCPKG_ROOT                 = $env:EDA_VCPKG_ROOT
$env:VCPKG_DEFAULT_TRIPLET      = 'x64-windows-static-md-release'
$env:VCPKG_DEFAULT_HOST_TRIPLET = 'x64-windows-static-md-release'
$env:VCPKG_DISABLE_METRICS      = '1'
# Keep vcpkg's downloads and binary cache with the other project tools (not on C:).
$env:VCPKG_DOWNLOADS            = "$env:EDA_TOOLS_ROOT/vcpkg_downloads"
$env:VCPKG_DEFAULT_BINARY_CACHE = "$env:EDA_TOOLS_ROOT/vcpkg_binary_cache"
foreach ($d in @($env:VCPKG_DOWNLOADS, $env:VCPKG_DEFAULT_BINARY_CACHE)) { New-Item -ItemType Directory -Force $d | Out-Null }

foreach ($p in @("$env:VCPKG_ROOT/vcpkg.exe", "$env:EDA_QT_ROOT/lib/cmake/Qt6")) {
    if (-not (Test-Path $p)) { Write-Warning "Missing: $p (see docs/BUILD.md)" }
}
Write-Host "MSVC $env:VCToolsVersion | cmake $((cmake --version | Select-Object -First 1) -replace 'cmake version ','') | Qt $env:EDA_QT_ROOT | vcpkg $env:VCPKG_ROOT"
