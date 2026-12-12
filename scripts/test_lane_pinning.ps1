# Verifies that dev_loop.ps1 lanes really pin the work: every cl.exe of a build, and a ctest
# grandchild (ctest -> eda_worker_ui.exe -> python.exe), must report the lane's processor group,
# exactly the lane's affinity mask, and BelowNormal priority.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test_lane_pinning.ps1
#
# Exit 0 = PASS. It touches tests/unit/test_core.cpp (timestamp only) so cl.exe has work to do.
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
. (Join-Path $PSScriptRoot 'host_profile.ps1')
Import-LaneNative
$DevLoop = Join-Path $PSScriptRoot 'dev_loop.ps1'
$LogDir = Join-Path $Root 'build/logs'

function Get-ExpectedLane([string] $Prefix, [datetime] $Since) {
    $log = Get-ChildItem $LogDir -Filter "$Prefix-*.log" | Where-Object { $_.LastWriteTime -ge $Since } |
           Sort-Object LastWriteTime | Select-Object -Last 1
    if (-not $log) { throw "no $Prefix log written since $Since" }
    $m = Select-String -Path $log.FullName -Pattern '\[guard\] lane group (\d+) mask (0x[0-9A-F]+)' | Select-Object -First 1
    if (-not $m) { throw "no lane record in $($log.FullName)" }
    [pscustomobject]@{ Group = $m.Matches[0].Groups[1].Value; Mask = $m.Matches[0].Groups[2].Value; Log = $log.FullName }
}

# Runs dev_loop with $DevArgs in the background and samples processes chosen by $Pick every 100 ms.
function Watch-Run([string[]] $DevArgs, [scriptblock] $Pick) {
    $out = Join-Path $LogDir ("lane-test-{0}.out" -f (Get-Date -Format 'HHmmssfff'))
    $p = Start-Process powershell -ArgumentList (@('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $DevLoop) + $DevArgs) `
         -PassThru -WindowStyle Hidden -RedirectStandardOutput $out -RedirectStandardError "$out.err"
    $null = $p.Handle  # cache the handle, otherwise ExitCode is empty after exit (Start-Process quirk)
    $seen = @{}
    while (-not $p.HasExited) {
        $all = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId, Name)
        foreach ($proc in (& $Pick $all)) {
            $pid0 = [int]$proc.ProcessId
            if (-not $seen.ContainsKey($pid0)) {
                $d = [EdaLane.Probe]::Describe($pid0)
                if ($d) { $seen[$pid0] = "$($proc.Name) pid $pid0 $d" }
            }
        }
        Start-Sleep -Milliseconds 100
    }
    $text = Get-Content $out -ErrorAction SilentlyContinue
    [pscustomobject]@{ Seen = @($seen.Values); Output = $text; ExitCode = $p.ExitCode }
}

function Test-Observed([string] $What, $Run, $Lane) {
    $ok = $true
    if (-not $Run.Seen.Count) { Write-Host "FAIL ${What}: no process observed"; return $false }
    foreach ($s in $Run.Seen) {
        $good = $s -match "groups=$($Lane.Group) mask=$($Lane.Mask) priority=BelowNormal$"
        Write-Host ("{0} {1}" -f $(if ($good) { 'ok  ' } else { 'FAIL' }), $s)
        if (-not $good) { $ok = $false }
    }
    return $ok
}

$pass = $true

# 1. cl.exe during a build
(Get-Item (Join-Path $Root 'tests/unit/test_core.cpp')).LastWriteTime = Get-Date
$t0 = Get-Date
$build = Watch-Run @('-Mode', 'build', '-Target', 'eda_unit_core') { param($all) $all | Where-Object { $_.Name -eq 'cl.exe' } }
$build.Output | Where-Object { $_ -match '^\[(lane|build)\]' } | ForEach-Object { Write-Host $_ }
$lane = Get-ExpectedLane 'build' $t0
Write-Host "expected: group $($lane.Group) mask $($lane.Mask) BelowNormal"
if ($build.ExitCode -ne 0) { Write-Host "FAIL build exit $($build.ExitCode)"; $pass = $false }
if (-not (Test-Observed 'cl.exe' $build $lane)) { $pass = $false }

# 2. ctest grandchild: ctest -> eda_worker_ui.exe -> python.exe (the crashing worker lives ~2 s)
$t1 = Get-Date
$test = Watch-Run @('-Mode', 'test', '-Regex', 'CrashingWorkerIsReported') {
    param($all)
    $ctest = @($all | Where-Object { $_.Name -eq 'ctest.exe' } | ForEach-Object { $_.ProcessId })
    $tests = @($all | Where-Object { $_.Name -eq 'eda_worker_ui.exe' -and $ctest -contains $_.ParentProcessId } | ForEach-Object { $_.ProcessId })
    $all | Where-Object { $_.Name -eq 'python.exe' -and $tests -contains $_.ParentProcessId }
}
$test.Output | Where-Object { $_ -match '^\[(lane|ctest)\]' } | ForEach-Object { Write-Host $_ }
$tlane = Get-ExpectedLane 'ctest' $t1
Write-Host "expected: group $($tlane.Group) mask $($tlane.Mask) BelowNormal"
if ($test.ExitCode -ne 0) { Write-Host "FAIL ctest exit $($test.ExitCode)"; $pass = $false }
if (-not (Test-Observed 'ctest grandchild' $test $tlane)) { $pass = $false }

Write-Host $(if ($pass) { 'PASS: cl.exe and the ctest grandchild ran in their lanes at BelowNormal' } else { 'FAIL' })
exit $(if ($pass) { 0 } else { 1 })
