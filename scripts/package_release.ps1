# v1.5 L4: the one setup dist/EDAWorkbench-v<version>-setup.exe, with the AI pack inside (never committed).
#   1. package.ps1 -NoSetup: the app folder, its smoke tests and the internal portable zip
#   2. package_aipack.ps1: the AI pack and its smoke test with the app
#   3. the app folder + aipack/ in one folder, made into the setup (make_installer.ps1), signed when the
#      owner's certificate is set (sign_files.ps1)
#   4. the setup under a test name: an upgrade over an older version with a separately unzipped pack (no file
#      of the old pack may stay), a fresh install into a path with a space (timed, on an HDD when this PC has
#      one), the system check (every pack feature available), the smoke test, and an uninstall that leaves
#      nothing; the numbers go to dist/setup-report-v<version>.json
# The local model is not in the setup: the app downloads it (Help > Install Assistant..., hash-checked, resumable).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/package_release.ps1 -Version 1.5.0
param(
    [Parameter(Mandatory)] [string] $Version,   # keep equal to kAppVersion in src/app/main.cpp
    [string] $OldVersion = '1.4.0-rc1',         # the upgrade test: dist/EDAWorkbench-v<old> and its aipack zip
    [string] $OutDir = 'dist'
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
. (Join-Path $PSScriptRoot 'host_profile.ps1')
. (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
$Out = Join-Path $Root $OutDir
$Setup = Join-Path $Out "EDAWorkbench-v$Version-setup.exe"
$Full = Join-Path $Out "EDAWorkbench-v$Version-full"
foreach ($f in $Setup, $Full) { if (Test-Path $f) { throw "$f exists: released files are never overwritten; use a new version" } }
$LogDir = Join-Path $Root 'build\logs'
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'
$Tar = Join-Path $env:SystemRoot 'System32\tar.exe'
$maker = Join-Path $PSScriptRoot 'make_installer.ps1'
New-Item -ItemType Directory -Force $LogDir | Out-Null

function Invoke-Lane([string] $Name, [string] $Exe, [string] $Arguments, [string] $Purpose = 'test', [int] $TimeoutSec = 1200) {
    $log = Join-Path $LogDir "release-$Name-$Stamp.log"
    $lane = Get-Lane $Purpose
    Write-Host (Format-LaneLine $lane)
    $t = [Diagnostics.Stopwatch]::StartNew()
    & $Guard -Log $log -Exe $Exe -Arguments $Arguments -Group $lane.Group -Mask ('0x{0:X}' -f $lane.Mask) -TimeoutSec $TimeoutSec | Out-Null
    $rc = $LASTEXITCODE
    if ($rc -ne 0) { throw "$Name failed with exit code $rc (log: $log)" }
    Write-Host "[release] $Name ok ($([math]::Round($t.Elapsed.TotalSeconds, 1)) s)"
    return $t.Elapsed.TotalSeconds
}
function Invoke-Script([string] $Script, [string] $Arguments) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $Script) @($Arguments -split ' ')
    if ($LASTEXITCODE -ne 0) { throw "$Script failed with exit code $LASTEXITCODE" }
}

# 1-2. The app and the pack, each with its own smoke tests
if (-not (Test-Path (Join-Path $Out "EDAWorkbench-v$Version-win64.zip"))) { Invoke-Script 'package.ps1' "-Version $Version -NoSetup" }
if (-not (Test-Path (Join-Path $Out "EDAWorkbench-v$Version-aipack-win64.zip"))) { Invoke-Script 'package_aipack.ps1' "-AppVersion $Version" }
$Dist = Join-Path $Out "EDAWorkbench-v$Version"
$PackDir = Join-Path $Out "EDAWorkbench-v$Version-aipack\aipack"
if (-not (Test-Path (Join-Path $PackDir 'python\python.exe'))) { throw "$PackDir is missing: run scripts/package_aipack.ps1 -AppVersion $Version" }

