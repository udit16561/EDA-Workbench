# Builds EDA Workbench from a fresh clone, on Windows 10/11 x64, in one command:
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1
#
#   1. checks the prerequisites (Git, Visual Studio 2022 Build Tools with C++, disk space); what needs
#      administrator rights is printed as a winget command for you to run, then run build.ps1 again
#   2. fetches the dependencies into the tools folder (EDA_TOOLS_ROOT, default: a "tools" folder next to the
#      clone): Qt, DuckDB, vcpkg packages (about 1 hour the first time), Qwt, NSIS, the portable uv with its
#      own Python interpreters and the hash-locked Python environments, and the pinned model files
#   3. configures and builds (CMake preset "release")
#   4. runs the quick tests (unit, integration, UI)
#   5. makes the one setup dist\EDAWorkbench-v<version>-setup.exe, with the AI pack inside, and tests it
#      (install, system check, smoke test, uninstall)
# Every step can be re-run: finished work is found and kept. Heavy steps run at below-normal priority.
#   -SkipTests   skip step 4      -SkipSetup   stop after step 4      -Cores N   cores for the heavy steps
param(
    [switch] $SkipTests,
    [switch] $SkipSetup,
    [int] $Cores = 0
)
$ErrorActionPreference = 'Stop'
$Root = $PSScriptRoot
Set-Location $Root
$Scripts = Join-Path $Root 'scripts'
$started = Get-Date

function Step([string] $name) { Write-Host ''; Write-Host "== $name" -ForegroundColor Cyan }
function Invoke-Script([string] $script, [string[]] $arguments) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Scripts $script) @arguments
    if ($LASTEXITCODE -ne 0) { throw "$script $($arguments -join ' ') failed (exit code $LASTEXITCODE); fix the reason above and run build.ps1 again" }
}

# ---- 1. prerequisites ------------------------------------------------------------------------------
Step '1/5 Prerequisites'
if ([Environment]::OSVersion.Version.Major -lt 10 -or -not [Environment]::Is64BitOperatingSystem) { throw 'Windows 10 or 11, 64-bit, is needed' }
if (-not $env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT = (& (Join-Path $Scripts 'tools_root.ps1')) }
New-Item -ItemType Directory -Force $env:EDA_TOOLS_ROOT | Out-Null
$env:EDA_TOOLS_ROOT = (Resolve-Path $env:EDA_TOOLS_ROOT).Path -replace '\\', '/'
Write-Host "tools folder: $env:EDA_TOOLS_ROOT"
$missing = @()
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { $missing += 'winget install --id Git.Git --exact' }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath } else { $null }
if (-not $vs) { $missing += 'winget install --id Microsoft.VisualStudio.2022.BuildTools --exact --override "--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"' }
if ($missing) {
    Write-Host 'Install these first (they need administrator approval), then run build.ps1 again:' -ForegroundColor Yellow
    $missing | ForEach-Object { Write-Host "  $_" }
    exit 2
}
$drive = [IO.Path]::GetPathRoot($env:EDA_TOOLS_ROOT)
$freeGb = [math]::Floor((Get-PSDrive -Name $drive.Substring(0, 1)).Free / 1GB)
if (-not (Test-Path (Join-Path $env:EDA_TOOLS_ROOT 'vcpkg')) -and $freeGb -lt 60) { throw "about 60 GB of free space is needed on $drive for the tools (free: $freeGb GB)" }
Write-Host "Git, MSVC ($vs) and $freeGb GB free: ok"

# ---- 2. dependencies (each stage skips what is already there) ----------------------------------------
Step '2/5 Dependencies'
$coreArgs = if ($Cores -gt 0) { @('-Cores', "$Cores") } else { @() }
foreach ($stage in 'toolchain', 'qt', 'duckdb', 'vcpkg', 'qwt', 'python', 'fm', 'label', 'models', 'nsis') {
    Write-Host "-- stage $stage"
    Invoke-Script 'install_dependencies.ps1' (@('-Stage', $stage) + $coreArgs)
}

# ---- 3. configure + build --------------------------------------------------------------------------
Step '3/5 Build'
if (-not (Test-Path (Join-Path $Root 'build/release/CMakeCache.txt'))) {
    . (Join-Path $Scripts 'dev_env.ps1') | Out-Null
    & cmake --preset release
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed (exit code $LASTEXITCODE)" }
}
Invoke-Script 'dev_loop.ps1' (@('-Mode', 'build') + $coreArgs)

# ---- 4. quick tests ---------------------------------------------------------------------------------
if (-not $SkipTests) {
    Step '4/5 Quick tests'
    Invoke-Script 'dev_loop.ps1' (@('-Mode', 'quick') + $coreArgs)
}

# ---- 5. the setup -----------------------------------------------------------------------------------
if (-not $SkipSetup) {
    Step '5/5 Setup'
    $version = (Select-String -Path (Join-Path $Scripts 'package.ps1') -Pattern '\$Version = ''([^'']+)''' | Select-Object -First 1).Matches[0].Groups[1].Value
    Invoke-Script 'package_release.ps1' @('-Version', $version)
}
Write-Host ''
Write-Host "build.ps1 done in $([math]::Round(((Get-Date) - $started).TotalMinutes, 1)) min" -ForegroundColor Green
