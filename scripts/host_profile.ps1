# Host sizing and pinned "lanes", shared by dev_loop.ps1, run_guarded.ps1, install_dependencies.ps1
# and setup_all.ps1. Dot-source it:  . (Join-Path $PSScriptRoot 'host_profile.ps1')
#
# Works on any Windows PC, from 4 cores to many-core machines with several processor groups. Builds,
# tests and benchmarks never refuse to run; they run in a *lane*: an aligned block of idle cores,
# pinned before the process starts, at BelowNormal priority, so other heavy work on the PC keeps its speed.
#
# Only read-only queries, except creating the default %USERPROFILE%\.eda\heavy_processes.txt.

$script:HeavyListPath = Join-Path $env:USERPROFILE '.eda\heavy_processes.txt'
$script:IdleThreshold = 10.0   # a logical processor is idle under 10% load
$script:BusyTotal = 70.0       # total load above this (or a heavy process) = shared machine

function Import-LaneNative {
    if (-not ('EdaLane.Topology' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'lane_native.cs') }
}

function Get-HostProfile {
    $cpus = @(Get-CimInstance Win32_Processor)
    $os = Get-CimInstance Win32_OperatingSystem
    [pscustomobject]@{
        Cpu     = ($cpus | Select-Object -First 1).Name.Trim()
        Cores   = [int](($cpus | Measure-Object NumberOfCores -Sum).Sum)
        Logical = [int](($cpus | Measure-Object NumberOfLogicalProcessors -Sum).Sum)
        TotalMB = [math]::Round($os.TotalVisibleMemorySize / 1KB)
        FreeMB  = [math]::Round($os.FreePhysicalMemory / 1KB)
    }
}

# Guard threshold: the larger of 4 GB or 15% of RAM.
function Get-DefaultMinFreeMB([int] $TotalMB) { [int][math]::Max(4096, [math]::Ceiling($TotalMB * 0.15)) }

function Initialize-HeavyList {
    if (Test-Path $script:HeavyListPath) { return }
    New-Item -ItemType Directory -Force (Split-Path -Parent $script:HeavyListPath) | Out-Null
    @'
# Process names that mean "a simulation is running" for scripts/dev_loop.ps1.
# One name per line, without .exe. PowerShell wildcards (* ?) are allowed. Case-insensitive.
# While any of these runs, builds/tests/benchmarks use the small "busy" lanes (they never refuse).
fluent*
fl[0-9][0-9][0-9]*
cfx5solve*
cfx5*
ansys*
matlab*
simpleFoam*
pimpleFoam*
comsol*
'@ | Set-Content -Encoding UTF8 $script:HeavyListPath
}

function Get-HeavyProcesses {
    Initialize-HeavyList
    $patterns = @(Get-Content $script:HeavyListPath | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith('#') })
    if (-not $patterns.Count) { return @() }
    @(Get-Process -ErrorAction SilentlyContinue |
      Where-Object { $n = $_.ProcessName; $patterns | Where-Object { $n -like $_ } } |
      Select-Object -ExpandProperty ProcessName -Unique | Sort-Object)
}

# Per-logical-processor load over $Seconds, for every processor group, joined with the topology.
# Source 1: "\Processor Information(*)\% Processor Time". Source 2 (this PC: performance counters are
# not registered): the kernel's per-processor idle/kernel/user times via NtQuerySystemInformationEx,
# which is the data that counter is computed from.
function Measure-CoreLoad([int] $Seconds = 5) {
    Import-LaneNative
    $topo = [EdaLane.Topology]::Query()
    $byKey = @{}; foreach ($c in $topo) { $byKey["$($c.Group),$($c.Index)"] = $c }
    $source = $null
    try {
        $samples = (Get-Counter '\Processor Information(*)\% Processor Time' -SampleInterval $Seconds -MaxSamples 1 -ErrorAction Stop).CounterSamples
        foreach ($s in $samples) { if ($byKey.ContainsKey($s.InstanceName)) { $byKey[$s.InstanceName].Load = [math]::Min(100, [math]::Max(0, $s.CookedValue)) } }
        $source = 'perf counter \Processor Information(*)\% Processor Time'
    } catch {
        $a = [EdaLane.CpuTimes]::Snapshot(); Start-Sleep -Seconds $Seconds; $b = [EdaLane.CpuTimes]::Snapshot()
        for ($g = 0; $g -lt $b.Count; $g++) {
            for ($i = 0; $i -lt $b[$g].Count; $i++) {
                $dt = $b[$g][$i][1] - $a[$g][$i][1]; $di = $b[$g][$i][0] - $a[$g][$i][0]
                if ($byKey.ContainsKey("$g,$i")) { $byKey["$g,$i"].Load = if ($dt -gt 0) { [math]::Min(100, [math]::Max(0, 100 * (1 - $di / $dt))) } else { 0 } }
            }
        }
        $source = 'kernel per-processor times (performance counters unavailable)'
    }
    [pscustomobject]@{ Cpus = @($topo); Source = $source; Seconds = $Seconds
                       Total = [math]::Round((@($topo) | Measure-Object Load -Average).Average, 1) }
}

