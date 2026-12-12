# Clean-machine test of the portable release in Windows Sandbox (docs/CLEAN_MACHINE_TEST.md).
# Windows Sandbox is a fresh, throw-away Windows with no Visual C++ runtime, Qt, Python or dev tools.
# The script maps the release zip read-only into the sandbox and an output folder read-write. The
# sandbox unzips the release, runs the release smoke test (import the sample CSV, open every chart,
# run the data checks) and writes its report and a list of the files it loaded. The script waits
# for the report and prints the result.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/clean_machine_test.ps1 [-Zip dist\EDAWorkbench-v1.0-rc1-win64.zip]
#
# Needs the optional feature "Windows Sandbox" (Containers-DisposableClientVM). Turning it on needs
# administrator rights and a restart, so the owner does it once:
#   Enable-WindowsOptionalFeature -Online -FeatureName Containers-DisposableClientVM -All
param(
    [string] $Zip = '',
    [int] $TimeoutMin = 15
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
if (-not $Zip) {
    $Zip = Get-ChildItem (Join-Path $Root 'dist') -Filter 'EDAWorkbench-v*-win64.zip' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Zip -or -not (Test-Path $Zip)) { Write-Host '[clean] no release zip; run scripts/package.ps1 first'; exit 2 }
$sandbox = Join-Path $env:SystemRoot 'System32\WindowsSandbox.exe'
if (-not (Test-Path $sandbox)) {
    Write-Host '[clean] Windows Sandbox is not installed. It needs administrator rights and a restart (owner):'
    Write-Host '        Enable-WindowsOptionalFeature -Online -FeatureName Containers-DisposableClientVM -All'
    Write-Host '        Then run this script again. Manual steps: docs/CLEAN_MACHINE_TEST.md'
    exit 3
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$work = Join-Path $Root "build/clean-machine/$stamp"
$in = Join-Path $work 'in'
$out = Join-Path $work 'out'
New-Item -ItemType Directory -Force $in, $out | Out-Null
Copy-Item $Zip (Join-Path $in 'release.zip')

# Runs inside the sandbox as WDAGUtilityAccount.
@'
$ErrorActionPreference = 'Continue'
$out = 'C:\eda-out'
Start-Transcript -Path "$out\sandbox.log"
$app = 'C:\eda-app'
Expand-Archive -Path 'C:\eda-in\release.zip' -DestinationPath $app -Force
$exe = Get-ChildItem $app -Recurse -Filter 'EDAWorkbench.exe' | Select-Object -First 1
$csv = Get-ChildItem $exe.Directory.FullName -Recurse -Filter 'sample_sensors.csv' | Select-Object -First 1
"exe: $($exe.FullName)"
"vc runtime in System32: $(Test-Path "$env:SystemRoot\System32\msvcp140.dll")"
$p = Start-Process -FilePath $exe.FullName -ArgumentList @('--workspace', "$env:TEMP\eda-ws", '--resource-profile', 'low-spec',
        '--smoke', $csv.FullName, '--smoke-report', "$out\smoke-report.json") -PassThru -Wait
"exit code: $($p.ExitCode)"
Get-ChildItem $exe.Directory.FullName -Filter '*.dll' | Select-Object -ExpandProperty Name | Set-Content "$out\dlls.txt"
Stop-Transcript
Set-Content "$out\done.txt" $p.ExitCode
'@ | Set-Content -Encoding UTF8 (Join-Path $in 'run.ps1')

$wsb = Join-Path $work 'clean-machine.wsb'
@"
<Configuration>
  <Networking>Disable</Networking>
  <vGPU>Disable</vGPU>
  <MemoryInMB>8192</MemoryInMB>
  <MappedFolders>
    <MappedFolder><HostFolder>$in</HostFolder><SandboxFolder>C:\eda-in</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$out</HostFolder><SandboxFolder>C:\eda-out</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
  <LogonCommand><Command>powershell -NoProfile -ExecutionPolicy Bypass -File C:\eda-in\run.ps1</Command></LogonCommand>
</Configuration>
"@ | Set-Content -Encoding UTF8 $wsb

Write-Host "[clean] starting Windows Sandbox (no network, no GPU, 8 GB, the minimum PC) with $Zip"
Start-Process $sandbox -ArgumentList "`"$wsb`""
$deadline = (Get-Date).AddMinutes($TimeoutMin)
while (-not (Test-Path (Join-Path $out 'done.txt')) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 5 }
if (-not (Test-Path (Join-Path $out 'done.txt'))) { Write-Host "[clean] no result after $TimeoutMin min; see $out"; exit 4 }
$report = Join-Path $out 'smoke-report.json'
if (-not (Test-Path $report)) { Write-Host "[clean] FAILED: the app wrote no report (missing DLL?). Log: $out\sandbox.log"; exit 1 }
$r = Get-Content $report -Raw | ConvertFrom-Json
Write-Host "[clean] passed=$($r.passed) rows=$($r.rows) charts=$(($r.charts.PSObject.Properties | ForEach-Object Name) -join ', ') suggestions=$($r.suggestions)"
Write-Host "[clean] report: $report  (close the Sandbox window; it discards everything)"
exit ($(if ($r.passed) { 0 } else { 1 }))
