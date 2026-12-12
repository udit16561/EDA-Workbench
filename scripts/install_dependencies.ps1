# Installs every development dependency of the EDA Workbench, strictly one
# stage at a time, each heavy step under the low-memory guard (run_guarded.ps1).
# Every stage is idempotent: completed work (Qt archives, vcpkg packages, the
# Python venv) is detected and reused, never deleted.
#
#   .\scripts\install_dependencies.ps1                 # all stages
#   .\scripts\install_dependencies.ps1 -Stage python   # one stage: toolchain|qt|duckdb|vcpkg|python|fm
#   .\scripts\install_dependencies.ps1 -Stage fm       # optional Tier 1 model env (uv + Python 3.12), not in 'all'
#   .\scripts\install_dependencies.ps1 -Stage models   # pinned model weights (python_fm_worker/models.lock.json), not in 'all'
#   .\scripts\install_dependencies.ps1 -Stage nsis     # NSIS (portable zip) for the per-user setup (scripts/make_installer.ps1), not in 'all'
#   .\scripts\install_dependencies.ps1 -Stage qwt      # Qwt 6.3.0 DLL for Phase V charts (ADR-013), built from the pinned source zip
#
# System-wide changes are NOT made by this script. If MSVC is missing it prints
# the winget command to run (it needs administrator approval).
param(
    [ValidateSet('all', 'toolchain', 'qt', 'duckdb', 'vcpkg', 'qwt', 'python', 'fm', 'label', 'models', 'llama', 'nsis')] [string] $Stage = 'all',
    [int] $MinFreeMB = 0,   # 0 = guard default max(4 GB, 15% of RAM)
    [int] $Cores = 0        # lane size override (0 = automatic: 8 while a simulation runs, else up to 32)
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$Tools = if ($env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT } else { (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }  # scripts/tools_root.ps1
$LogDir = Join-Path $Tools 'logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'
. (Join-Path $PSScriptRoot 'host_profile.ps1')
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'

# Every heavy step runs in a pinned build lane (same logic as dev_loop.ps1, host_profile.ps1
# Get-Lane): idle cores only, BelowNormal, never refused while a simulation runs (smaller lane).
# vcpkg and CMake parallelism are capped to the lane size.
function Invoke-Guarded([string] $Name, [string] $Exe, [string] $Arguments) {
    $log = Join-Path $LogDir "$Name-$Stamp.log"
    $lane = Get-Lane 'build' -Cores $Cores
    Write-Host (Format-LaneLine $lane)
    $env:VCPKG_MAX_CONCURRENCY = "$($lane.Size)"
    $env:CMAKE_BUILD_PARALLEL_LEVEL = "$($lane.Size)"
    Write-Host "== $Name (log: $log)"
    & $Guard -Log $log -MinFreeMB $MinFreeMB -Exe $Exe -Arguments $Arguments -Group $lane.Group -Mask ('0x{0:X}' -f $lane.Mask) | Out-Null
    $rc = $LASTEXITCODE
    if ($rc -eq 99) { throw "$Name stopped by the memory guard (free RAM below the guard threshold). Caches are intact; re-run this stage when memory is available." }
    if ($rc -ne 0) { throw "$Name failed with exit code $rc. See $log" }
}

function Stage-Toolchain {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath } else { $null }
    if (-not $vs) {
        Write-Host 'MSVC not found. Install (system-wide, needs approval):'
        Write-Host '  winget install --id Microsoft.VisualStudio.2022.BuildTools --exact --override "--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"'
        throw 'toolchain missing'
    }
    Write-Host "MSVC found at $vs"
}

function Get-ToolsPython {
    $venv = Join-Path $Tools 'venv'
    $py = Join-Path $venv 'Scripts\python.exe'
    if (-not (Test-Path $py)) {
        & py -3.13 -m venv $venv
        & $py -m pip install --disable-pip-version-check -q aqtinstall==3.3.0   # provides py7zr for fetch_qt.py
    }
    return $py
}

function Stage-Qt {
    $prefix = Join-Path $Tools 'Qt/6.11.3/msvc2022_64'
    if (Test-Path (Join-Path $prefix 'lib/cmake/Qt6Graphs')) { Write-Host "Qt 6.11.3 already installed at $prefix"; return }
    $py = Get-ToolsPython
    Invoke-Guarded 'qt-fetch' $py "-I scripts/fetch_qt.py --version 6.11.3 --out $Tools/Qt --modules qtgraphs qtquick3d qtshadertools"
}

function Stage-DuckDb {
    Invoke-Guarded 'duckdb-fetch' 'python' '-I scripts/fetch_duckdb.py'
}

function Stage-Vcpkg {
    . (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
    if (-not (Test-Path "$env:VCPKG_ROOT/vcpkg.exe")) {
        git clone https://github.com/microsoft/vcpkg.git $env:VCPKG_ROOT
        git -C $env:VCPKG_ROOT checkout 2026.10.16
        & "$env:VCPKG_ROOT/bootstrap-vcpkg.bat" -disableMetrics
    }
    # Parallelism = lane size (set by Invoke-Guarded); installed packages and the binary cache are reused.
    Invoke-Guarded 'vcpkg-install' "$env:VCPKG_ROOT/vcpkg.exe" `
        "install --triplet x64-windows-static-md-release --host-triplet x64-windows-static-md-release --x-install-root=$env:EDA_TOOLS_ROOT/vcpkg_installed"
}

# Qwt 6.3.0 (Qwt License 1.0 = LGPL-2.1 + exceptions; linked as a DLL, ADR-013). Built with
# cmake/qwt/CMakeLists.txt against the project's Qt, not with the vcpkg port (that port pulls in
# vcpkg's own static qtbase). Pinned source: SourceForge qwt-6.3.0.zip, MD5 published by
# SourceForge, SHA-256 recorded in docs/DEPENDENCIES.md and checked here before extraction.
$QwtVersion = '6.3.0'
$QwtSha256 = '268d8d41974d263014fea13168324452f41e02880db573794f559995a4e11331'
# llama.cpp CPU build for the local assistant (Spike C, docs/AI_FEATURES.md §6.2). Every b-build is
# marked pre-release since the v1.0.0 tag (which has no binaries); pinned to a build two weeks old
# (docs/QUESTIONS.md). SHA-256 from the GitHub release asset digest.
$LlamaBuild = 'b12329'
$LlamaZip = "llama-$LlamaBuild-bin-win-cpu-x64.zip"
$LlamaSha256 = '0867c46f4116084cb6e25c0951c6330a8cd860c54b4fd7da0353649875d59a65'
function Stage-Qwt {
    $prefix = Join-Path $Tools "qwt-$QwtVersion"
    if (Test-Path (Join-Path $prefix 'bin/qwt.dll')) { Write-Host "Qwt $QwtVersion already installed at $prefix"; return }
    . (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
    $dl = Join-Path $Tools "qwt_download_$QwtVersion"
    $zip = Join-Path $dl "qwt-$QwtVersion.zip"
    if (-not (Test-Path $zip)) {
        New-Item -ItemType Directory -Force $dl | Out-Null
        Invoke-WebRequest -UseBasicParsing -Uri "https://downloads.sourceforge.net/project/qwt/qwt/$QwtVersion/qwt-$QwtVersion.zip" -OutFile $zip
    }
    $sha = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
    if ($sha -ne $QwtSha256) { throw "qwt-$QwtVersion.zip SHA-256 mismatch: $sha (expected $QwtSha256)" }
    $src = Join-Path $Tools "qwt-$QwtVersion-src"
    if (-not (Test-Path (Join-Path $src "qwt-$QwtVersion/src/qwt_global.h"))) { Expand-Archive -Path $zip -DestinationPath $src -Force }
    $build = Join-Path $Tools "qwt-$QwtVersion-build"
    $cfg = "-S `"$Root/cmake/qwt`" -B `"$build`" -G Ninja -DCMAKE_BUILD_TYPE=Release " +
           "-DQWT_SOURCE_DIR=`"$src/qwt-$QwtVersion`" -DCMAKE_PREFIX_PATH=`"$env:EDA_QT_ROOT`" -DCMAKE_INSTALL_PREFIX=`"$prefix`""
    Invoke-Guarded 'qwt-configure' 'cmake' $cfg
    Invoke-Guarded 'qwt-build' 'cmake' "--build `"$build`" --parallel $env:CMAKE_BUILD_PARALLEL_LEVEL"
    Invoke-Guarded 'qwt-install' 'cmake' "--install `"$build`""
    Write-Host "Qwt $QwtVersion installed at $prefix. Reconfigure the app build: scripts/dev_loop.ps1 -Mode quick"
}

function Stage-Python {
    $venv = Join-Path $Root 'python_worker/.venv'
    $py = Join-Path $venv 'Scripts/python.exe'
    if (-not (Test-Path $py)) {
        Write-Host "Creating isolated venv $venv (CPython 3.13)"
        & py -3.13 -m venv $venv
    }
    Invoke-Guarded 'pip-tools' $py '-m pip install --disable-pip-version-check -q pip-tools==7.6.2'
    $lock = Join-Path $Root 'python_worker/requirements.lock'
    if (-not (Test-Path $lock)) {
        # --only-binary: resolve to wheels only; a package without a win_amd64/py3 wheel fails
        # here instead of being compiled from source later.
        Invoke-Guarded 'pip-compile' $py "-m piptools compile --quiet --generate-hashes --strip-extras --allow-unsafe --pip-args `"--only-binary=:all:`" -o python_worker/requirements.lock python_worker/requirements.in"
    }
    # Installs exactly the locked set (hash-checked), removing anything not in the lock.
    Invoke-Guarded 'pip-sync' $py '-m piptools sync --pip-args "--disable-pip-version-check --no-cache-dir --only-binary=:all:" python_worker/requirements.lock'
}

# Optional Tier 1 foundation-model env (docs/AI_FEATURES.md §9): portable uv (pinned, SHA-256
# checked) -> uv-managed CPython 3.12 under <tools>/python -> python_fm_worker/.venv synced from the
# hashed lock. No system Python is installed or changed.
$UvVersion = '0.13.7'
$UvSha256 = '0cdc5b38fe5a8168ed6a25814f5ba43c21d313dd3187314fccb37b7cec46e021'
function Stage-Fm {
    $uvDir = Join-Path $Tools 'uv'
    $uv = Join-Path $uvDir 'uv.exe'
    if (-not (Test-Path $uv)) {
        $dl = Join-Path $Tools "uv_download_$UvVersion"
        New-Item -ItemType Directory -Force $dl | Out-Null
        $zip = Join-Path $dl 'uv-x86_64-pc-windows-msvc.zip'
        $url = "https://github.com/astral-sh/uv/releases/download/$UvVersion/uv-x86_64-pc-windows-msvc.zip"
        Write-Host "Downloading uv $UvVersion"
        & "$env:SystemRoot\System32\curl.exe" -sSL --max-time 300 -o $zip $url
        $hash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
        if ($hash -ne $UvSha256) { throw "uv zip SHA-256 mismatch: $hash (expected $UvSha256)" }
        Expand-Archive -Force $zip $uvDir
    }
    $env:UV_PYTHON_INSTALL_DIR = Join-Path $Tools 'python'
    $env:UV_CACHE_DIR = Join-Path $Tools 'uv_cache'
    $env:UV_NO_MODIFY_PATH = '1'
    Invoke-Guarded 'uv-python' $uv 'python install 3.12 --no-bin --no-registry'
    $venv = Join-Path $Root 'python_fm_worker/.venv'
    if (-not (Test-Path (Join-Path $venv 'Scripts/python.exe'))) {
        Invoke-Guarded 'uv-venv' $uv "venv --python 3.12 `"$venv`""
    }
    Invoke-Guarded 'uv-fm-sync' $uv "pip sync --require-hashes --python `"$venv/Scripts/python.exe`" python_fm_worker/requirements.lock"
}

# Label & Improve worker env (Spike D, docs/LABEL_AND_IMPROVE.md §2): uv CPython 3.12 + the hashed lock.
function Stage-Label {
    Stage-Fm  # uv, the uv-managed interpreter and the shared uv cache (torch wheels are shared)
    $uv = Join-Path $Tools 'uv/uv.exe'
    $venv = Join-Path $Root 'python_label_worker/.venv'
    if (-not (Test-Path (Join-Path $venv 'Scripts/python.exe'))) {
        Invoke-Guarded 'uv-label-venv' $uv "venv --python 3.12 `"$venv`""
    }
    Invoke-Guarded 'uv-label-sync' $uv "pip sync --require-hashes --python `"$venv/Scripts/python.exe`" python_label_worker/requirements.lock"
}

# Pinned model weights into <tools>/models, size + SHA-256 checked (scripts/fetch_models.py).
function Stage-Models {
    $py = Join-Path $Root 'python_fm_worker/.venv/Scripts/python.exe'
    if (-not (Test-Path $py)) { throw 'FM env missing: run -Stage fm first' }
    $env:HF_HUB_DISABLE_TELEMETRY = '1'
    $env:HF_HOME = Join-Path $Tools 'models/.hf_home'
    Invoke-Guarded 'fetch-models' $py "-I -X utf8 `"$(Join-Path $Root 'scripts/fetch_models.py')`" --models-dir `"$(Join-Path $Tools 'models')`""
}

# llama.cpp (MIT) Windows CPU binaries into <tools>/llama.cpp-<build>, hash-checked; licence alongside.
function Stage-Llama {
    $prefix = Join-Path $Tools "llama.cpp-$LlamaBuild"
    if (Test-Path (Join-Path $prefix 'llama-server.exe')) { Write-Host "llama.cpp $LlamaBuild already installed at $prefix"; return }
    if (Test-Path (Join-Path $PSScriptRoot 'proxy_env.ps1')) { . (Join-Path $PSScriptRoot 'proxy_env.ps1') | Out-Null }
    $dl = Join-Path $Tools "llama_download_$LlamaBuild"
    $zip = Join-Path $dl $LlamaZip
    New-Item -ItemType Directory -Force $dl | Out-Null
    if (-not (Test-Path $zip)) {
        Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/ggml-org/llama.cpp/releases/download/$LlamaBuild/$LlamaZip" -OutFile $zip
    }
    $sha = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
    if ($sha -ne $LlamaSha256) { throw "$LlamaZip SHA-256 mismatch: $sha (expected $LlamaSha256)" }
    $lic = Join-Path $dl 'LICENSE'
    if (-not (Test-Path $lic)) {
        Invoke-WebRequest -UseBasicParsing -Uri "https://raw.githubusercontent.com/ggml-org/llama.cpp/$LlamaBuild/LICENSE" -OutFile $lic
    }
    Expand-Archive -Path $zip -DestinationPath $prefix -Force
    Copy-Item $lic (Join-Path $prefix 'LICENSE-llama.cpp.txt')
    if (-not (Test-Path (Join-Path $prefix 'llama-server.exe'))) { throw "llama-server.exe not found in $LlamaZip" }
    Write-Host "llama.cpp $LlamaBuild installed at $prefix (SHA-256 $sha)"
}

# NSIS builds the per-user setup (v1.4a). Official portable zip from SourceForge, nothing is installed.
# The pinned SHA-256 is of the zip whose size and MD5 equal the ones in SourceForge's file feed.
$NsisVersion = '3.13'
$NsisSha256 = 'ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8'
function Stage-Nsis {
    $prefix = Join-Path $Tools "nsis-$NsisVersion"
    if (Test-Path (Join-Path $prefix 'makensis.exe')) { Write-Host "NSIS $NsisVersion already installed at $prefix"; return }
    if (Test-Path (Join-Path $PSScriptRoot 'proxy_env.ps1')) { . (Join-Path $PSScriptRoot 'proxy_env.ps1') | Out-Null }
    $dl = Join-Path $Tools "nsis_download_$NsisVersion"
    $zip = Join-Path $dl "nsis-$NsisVersion.zip"
    New-Item -ItemType Directory -Force $dl | Out-Null
    if (-not (Test-Path $zip)) {
        # curl.exe follows SourceForge's mirror redirect (Invoke-WebRequest gets an HTML page from it)
        & "$env:SystemRoot\System32\curl.exe" -sSfL -o $zip "https://downloads.sourceforge.net/project/nsis/NSIS%203/$NsisVersion/nsis-$NsisVersion.zip"
        if ($LASTEXITCODE -ne 0) { throw "download of nsis-$NsisVersion.zip failed (curl exit $LASTEXITCODE)" }
    }
    $sha = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
    if ($sha -ne $NsisSha256) { throw "nsis-$NsisVersion.zip SHA-256 mismatch: $sha (expected $NsisSha256)" }
    $unpack = Join-Path $dl 'unpacked'
    Expand-Archive -Path $zip -DestinationPath $unpack -Force
    Move-Item (Join-Path $unpack "nsis-$NsisVersion") $prefix
    if (-not (Test-Path (Join-Path $prefix 'makensis.exe'))) { throw "makensis.exe not found in nsis-$NsisVersion.zip" }
    Write-Host "NSIS $NsisVersion installed at $prefix"
}

$stages = if ($Stage -eq 'all') { @('toolchain', 'qt', 'duckdb', 'vcpkg', 'python') } else { @($Stage) }
foreach ($s in $stages) {
    switch ($s) {
        'toolchain' { Stage-Toolchain }
        'qt'        { Stage-Qt }
        'duckdb'    { Stage-DuckDb }
        'vcpkg'     { Stage-Vcpkg }
        'qwt'       { Stage-Qwt }
        'python'    { Stage-Python }
        'fm'        { Stage-Fm }
        'label'     { Stage-Label }
        'models'    { Stage-Models }
        'llama'     { Stage-Llama }
        'nsis'      { Stage-Nsis }
    }
    Write-Host "== stage '$s' complete"
}
