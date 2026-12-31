# v1.5 Z8b: makes the owner's release signing key (Ed25519, for MANIFEST.eda.sig; docs/SIGNING.md). The owner runs
# this himself, once, in his own console: the passphrase (12+ characters) is typed only by him into eda_sign, which
# reads it with echo off; it never goes into a file, a variable here, a log or the repo. The private key file is
# written outside the repo (default %USERPROFILE%\.eda\signing) and is encrypted with the passphrase
# (Argon2id + XChaCha20-Poly1305). The public key is copied to release/signing_public_key.txt, which is committed:
# builds made after that are built with it and refuse an AI pack or app folder whose signature does not match.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/make_signing_key.ps1 [-KeyDir <folder outside the repo>]
param([string] $KeyDir = (Join-Path $env:USERPROFILE '.eda\signing'))
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$tool = Join-Path $root 'build/release/bin/eda_sign.exe'
if (-not (Test-Path $tool)) { throw "eda_sign.exe not found: build it first (dev_loop.ps1 -Mode build -Target eda_sign)" }
$full = [IO.Path]::GetFullPath($KeyDir)
if ($full.StartsWith([IO.Path]::GetFullPath($root), [StringComparison]::OrdinalIgnoreCase)) { throw "the key folder must be outside the repo: $full" }
if ([Console]::IsInputRedirected) { throw 'run this in your own console: the passphrase is typed by you' }
New-Item -ItemType Directory -Force $full | Out-Null
$priv = Join-Path $full 'release.key'
$pub = Join-Path $full 'release.pub'
if (Test-Path $priv) { throw "a key already exists: $priv (a new key would make earlier releases unverifiable; move it away first if you mean it)" }
Write-Host 'Type a new passphrase (12+ characters) twice. Nothing is shown while you type. Keep it in your password manager.'
& $tool keygen $priv $pub
if ($LASTEXITCODE -ne 0) { throw "eda_sign keygen failed (exit $LASTEXITCODE)" }
$dest = Join-Path $root 'release/signing_public_key.txt'
New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
Copy-Item $pub $dest -Force
Write-Host "Private key: $priv  (back it up offline; never into the repo or a cloud folder)"
Write-Host "Public key:  $dest  (commit this file; the next build checks signatures with it)"