# 3. One folder, one setup
Write-Host "[release] $Full = the app + aipack/"
& robocopy $Dist $Full /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "copying the app failed (robocopy $LASTEXITCODE)" }
& robocopy $PackDir (Join-Path $Full 'aipack') /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "copying the pack failed (robocopy $LASTEXITCODE)" }
# README.txt stays as package.ps1 wrote it: it is listed in the app's manifest (MANIFEST.eda)
$vcRedist = Join-Path $env:VCToolsRedistDir 'vc_redist.x64.exe'
if (-not (Test-Path $vcRedist)) { throw "vc_redist.x64.exe not found under $env:VCToolsRedistDir" }
Invoke-Lane 'setup' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$Full`" -Out `"$Setup`" -Version $Version -VcRedist `"$vcRedist`"" 'build' | Out-Null
& (Join-Path $PSScriptRoot 'sign_files.ps1') $Setup

# 4. The same folder as a setup under a test name, so that no check touches a real installation
$testRoot = Join-Path ([IO.Path]::GetTempPath()) "eda-release-$Stamp"
$hdd = Get-PhysicalDisk -ErrorAction SilentlyContinue | Where-Object MediaType -eq 'HDD' | Select-Object -First 1
if ($hdd) {
    $letter = (Get-Partition -DiskNumber $hdd.DeviceId -ErrorAction SilentlyContinue | Where-Object DriveLetter | Select-Object -First 1).DriveLetter
    if ($letter) { $testRoot = "${letter}:\eda-release-$Stamp" }
}
$disk = if ($hdd -and $testRoot -notlike "$([IO.Path]::GetTempPath())*") { 'HDD' } else { 'SSD (no HDD on this PC)' }
$testId = "EDAWorkbench-release-$Stamp"
$testName = "EDA Workbench release $Stamp"
$testSetup = Join-Path $testRoot 'setup-test.exe'
$installed = Join-Path $testRoot 'installed app'
New-Item -ItemType Directory -Force $testRoot | Out-Null
Invoke-Lane 'setup-test-build' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$Full`" -Out `"$testSetup`" -Version $Version -ProductId $testId -Name `"$testName`"" 'build' | Out-Null
$report = [ordered]@{ version = $Version; setup = (Split-Path $Setup -Leaf); setup_mb = [math]::Round((Get-Item $Setup).Length / 1MB, 1)
    setup_sha256 = (Get-FileHash -Algorithm SHA256 $Setup).Hash.ToLower(); installed_mb = [math]::Round((Get-ChildItem -LiteralPath $Full -Recurse -File | Measure-Object Length -Sum).Sum / 1MB, 1)
    disk = $disk; shared_machine = [bool]@(Get-HeavyProcesses).Count }   # a simulation was running during the timings

