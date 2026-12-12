# Runs one command pinned to a lane of idle cores, at BelowNormal priority, under a low-memory guard
# (builds, tests, benchmarks and setup steps), so it never slows a simulation on the same workstation.
#
#   .\scripts\run_guarded.ps1 -Log build.log -Exe cmake -Arguments "--build --preset release"
#   .\scripts\run_guarded.ps1 ... -Group 0 -Mask 0xFF00000000      # lane chosen by the caller
#
# * Lane: without -Group/-Mask the guard picks a 'build' lane itself (host_profile.ps1 Get-Lane;
#   -Cores overrides its size) and prints the [lane] line. The command is created SUSPENDED with
#   that processor-group affinity and BELOW_NORMAL_PRIORITY_CLASS, pinned, then resumed
#   (lane_native.cs), so no instruction runs unpinned and every descendant inherits both.
# * Priority backstop: every sample lowers any process in the launched tree found above BelowNormal.
# * Memory: if free RAM stays below -MinFreeMB (default max(4 GB, 15% of RAM)) for -Strikes samples,
#   only the launched process tree is stopped and the guard exits with code 99.
# Otherwise it exits with the command's exit code. Output is appended to -Log.
param(
    [Parameter(Mandatory)] [string] $Log,
    [int] $MinFreeMB = 0,   # 0 = max(4096, 15% of RAM)
    [int] $IntervalSec = 5,
    [int] $Strikes = 3,
    [Parameter(Mandatory)] [string] $Exe,
    [string] $Arguments = '',
    [int] $Group = -1,          # processor group of the lane (-1: choose a build lane here)
    [string] $Mask = '',        # affinity mask inside that group, hex (0x...) or decimal
    [int] $Cores = 0,           # lane size when the guard chooses the lane itself
    [int] $TimeoutSec = 0,      # > 0: stop the launched process tree after this many seconds (exit 98)
    [string] $WorkingDirectory = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'host_profile.ps1')
# A relative -Exe used to start nothing and log no exit line; resolve it against the current directory.
if ((Test-Path -LiteralPath $Exe -PathType Leaf) -and -not [IO.Path]::IsPathRooted($Exe)) { $Exe = (Resolve-Path -LiteralPath $Exe).Path }
if ($MinFreeMB -le 0) { $MinFreeMB = Get-DefaultMinFreeMB (Get-HostProfile).TotalMB }
$Below = [System.Diagnostics.ProcessPriorityClass]::BelowNormal
$self = Get-Process -Id $PID
if ($self.PriorityClass -ne [System.Diagnostics.ProcessPriorityClass]::Idle) { $self.PriorityClass = $Below }
Import-LaneNative
if ($Group -lt 0 -or -not $Mask) {
    $lane = Get-Lane 'build' -Cores $Cores
    $Group = $lane.Group; $maskValue = $lane.Mask
    $env:VCPKG_MAX_CONCURRENCY = "$($lane.Size)"
    Write-Host (Format-LaneLine $lane)
} else {
    $maskValue = if ($Mask -match '^0x') { [Convert]::ToUInt64($Mask.Substring(2), 16) } else { [uint64]$Mask }
}

