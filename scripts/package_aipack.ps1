# Builds the AI pack dist/EDAWorkbench-v<version>-aipack-win64.zip (never committed): text grouping, label
# checks, model comparison and reading PDF files for PCs without Python. The zip holds one folder, aipack/, to unzip next to EDAWorkbench.exe:
#   python/               uv-managed portable CPython + requirements-pack.lock (hash-checked, no PyTorch)
#   python_label_worker/  the worker; python_fm_worker/ its model registry
#   python_worker/src/    the model comparison of the model advisor (eda_worker)
#   models/               MiniLM as ONNX (hash-checked by the registry)
#   licenses/, NOTICE.txt, README.txt
# It stops when a forbidden file is in the pack or ONNX Runtime could use the network. Then the smoke
# test: the app zip and the pack zip, unzipped into one new folder, pass the system check with every pack
# feature available, group the support-ticket sample, read a PDF, check labels and compare models
# (aipack_smoke.py) with an empty user profile, a Windows-only PATH, no EDA_TOOLS_ROOT and no proxy.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/package_aipack.ps1
#
# Build the app package first (scripts/package.ps1). Licences: docs/DEPENDENCIES.md "AI pack".
param(
    [string] $AppVersion = '1.5.0-rc2',   # the app package used by the smoke test
    [string] $Version = '',               # empty: the app version (the pack always ships with its app)
    [string] $OutDir = 'dist'             # v1.4 S0: releases go to dist/ itself (new names)
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
. (Join-Path $PSScriptRoot 'host_profile.ps1')
. (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
if (Test-Path (Join-Path $PSScriptRoot 'proxy_env.ps1')) { . (Join-Path $PSScriptRoot 'proxy_env.ps1') | Out-Null }
$Tools = if ($env:EDA_TOOLS_ROOT) { $env:EDA_TOOLS_ROOT } else { (& (Join-Path $PSScriptRoot 'tools_root.ps1')) }
$Tools = (Resolve-Path $Tools).Path
if (-not $Version) { $Version = $AppVersion }
$Out = Join-Path $Root $OutDir
New-Item -ItemType Directory -Force $Out | Out-Null
$AppZip = Join-Path $Out "EDAWorkbench-v$AppVersion-win64.zip"
if (-not (Test-Path $AppZip)) { throw "$AppZip is missing: run scripts/package.ps1 first" }
$Stage = Join-Path $Out "EDAWorkbench-v$Version-aipack"
$Pack = Join-Path $Stage 'aipack'
$Zip = Join-Path $Out "EDAWorkbench-v$Version-aipack-win64.zip"
# A released file is never replaced (2026-12-12: a run without -Version overwrote the v1.0 pack of rc3/rc4).
if (Test-Path $Zip) { throw "$Zip exists: released files are never overwritten; use a new version" }
$LogDir = Join-Path $Root 'build\logs'
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'
$Tar = Join-Path $env:SystemRoot 'System32\tar.exe'   # Compress-Archive is slow with thousands of files
New-Item -ItemType Directory -Force $LogDir | Out-Null

function Invoke-Lane([string] $Name, [string] $Exe, [string] $Arguments, $Lane, [int] $TimeoutSec = 1200) {
    $log = Join-Path $LogDir "aipack-$Name-$Stamp.log"
    Write-Host (Format-LaneLine $Lane)
    & $Guard -Log $log -Exe $Exe -Arguments $Arguments -Group $Lane.Group -Mask ('0x{0:X}' -f $Lane.Mask) -TimeoutSec $TimeoutSec | Out-Null
    $rc = $LASTEXITCODE
    if ($rc -ne 0) { throw "$Name failed with exit code $rc (log: $log)" }
    Write-Host "[aipack] $Name ok"
}
$lane = Get-Lane 'build'

# 1. A fresh copy of the interpreter (only our own output folder under dist/), without Tcl/Tk, pip,
#    tests and headers: not needed, and less to license.
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force "$Pack\python", "$Pack\licenses" | Out-Null
$src = Join-Path $Tools 'python\cpython-3.12.16-windows-x86_64-none'
$skipDirs = 'tcl', 'include', 'libs', 'Scripts', 'Lib\tkinter', 'Lib\idlelib', 'Lib\turtledemo', 'Lib\ensurepip', 'Lib\test', 'Lib\site-packages' |
    ForEach-Object { '"' + (Join-Path $src $_) + '"' }
& "$env:SystemRoot\System32\robocopy.exe" $src "$Pack\python" /E /NFL /NDL /NJH /NJS /NP /XD ($skipDirs -replace '"', '') `
    /XF '_tkinter.pyd' 'tcl86t.dll' 'tk86t.dll' '_test*.pyd' '_ctypes_test.pyd' '*.pyc' | Out-Null
if ($LASTEXITCODE -ge 8) { throw "copying the interpreter failed (robocopy $LASTEXITCODE)" }

# 2. Exactly the locked packages (hash-checked wheels only; the lock is complete, so nothing is resolved again)
Invoke-Lane 'packages' (Join-Path $Tools 'uv\uv.exe') ("pip install --python `"$Pack\python\python.exe`" --break-system-packages --no-deps --require-hashes " +
    "--only-binary :all: --link-mode copy -r `"$Root\python_label_worker\requirements-pack.lock`"") $lane
if (Test-Path "$Pack\python\Scripts") { Remove-Item -Recurse -Force "$Pack\python\Scripts" }  # launchers with this PC's path
# Numba's optional TBB plugin needs tbb12.dll, which is not in the wheel: it can never load. Numba runs its
# threads in another way then; without the file the system check (every import is found) stays strict.
$tbb = @(Get-ChildItem "$Pack\python\Lib\site-packages\numba\np\ufunc" -Filter 'tbbpool*.pyd')
if ($tbb.Count -ne 1) { throw "expected one Numba TBB plugin, found $($tbb.Count)" }
$tbb | Remove-Item

# 3. The worker, its registry and the model (the registry checks the hashes again on every run)
New-Item -ItemType Directory -Force "$Pack\python_label_worker\eda_label_worker", "$Pack\python_fm_worker\eda_fm_worker", "$Pack\python_worker\src\eda_worker" | Out-Null
Copy-Item "$Root\python_label_worker\label_job.py", "$Root\python_label_worker\pdf_job.py", "$Root\python_label_worker\issues_job.py", "$Root\python_label_worker\help_job.py", "$Root\python_label_worker\cluster_job.py", "$Root\python_label_worker\anomaly_job.py", "$Root\python_label_worker\map_job.py", "$Root\python_label_worker\similar_job.py", "$Root\python_label_worker\log_job.py" "$Pack\python_label_worker"
Copy-Item "$Root\python_label_worker\eda_label_worker\*.py" "$Pack\python_label_worker\eda_label_worker"
# Drain3 0.9.11's core (MIT), vendored with its licence (v1.2 U5, QUESTIONS #100)
New-Item -ItemType Directory -Force "$Pack\python_label_worker\eda_label_worker\_vendor\drain3" | Out-Null
Copy-Item "$Root\python_label_worker\eda_label_worker\_vendor\drain3\*.py", "$Root\python_label_worker\eda_label_worker\_vendor\drain3\LICENSE.txt" "$Pack\python_label_worker\eda_label_worker\_vendor\drain3"
Copy-Item "$Root\python_worker\src\eda_worker\*.py" "$Pack\python_worker\src\eda_worker"
Copy-Item "$Root\python_fm_worker\models.lock.json" "$Pack\python_fm_worker"
Copy-Item "$Root\python_fm_worker\eda_fm_worker\*.py" "$Pack\python_fm_worker\eda_fm_worker"
$entry = (Get-Content "$Root\python_fm_worker\models.lock.json" -Raw | ConvertFrom-Json).models | Where-Object { $_.key -eq 'minilm-l6-v2-onnx' }
$modelRel = Join-Path ($entry.repo_id -replace '/', '__') $entry.revision
foreach ($f in $entry.files.PSObject.Properties) {
    $to = Join-Path "$Pack\models\$modelRel" $f.Name
    New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
    Copy-Item (Join-Path "$Tools\models\$modelRel" $f.Name) $to
    if ($f.Value.sha256 -and (Get-FileHash -Algorithm SHA256 $to).Hash.ToLower() -ne $f.Value.sha256) { throw "$($f.Name): SHA-256 mismatch" }
}

# 4. Licences. Most wheels carry their own (python\Lib\site-packages\*.dist-info); flatbuffers, tokenizers
#    and the model are Apache-2.0 without the text.
$site = "$Pack\python\Lib\site-packages"
Copy-Item "$Pack\python\LICENSE.txt" "$Pack\licenses\CPython-PSF.txt"
Copy-Item "$Root\LICENSE" "$Pack\licenses\EDAWorkbench-MIT.txt"
$depRecord = @("$Root\docs\DEPENDENCIES.md", "$Root\licenses\DEPENDENCIES.md") | Where-Object { Test-Path $_ } | Select-Object -First 1  # licenses\: the clean code repository
Copy-Item $depRecord "$Pack\licenses\DEPENDENCIES.md"
Copy-Item (Get-ChildItem $site -Recurse -Filter 'LICENSE.APACHE' | Select-Object -First 1).FullName "$Pack\licenses\Apache-2.0.txt"
$noText = @(Get-ChildItem -Directory $site -Filter '*.dist-info' | Where-Object {
        -not (Get-ChildItem $_.FullName -Recurse -File | Where-Object { $_.Name -match '(?i)licen[cs]e|copying|notice' })
    } | ForEach-Object { $_.Name -replace '-[0-9].*$', '' })
$unknown = @($noText | Where-Object { $_ -notin 'flatbuffers', 'tokenizers', 'onnxruntime' })   # onnxruntime: LICENSE in its package folder
if ($unknown.Count) { throw "no licence text for: $($unknown -join ', ')" }
if (-not (Test-Path "$site\onnxruntime\LICENSE") -or -not (Test-Path "$site\onnxruntime\ThirdPartyNotices.txt")) { throw 'ONNX Runtime licence files are missing' }
@"
EDA & ML Intelligence Workbench, AI pack $Version - third-party notice

* CPython 3.12 (python-build-standalone, through uv): PSF licence and the licences of its bundled
  libraries (licenses\CPython-PSF.txt).
* Python packages: each package's licence is in python\Lib\site-packages\<name>.dist-info. The versions
  and licences are listed in licenses\DEPENDENCIES.md, section "AI pack". flatbuffers and tokenizers are
  Apache-2.0 (licenses\Apache-2.0.txt).
* Numba is complete except for its optional TBB plugin (numba\np\ufunc\tbbpool*.pyd), which needs a DLL
  that is not part of the package.
* ONNX Runtime: MIT (python\Lib\site-packages\onnxruntime\LICENSE and ThirdPartyNotices.txt).
* The OpenBLAS DLLs in NumPy and SciPy contain the GCC runtime library, GPL-3.0-or-later WITH
  GCC-exception-3.1, unmodified. The exception lets programs under any licence use it; the full texts are
  in the licence files of numpy and scipy. Source: https://gcc.gnu.org/git/?p=gcc.git
* Model sentence-transformers/all-MiniLM-L6-v2 (revision $($entry.revision)): Apache-2.0
  (licenses\Apache-2.0.txt), unmodified.
* Microsoft Visual C++ runtime DLLs inside the packages (redistributable files).

Not included: PyTorch, Intel OpenMP, Intel MKL.
licenses\SBOM.cdx.json (CycloneDX 1.6) lists every component and program file of the pack.
"@ | Set-Content -Encoding UTF8 "$Pack\NOTICE.txt"
@"
AI pack $Version for EDA & ML Intelligence Workbench (Windows 64-bit, needs v$AppVersion or newer)
=============================================================================================

Turns on Group similar texts, Check labels and the model comparison of the Model advisor (Data menu),
and reading PDF files. No installation, administrator rights or internet needed.

1. Close the app.
2. Unzip this file into the folder that contains EDAWorkbench.exe, so that the folder looks like this:
       EDAWorkbench.exe
       aipack\python\python.exe
   (Windows "Extract all" suggests a new folder: change it to the app's folder.)
3. Start the app. The features above are now available (Help -> System check lists them). PDF files:
   text only, scanned pages are not read. The first run takes longer.

To remove the pack, close the app and delete the aipack folder.

The AI assistant (Explain and Recommend, Qwen3-4B) is not in this pack: it is about 2.5 GB. To download it,
use Help -> Install local assistant in the app (needs the internet once and 8 GB RAM).

Privacy: your texts stay on this PC. The pack contains no network client, and its ONNX Runtime files
import no Windows networking DLL. ONNX Runtime can write local Windows trace events (ETW). The worker turns
off the optional ones, but a short start-up event may still be written. Whether Windows itself collects
such events depends on your Windows diagnostic settings.

Licences: NOTICE.txt and licenses\.
"@ | Set-Content -Encoding UTF8 "$Pack\README.txt"

# 5. Nothing that must not ship, and no networking in ONNX Runtime
$bad = @(Get-ChildItem $Pack -Recurse -File | Where-Object {
        $_.Name -match '(?i)^(libiomp|mkl|torch|c10).*\.(dll|pyd|lib)$' -or $_.FullName -match '(?i)\\site-packages\\(torch|torchvision|transformers|huggingface_hub|hf_xet|httpx2?|pip)\\' })
if ($bad.Count) { throw "must not be in the pack: $(($bad | Select-Object -First 5 | ForEach-Object { $_.FullName.Substring($Pack.Length) }) -join ', ')" }
$dumpbin = Join-Path (Split-Path (Get-Command cl.exe).Source) 'dumpbin.exe'
$ort = @(Get-ChildItem "$site\onnxruntime\capi\*" -Include *.dll, *.pyd)
if ($ort.Count -lt 2) { throw 'ONNX Runtime binaries not found' }
foreach ($f in $ort) {
    $net = & $dumpbin /nologo /dependents $f.FullName | Where-Object { $_ -match '(?i)^\s+(winhttp|wininet|ws2_32|wsock32|urlmon|libcurl\S*)\.dll\s*$' }
    if ($net) { throw "$($f.Name) imports $($net.Trim() -join ', '): it could send telemetry (docs/DEPENDENCIES.md)" }
}
Write-Host "[aipack] checks ok: no forbidden files, $($ort.Count) ONNX Runtime binaries without networking imports"

# The SBOM (v1.4c): it stops on a program file that belongs to no component and on a package without a licence
Invoke-Lane 'sbom' "$Pack\python\python.exe" ("-I -B -X utf8 `"$Root\scripts\make_sbom.py`" aipack --folder `"$Pack`" --version $Version " +
    "--cpython-header `"$src\include\patchlevel.h`" --out `"$Pack\licenses\SBOM.cdx.json`"") $lane 600
Copy-Item "$Pack\licenses\SBOM.cdx.json" "$Out\sbom-v$Version-aipack.cdx.json"

# No paths of this PC in the text files (docs/TEST_PLAN.md S12). The exe has its own test (app_has_no_dev_paths).
foreach ($file in Get-ChildItem $Pack -Recurse -File | Where-Object { $_.Extension -in '.py', '.md', '.txt', '.json', '.lock', '.edaproj', '.csv' }) {
    if ($file.Length -gt 20MB) { continue }
    $text = [IO.File]::ReadAllText($file.FullName).Replace('\\', '/').Replace('\', '/')
    foreach ($bad in $Root, $Tools, $env:USERPROFILE) {
        if ($text.IndexOf($bad.Replace('\', '/'), [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$($file.FullName) contains the path $bad of this PC" }
    }
}

# 6. Zip
if (Test-Path $Zip) { Remove-Item -Force $Zip }
& (Join-Path $PSScriptRoot 'sign_manifest.ps1') $Pack  # v1.5 Z8b: the app refuses a changed pack
Invoke-Lane 'zip' $Tar "-a -c -f `"$Zip`" -C `"$Stage`" aipack" $lane

# 7. Smoke test from both zips, as a user would unzip them
$smoke = Join-Path $Root 'build\aipack-smoke'
if (Test-Path $smoke) { Remove-Item -Recurse -Force $smoke }
$userProfile = Join-Path $smoke 'profile'
New-Item -ItemType Directory -Force "$smoke\app", "$userProfile\Local", "$userProfile\Roaming", "$userProfile\Temp" | Out-Null
Invoke-Lane 'unzip-app' $Tar "-x -f `"$AppZip`" -C `"$smoke\app`"" $lane
$app = (Get-ChildItem "$smoke\app" -Recurse -Filter EDAWorkbench.exe | Select-Object -First 1).DirectoryName
Invoke-Lane 'unzip-pack' $Tar "-x -f `"$Zip`" -C `"$app`"" $lane
$csv = Join-Path $app 'samples\sample_tickets.csv'
if (-not (Test-Path $csv)) { throw "$csv is missing in the app package" }
# a one-page PDF (startxref 0, no cross-reference table: pypdf rebuilds the table)
$stream = 'BT /F1 12 Tf 20 100 Td (The parcel arrived late) Tj ET'
$pdfDir = Join-Path $smoke 'pdf'
New-Item -ItemType Directory -Force $pdfDir | Out-Null
$pdfText = @('%PDF-1.4', '1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj', '2 0 obj << /Type /Pages /Kids [3 0 R] /Count 1 >> endobj',
    '3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >> endobj',
    "4 0 obj << /Length $($stream.Length) >>", 'stream', $stream, 'endstream endobj',
    '5 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> endobj', 'trailer << /Size 6 /Root 1 0 R >>', 'startxref', '0', '%%EOF') -join "`n"
[IO.File]::WriteAllText("$pdfDir\letter.pdf", $pdfText, [Text.Encoding]::ASCII)
@{ files = @("$pdfDir\letter.pdf"); output_path = "$pdfDir\pages.parquet"; cancel_file = "$pdfDir\cancel" } | ConvertTo-Json |
    Set-Content -Encoding ascii "$pdfDir\manifest.json"
[IO.File]::WriteAllText("$pdfDir\check.py", "import sys, pyarrow.parquet as pq`nrows = pq.read_table(sys.argv[1]).to_pylist()`n" +
    "assert len(rows) == 1 and rows[0]['text'].strip() == 'The parcel arrived late', rows`n", [Text.Encoding]::ASCII)
$report = Join-Path $LogDir "aipack-smoke-$Stamp.json"
$testLane = Get-Lane 'test'   # before the environment changes: it reads the real profile
$saved = @{}
$clean = @{
    PATH = "$env:SystemRoot\System32;$env:SystemRoot"; QT_QPA_PLATFORM = 'offscreen'; QT_PLUGIN_PATH = $null
    USERPROFILE = $userProfile; LOCALAPPDATA = "$userProfile\Local"; APPDATA = "$userProfile\Roaming"
    TEMP = "$userProfile\Temp"; TMP = "$userProfile\Temp"; EDA_TOOLS_ROOT = $null; PYTHONPATH = $null; PYTHONHOME = $null
    HTTP_PROXY = $null; HTTPS_PROXY = $null; ALL_PROXY = $null
}
foreach ($k in $clean.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $clean[$k]) }
try {
    Invoke-Lane 'smoke' "$app\EDAWorkbench.exe" ("--workspace `"$smoke\ws`" --resource-profile low-spec --no-assistant " +
        "--smoke-texts `"$csv`" --smoke-report `"$report`"") $testLane 700
    Invoke-Lane 'smoke-selfcheck' "$app\EDAWorkbench.exe" ("--workspace `"$smoke\ws-check`" --no-assistant --selfcheck " +
        "--selfcheck-report `"$smoke\selfcheck.txt`"") $testLane 300
    Invoke-Lane 'smoke-features' "$app\aipack\python\python.exe" "-I -X utf8 `"$Root\scripts\aipack_smoke.py`" `"$app\aipack`" `"$smoke\features`"" $testLane 1200
    Invoke-Lane 'smoke-pdf' "$app\aipack\python\python.exe" "-I -X utf8 `"$app\aipack\python_label_worker\pdf_job.py`" `"$pdfDir\manifest.json`"" $testLane 120
    Invoke-Lane 'smoke-pdf-check' "$app\aipack\python\python.exe" "-I -X utf8 `"$pdfDir\check.py`" `"$pdfDir\pages.parquet`"" $testLane 120
} finally {
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
}
$check = Get-Content "$smoke\selfcheck.txt" -Raw
foreach ($want in 'Result: OK', 'AI pack: installed', 'available  Group similar texts', 'available  Read PDF files', 'available  Check labels', 'available  Compare models') {
    if (-not $check.Contains($want)) { throw "the system check with the pack does not say '$want':`n$check" }
}
Copy-Item "$smoke\selfcheck.txt" "$Out\selfcheck-v$AppVersion-with-aipack.txt"
Get-Content (Join-Path $LogDir "aipack-smoke-features-$Stamp.log") | Where-Object { $_ -like '`[smoke`]*' } | ForEach-Object { Write-Host $_ }
$r = Get-Content $report -Raw | ConvertFrom-Json
if (-not $r.passed) { throw "AI pack smoke test failed: $($r.error) (report: $report)" }
Copy-Item $report "$Out\smoke-report-v$Version-aipack.json"
Write-Host "[aipack] smoke passed: $($r.rows) rows grouped and a PDF read with the pack from $app\aipack"
$size = [math]::Round((Get-Item $Zip).Length / 1MB, 1)
$unpacked = [math]::Round((Get-ChildItem $Pack -Recurse -File | Measure-Object Length -Sum).Sum / 1MB)
Write-Host "[aipack] $Zip ($size MB, $unpacked MB unpacked, SHA-256 $((Get-FileHash -Algorithm SHA256 $Zip).Hash.ToLower()))"
