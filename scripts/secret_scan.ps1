# v1.5 Z8b: fails when a tracked file looks like a secret: private-key files or blocks, signing keys, password or
# passphrase assignments with a literal value, API keys. Run by dev_loop.ps1 -Mode full and before a public push.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/secret_scan.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    $files = @(git ls-files) | Where-Object { $_ -notmatch '^third_party/|\.(png|jpg|gif|ico|parquet|onnx|bin|ttf|otf|woff2?|zip|xlsx|docx|pdf)$' }
    $badNames = '\.(pfx|p12|pem|key|snk|keystore|jks)$|(^|/)id_(rsa|ed25519|ecdsa)$|(^|/)\.env$|credentials\.json$'
    $patterns = @(
        '-----BEGIN ([A-Z]+ )?PRIVATE KEY-----',
        'eda-signing-key 1',
        '(?i)\b(password|passwd|passphrase|pwd)\s*[:=]\s*["''][^"''\s$%{}<>]{4,}["'']',
        '\bsk-ant-(?!TESTKEY-DO-NOT-LEAK-0000\b)[A-Za-z0-9_-]{16,}',  # the canary tests' fake key is allowed
        '\bsk-[A-Za-z0-9]{32,}',
        '\bAKIA[0-9A-Z]{16}\b',
        '\bgh[pousr]_[A-Za-z0-9]{30,}'
    )
    $hits = @()
    foreach ($f in $files) {
        if ($f -match $badNames) { $hits += "${f}: private-key or secrets file"; continue }
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { continue }
        if ($f -match '^scripts/secret_scan\.ps1$|^tests/unit/test_signed_manifest\.cpp$|^src/tools/eda_sign\.cpp$') { continue }  # the patterns and the key format themselves
        foreach ($p in $patterns) {
            $m = Select-String -LiteralPath $f -Pattern $p -List
            if ($m) { $hits += "${f}:$($m.LineNumber): matches $p" }
        }
    }
    if ($hits.Count) { $hits | ForEach-Object { Write-Host "[secrets] $_" }; Write-Host "[secrets] FAILED: $($hits.Count) finding(s)"; exit 1 }
    Write-Host "[secrets] ok: $($files.Count) tracked files, no private keys or literal passwords"
} finally { Pop-Location }
