# Looks for known vulnerabilities in every Python lock file with osv-scanner (Apache-2.0).
# The vulnerability database is downloaded and compared on this PC: the package list is not sent anywhere.
# The results with a decision each: docs/SECURITY_SCAN.md.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/scan_deps.ps1
#
# Exit code: 0 = no known vulnerability, 1 = at least one, 2 = a scan could not run.
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
if (Test-Path (Join-Path $PSScriptRoot 'proxy_env.ps1')) { . (Join-Path $PSScriptRoot 'proxy_env.ps1') | Out-Null }
$Version = '2.7.1'   # https://github.com/google/osv-scanner/releases/tag/v2.7.1
$Sha256 = '7121dcf420aefbbf89a7f0050c4d3094e079ff93afd334dfc96f16b02ec85800'
$Tools = if ($env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT } else { (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }
$Dir = Join-Path $Tools "osv-scanner-$Version"
$Exe = Join-Path $Dir 'osv-scanner.exe'
if (-not (Test-Path $Exe)) {
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $tmp = "$Exe.part"
    Invoke-WebRequest -UseBasicParsing -OutFile $tmp -Uri "https://github.com/google/osv-scanner/releases/download/v$Version/osv-scanner_windows_amd64.exe"
    if ((Get-FileHash -Algorithm SHA256 $tmp).Hash.ToLower() -ne $Sha256) { Remove-Item $tmp; throw 'osv-scanner: SHA-256 mismatch' }
    Move-Item $tmp $Exe
}
if ((Get-FileHash -Algorithm SHA256 $Exe).Hash.ToLower() -ne $Sha256) { throw "$Exe does not have the pinned SHA-256" }
$env:OSV_SCANNER_LOCAL_DB_CACHE_DIRECTORY = Join-Path $Dir 'db'
$LogDir = Join-Path $Root 'build/logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$locks = @(& git ls-files '*requirements*.lock')
if (-not $locks.Count) { throw 'no lock files found' }
$found = 0
$broken = 0
foreach ($lock in $locks) {
    $name = $lock -replace '[\\/]', '-'
    $out = Join-Path $LogDir "osv-$name-$stamp.json"
    $err = Join-Path $LogDir "osv-$name-$stamp.log"
    $p = Start-Process $Exe -NoNewWindow -Wait -PassThru -RedirectStandardOutput $out -RedirectStandardError $err -ArgumentList @(
        'scan', 'source', '--offline-vulnerabilities', '--download-offline-databases', '--format', 'json', '--all-packages', '--lockfile', "requirements.txt:$lock")
    $r = $null
    try { $r = Get-Content $out -Raw | ConvertFrom-Json } catch { }
    $packages = @($r.results | ForEach-Object { $_.packages } | Where-Object { $_ })
    if ($p.ExitCode -notin 0, 1 -or -not $packages.Count) {
        Write-Host "[osv] ${lock}: the scan did not run (exit code $($p.ExitCode), log: $err)"
        $broken++
        continue
    }
    $bad = @($packages | Where-Object { $_.vulnerabilities })
    Write-Host "[osv] ${lock}: $($packages.Count) packages, $($bad.Count) with known vulnerabilities"
    foreach ($b in $bad) {
        # One vulnerability often has several entries (GHSA, PYSEC, CVE): count the groups of the scanner.
        $n = @($b.groups).Count
        $fixed = @($b.vulnerabilities | ForEach-Object { $_.affected } | Where-Object { $_.package.name -eq $b.package.name } |
                ForEach-Object { $_.ranges } | ForEach-Object { $_.events } | ForEach-Object { $_.fixed } | Where-Object { $_ } | Select-Object -Unique) -join ', '
        Write-Host "      $($b.package.name) $($b.package.version): $n, fixed in: $(if ($fixed) { $fixed } else { 'no fix' }); details: $out"
        $found += $n
    }
}
Write-Host "[osv] $($locks.Count) lock files, $found vulnerabilities (one in two files counts twice), $broken scans failed (osv-scanner $Version)"
if ($broken) { exit 2 }
exit $(if ($found) { 1 } else { 0 })
