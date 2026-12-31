# v1.5 Z8b: writes MANIFEST.eda (SHA-512 and size of every file) into a release folder and, when the owner set
# EDA_RELEASE_KEY_FILE (his encrypted release key, scripts/make_signing_key.ps1), signs it: eda_sign then asks him
# for the passphrase in this console. Without the variable the folder carries an unsigned manifest and the build is
# "unofficial" (hashes only). Called by package.ps1 (app folder) and package_aipack.ps1 (AI pack) before zipping.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sign_manifest.ps1 <folder>
param([Parameter(Mandatory = $true)] [string] $Folder)
$ErrorActionPreference = 'Stop'
$tool = Join-Path (Split-Path -Parent $PSScriptRoot) 'build/release/bin/eda_sign.exe'
if (-not (Test-Path $tool)) { throw "[manifest] eda_sign.exe not found: build it first" }
& $tool manifest $Folder
if ($LASTEXITCODE -ne 0) { throw "[manifest] eda_sign manifest failed for $Folder" }
$key = $env:EDA_RELEASE_KEY_FILE
if (-not $key) { Write-Host "[manifest] unsigned: EDA_RELEASE_KEY_FILE is not set ($Folder)"; exit 0 }
if (-not (Test-Path -LiteralPath $key)) { throw "[manifest] EDA_RELEASE_KEY_FILE does not exist: $key" }
Write-Host "[manifest] signing ${Folder}: type the release key passphrase"
& $tool sign $key $Folder
if ($LASTEXITCODE -ne 0) { throw "[manifest] signing failed for $Folder" }
$pub = Join-Path (Split-Path -Parent $PSScriptRoot) 'release/signing_public_key.txt'
if (Test-Path $pub) {
    & $tool verify $pub $Folder
    if ($LASTEXITCODE -ne 0) { throw "[manifest] the signature of $Folder does not verify with release/signing_public_key.txt" }
}
