# Builds the portable release folder dist/EDAWorkbench-v<version>/ and its zip (never committed):
#   EDAWorkbench.exe + Qt runtime (windeployqt) + qwt.dll + duckdb.dll + MSVC runtime DLLs,
#   licenses/ + NOTICE.txt, a sample project, README.txt (5-minute quick start);
# then runs the release smoke test on the packaged exe (offscreen, clean temp profile: import a CSV,
# open every chart, run the data checks, export the report as HTML and PDF) and, only if it passes, zips the
# folder and builds the per-user setup dist/EDAWorkbench-v<version>-setup.exe (installed, checked and
# uninstalled once under a test name). Needs NSIS: install_dependencies.ps1 -Stage nsis.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/package.ps1 [-Version 0.1]
#
# Every heavy step runs in a lane at BelowNormal with the RAM guard (host_profile.ps1, run_guarded.ps1).
param(
    [string] $Version = '1.5.0-rc2',   # keep equal to kAppVersion in src/app/main.cpp
    [string] $OutDir = 'dist',         # v1.4 S0: releases go to dist/ itself (new names; existing files are never overwritten)
    [string] $Preset = 'release',
    [switch] $NoSetup                  # v1.5 L4: package_release.ps1 makes the one setup, with the AI pack
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
. (Join-Path $PSScriptRoot 'host_profile.ps1')
. (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
$Tools = if ($env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT } else { (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }
$Build = Join-Path $Root "build/$Preset"
$Bin = Join-Path $Build 'bin'
$Out = Join-Path $Root $OutDir
New-Item -ItemType Directory -Force $Out | Out-Null
$Dist = Join-Path $Out "EDAWorkbench-v$Version"
$Zip = Join-Path $Out "EDAWorkbench-v$Version-win64.zip"
$Setup = Join-Path $Out "EDAWorkbench-v$Version-setup.exe"
foreach ($f in $Zip, $Setup) { if (Test-Path $f) { throw "$f exists: released files are never overwritten; use a new version" } }
if (-not (Test-Path "$Tools/nsis-3.13/makensis.exe")) { throw 'NSIS is missing: run scripts/install_dependencies.ps1 -Stage nsis' }
$LogDir = Join-Path $Root 'build/logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'

function Invoke-Lane([string] $Name, [string] $Exe, [string] $Arguments, [string] $Purpose = 'build', [int] $TimeoutSec = 1200) {
    $log = Join-Path $LogDir "package-$Name-$Stamp.log"
    $lane = Get-Lane $Purpose
    Write-Host (Format-LaneLine $lane)
    # A time limit on every step: a missing DLL shows a modal Windows dialog and would wait forever.
    & $Guard -Log $log -Exe $Exe -Arguments $Arguments -Group $lane.Group -Mask ('0x{0:X}' -f $lane.Mask) -TimeoutSec $TimeoutSec | Out-Null
    $rc = $LASTEXITCODE
    if ($rc -eq 98) { throw "$Name timed out after $TimeoutSec s (log: $log)" }
    if ($rc -ne 0) { throw "$Name failed with exit code $rc (log: $log)" }
    Write-Host "[package] $Name ok (log: $log)"
}

# 1. Build the app (incremental) in a lane
Invoke-Lane 'build' 'cmake' "--build `"$Build`" --target eda_workbench eda_bench --parallel $env:CMAKE_BUILD_PARALLEL_LEVEL"

# 2. Fresh release folder (only our own output folder under dist/)
if (Test-Path $Dist) { Remove-Item -Recurse -Force $Dist }
New-Item -ItemType Directory -Force $Dist, "$Dist/licenses", "$Dist/samples" | Out-Null
Copy-Item "$Bin/EDAWorkbench.exe", "$Bin/duckdb.dll", "$Bin/qwt.dll" $Dist

# 3. Qt runtime for the exe and for qwt.dll (PrintSupport, Concurrent, Svg), no translations
$deploy = Join-Path $env:EDA_QT_ROOT 'bin/windeployqt.exe'
Invoke-Lane 'windeployqt' $deploy "--release --no-translations --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw --no-compiler-runtime --verbose 0 `"$Dist/EDAWorkbench.exe`" `"$Dist/qwt.dll`""

# windeployqt follows the exe's imports, not qwt.dll's: add what Qwt needs, and the offscreen
# platform plugin (headless runs, the smoke test below).
foreach ($dll in 'Qt6PrintSupport.dll', 'Qt6Concurrent.dll', 'Qt6Svg.dll') { Copy-Item (Join-Path $env:EDA_QT_ROOT "bin/$dll") $Dist -Force }
New-Item -ItemType Directory -Force "$Dist/platforms" | Out-Null
Copy-Item (Join-Path $env:EDA_QT_ROOT 'plugins/platforms/qoffscreen.dll') "$Dist/platforms/" -Force
# v1.3 K1 (ADR-017): cloud AI uses TLS through Windows Schannel only; no OpenSSL backend is shipped.
New-Item -ItemType Directory -Force "$Dist/tls" | Out-Null
Copy-Item (Join-Path $env:EDA_QT_ROOT 'plugins/tls/qschannelbackend.dll') "$Dist/tls/" -Force
Remove-Item "$Dist/tls/qopensslbackend.dll", "$Dist/tls/qcertonlybackend.dll" -ErrorAction SilentlyContinue
if (Get-ChildItem $Dist -Recurse -File | Where-Object { $_.Name -match '^(libssl|libcrypto|qopensslbackend)' }) { throw 'OpenSSL must not be in the package (TLS is Schannel)' }
# 4. MSVC runtime DLLs (Microsoft Visual C++ redistributable files; redistribution permitted)
$crt = Get-ChildItem -Directory (Join-Path $env:VCToolsRedistDir 'x64') -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
if (-not $crt) { throw "MSVC redistributable CRT folder not found under $env:VCToolsRedistDir" }
Copy-Item (Join-Path $crt.FullName '*.dll') $Dist
foreach ($dll in Get-ChildItem $crt.FullName -Filter '*.dll') {   # unmodified release files only (docs/DEPENDENCIES.md)
    $copy = Join-Path $Dist $dll.Name
    if ((Get-FileHash $copy).Hash -ne (Get-FileHash $dll.FullName).Hash) { throw "$($dll.Name) differs from its source" }
    $sig = Get-AuthenticodeSignature $copy
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') { throw "$($dll.Name): no valid Microsoft signature ($($sig.Status))" }
}
if ($crt.FullName -match 'debug_nonredist') { throw "debug runtime files must not be distributed: $($crt.FullName)" }

if (Test-Path "$Dist/EDAWorkbench.dev.txt") { throw 'EDAWorkbench.dev.txt (development paths) must not be in the package' }
# Owner decision 2026-12-03 (ADR-016): no Direct3D/DXC compilers and no software OpenGL. The app paints with
# Qt's raster engine (Widgets + Qwt), so it needs none of them; this fails if windeployqt brings one back.
$graphics = 'dxil.dll', 'dxcompiler.dll', 'd3dcompiler_47.dll', 'opengl32sw.dll'
$found = @(Get-ChildItem $Dist -Recurse -File | Where-Object { $graphics -contains $_.Name.ToLower() })
if ($found.Count) { throw "graphics DLLs must not be in the package: $($found.Name -join ', ')" }
# every DLL that EDAWorkbench.exe and qwt.dll import must be in the folder or be a Windows DLL
$dumpbin = Join-Path (Split-Path (Get-Command cl.exe).Source) 'dumpbin.exe'
foreach ($binFile in "$Dist/EDAWorkbench.exe", "$Dist/qwt.dll") {  # not $bin: PowerShell names ignore case ($Bin)
    $imports = & $dumpbin /nologo /dependents $binFile | Where-Object { $_ -match '^\s+(\S+\.dll)\s*$' } | ForEach-Object { $Matches[1] }
    foreach ($imp in $imports) {
        $isSystem = $imp -match '^(api-ms-win|KERNEL32|USER32|GDI32|SHELL32|ADVAPI32|OLE32|OLEAUT32|WS2_32|ole32|dwmapi|uxtheme|imm32|winmm|version|netapi32|userenv|shlwapi|comdlg32|winspool|mpr|bcrypt|crypt32|d3d|dxgi|dwrite|authz|setupapi|ntdll|winhttp|dbghelp|wintrust)'
        if (-not $isSystem -and -not (Test-Path (Join-Path $Dist $imp))) { throw "$((Split-Path $binFile -Leaf)) imports $imp, which is not in the release folder" }
    }
}

# 5. Licences and NOTICE
Copy-Item "$Root/LICENSE" "$Dist/licenses/EDAWorkbench-MIT.txt"
$depRecord = @("$Root/docs/DEPENDENCIES.md", "$Root/licenses/DEPENDENCIES.md") | Where-Object { Test-Path $_ } | Select-Object -First 1  # licenses/: the clean code repository
Copy-Item $depRecord "$Dist/licenses/DEPENDENCIES.md"
Copy-Item "$Tools/qwt-6.3.0/share/qwt/LICENSE-Qwt-1.0.txt" "$Dist/licenses/Qwt-License-1.0.txt"
Copy-Item "$Tools/duckdb-LICENSE-1.5.6.txt" "$Dist/licenses/DuckDB-MIT.txt"
Copy-Item "$Tools/licenses/LGPL-3.0-only.txt" "$Dist/licenses/LGPL-3.0-only.txt"
Copy-Item "$Tools/licenses/GPL-3.0-only.txt" "$Dist/licenses/GPL-3.0-only.txt"
Copy-Item "$Tools/licenses/LGPL-2.1-only.txt" "$Dist/licenses/LGPL-2.1-only.txt"
@"
Qt $((Split-Path -Leaf (Split-Path -Parent $env:EDA_QT_ROOT))) is used unmodified under the GNU LGPL v3 and linked dynamically (the Qt6*.dll files and plugins).
You may replace these DLLs with your own build of the same Qt version.
The complete corresponding source code of this Qt version is available at https://download.qt.io/archive/qt/
(single/qt-everywhere-src-<version>.tar.xz). On request, the distributor of this package provides the same
source code on a medium customarily used for software interchange, for at least three years from this release.
"@ | Set-Content -Encoding UTF8 "$Dist/licenses/QT-SOURCE-OFFER.txt"
Copy-Item "$Root/third_party/miniz-3.1.2/LICENSE" "$Dist/licenses/miniz-MIT.txt"
Copy-Item "$Root/src/ui/icons/LICENSE-lucide.txt" "$Dist/licenses/Lucide-ISC.txt"
Copy-Item "$Root/third_party/fonts/Inter/LICENSE.txt" "$Dist/licenses/Inter-OFL-1.1.txt"
Copy-Item "$Root/third_party/fonts/JetBrainsMono/OFL.txt" "$Dist/licenses/JetBrainsMono-OFL-1.1.txt"
Copy-Item "$Root/third_party/fonts/SpaceGrotesk/OFL.txt" "$Dist/licenses/SpaceGrotesk-OFL-1.1.txt"
Copy-Item "$Root/third_party/fonts/SourceSans3/OFL.txt" "$Dist/licenses/SourceSans3-OFL-1.1.txt"
Copy-Item "$Root/third_party/fonts/Roboto/LICENSE.txt" "$Dist/licenses/Roboto-Apache-2.0.txt"
Copy-Item "$Tools/nsis-3.13/COPYING" "$Dist/licenses/NSIS-COPYING.txt"
$vcpkgShare = Join-Path $Tools 'vcpkg_installed/x64-windows-static-md-release/share'
New-Item -ItemType Directory -Force "$Dist/licenses/static-libraries" | Out-Null
foreach ($pkg in Get-ChildItem -Directory $vcpkgShare) {   # Arrow and its static dependencies, Eigen, Boost, ...
    $c = Join-Path $pkg.FullName 'copyright'
    if (Test-Path $c) { Copy-Item $c "$Dist/licenses/static-libraries/$($pkg.Name).txt" }
}
@"
EDA & ML Intelligence Workbench $Version - third-party notice

The application is MIT-licensed (licenses/EDAWorkbench-MIT.txt). It ships these components:

* Qt 6.11.3 (Core, Gui, Widgets, Svg, PrintSupport, Concurrent and plugins), (c) The Qt Company,
  used unmodified under the GNU LGPL v3 (licenses/LGPL-3.0-only.txt, licenses/GPL-3.0-only.txt).
  Qt is dynamically linked: the Qt DLLs next to EDAWorkbench.exe can be replaced by compatible
  builds. Qt source code: https://download.qt.io/official_releases/qt/6.11/6.11.3/
  Offer of the Qt source: licenses/QT-SOURCE-OFFER.txt. Qt's bundled FreeType and grayraster are used
  under the FreeType License (FTL), chosen over GPL-2.0; other dual licences: the permissive option
  (licence audit, owner policy 2026-12-03).
* Qwt 6.3.0, (c) Uwe Rathmann and Josef Wilgen, Qwt License 1.0 (LGPL 2.1 with exceptions;
  licenses/Qwt-License-1.0.txt, licenses/LGPL-2.1-only.txt), unmodified, dynamically linked
  (qwt.dll). Source: https://sourceforge.net/projects/qwt/files/qwt/6.3.0/
* DuckDB 1.5.6, (c) Stichting DuckDB Foundation, MIT (licenses/DuckDB-MIT.txt).
* Apache Arrow C++ and its static dependencies, Eigen (MPL-2.0, unmodified), Boost (BSL-1.0) and
  other statically linked libraries: licence texts in licenses/static-libraries/.
* SQLite 3.53.4, public domain (licenses/static-libraries/sqlite3.txt).
* miniz 3.1.2, MIT (licenses/miniz-MIT.txt).
* Lucide icons 1.71.0, ISC (licenses/Lucide-ISC.txt).
* Fonts Inter 4.1, JetBrains Mono 2.304, Space Grotesk 2.0.0, Source Sans 3 3.052R: SIL Open Font
  License 1.1, bundled unmodified (licenses/*-OFL-1.1.txt). 'Source' is a Reserved Font Name of Adobe.
* Font Roboto 2.138, (c) Google, Apache License 2.0, bundled unmodified (licenses/Roboto-Apache-2.0.txt).
* Microsoft Visual C++ runtime DLLs (Visual C++ redistributable files).
* The setup program is made with NSIS 3.13, (c) NSIS contributors, zlib/libpng licence (zlib
  compression only; licenses/NSIS-COPYING.txt).

The full dependency matrix with versions and checksums is in licenses/DEPENDENCIES.md.
licenses/SBOM.cdx.json (CycloneDX 1.6) lists every component and program file of this folder.
Nothing GPL-only, non-commercial or research-only is part of this release.
"@ | Set-Content -Encoding UTF8 "$Dist/NOTICE.txt"

# 6. The three sample datasets as CSV, and a sample project with the time series
$env:QT_QPA_PLATFORM = 'offscreen'
try {
    Invoke-Lane 'samples' "$Dist/EDAWorkbench.exe" "--write-samples `"$Dist/samples`"" 'build' 120
    Invoke-Lane 'sample-project' "$Dist/EDAWorkbench.exe" "--make-sample-project `"$Dist/samples/Sample project.edaproj`" --sample-csv `"$Dist/samples/sample_sensors.csv`"" 'build' 120
} finally {
    Remove-Item Env:\QT_QPA_PLATFORM
}

# 7. README with the 5-minute quick start
@"
EDA & ML Intelligence Workbench $Version (Windows 64-bit)
====================================================================

Explore, check and analyse tables, time series and texts on your own PC. Everything runs locally;
source files are never modified. Runs on 4 cores / 8 GB RAM without a GPU.

Start: either run the setup (EDAWorkbench-...-setup.exe: installs for you only, with a Start menu
entry) or unzip the zip anywhere and double-click EDAWorkbench.exe. No administrator rights.
If Windows SmartScreen warns about an unknown publisher: More info -> Run anyway (not signed yet).
Remove an installed copy in Windows Settings -> Apps -> Installed apps. Your projects, your own
files, and the settings, logs and downloaded AI Assistant in %LOCALAPPDATA%\EDA Workbench stay.

Five-minute quick start
-----------------------
1. Start page -> "Open project" -> choose the folder "samples\Sample project.edaproj".
   It loads the machine sensor sample by itself. "Try sample dataset" offers three: customers (a
   table), machine sensors (time series) and support tickets (texts). The folder "samples" has
   them as CSV files too. All are generated, with known problems for the checks to find.
2. Overview (left rail): one tile per dataset - rows, columns, filled share, time span, completeness.
3. Quality (left rail): the data checks have already run. Each card shows the evidence (how many
   rows, which period). "Show rows" filters the grid; "Flag rows" / "Set to empty" creates a new
   dataset version (the original stays); "Dismiss" hides the card.
4. Explore (left rail): pick a suggested chart or use the buttons and "More charts". In a time
   series: wheel to zoom, drag to pan, Shift+drag to select a period. "+ Histogram": drag across bars to select a range. "+ Scatter / density": click a bin
   to select its rows. "+ Correlation": click a cell to open that pair's scatter. The Chart panel on
   the right shows the selection ("Show rows in Data") and exports the chart (image, data).
5. Your own data: Start page -> "Import data" (CSV, TSV, Excel .xlsx, Parquet, JSON, SQLite and
   DuckDB files, Word documents; PDF with the AI pack), or drop files on the window. For tables,
   "Copy into project" is fast to explore; "Read original file (no copy)" saves disk space.
   The import wizard detects delimiter, header, encoding, decimal/thousands separators and date
   formats, and offers "Fill down" for report columns written only on their first row.
   "Folder as one dataset" turns a folder of files with the same columns into one dataset.
6. Stats (left rail): pick a column and what to compare it with; the advisor recommends a test. The
   result card shows the numbers, one plain sentence, warnings and next steps. Describe gives a table.
7. File -> Export report (needs an open project): one offline HTML file and a PDF in the project's
   "reports" folder, with the data summary, steps, suggestions, results and the current chart.
8. Optional: Help -> Install AI Assistant downloads a local AI model (about 2.5 GB, needs the
   internet once) that explains cards and results. Needs 8 GB RAM; nothing is sent anywhere.
9. File -> Project settings: time zone (turns on the daylight-saving check) and column roles.

Data -> Group similar texts needs the AI pack. The setup installs it; with the internal zip, unzip the AI pack zip into this folder.

The search field at the top (Ctrl+K) finds every command by name. Settings -> Appearance changes
colours, font, font size and spacing.
The bar at the bottom left opens Steps, Problems, Jobs and Log.

Smaller PCs: start with  EDAWorkbench.exe --resource-profile low-spec  to use the 4-core / 8 GB
settings. Logs: %LOCALAPPDATA%\EDA Workbench\EDA Workbench\workspace\logs.

Licences: NOTICE.txt and licenses\.
"@ | Set-Content -Encoding UTF8 "$Dist/README.txt"

# The SBOM (v1.4c): it stops on a program file that belongs to no listed component
$python = Join-Path $Tools 'python/cpython-3.12.16-windows-x86_64-none/python.exe'
$vcRuntime = Split-Path -Leaf ($env:VCToolsRedistDir.TrimEnd(''))
Invoke-Lane 'sbom' $python ("-I -X utf8 `"$PSScriptRoot/make_sbom.py`" app --folder `"$Dist`" --version $Version --qt `"$env:EDA_QT_ROOT`" " +
    "--vcpkg `"$Tools/vcpkg_installed/x64-windows-static-md-release`" --manifest `"$Root/vcpkg.json`" --vc-runtime $vcRuntime " +
    "--out `"$Dist/licenses/SBOM.cdx.json`"") 'build' 300
Copy-Item "$Dist/licenses/SBOM.cdx.json" "$Out/sbom-v$Version.cdx.json"
# Licence policy (owner 2026-12-03): every component of the SBOM, the shipped Qt modules and their
# qt_attribution.json; fails on anything the policy does not allow
Invoke-Lane 'licence-audit' $python ("-I -X utf8 `"$PSScriptRoot/licence_audit.py`" --folder `"$Dist`" --qt `"$env:EDA_QT_ROOT`" " +
    "--report `"$Out/licence-audit-v$Version.txt`"") 'build' 300

# No paths of this PC in the text files (docs/TEST_PLAN.md S12). The exe has its own test (app_has_no_dev_paths).
foreach ($file in Get-ChildItem $Dist -Recurse -File | Where-Object { $_.Extension -in '.py', '.md', '.txt', '.json', '.lock', '.edaproj', '.csv' }) {
    if ($file.Length -gt 20MB) { continue }
    $text = [IO.File]::ReadAllText($file.FullName).Replace('\\', '/').Replace('\', '/')
    foreach ($bad in $Root, $Tools, $env:USERPROFILE) {
        if ($text.IndexOf($bad.Replace('\', '/'), [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$($file.FullName) contains the path $bad of this PC" }
    }
}

# Optional code signing of our exe (next track N6): only with EDA_SIGN_CERT_THUMBPRINT, else one "[sign] skipped" line.
# Before the smoke tests, so they run the signed file.
& (Join-Path $PSScriptRoot 'sign_files.ps1') "$Dist/EDAWorkbench.exe"
& (Join-Path $PSScriptRoot 'sign_manifest.ps1') $Dist  # v1.5 Z8b: after the exe is signed, so its hash is the final one

# 8. Smoke test of the packaged exe: offscreen, clean temporary profile, and a PATH with only the
# Windows folders, so a DLL that is missing from the release cannot be found in Qt's or vcpkg's
# folders of this development PC (the clean-machine test in Windows Sandbox: scripts/clean_machine_test.ps1)
$smokeRoot = Join-Path ([IO.Path]::GetTempPath()) "eda-smoke-$Stamp"
$samples = 'sample_customers', 'sample_sensors', 'sample_tickets'
# the same setup under a test name, so that the installed-copy check below never touches a real installation
$testId = "EDAWorkbench-smoke-$Stamp"
$testSetup = Join-Path $smokeRoot 'setup-test.exe'
$installed = Join-Path $smokeRoot 'installed app'
New-Item -ItemType Directory -Force $smokeRoot | Out-Null
$maker = Join-Path $PSScriptRoot 'make_installer.ps1'
$vcRedist = Join-Path $env:VCToolsRedistDir 'vc_redist.x64.exe'   # offered by the setup with consent (#50)
if (-not (Test-Path $vcRedist)) { throw "vc_redist.x64.exe not found under $env:VCToolsRedistDir" }
Invoke-Lane 'setup-test-build' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$Dist`" -Out `"$testSetup`" -Version $Version -ProductId $testId -Name `"EDA Workbench smoke $Stamp`" -VcRedist `"$vcRedist`""
$savedPath = $env:PATH
$savedPlugins = $env:QT_PLUGIN_PATH
$env:QT_QPA_PLATFORM = 'offscreen'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
Remove-Item Env:\QT_PLUGIN_PATH -ErrorAction SilentlyContinue
try {
    # once without the faster code of Qt and Arrow (docs/CPU_PORTABILITY.md)
    $env:QT_NO_CPU_FEATURE = 'avx f16c fma bmi bmi2 avx2 avx512f avx512cd avx512dq avx512bw avx512vl vaes'
    $env:ARROW_USER_SIMD_LEVEL = 'NONE'
    Invoke-Lane 'smoke-plain-cpu' "$Dist/EDAWorkbench.exe" "--workspace `"$smokeRoot/plain-cpu`" --resource-profile low-spec --smoke `"$Dist/samples/sample_customers.csv`" --smoke-report `"$LogDir/package-smoke-plain-cpu-$Stamp.json`"" 'test' 300
    Remove-Item Env:\QT_NO_CPU_FEATURE, Env:\ARROW_USER_SIMD_LEVEL
    Invoke-Lane 'selfcheck' "$Dist/EDAWorkbench.exe" "--workspace `"$smokeRoot/selfcheck`" --selfcheck --selfcheck-report `"$LogDir/package-selfcheck-$Stamp.txt`"" 'test' 120
    foreach ($s in $samples) {
        Invoke-Lane "smoke-$s" "$Dist/EDAWorkbench.exe" "--workspace `"$smokeRoot/$s`" --resource-profile low-spec --smoke `"$Dist/samples/$s.csv`" --smoke-report `"$LogDir/package-smoke-$s-$Stamp.json`"" 'test' 300
    }
    # once on screen (the Windows platform plugin instead of offscreen): every chart painted in a real window
    Remove-Item Env:\QT_QPA_PLATFORM
    try {
        Invoke-Lane 'smoke-onscreen' "$Dist/EDAWorkbench.exe" "--workspace `"$smokeRoot/onscreen`" --resource-profile low-spec --smoke `"$Dist/samples/sample_sensors.csv`" --smoke-report `"$LogDir/package-smoke-onscreen-$Stamp.json`"" 'test' 600
    } finally { $env:QT_QPA_PLATFORM = 'offscreen' }
    # upgrade over an older version (v1.4 S0): the rc8 files under the same test id first, then this setup over them;
    # the marker must name this version and no file that only rc8 had may stay
    $oldDist = Join-Path $Root 'dist/EDAWorkbench-v1.0-rc8'
    if (Test-Path (Join-Path $oldDist 'EDAWorkbench.exe')) {
        $oldSetup = Join-Path $smokeRoot 'setup-old.exe'
        Invoke-Lane 'setup-old-build' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$oldDist`" -Out `"$oldSetup`" -Version 1.0-rc8 -ProductId $testId -Name `"EDA Workbench smoke $Stamp`""
        Invoke-Lane 'setup-old-install' $oldSetup "/S /D=$installed" 'test' 300
        $oldOnly = @(Get-ChildItem -LiteralPath $oldDist -Recurse -File | ForEach-Object { $_.FullName.Substring($oldDist.Length + 1) } |
            Where-Object { -not (Test-Path -LiteralPath (Join-Path $Dist $_)) })
        Invoke-Lane 'setup-upgrade' $testSetup "/S /D=$installed" 'test' 300
        $marker = (Get-Content -LiteralPath (Join-Path $installed "$testId.install") -Raw).Trim()
        if ($marker -ne $Version) { throw "after the upgrade the installed version is '$marker', not $Version" }
        $stale = @($oldOnly | Where-Object { Test-Path -LiteralPath (Join-Path $installed $_) })
        if ($stale.Count) { throw "the upgrade left $($stale.Count) files of rc8, e.g. $($stale[0])" }
        Write-Host "[package] setup: upgrade over rc8 passed ($($oldOnly.Count) rc8-only files removed, version $marker)"
    } else {
        Write-Host '[package] setup: upgrade test skipped (dist/EDAWorkbench-v1.0-rc8 not found)'
    }
    # install (silent, into a path with a space), check and run the installed copy, uninstall
    if (-not (Test-Path (Join-Path $installed "$testId.install"))) { Invoke-Lane 'setup-install' $testSetup "/S /D=$installed" 'test' 300 }
    try {
        Invoke-Lane 'setup-selfcheck' "$installed\EDAWorkbench.exe" "--workspace `"$smokeRoot/installed-selfcheck`" --selfcheck --selfcheck-report `"$smokeRoot/installed-selfcheck.txt`"" 'test' 120
        Invoke-Lane 'setup-smoke' "$installed\EDAWorkbench.exe" "--workspace `"$smokeRoot/installed-ws`" --resource-profile low-spec --smoke `"$installed\samples\sample_sensors.csv`" --smoke-report `"$LogDir/package-smoke-installed-$Stamp.json`"" 'test' 300
    } finally {
        Invoke-Lane 'setup-uninstall' "$installed\Uninstall.exe" "/S _?=$installed" 'test' 300
    }
    $left = @(Get-ChildItem -LiteralPath $installed -Recurse -Force | Where-Object { $_.Name -ne 'Uninstall.exe' })
    if ($left.Count) { throw "the uninstaller left $($left.Count) items, e.g. $($left[0].FullName)" }
    if (Test-Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$testId") { throw 'the uninstaller left its registry entry' }
    Write-Host '[package] setup: installed, self-check and smoke test of the installed copy passed, uninstalled without leftovers'
} finally {
    $env:PATH = $savedPath
    if ($savedPlugins) { $env:QT_PLUGIN_PATH = $savedPlugins }
    Remove-Item Env:\QT_QPA_PLATFORM
    Remove-Item Env:\QT_NO_CPU_FEATURE, Env:\ARROW_USER_SIMD_LEVEL -ErrorAction SilentlyContinue
}
Copy-Item "$LogDir/package-selfcheck-$Stamp.txt" "$Out/selfcheck-v$Version.txt"
$all = [ordered]@{}
foreach ($s in @('plain-cpu', 'onscreen') + $samples + @('installed')) {
    $report = "$LogDir/package-smoke-$s-$Stamp.json"
    $r = Get-Content $report -Raw | ConvertFrom-Json
    if (-not $r.passed) { throw "smoke test failed for ${s}: $($r.error) (report: $report)" }
    Write-Host "[package] smoke passed: ${s}: $($r.rows) rows, $(@($r.charts.PSObject.Properties).Count) charts, suggestions: $($r.suggestions), report: HTML $($r.report.html_bytes) bytes, PDF $($r.report.pdf_bytes) bytes"
    $all[$s] = $r
}
$all | ConvertTo-Json -Depth 6 | Set-Content -Encoding UTF8 "$Out/smoke-report-v$Version.json"

# 9. Zip (never committed: dist/ is ignored)
if (Test-Path $Zip) { Remove-Item -Force $Zip }
Compress-Archive -Path $Dist -DestinationPath $Zip -CompressionLevel Optimal
$size = [math]::Round((Get-Item $Zip).Length / 1MB, 1)
$sha = (Get-FileHash -Algorithm SHA256 $Zip).Hash.ToLower()
Write-Host "[package] $Zip ($size MB, SHA-256 $sha)"

# 10. The per-user setup of the same folder (v1.4a)
if ($NoSetup) { Write-Host '[package] setup skipped (-NoSetup): scripts/package_release.ps1 makes it with the AI pack'; return }
if (Test-Path $Setup) { Remove-Item -Force $Setup }
Invoke-Lane 'setup' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$Dist`" -Out `"$Setup`" -Version $Version -VcRedist `"$vcRedist`""
& (Join-Path $PSScriptRoot 'sign_files.ps1') $Setup
$setupSize = [math]::Round((Get-Item $Setup).Length / 1MB, 1)
Write-Host "[package] $Setup ($setupSize MB, SHA-256 $((Get-FileHash -Algorithm SHA256 $Setup).Hash.ToLower()))"