$savedPath = $env:PATH
$env:QT_QPA_PLATFORM = 'offscreen'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
try {
    # upgrade: the older version under the same test id, with its pack unzipped beside it as its README said
    $oldDist = Join-Path $Out "EDAWorkbench-v$OldVersion"
    $oldPack = Join-Path $Out "EDAWorkbench-v$OldVersion-aipack-win64.zip"
    if ((Test-Path (Join-Path $oldDist 'EDAWorkbench.exe')) -and (Test-Path $oldPack)) {
        $oldSetup = Join-Path $testRoot 'setup-old.exe'
        Invoke-Lane 'setup-old-build' 'powershell' "-NoProfile -ExecutionPolicy Bypass -File `"$maker`" -Source `"$oldDist`" -Out `"$oldSetup`" -Version $OldVersion -ProductId $testId -Name `"$testName`"" 'build' | Out-Null
        Invoke-Lane 'setup-old-install' $oldSetup "/S /D=$installed" 'test' 600 | Out-Null
        Invoke-Lane 'unzip-old-pack' $Tar "-x -f `"$oldPack`" -C `"$installed`"" 'test' 600 | Out-Null
        $oldFiles = @(Get-ChildItem -LiteralPath $installed -Recurse -File | ForEach-Object { $_.FullName.Substring($installed.Length + 1) } |
            Where-Object { -not (Test-Path -LiteralPath (Join-Path $Full $_)) -and $_ -ne "$testId.install" -and $_ -ne 'Uninstall.exe' })
        $report.upgrade_s = [math]::Round((Invoke-Lane 'setup-upgrade' $testSetup "/S /D=$installed" 'test' 1200), 1)
        $marker = (Get-Content -LiteralPath (Join-Path $installed "$testId.install") -Raw).Trim()
        if ($marker -ne $Version) { throw "after the upgrade the installed version is '$marker', not $Version" }
        $stale = @($oldFiles | Where-Object { Test-Path -LiteralPath (Join-Path $installed $_) })
        if ($stale.Count) { throw "the upgrade left $($stale.Count) files of v$OldVersion, e.g. $($stale[0])" }
        $report.upgrade_from = $OldVersion
        $report.upgrade_old_only_files_removed = $oldFiles.Count
        Invoke-Lane 'setup-upgrade-uninstall' "$installed\Uninstall.exe" "/S _?=$installed" 'test' 1200 | Out-Null
        Remove-Item -LiteralPath "$installed\Uninstall.exe" -ErrorAction SilentlyContinue
    } else {
        Write-Host "[release] upgrade test skipped ($oldDist or $oldPack not found)"
    }
    # fresh install, timed; then the installed copy is checked and removed
    $report.install_s = [math]::Round((Invoke-Lane 'setup-install' $testSetup "/S /D=$installed" 'test' 1200), 1)
    try {
        Invoke-Lane 'setup-selfcheck' "$installed\EDAWorkbench.exe" "--workspace `"$testRoot\selfcheck`" --no-assistant --selfcheck --selfcheck-report `"$testRoot\selfcheck.txt`"" 'test' 300 | Out-Null
        $check = Get-Content "$testRoot\selfcheck.txt" -Raw
        foreach ($want in 'Result: OK', 'AI pack: installed', 'available  Group similar texts', 'available  Read PDF files', 'available  Check labels', 'available  Compare models') {
            if (-not $check.Contains($want)) { throw "the system check of the installed copy does not say '$want':`n$check" }
        }
        Invoke-Lane 'setup-smoke' "$installed\EDAWorkbench.exe" "--workspace `"$testRoot\ws`" --resource-profile low-spec --smoke `"$installed\samples\sample_sensors.csv`" --smoke-report `"$testRoot\smoke.json`"" 'test' 600 | Out-Null
        Invoke-Lane 'setup-smoke-texts' "$installed\EDAWorkbench.exe" "--workspace `"$testRoot\ws-texts`" --resource-profile low-spec --no-assistant --smoke-texts `"$installed\samples\sample_tickets.csv`" --smoke-report `"$testRoot\smoke-texts.json`"" 'test' 900 | Out-Null
        foreach ($r in 'smoke', 'smoke-texts') {
            $j = Get-Content "$testRoot\$r.json" -Raw | ConvertFrom-Json
            if (-not $j.passed) { throw "$r of the installed copy failed: $($j.error)" }
        }
        Copy-Item "$testRoot\selfcheck.txt" "$Out\selfcheck-v$Version-setup.txt"
    } finally {
        $report.uninstall_s = [math]::Round((Invoke-Lane 'setup-uninstall' "$installed\Uninstall.exe" "/S _?=$installed" 'test' 1200), 1)
    }
    $left = @(Get-ChildItem -LiteralPath $installed -Recurse -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'Uninstall.exe' })
    if ($left.Count) { throw "the uninstaller left $($left.Count) items, e.g. $($left[0].FullName)" }
    if (Test-Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$testId") { throw 'the uninstaller left its registry entry' }
} finally {
    $env:PATH = $savedPath
    Remove-Item Env:\QT_QPA_PLATFORM -ErrorAction SilentlyContinue
}
$report | ConvertTo-Json | Set-Content -Encoding UTF8 "$Out\setup-report-v$Version.json"
Remove-Item -LiteralPath $testRoot -Recurse -Force -ErrorAction SilentlyContinue   # this run's own test folder
Write-Host "[release] $Setup ($($report.setup_mb) MB, $($report.installed_mb) MB installed, install $($report.install_s) s on $disk, SHA-256 $($report.setup_sha256))"
Write-Host '[release] the portable zip is for internal tests only; the Release carries the setup'
