# One entry point for every build/test command; safe to use on a PC that is busy with other
# heavy work (for example simulations). It:
#   * loads the MSVC + vcpkg + Qt environment (dev_env.ps1) and, when present, a network proxy (proxy_env.ps1),
#   * runs each step in a LANE (host_profile.ps1 Get-Lane): an aligned block of idle cores (< 10%
#     load over 5 s) in the processor group with the most idle cores, pinned before the process
#     starts (Job Object group affinity) at BelowNormal, inherited by every child (cmake, ninja, cl,
#     ctest, tests, python, eda_bench), under the free-RAM guard max(4 GB, 15% RAM),
#   * lane sizes: build 8 cores (ninja -j 8) while a simulation runs (a process from
#     %USERPROFILE%\.eda\heavy_processes.txt, or total CPU > 70%), else up to 32; ctest -j 4 / -j 8
#     (lane = 2 cores per parallel test); bench 4 cores. -Cores N overrides. No idle block of that
#     size: halve down to 2; below 2: wait and retry every 60 s for up to 30 min. It never refuses,
#   * prints one [lane] line per step, e.g. "[lane] node 0, group 0, cores 32-39 (8), BelowNormal, ...",
#   * writes the full output to build/logs/<mode>-<timestamp>.log,
#   * prints only a compact summary (result line + the first errors / failed tests).
#
# Usage (from bash or PowerShell):
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/dev_loop.ps1 -Mode build -Target eda_unit_core
#   ... -Mode test -Label unit            # ctest label: unit | integration | ui | worker | deps | perf
#   ... -Mode test -Regex DuckDb          # ctest -R
#   ... -Mode quick                       # build all, then ctest (unit + integration + ui)
#   ... -Mode full                        # quick + worker pytest + quick perf suite (100K rows)
#   ... -Mode bench                       # quick perf suite only (100K rows)
#   ... -Mode bench5m                     # full suite at 5M rows + GUI lag during a 5M import (low-spec, bench lane)
#   ... -Mode bench5m -Only audit_full    # one scenario at 5M rows
#   ... -Mode worker                      # python_worker pytest (worker venv)
#   ... -Mode asan                        # AddressSanitizer: core, import, project, recipe, report, assistant + malformed files
#   ... -Mode accept8gb                   # the acceptance test with all its processes inside one 8 GB job
#   ... -Mode configure                   # re-run CMake configure on the EXISTING build dir
#   ... -Mode quick -Detach               # run in the background; poll with -Mode status
#   ... -Mode status                      # state + summary of the last detached run
param(
    [ValidateSet('configure', 'build', 'test', 'quick', 'full', 'bench', 'bench5m', 'benchcharts', 'worker', 'fmworker', 'labelworker', 'asan', 'accept8gb', 'spike', 'benchfeatures', 'scale', 'status')] [string] $Mode = 'quick',
    [string] $Target = '',
    [string] $Label = '',
    [string] $Regex = '',
    [ValidateSet('release', 'relwithdebinfo', 'asan')] [string] $Preset = 'release',
    [int] $Cores = 0,       # lane size override (0 = automatic, see header)
    [int] $MinFreeMB = 0,   # 0 = max(4096, 15% of RAM)
    [int] $MaxLines = 40,
    [ValidateSet('fm', 'label', 'decider')] [string] $PyEnv = 'fm',   # -Mode spike: python_fm_worker / python_label_worker env, or the dev-only decider spike env (tools/spike_envs)
    [string] $Script = '',                                   # -Mode spike: script under scripts/spikes
    [ValidateSet('low-spec', 'host')] [string] $ResourceProfile = 'low-spec',  # -Mode spike
    [string] $ScriptArgs = '',                               # -Mode spike: extra arguments; -Mode benchfeatures: extra bench arguments
    [string] $Only = '',                                     # -Mode bench5m: one scenario id (skips the UI and chart parts)
    [string] $Sizes = '10000000,50000000,100000000,500000000,1000000000',  # -Mode scale: rows per size
    [string] $TextSizes = '100000,500000,1000000',           # -Mode scale: texts for text grouping
    [string] $ScaleDir = '',                                 # -Mode scale: data and work folder outside the repo
    [string] $ScaleSeed = '',                                # -Mode scale: an earlier results folder; its largest size seeds the time cap
    [switch] $Detach
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$LogDir = Join-Path $Root 'build/logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$StateFile = Join-Path $LogDir 'detached.json'
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'
. (Join-Path $PSScriptRoot 'host_profile.ps1')

function Show-Summary([string] $Log, [string] $Kind, [int] $Rc) {
    if (-not (Test-Path $Log)) { Write-Host "no log at $Log"; return }
    $lines = Get-Content $Log
    switch ($Kind) {
        'build' {
            $hits = $lines | Select-String -Pattern 'error C\d+|error LNK\d+|fatal error|^FAILED:|CMake Error|ninja: build stopped' |
                    Select-Object -First $MaxLines
            if ($hits) { $hits | ForEach-Object { Write-Host $_.Line } }
            $warn = ($lines | Select-String -Pattern 'warning C\d+').Count
            Write-Host "[build] exit $Rc, $warn compiler warning line(s)"
        }
        'ctest' {
            $res = $lines | Select-String -Pattern 'tests passed|tests failed out of|No tests were found' | Select-Object -Last 1
            if ($res -and $res.Line -match 'No tests were found') { Write-Host '[ctest] no test matched the label/regex: treated as a failure' }
            $failedBlock = $false
            foreach ($l in $lines) {
                if ($l -match 'The following tests FAILED') { $failedBlock = $true; Write-Host $l; continue }
                if ($failedBlock -and $l -match '^\s+\d+ - ') { Write-Host $l }
            }
            $gtest = $lines | Select-String -Pattern '^\[  FAILED  \].*\(' | Select-Object -First 15
            if ($gtest) { $gtest | ForEach-Object { Write-Host $_.Line } }
            if ($res) { Write-Host "[ctest] $($res.Line.Trim())" } else { Write-Host "[ctest] exit $Rc (no summary line; see log)" }
        }
        'pytest' {
            $lines | Select-String -Pattern '^(FAILED|ERROR) ' | Select-Object -First 20 | ForEach-Object { Write-Host $_.Line }
            $res = $lines | Select-String -Pattern '\d+ (passed|failed)' | Select-Object -Last 1
            if ($res) { Write-Host "[pytest] $($res.Line.Trim())" } else { Write-Host "[pytest] exit $Rc" }
        }
        'bench' {
            $lines | Select-String -Pattern 'OVER BUDGET|ERROR|inconsisten|^\[assistant-speed\]|^\[feature-bench\]|^\[charts\]|Gate' | Select-Object -First 20 | ForEach-Object { Write-Host $_.Line }
            Write-Host "[bench] exit $Rc"
        }
        'spike' {
            # Spike scripts print their own one-line results as "[spike] ..."; tracebacks are shown too.
            $lines | Select-String -Pattern '^\[spike\]|^Traceback|Error:' | Select-Object -Last $MaxLines | ForEach-Object { Write-Host $_.Line }
            Write-Host "[spike] exit $Rc"
        }
    }
    if ($Rc -eq 99) { Write-Host '[guard] stopped: free RAM stayed below the threshold. Close other apps and re-run.' }
    Write-Host "[log] $Log"
}

function Invoke-Step([string] $Name, [string] $Kind, [string] $Exe, [string] $Arguments, $Lane) {
    $log = Join-Path $LogDir ("{0}-{1}.log" -f $Name, (Get-Date -Format 'yyyyMMdd-HHmmss'))
    Format-LaneLine $Lane | Add-Content $log
    & $Guard -Log $log -MinFreeMB $MinFreeMB -Exe $Exe -Arguments $Arguments -Group $Lane.Group -Mask ('0x{0:X}' -f $Lane.Mask) | Out-Null
    $rc = $LASTEXITCODE
    Show-Summary $log $Kind $rc
    return $rc
}

# ---- status of a detached run ---------------------------------------------------
if ($Mode -eq 'status') {
    if (-not (Test-Path $StateFile)) { Write-Host 'No detached run recorded.'; exit 0 }
    $s = Get-Content -Raw $StateFile | ConvertFrom-Json
    $p = Get-Process -Id $s.pid -ErrorAction SilentlyContinue
    if ($p) {
        Write-Host "RUNNING  mode=$($s.mode) since $($s.started)  pid=$($s.pid)"
        if (Test-Path $s.log) { Get-Content $s.log -Tail 5 | ForEach-Object { Write-Host "  $_" } }
        exit 0
    }
    Write-Host "FINISHED mode=$($s.mode) started $($s.started)"
    if (Test-Path $s.log) { Get-Content $s.log | Select-String -Pattern '^\[(lane|build|ctest|pytest|bench|guard|log|done)\]|FAILED|error C|error LNK' |
        Select-Object -Last $MaxLines | ForEach-Object { Write-Host $_.Line } }
    exit 0
}

# ---- priority and memory floor -------------------------------------------------------
# Lower this process first: it only measures and waits; the real work runs in pinned lanes.
$self = Get-Process -Id $PID
if ($self.PriorityClass -ne [System.Diagnostics.ProcessPriorityClass]::Idle) {
    $self.PriorityClass = [System.Diagnostics.ProcessPriorityClass]::BelowNormal
}
$hostInfo = Get-HostProfile
$minFreeUserSet = $PSBoundParameters.ContainsKey('MinFreeMB') -and $MinFreeMB -gt 0
if (-not $minFreeUserSet) { $MinFreeMB = Get-DefaultMinFreeMB $hostInfo.TotalMB }

# ---- detach: re-launch this script in the background, summary goes to one log ----
if ($Detach) {
    $outer = Join-Path $LogDir ("detached-{0}-{1}.log" -f $Mode, (Get-Date -Format 'yyyyMMdd-HHmmss'))
    # The detached copy chooses its lanes itself; only explicit user values are passed on.
    $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Mode $Mode -Preset $Preset"
    if ($Cores -gt 0)    { $argList += " -Cores $Cores" }
    if ($minFreeUserSet) { $argList += " -MinFreeMB $MinFreeMB" }
    if ($Target) { $argList += " -Target $Target" }
    if ($Label)  { $argList += " -Label $Label" }
    if ($Regex)  { $argList += " -Regex `"$Regex`"" }
    if ($Only)   { $argList += " -Only `"$Only`"" }
    if ($Script) { $argList += " -Script `"$Script`" -ResourceProfile $ResourceProfile -PyEnv $PyEnv" }
    if ($ScriptArgs) { $argList += " -ScriptArgs `"$ScriptArgs`"" }
    if ($Mode -eq 'scale') {
        $argList += " -Sizes `"$Sizes`" -TextSizes `"$TextSizes`""
        if ($ScaleDir) { $argList += " -ScaleDir `"$ScaleDir`"" }
        if ($ScaleSeed) { $argList += " -ScaleSeed `"$ScaleSeed`"" }
    }
    $p = Start-Process powershell -ArgumentList $argList -WindowStyle Hidden -PassThru `
         -RedirectStandardOutput $outer -RedirectStandardError "$outer.stderr"
    @{ pid = $p.Id; mode = $Mode; started = (Get-Date -Format s); log = $outer } | ConvertTo-Json | Set-Content $StateFile
    Write-Host "Detached: pid $($p.Id). Poll with: scripts/dev_loop.ps1 -Mode status"
    exit 0
}

# ---- environment -------------------------------------------------------------------
if (Test-Path (Join-Path $PSScriptRoot 'proxy_env.ps1')) { . (Join-Path $PSScriptRoot 'proxy_env.ps1') }
if ($Mode -ne 'worker') { . (Join-Path $PSScriptRoot 'dev_env.ps1') }
$BuildDir = Join-Path $Root "build/$Preset"
$started = Get-Date
$rc = 0

function Need-BuildDir {
    if (-not (Test-Path (Join-Path $BuildDir 'CMakeCache.txt'))) {
        Write-Host "No configured build directory at $BuildDir."
        Write-Host "Configure it once first:  . .\scripts\dev_env.ps1; cmake --preset $Preset"
        exit 3
    }
}

# Picks the lane for one step and prints the [lane] line. vcpkg (run by cmake configure) and
# CMake's own parallel builds are capped to the lane size.
function New-Lane([string] $Purpose) {
    $l = Get-Lane $Purpose -Cores $Cores
    Write-Host (Format-LaneLine $l)
    $env:VCPKG_MAX_CONCURRENCY = "$($l.Size)"
    $env:CMAKE_BUILD_PARALLEL_LEVEL = "$($l.Size)"
    return $l
}

function Run-Build([string] $T) {
    Need-BuildDir
    $lane = New-Lane 'build'
    # Each cl.exe needs up to ~2 GB: never more jobs than free RAM / 2 GB.
    $byRam = [math]::Max(1, [math]::Floor((Get-HostProfile).FreeMB / 2048))
    $jobs = [int][math]::Min($lane.Size, $byRam)
    $a = "--build --preset $Preset -j $jobs"
    if ($T) { $a += " --target $T" }
    return Invoke-Step 'build' 'build' 'cmake' $a $lane
}

function Run-CTest([string] $L, [string] $R, [string] $TestPreset = $Preset) {
    Need-BuildDir
    $lane = New-Lane 'test'
    # Timing-sensitive suites (GUI lag percentiles, cancel latency) are RUN_SERIAL in CMake, so
    # parallel jobs never overlap them.
    $a = "--preset $TestPreset --output-on-failure --no-tests=error -j $($lane.TestJobs)"
    if ($L) { $a += " -L $L" }
    if ($R) { $a += " -R `"$R`"" }
    return Invoke-Step 'ctest' 'ctest' 'ctest' $a $lane
}

function Run-Worker {
    $py = Join-Path $Root 'python_worker/.venv/Scripts/python.exe'
    if (-not (Test-Path $py)) { Write-Host "Worker venv missing ($py). Ask the user to run: scripts/install_dependencies.ps1 -Stage python"; return 3 }
    $lane = New-Lane 'test'
    Push-Location (Join-Path $Root 'python_worker')
    try { return Invoke-Step 'pytest' 'pytest' $py '-I -m pytest -q -rs' $lane } finally { Pop-Location }
}

function Run-FmWorker {
    $py = Join-Path $Root 'python_fm_worker/.venv/Scripts/python.exe'
    if (-not (Test-Path $py)) { Write-Host "FM venv missing ($py). Ask the user to run: scripts/install_dependencies.ps1 -Stage fm"; return 3 }
    $lane = New-Lane 'test'
    Push-Location (Join-Path $Root 'python_fm_worker')
    try { return Invoke-Step 'pytest-fm' 'pytest' $py '-I -m pytest -q -rs' $lane } finally { Pop-Location }
}

function Run-LabelWorker {
    $py = Join-Path $Root 'python_label_worker/.venv/Scripts/python.exe'
    if (-not (Test-Path $py)) { Write-Host "Label venv missing ($py). Run: scripts/install_dependencies.ps1 -Stage label"; return 3 }
    $lane = New-Lane 'test'
    Push-Location (Join-Path $Root 'python_label_worker')
    try { return Invoke-Step 'pytest-label' 'pytest' $py '-I -m pytest -q -rs' $lane } finally { Pop-Location }
}

# One spike script in the FM env, pinned to the 4-core bench lane (low-spec) or a build-size lane
# (host, informational). The script applies the profile's thread and memory caps itself.
function Run-Spike {
    $py = Join-Path $Root "python_$($PyEnv)_worker/.venv/Scripts/python.exe"
    if ($PyEnv -eq 'decider') { $py = Join-Path $env:EDA_TOOLS_ROOT 'spike_envs/decider/Scripts/python.exe' }
    if (-not (Test-Path $py)) { Write-Host "venv missing ($py). Run: scripts/install_dependencies.ps1 -Stage $PyEnv"; return 3 }
    if (-not $Script) { Write-Host 'Mode spike needs -Script <file under scripts/spikes>'; return 2 }
    $path = Join-Path $Root "scripts/spikes/$Script"
    if (-not (Test-Path $path)) { Write-Host "No spike script $path"; return 2 }
    $lane = if ($ResourceProfile -eq 'low-spec') { New-Lane 'bench' } else { New-Lane 'build' }
    $env:HF_HUB_OFFLINE = '1'
    $env:TRANSFORMERS_OFFLINE = '1'
    $env:CUDA_VISIBLE_DEVICES = ''
    $env:EDA_LANE_SIZE = "$($lane.Size)"
    $env:EDA_SHARED_MACHINE = if ($lane.Busy -or @(Get-HeavyProcesses).Count) { '1' } else { '0' }
    $a = "-I -X utf8 `"$path`" --profile $ResourceProfile $ScriptArgs"
    return Invoke-Step "spike-$([IO.Path]::GetFileNameWithoutExtension($Script))-$ResourceProfile" 'spike' $py $a $lane
}

# Inserts a "machine" object (shared-machine flag, heavy processes, lane, per-core load before and
# after) at the top of results.json and as a section of report.md. Text insertion on purpose:
# results.json may contain bare '-' for NaN, which JSON parsers reject.
function Add-MachineRecord([string] $OutDir, $Lane, $After, [bool] $Shared) {
    $heavyAll = @(@($Lane.Heavy) + @(Get-HeavyProcesses) | Where-Object { $_ } | Sort-Object -Unique)
    $machine = [ordered]@{
        shared_machine       = $Shared
        heavy_processes      = $heavyAll
        lane                 = [ordered]@{ node = $Lane.Node; group = $Lane.Group; cores = @($Lane.Globals)
                                           mask = ('0x{0:X}' -f $Lane.Mask); size = $Lane.Size
                                           requested = $Lane.Requested; reason = $Lane.Reason }
        load_source          = $Lane.Source
        total_load_before    = $Lane.TotalLoad
        per_core_load_before = @($Lane.Loads)
        total_load_after     = $After.Total
        per_core_load_after  = @($After.Cpus | Sort-Object Global | ForEach-Object { [math]::Round($_.Load, 1) })
    }
    $json = $machine | ConvertTo-Json -Depth 4 -Compress
    $rf = Join-Path $OutDir 'results.json'
    if (Test-Path $rf) {
        $text = Get-Content -Raw $rf
        $k = $text.IndexOf('{')
        $utf8 = New-Object System.Text.UTF8Encoding($false)
        [IO.File]::WriteAllText($rf, $text.Substring(0, $k + 1) + "`n  `"machine`": $json," + $text.Substring($k + 1), $utf8)
    }
    $md = Join-Path $OutDir 'report.md'
    if (Test-Path $md) {
        $heavyText = if ($heavyAll.Count) { $heavyAll -join ', ' } else { 'none' }
        $sharedText = if ($Shared) { 'yes' } else { 'no' }
        $section = @(
            '', '## Machine during this run', '', '| | |', '|---|---|',
            "| Shared machine | **$sharedText** |",
            "| Heavy processes | $heavyText |",
            "| Lane | NUMA node $($Lane.Node), processor group $($Lane.Group), cores $(Format-CpuRanges $Lane.Globals) ($($Lane.Size)), BelowNormal; reason: $($Lane.Reason) |",
            "| Total CPU load before / after | $($Lane.TotalLoad)% / $($After.Total)% (5 s each; $($Lane.Source)) |")
        Add-Content -Encoding UTF8 $md $section
    }
}

# 100K quick suite pinned to the 4-core bench lane with --profile low-spec (gated by
# budgets_quick.json when present). On a quiet machine a second, informational pass runs with the
# host profile in a build-size lane. Benchmarks never refuse; a shared run is recorded as such.
function Run-Bench {
    $bench = Join-Path $BuildDir 'bin/eda_bench.exe'
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $budgets = Join-Path $Root 'tests/performance/budgets_quick.json'
    $lane = New-Lane 'bench'
    $out = Join-Path $Root ("benchmarks/results/quick-{0}-low-spec" -f $stamp)
    $a = "--suite quick --rows 100000 --reps 3 --profile low-spec --data-dir `"$BuildDir/bench-data`" --out `"$out`""
    if (Test-Path $budgets) { $a += " --budgets `"$budgets`"" } else { Write-Host '[bench] no budgets_quick.json yet: measuring only (create it with scripts/make_budgets.py)' }
    $r = Invoke-Step 'bench-low-spec' 'bench' $bench $a $lane
    $after = Measure-CoreLoad 5
    $shared = [bool]($lane.Busy -or @(Get-HeavyProcesses).Count -or $after.Total -gt 70)
    Add-MachineRecord $out $lane $after $shared
    Write-Host "[bench] low-spec report: $out\report.md (shared machine: $shared)"
    # AI Assistant speed (test week T1.2): llama-bench as the app runs llama-server, 4 threads; a drop of
    # more than 30% against tests/performance/assistant_speed.json fails the bench.
    $py = Join-Path $Root 'python_fm_worker/.venv/Scripts/python.exe'
    if (Test-Path $py) {
        $env:EDA_SHARED_MACHINE = if ($shared) { '1' } else { '0' }
        $ra = "-I -X utf8 `"$(Join-Path $Root 'scripts/assistant_speed_guard.py')`" --out `"$out\assistant_speed.json`""
        $rs = Invoke-Step 'bench-assistant-speed' 'bench' $py $ra (New-Lane 'bench')
        if ($r -eq 0) { $r = $rs }
    }
    if (-not $shared) {
        $hl = New-Lane 'build'
        $hout = Join-Path $Root ("benchmarks/results/quick-{0}-host" -f $stamp)
        $ha = "--suite quick --rows 100000 --reps 3 --profile host --threads $($hl.Size) --data-dir `"$BuildDir/bench-data`" --out `"$hout`""
        $rh = Invoke-Step 'bench-host' 'bench' $bench $ha $hl
        Add-MachineRecord $hout $hl (Measure-CoreLoad 5) $false
        Write-Host "[bench] host report (informational): $hout\report.md"
        if ($rh -ne 0 -and $r -eq 0) { $r = $rh }
    }
    # Test week T2: every feature at 5M rows against tests/performance/budgets_features.json (about 35 min).
    $rf = Run-BenchFeatures
    if ($rf -ne 0 -and $r -eq 0) { $r = $rf }
    return $r
}

# Test week T2: the latency of every feature (eda_feature_bench) at 5M rows, low-spec profile, 4-core bench
# lane, gated by tests/performance/budgets_features.json when present (make_budgets.py), then the chart
# interactions (eda_chart_bench: zoom, pan, brush) on the 5M benchmark Parquet. -Only REGEX selects features.
function Run-BenchFeatures {
    $exe = Join-Path $BuildDir 'bin/eda_feature_bench.exe'
    if (-not (Test-Path $exe)) { Write-Host "missing ${exe}: build the target eda_feature_bench first"; return 2 }
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $out = Join-Path $Root ("benchmarks/results/features-{0}-low-spec" -f $stamp)
    $budgets = Join-Path $Root 'tests/performance/budgets_features.json'
    $lane = New-Lane 'bench'
    $env:EDA_SHARED_MACHINE = if ($lane.Busy -or @(Get-HeavyProcesses).Count) { '1' } else { '0' }
    $a = "--rows 5000000 --reps 5 --out `"$out`" --data-dir `"$BuildDir/feature-data`" --app `"$(Join-Path $BuildDir 'bin/EDAWorkbench.exe')`""
    if ($Only) { $a += " --only `"$Only`"" }
    if ($ScriptArgs) { $a += " $ScriptArgs" }   # v1.5 Z1: e.g. -ScriptArgs "--rows 10000000 --memory-limit 300MiB --once"
    if (Test-Path $budgets) { $a += " --budgets `"$budgets`"" } else { Write-Host '[bench] no budgets_features.json yet: measuring only (create it with scripts/make_budgets.py)' }
    $r = Invoke-Step 'bench-features' 'bench' $exe $a $lane
    $after = Measure-CoreLoad 5
    $shared = [bool]($lane.Busy -or @(Get-HeavyProcesses).Count -or $after.Total -gt 70)
    Add-MachineRecord $out $lane $after $shared
    Write-Host "[bench] features report: $out\report.md (shared machine: $shared)"
    $charts = Join-Path $BuildDir 'bin/eda_chart_bench.exe'
    $scada = "$BuildDir/bench-data/rows_5000000/bench_5000000_scada.parquet"
    if (-not $Only -and (Test-Path $charts)) {
        if (-not (Test-Path $scada)) {  # eda_bench writes its 5M files on first use
            $g = "--suite full --rows 5000000 --reps 1 --profile low-spec --only `"^load_parquet_to_table$`" --data-dir `"$BuildDir/bench-data`" --out `"$out/gen`""
            $null = Invoke-Step 'bench-features-data' 'bench' (Join-Path $BuildDir 'bin/eda_bench.exe') $g (New-Lane 'bench')
        }
        $rc2 = Invoke-Step 'bench-features-charts' 'bench' $charts "--parquet `"$scada`" --out `"$out/charts.md`" --samples 30" (New-Lane 'bench')
        if ($r -eq 0) { $r = $rc2 }
    }
    return $r
}

# v1.4 S5: scale runs. Machine sensors at each size (files outside the repo, deleted after the size), both
# profiles (low-spec in the 4-core bench lane, workstation in a 32-core lane), one run per feature; a size
# is skipped when its estimated disk need exceeds 40 % of the free space. Text grouping at each text size on the
# workstation profile (the worker with 32 threads).
function Run-Scale {
    $exe = Join-Path $BuildDir 'bin/eda_feature_bench.exe'
    if (-not (Test-Path $exe)) { Write-Host "missing ${exe}: build the target eda_feature_bench first"; return 2 }
    $base = if ($ScaleDir) { $ScaleDir } else { Join-Path (Split-Path -Parent $env:EDA_TOOLS_ROOT) 'scale-run' }
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $results = Join-Path $Root ("benchmarks/results/scale-{0}" -f $stamp)
    New-Item -ItemType Directory -Force $results | Out-Null
    $features = '^(import_parquet|column_profile|suggestions|chart_open_histogram|chart_open_bars|chart_open_time_series|timeseries_zoom|dashboard_open|audit_full|compare_drift|discover_kmeans)$'
    $bytesPerRow = 60.0  # first guess; then measured from the last Parquet file
    $rc = 0
    # an operation whose time, scaled linearly from the last size, would pass $capMin minutes is not run at the
    # next size; sizes.txt says so (the measured time and the projection)
    $capMin = 90
    $last = @{ 'low-spec' = @{}; 'workstation' = @{} }
    $lastRows = @{ 'low-spec' = 0; 'workstation' = 0 }
    if ($ScaleSeed) {
        foreach ($d in Get-ChildItem $ScaleSeed -Directory | Where-Object { $_.Name -match '^(\d+)-(low-spec|workstation)$' }) {
            $n0 = [uint64]($d.Name -split '-', 2)[0]; $p0 = ($d.Name -split '-', 2)[1]
            if ($n0 -le $lastRows[$p0] -or -not (Test-Path "$($d.FullName)/results.json")) { continue }
            $j = (Get-Content -Raw "$($d.FullName)/results.json") -replace ':\s*-(?=\s*[,}])', ': null' | ConvertFrom-Json
            $last[$p0] = @{}
            foreach ($r in $j.results) { $last[$p0][$r.id] = if ($r.status -eq 'ok') { [double]$r.cold_ms } else { -1.0 } }
            $lastRows[$p0] = $n0
        }
    }
    foreach ($n in ($Sizes -split ',' | Where-Object { $_ } | ForEach-Object { [uint64]$_ })) {
        $drive = (Get-Item (Split-Path -Qualifier $base)).PSDrive
        $free = [double](Get-PSDrive $drive.Name).Free
        $need = $n * $bytesPerRow * 6  # the Parquet file, the imported copy, a derived copy and spill
        $line = "[scale] $n rows: need ~{0:N0} GB, free {1:N0} GB (limit 40 % = {2:N0} GB)" -f ($need / 1GB), ($free / 1GB), (0.4 * $free / 1GB)
        Write-Host $line; Add-Content (Join-Path $results 'sizes.txt') $line
        if ($need -gt 0.4 * $free) { Add-Content (Join-Path $results 'sizes.txt') "[scale] $n rows: skipped (disk)"; continue }
        $data = Join-Path $base "data-$n"
        foreach ($p in 'low-spec', 'workstation') {
            $lane = if ($p -eq 'workstation') { $l = Get-Lane 'bench' -Cores 32; Write-Host (Format-LaneLine $l); $l } else { New-Lane 'bench' }
            $out = Join-Path $base "out-$n-$p"
            $ids = @($features.Trim('^', '$', '(', ')') -split '\|')
            $run = @($ids | Where-Object {
                $ms = $last[$p][$_]
                if ($null -eq $ms -or $lastRows[$p] -eq 0) { return $true }
                if ($ms -lt 0) {  # it failed at the last size: not tried at a larger one
                    Add-Content (Join-Path $results 'sizes.txt') "[scale] $n rows ${p}: $_ not run, it failed at $($lastRows[$p]) rows"
                    return $false
                }
                $proj = $ms * $n / $lastRows[$p] / 60000
                if ($proj -le $capMin) { return $true }
                Add-Content (Join-Path $results 'sizes.txt') ("[scale] $n rows ${p}: $_ not run, {0:N0} s at {1} rows projects to {2:N0} min (cap $capMin min)" -f ($ms / 1000), $lastRows[$p], $proj)
                return $false
            })
            if (-not $run) { continue }
            $a = "--rows $n --once --profile $p --only `"^($($run -join '|'))$`" --out `"$out`" --data-dir `"$data`""
            $r = Invoke-Step "scale-$n-$p" 'bench' $exe $a $lane
            if ($r -ne 0) { $rc = $r }
            $after = Measure-CoreLoad 5
            $shared = [bool]($lane.Busy -or @(Get-HeavyProcesses).Count -or $after.Total -gt 70)
            $dest = Join-Path $results "$n-$p"
            New-Item -ItemType Directory -Force $dest | Out-Null
            foreach ($f in 'results.json', 'report.md') { if (Test-Path "$out/$f") { Copy-Item "$out/$f" $dest } }
            if (Test-Path "$out/results.json") {
                $j = (Get-Content -Raw "$out/results.json") -replace ':\s*-(?=\s*[,}])', ': null' | ConvertFrom-Json
                foreach ($r in $j.results) { if ($r.status -eq 'ok') { $last[$p][$r.id] = [double]$r.cold_ms } else { $last[$p][$r.id] = -1.0 } }
                $lastRows[$p] = $n
            }
            Add-MachineRecord $dest $lane $after $shared
            Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
        }
        $pq = Get-ChildItem $data -Filter '*.parquet' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($pq) { $bytesPerRow = [math]::Max(10.0, $pq.Length / $n); Add-Content (Join-Path $results 'sizes.txt') ("[scale] $n rows: parquet {0:N1} GB" -f ($pq.Length / 1GB)) }
        Remove-Item -Recurse -Force $data -ErrorAction SilentlyContinue
    }
    foreach ($t in ($TextSizes -split ',' | Where-Object { $_ } | ForEach-Object { [uint64]$_ })) {
        $out = Join-Path $base "out-text-$t"
        $a = "--rows 1000000 --once --profile workstation --text-rows $t --only `"^text_grouping$`" --out `"$out`" --data-dir `"$base/data-text`""
        $lane = Get-Lane 'bench' -Cores 32; Write-Host (Format-LaneLine $lane)
        $r = Invoke-Step "scale-text-$t" 'bench' $exe $a $lane
        if ($r -ne 0) { $rc = $r }
        $dest = Join-Path $results "text-$t"
        New-Item -ItemType Directory -Force $dest | Out-Null
        foreach ($f in 'results.json', 'report.md') { if (Test-Path "$out/$f") { Copy-Item "$out/$f" $dest } }
        Add-MachineRecord $dest $lane (Measure-CoreLoad 5) ([bool]($lane.Busy -or @(Get-HeavyProcesses).Count))
        Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
    }
    Remove-Item -Recurse -Force (Join-Path $base 'data-text') -ErrorAction SilentlyContinue
    Write-Host "[scale] results: $results"
    return $rc
}

# Phase gates at 5M rows. Full suite at 5M with the
# low-spec profile in the 4-core bench lane, then the GUI-lag benchmark during a 5M CSV import.
# A run while a simulation is active is recorded as shared_machine (never refused).
function Run-Bench5M {
    $bench = Join-Path $BuildDir 'bin/eda_bench.exe'
    $ui = Join-Path $BuildDir 'bin/eda_ui_bench.exe'
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $lane = New-Lane 'bench'
    $data = "$BuildDir/bench-data"
    $out = Join-Path $Root ("benchmarks/results/full5m-{0}-low-spec" -f $stamp)
    $a = "--suite full --rows 5000000 --reps 3 --profile low-spec --data-dir `"$data`" --out `"$out`""
    if ($Only) { $a += " --only $Only" }
    $r = Invoke-Step 'bench5m-low-spec' 'bench' $bench $a $lane
    if ($r -eq 0 -and -not $Only) {
        $f = "$data/rows_5000000/bench_5000000"
        $ua = "--csv `"${f}_scada.csv`" --parquet `"${f}_scada.parquet`" --out `"$out/ui.md`""
        $r = Invoke-Step 'bench5m-ui' 'bench' $ui $ua (New-Lane 'bench')
    }
    $charts = Join-Path $BuildDir 'bin/eda_chart_bench.exe'
    if ((Test-Path $charts) -and -not $Only) {  # Phase V gate: chart interaction p95 < 100 ms
        $ca = "--parquet `"$data/rows_5000000/bench_5000000_scada.parquet`" --out `"$out/charts.md`" --samples 30"
        $rc2 = Invoke-Step 'bench5m-charts' 'bench' $charts $ca (New-Lane 'bench')
        if ($r -eq 0) { $r = $rc2 }
    }
    $after = Measure-CoreLoad 5
    $shared = [bool]($lane.Busy -or @(Get-HeavyProcesses).Count -or $after.Total -gt 70)
    Add-MachineRecord $out $lane $after $shared
    Write-Host "[bench] 5M report: $out\report.md and $out\ui.md (shared_machine: $shared)"
    return $r
}

switch ($Mode) {
    'configure' { Need-BuildDir; $rc = Invoke-Step 'configure' 'build' 'cmake' "--preset $Preset" (New-Lane 'build') }
    'build'     { $rc = Run-Build $Target }
    'test'      { $rc = Run-CTest $Label $Regex }
    'worker'    { $rc = Run-Worker }
    'fmworker'  { $rc = Run-FmWorker }
    'labelworker' { $rc = Run-LabelWorker }
    'spike'     { $rc = Run-Spike }
    'benchfeatures' { $rc = Run-BenchFeatures }
    'scale' { $rc = Run-Scale }
    'accept8gb' {
        Need-BuildDir
        $py = Join-Path $Root 'python_worker/.venv/Scripts/python.exe'
        $a = "-I -X utf8 `"$Root/tests/support/run_limited.py`" --limit-gb 8 --path `"$env:EDA_QT_ROOT/bin`" -- `"$BuildDir/bin/eda_acceptance.exe`""
        $log = Join-Path $LogDir ("accept8gb-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
        $env:QT_QPA_PLATFORM = 'offscreen'
        $lane = New-Lane 'bench'   # 4 cores, like the smallest supported PC
        & $Guard -Log $log -MinFreeMB $MinFreeMB -Exe $py -Arguments $a -Group $lane.Group -Mask ('0x{0:X}' -f $lane.Mask) | Out-Null
        $rc = $LASTEXITCODE
        Get-Content $log | Select-String -Pattern '^\[  (PASSED|FAILED|SKIPPED) |^\[ +(OK|FAILED|SKIPPED) +\] \w+\.|^\[limit\]' | ForEach-Object { Write-Host $_.Line }
        Write-Host "[log] $log"
    }
    'asan'      {
        # An own build folder with the targets that read files from outside; no app and no GUI tests.
        $Preset = 'asan'
        $BuildDir = Join-Path $Root 'build/asan'
        if (-not (Test-Path (Join-Path $BuildDir 'CMakeCache.txt'))) { $rc = Invoke-Step 'configure' 'build' 'cmake' '--preset asan' (New-Lane 'build') }
        if ($rc -eq 0) { $rc = Run-Build 'eda_unit_core eda_unit_data eda_unit_project eda_unit_stats eda_unit_workers eda_unit_assistant eda_import_one' }
        # ASan's own report; no abort() dialog, and allocation failures return null as without it
        $env:ASAN_OPTIONS = 'allocator_may_return_null=1:detect_stack_use_after_return=0'
        if ($rc -eq 0) { $rc = Run-CTest '' '' 'asan' }
    }
    'quick'     {
        $rc = Run-Build ''
        if ($rc -eq 0) { $rc = Run-CTest '' '' $(if ($Preset -eq 'release') { 'release-quick' } else { $Preset }) }  # without the acceptance test (real datasets, minutes) and the malformed files (a minute): -Mode full.
        # A preset, not -LE: ctest only skips a test that matches the preset's AND the command line's exclusion.
    }
    'full'      {
        $rc = Run-Build ''
        if ($rc -eq 0) { $rc = Run-CTest '' '' }
        if ($rc -eq 0) { $rc = Run-Worker }
        if ($rc -eq 0) { $rc = Run-Bench }
        if ($rc -eq 0) { & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'secret_scan.ps1'); $rc = $LASTEXITCODE }  # v1.5 Z8b
        if ($rc -eq 0 -and (Test-Path (Join-Path $PSScriptRoot 'claims_check.ps1'))) { & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'claims_check.ps1'); $rc = $LASTEXITCODE }  # v1.5 Z8 (not in the public tree)
    }
    'bench'     { Need-BuildDir; $rc = Run-Bench }
    'bench5m'   { Need-BuildDir; $rc = Run-Bench5M }
    'benchcharts' {  # Phase V gate only (needs the 5M fixture from -Mode bench5m)
        Need-BuildDir
        $out = Join-Path $Root ('benchmarks/results/charts5m-{0}-low-spec' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
        New-Item -ItemType Directory -Force $out | Out-Null
        $ca = "--parquet `"$BuildDir/bench-data/rows_5000000/bench_5000000_scada.parquet`" --out `"$out/charts.md`" --samples 30"
        $lane = New-Lane 'bench'
        $rc = Invoke-Step 'bench5m-charts' 'bench' (Join-Path $BuildDir 'bin/eda_chart_bench.exe') $ca $lane
        $shared = [bool]($lane.Busy -or @(Get-HeavyProcesses).Count)
        Write-Host "[bench] charts report: $out\charts.md (shared_machine: $shared)"
    }
}
$mins = [math]::Round(((Get-Date) - $started).TotalMinutes, 1)
Write-Host "[done] mode=$Mode exit=$rc in $mins min"
exit $rc