function Get-FreeMB { [math]::Round((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory / 1KB) }
# Descendants of $RootId, in discovery order (root first). Windows reuses PIDs, so a
# process only counts as a child if it was created AFTER its parent; otherwise an
# unrelated process whose (long dead) parent had a now-reused PID could be matched.
function Get-Tree([int] $RootId) {
    $all = @(Get-CimInstance Win32_Process | Select-Object ProcessId, ParentProcessId, CreationDate)
    $byId = @{}; foreach ($p in $all) { $byId[[int]$p.ProcessId] = $p }
    $ids = [System.Collections.Generic.List[int]]::new(); $ids.Add($RootId)
    for ($i = 0; $i -lt $ids.Count; $i++) {
        $parent = $byId[$ids[$i]]
        foreach ($p in $all) {
            if ($p.ParentProcessId -eq $ids[$i] -and -not $ids.Contains([int]$p.ProcessId) -and
                $parent -and $p.CreationDate -ge $parent.CreationDate) { $ids.Add([int]$p.ProcessId) }
        }
    }
    return $ids
}

# Lowers every process of the launched tree that runs above BelowNormal; returns how many it changed.
function Set-TreeBelowNormal([int] $RootId) {
    $n = 0
    foreach ($id in (Get-Tree $RootId)) {
        $p = Get-Process -Id $id -ErrorAction SilentlyContinue
        if (-not $p) { continue }
        try {
            if ($p.PriorityClass -in 'Normal', 'AboveNormal', 'High', 'RealTime') { $p.PriorityClass = $Below; $n++ }
        } catch { }  # exited meanwhile, or access denied: leave it
    }
    return $n
}

$logDir = Split-Path -Parent $Log
if ($logDir) { New-Item -ItemType Directory -Force $logDir | Out-Null }
$exe = $Exe
$quoted = $Arguments
"[guard] $(Get-Date -Format s) start: $exe $quoted (free RAM $(Get-FreeMB) MB, threshold $MinFreeMB MB, priority $($self.PriorityClass))" | Tee-Object -FilePath $Log -Append

$errLog = "$Log.stderr"
$exePart = if ($exe -match '[\s"]') { '"' + $exe.Trim('"') + '"' } else { $exe }
$cmdLine = if ($quoted) { "$exePart $quoted" } else { $exePart }
$cwd = if ($WorkingDirectory) { $WorkingDirectory } else { (Get-Location).ProviderPath }
"[guard] lane group $Group mask 0x$('{0:X}' -f $maskValue)" | Add-Content $Log
$proc = [EdaLane.Launcher]::Start($cmdLine, $cwd, $Group, $maskValue, "$Log.stdout", $errLog)
$low = 0; $minSeen = Get-FreeMB; $lowered = 0
$started = Get-Date
while (-not [EdaLane.Launcher]::WaitExit($proc, $IntervalSec * 1000)) {
    $lowered += Set-TreeBelowNormal $proc.Pid
    if ($TimeoutSec -gt 0 -and ((Get-Date) - $started).TotalSeconds -gt $TimeoutSec) {
        "[guard] $(Get-Date -Format s) timeout after $TimeoutSec s: stopping launched process tree" | Tee-Object -FilePath $Log -Append
        $tree = Get-Tree $proc.Pid
        for ($k = $tree.Count - 1; $k -ge 0; $k--) { Stop-Process -Id $tree[$k] -Force -ErrorAction SilentlyContinue }
        Get-Content "$Log.stdout", $errLog -ErrorAction SilentlyContinue | Add-Content $Log
        exit 98
    }
    $free = Get-FreeMB; if ($free -lt $minSeen) { $minSeen = $free }
    if ($free -lt $MinFreeMB) { $low++ } else { $low = 0 }
    if ($low -ge $Strikes) {
        "[guard] $(Get-Date -Format s) free RAM $free MB < $MinFreeMB MB for $($Strikes * $IntervalSec) s: stopping launched process tree" | Tee-Object -FilePath $Log -Append
        $tree = Get-Tree $proc.Pid
        # Only the tree rooted at the process this script launched; leaves first so no
        # surviving parent can spawn new children while the tree is being stopped.
        for ($k = $tree.Count - 1; $k -ge 0; $k--) { Stop-Process -Id $tree[$k] -Force -ErrorAction SilentlyContinue }
        Get-Content "$Log.stdout", $errLog -ErrorAction SilentlyContinue | Add-Content $Log
        exit 99
    }
}
$exitCode = [EdaLane.Launcher]::ExitCode($proc)
[EdaLane.Launcher]::Close($proc)
Get-Content "$Log.stdout", $errLog -ErrorAction SilentlyContinue | Add-Content $Log
Remove-Item "$Log.stdout", $errLog -ErrorAction SilentlyContinue
"[guard] $(Get-Date -Format s) exit code $exitCode; lowest free RAM seen $minSeen MB; raised processes lowered to BelowNormal: $lowered" | Tee-Object -FilePath $Log -Append
exit $exitCode
