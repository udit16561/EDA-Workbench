# Clean-machine test of the portable release in Windows Sandbox (docs/CLEAN_MACHINE_TEST.md).
# Windows Sandbox is a fresh, throw-away Windows with no Visual C++ runtime, Qt, Python or dev tools.
# The script maps the setup read-only into the sandbox and an output folder read-write. The sandbox
# installs it silently, runs the self-check and the release smoke test (import the sample CSV, open every
# chart, run the data checks), then uninstalls it and counts what is left. The script waits and prints the result.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/clean_machine_test.ps1 [-Setup dist\EDAWorkbench-v1.5.0-setup.exe]
#
# Needs the optional feature "Windows Sandbox" (Containers-DisposableClientVM). Turning it on needs
# administrator rights and a restart, so the owner does it once:
#   Enable-WindowsOptionalFeature -Online -FeatureName Containers-DisposableClientVM -All
param(
    [string] $Setup = '',
    [int] $TimeoutMin = 20
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
if (-not $Setup) {
    $Setup = Get-ChildItem (Join-Path $Root 'dist') -Filter 'EDAWorkbench-v*-setup.exe' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Setup -or -not (Test-Path $Setup)) { Write-Host '[clean] no setup; run scripts/package_release.ps1 first'; exit 2 }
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
Copy-Item $Setup (Join-Path $in 'setup.exe')

# Runs inside the sandbox as WDAGUtilityAccount.
@'
$ErrorActionPreference = 'Continue'
$out = 'C:\eda-out'
Start-Transcript -Path "$out\sandbox.log"
$app = Join-Path $env:LOCALAPPDATA 'Programs\EDA Workbench'
"vc runtime in System32: $(Test-Path "$env:SystemRoot\System32\msvcp140.dll")"
$code = 1
$p = Start-Process -FilePath 'C:\eda-in\setup.exe' -ArgumentList '/S' -PassThru -Wait
"setup exit code: $($p.ExitCode)"
$exe = Join-Path $app 'EDAWorkbench.exe'
if (Test-Path $exe) {
    $env:QT_QPA_PLATFORM = 'offscreen'
    $s = Start-Process -FilePath $exe -ArgumentList "--workspace `"$env:TEMP\eda-sc`" --no-assistant --selfcheck --selfcheck-report `"$out\selfcheck.txt`"" -PassThru -Wait
    "self-check exit code: $($s.ExitCode)"
    $p = Start-Process -FilePath $exe -ArgumentList "--workspace `"$env:TEMP\eda-ws`" --resource-profile low-spec --smoke `"$app\samples\sample_sensors.csv`" --smoke-report `"$out\smoke-report.json`"" -PassThru -Wait
    "smoke exit code: $($p.ExitCode)"
    Get-ChildItem $app -Filter '*.dll' | Select-Object -ExpandProperty Name | Set-Content "$out\dlls.txt"
    $u = Start-Process -FilePath "$app\Uninstall.exe" -ArgumentList "/S _?=$app" -PassThru -Wait
    $left = @(Get-ChildItem -LiteralPath $app -Recurse -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'Uninstall.exe' }).Count
    "uninstall exit code: $($u.ExitCode), files left: $left"
    if ($s.ExitCode -eq 0 -and $p.ExitCode -eq 0 -and $left -eq 0) { $code = 0 }
}
Stop-Transcript
Set-Content "$out\done.txt" $code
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

Write-Host "[clean] starting Windows Sandbox (no network, no GPU, 8 GB, the minimum PC) with $Setup"
Start-Process $sandbox -ArgumentList "`"$wsb`""
$deadline = (Get-Date).AddMinutes($TimeoutMin)
while (-not (Test-Path (Join-Path $out 'done.txt')) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 5 }
if (-not (Test-Path (Join-Path $out 'done.txt'))) { Write-Host "[clean] no result after $TimeoutMin min; see $out"; exit 4 }
$report = Join-Path $out 'smoke-report.json'
if (-not (Test-Path $report)) { Write-Host "[clean] FAILED: the app wrote no report (missing DLL?). Log: $out\sandbox.log"; exit 1 }
$r = Get-Content $report -Raw | ConvertFrom-Json
Write-Host "[clean] passed=$($r.passed) rows=$($r.rows) charts=$(($r.charts.PSObject.Properties | ForEach-Object Name) -join ', ') suggestions=$($r.suggestions)"
Write-Host "[clean] report: $report  (close the Sandbox window; it discards everything)"
$code = [int](Get-Content (Join-Path $out 'done.txt') -Raw)
if ($code) { Write-Host "[clean] FAILED: self-check, smoke test or uninstall; see $out\sandbox.log" }
exit ($(if ($r.passed -and $code -eq 0) { 0 } else { 1 }))
