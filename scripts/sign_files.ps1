# Optional code signing (next track N6). Signs the given files with the certificate whose SHA-1 thumbprint is in
# EDA_SIGN_CERT_THUMBPRINT (Windows certificate store: CurrentUser\My or LocalMachine\My, or a cloud signing
# provider that exposes one there), SHA-256 digest and an RFC 3161 time stamp (EDA_SIGN_TIMESTAMP_URL, default
# below), then verifies each signature. Without the variable it signs nothing and says so in one line: the
# release is then unsigned, as all releases so far (docs/RELEASE_CHECKLIST.md, QUESTIONS #74, #75).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sign_files.ps1 <file> [<file> ...]
param([Parameter(ValueFromRemainingArguments = $true)] [string[]] $Files)
$ErrorActionPreference = 'Stop'
$thumb = $env:EDA_SIGN_CERT_THUMBPRINT
if (-not $thumb) {
    Write-Host "[sign] skipped: EDA_SIGN_CERT_THUMBPRINT is not set, $(@($Files).Count) file(s) stay unsigned"
    exit 0
}
$thumb = ($thumb -replace '\s', '').ToUpperInvariant()
if ($thumb -notmatch '^[0-9A-F]{40}$') { throw "[sign] EDA_SIGN_CERT_THUMBPRINT is not a 40-digit SHA-1 thumbprint" }
$timestamp = if ($env:EDA_SIGN_TIMESTAMP_URL) { $env:EDA_SIGN_TIMESTAMP_URL } else { 'http://timestamp.digicert.com' }
# the newest signtool of the Windows SDK (installed with the MSVC build tools)
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
    Sort-Object { [version]$_.Directory.Parent.Name } -ErrorAction SilentlyContinue | Select-Object -Last 1
if (-not $signtool) { throw '[sign] signtool.exe not found: install the Windows SDK (part of the MSVC build tools)' }
foreach ($f in $Files) {
    if (-not (Test-Path -LiteralPath $f)) { throw "[sign] no such file: $f" }
    & $signtool.FullName sign /sha1 $thumb /fd SHA256 /tr $timestamp /td SHA256 /q $f
    if ($LASTEXITCODE -ne 0) { throw "[sign] signtool could not sign $f (exit $LASTEXITCODE)" }
    & $signtool.FullName verify /pa /q $f
    if ($LASTEXITCODE -ne 0) { throw "[sign] the signature of $f does not verify (exit $LASTEXITCODE)" }
    Write-Host "[sign] signed and verified: $f"
}