function Format-CpuRanges([int[]] $Globals) {
    $g = @($Globals | Sort-Object); if (-not $g.Count) { return '' }
    $parts = @(); $start = $g[0]; $prev = $g[0]
    for ($k = 1; $k -le $g.Count; $k++) {
        if ($k -lt $g.Count -and $g[$k] -eq $prev + 1) { $prev = $g[$k]; continue }
        $parts += $(if ($start -eq $prev) { "$start" } else { "$start-$prev" })
        if ($k -lt $g.Count) { $start = $g[$k]; $prev = $g[$k] }
    }
    $parts -join ','
}

# Finds an aligned block of $Size idle logical processors inside one (node, group) domain.
# Blocks of >= one L3 domain (8 here) are runs of whole, fully idle L3 domains; smaller blocks are
# aligned sub-blocks inside one L3 domain. Domains with the most idle processors are tried first.
function Find-IdleBlock($Cpus, [int] $Size) {
    $domains = $Cpus | Group-Object Node, Group | Sort-Object { @($_.Group | Where-Object { $_.Load -lt $script:IdleThreshold }).Count } -Descending
    foreach ($d in $domains) {
        $cells = @($d.Group | Group-Object L3 | ForEach-Object { , @($_.Group | Sort-Object Index) } | Sort-Object { $_[0].Index })
        if (-not $cells.Count) { continue }
        $cellSize = $cells[0].Count
        if ($Size -ge $cellSize -and $Size % $cellSize -eq 0) {
            $m = $Size / $cellSize
            for ($s = 0; $s -le $cells.Count - $m; $s++) {
                $win = @(); for ($k = $s; $k -lt $s + $m; $k++) { $win += $cells[$k] }
                $contiguous = ($win[-1].Index - $win[0].Index + 1) -eq $win.Count
                if ($contiguous -and -not ($win | Where-Object { $_.Load -ge $script:IdleThreshold })) { return , $win }
            }
        } elseif ($Size -lt $cellSize) {
            $ordered = $cells | Sort-Object { @($_ | Where-Object { $_.Load -lt $script:IdleThreshold }).Count } -Descending
            foreach ($cell in $ordered) {
                for ($o = 0; $o + $Size -le $cell.Count; $o += $Size) {
                    $blk = @($cell[$o..($o + $Size - 1)])
                    if (-not ($blk | Where-Object { $_.Load -ge $script:IdleThreshold })) { return , $blk }
                }
            }
        }
    }
    return $null
}

# Lane sizes (cores): build busy 8 / idle 32; test busy 8 (ctest -j 4) / idle 16 (ctest -j 8);
# bench 4. -Cores overrides the size. If no idle block of that size exists it is halved down to 2;
# below 2 the call waits and re-measures every 60 s for up to $MaxWaitMin minutes.
function Get-Lane([ValidateSet('build', 'test', 'bench')] [string] $Purpose, [int] $Cores = 0, [int] $MaxWaitMin = 30) {
    $deadline = (Get-Date).AddMinutes($MaxWaitMin)
    while ($true) {
        $m = Measure-CoreLoad 5
        $heavy = @(Get-HeavyProcesses)
        $busy = $heavy.Count -gt 0 -or $m.Total -gt $script:BusyTotal
        $want = if ($Cores -gt 0) { $Cores } else {
            switch ($Purpose) { 'build' { if ($busy) { 8 } else { 32 } } 'test' { if ($busy) { 8 } else { 16 } } 'bench' { 4 } } }
        $size = $want; $block = $null
        while ($size -ge 2 -and -not $block) {
            $block = Find-IdleBlock $m.Cpus $size
            if (-not $block) { $size = [int][math]::Floor($size / 2) }
        }
        if ($block) { break }
        if ((Get-Date) -ge $deadline) { throw "No 2 idle cores (load < $($script:IdleThreshold)%) found for $MaxWaitMin min; machine fully loaded." }
        Write-Host "[lane] no 2 idle cores free (total load $($m.Total)%); retrying in 60 s"
        Start-Sleep -Seconds 60
    }
    $mask = [uint64]0; foreach ($c in $block) { $mask = $mask -bor ([uint64]1 -shl $c.Index) }
    $reason = if ($heavy.Count) { "$((@($heavy) | Select-Object -First 4) -join ', ') running" }
              elseif ($busy) { "total CPU $($m.Total)% > $($script:BusyTotal)%" } else { 'machine quiet' }
    if ($size -lt $want) { $reason += "; no idle block of $want, halved to $size" }
    $testJobs = if ($Purpose -eq 'test') { [math]::Max(1, [int][math]::Floor($size / 2)) } else { 0 }
    [pscustomobject]@{
        Purpose = $Purpose; Node = $block[0].Node; Group = $block[0].Group; Mask = $mask
        Size = $size; Requested = $want; Globals = @($block | ForEach-Object { $_.Global })
        Busy = $busy; Heavy = $heavy; TotalLoad = $m.Total; Reason = $reason; Source = $m.Source
        TestJobs = $testJobs; Loads = @($m.Cpus | Sort-Object Global | ForEach-Object { [math]::Round($_.Load, 1) })
    }
}

function Format-LaneLine($Lane) {
    "[lane] node {0}, group {1}, cores {2} ({3}), BelowNormal, {4}, reason: {5}" -f $Lane.Node, $Lane.Group,
        (Format-CpuRanges $Lane.Globals), $Lane.Size, $Lane.Purpose, $Lane.Reason
}
