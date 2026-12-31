# Builds the per-user setup (scripts/installer.nsi) from a release folder made by package.ps1.
# Needs NSIS: install_dependencies.ps1 -Stage nsis. -ProductId and -Name differ only in the test
# (tests/support/check_installer.py), so it never touches a real installation.
param(
    [Parameter(Mandatory)] [string] $Source,
    [Parameter(Mandatory)] [string] $Out,
    [Parameter(Mandatory)] [string] $Version,
    [string] $ProductId = 'EDAWorkbench',
    [string] $Name = 'EDA Workbench',
    [string] $VcRedist = ''   # Microsoft's signed vc_redist.x64.exe, offered with consent (#50); empty: not offered
)
$ErrorActionPreference = 'Stop'
$Tools = if ($env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT } else { (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }
$makensis = Join-Path $Tools 'nsis-3.13/makensis.exe'
if (-not (Test-Path $makensis)) { throw "NSIS not found at $makensis; run scripts/install_dependencies.ps1 -Stage nsis" }
$Source = (Resolve-Path -LiteralPath $Source).Path.TrimEnd('\')
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
if (-not (Test-Path -LiteralPath (Join-Path $Source 'EDAWorkbench.exe'))) { throw "$Source has no EDAWorkbench.exe" }

# the list of what the uninstaller removes: every file by name, then the folders that are then empty
function ConvertTo-Nsis([string] $path) { '"$INSTDIR\' + $path.Substring($Source.Length + 1).Replace('$', '$$') + '"' }
$files = @(Get-ChildItem -LiteralPath $Source -Recurse -File -Force)
$folders = @(Get-ChildItem -LiteralPath $Source -Recurse -Directory -Force | Sort-Object { $_.FullName.Length } -Descending)
$lines = @($files | ForEach-Object { 'Delete ' + (ConvertTo-Nsis $_.FullName) }) + @($folders | ForEach-Object { 'RMDir ' + (ConvertTo-Nsis $_.FullName) })
$list = "$Out.files.nsh"
Set-Content -LiteralPath $list -Value $lines -Encoding UTF8
$sizeKb = [int][math]::Ceiling(($files | Measure-Object Length -Sum).Sum / 1KB)
$vcBld = 0
if ($VcRedist) {
    $VcRedist = (Resolve-Path -LiteralPath $VcRedist).Path
    $sig = Get-AuthenticodeSignature -LiteralPath $VcRedist
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') { throw "$VcRedist is not signed by Microsoft" }
    $vcBld = (Get-Item -LiteralPath $VcRedist).VersionInfo.FileBuildPart
}
$numbers = @([regex]::Match($Version, '^\d+(\.\d+){0,3}').Value.Split('.') | Where-Object { $_ })
while ($numbers.Count -lt 4) { $numbers += '0' }

try {
    $packDef = if (Test-Path -LiteralPath (Join-Path $Source 'aipack\python\python.exe')) { '/DWITH_AIPACK=1' } else { '/DNO_AIPACK=1' }  # v1.5 L4
    $signDef = if ($env:EDA_SIGN_CERT_THUMBPRINT) { "/DSIGN_SCRIPT=$(Join-Path $PSScriptRoot 'sign_files.ps1')" } else { '/DNO_SIGN=1' }
    & $makensis /V2 /WX $signDef $packDef /INPUTCHARSET UTF8 "/DAPP_ID=$ProductId" "/DAPP_NAME=$Name" "/DVERSION=$Version" "/DVERSION4=$($numbers -join '.')" "/DSOURCE=$Source" "/DOUTFILE=$Out" "/DFILE_LIST=$list" "/DSIZE_KB=$sizeKb" "/DVC_REDIST=$VcRedist" "/DVC_REDIST_BLD=$vcBld" (Join-Path $PSScriptRoot 'installer.nsi')
    if ($LASTEXITCODE -ne 0) { throw "makensis failed with exit code $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $list -ErrorAction SilentlyContinue
}
$sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $Out).Hash.ToLower()
Write-Host "[installer] $Out ($([math]::Round((Get-Item -LiteralPath $Out).Length / 1MB, 1)) MB, SHA-256 $sha)"
