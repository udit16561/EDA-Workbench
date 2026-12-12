# Verifies every installed dependency by building and running the standalone
# checks in tests/dependency (ctest label 'deps') and the Python worker tests.
# Strictly sequential, one compile job, every heavy step under the memory guard.
#
#   .\scripts\verify_dependencies.ps1
#
# Results: <tools>/logs/verify-*.log and build/release/depcheck-out/.
param([int] $MinFreeMB = 300, [string] $Preset = 'release')
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
. (Join-Path $PSScriptRoot 'dev_env.ps1') | Out-Null
$LogDir = Join-Path $env:EDA_TOOLS_ROOT 'logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$Guard = Join-Path $PSScriptRoot 'run_guarded.ps1'
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$results = [ordered]@{}

function Step([string] $Name, [string] $Exe, [string] $Arguments) {
    $log = Join-Path $LogDir "verify-$Name-$Stamp.log"
    Write-Host "== $Name"
    & $Guard -Log $log -MinFreeMB $MinFreeMB -Exe $Exe -Arguments $Arguments | Out-Null
    $rc = $LASTEXITCODE
    $results[$Name] = @{ rc = $rc; log = $log }
    if ($rc -eq 99) { throw "$Name stopped by the memory guard. See $log" }
    Write-Host ("   exit code {0}  ({1})" -f $rc, $log)
    return $rc
}

$venvPy = Join-Path $Root 'python_worker/.venv/Scripts/python.exe'
if (Test-Path $venvPy) { $env:EDA_WORKER_PYTHON = $venvPy; $env:EDA_WORKER_SRC = Join-Path $Root 'python_worker/src' }
$cmake = (Get-Command cmake).Source
$ctest = (Get-Command ctest).Source
$env:CMAKE_BUILD_PARALLEL_LEVEL = '1'
if ((Step 'configure' $cmake "--preset $Preset") -ne 0) { throw 'CMake configure failed' }
if ((Step 'build-depchecks' $cmake "--build --preset $Preset --target dependency_checks -j 1") -ne 0) { throw 'dependency checks failed to compile' }
Step 'ctest-deps' $ctest "--preset $Preset -L deps -j 1 --output-on-failure" | Out-Null
# Worker integration tests are a separate stage (label 'worker'); run with: ctest --preset release -L worker -j 1

$out = Join-Path $Root "build/$Preset/depcheck-out"
$py = Join-Path $Root 'python_worker/.venv/Scripts/python.exe'
if (Test-Path $py) {
    $env:PYTHONPATH = Join-Path $Root 'python_worker/src'
    $env:EDA_NATIVE_IPC = Join-Path $out 'depcheck_native.arrow'
    $env:EDA_NATIVE_PARQUET = Join-Path $out 'depcheck_zstd.parquet'
    $env:EDA_INTERCHANGE_DIR = $out
    # Each step is a separate, sequential process so memory peaks stay isolated.
    Step 'pip-check' $py '-m pip check' | Out-Null
    foreach ($m in 'numpy', 'scipy', 'sklearn', 'xgboost', 'lightgbm', 'catboost', 'imblearn', 'optuna', 'pyarrow') {
        Step "import-$m" $py "-c `"import $m, sys; print('$m', $m.__version__, sys.version.split()[0])`"" | Out-Null
    }
    Step 'pytest-ml' $py '-m pytest -q -rs -c python_worker/pytest.ini python_worker/tests' | Out-Null
    # Reverse direction of the interchange check: files written by pyarrow, verified natively.
    Step 'interchange-verify-native' (Join-Path $Root "build/$Preset/bin/dep_interchange.exe") "verify `"$out`"" | Out-Null
    Step 'pytest-torch' $py '-m pytest -q -rs -c python_worker/pytest.ini -m torch python_worker/tests' | Out-Null
    Step 'worker-selftest-torch' $py "-m eda_worker --selftest --with-torch --arrow-ipc `"$($env:EDA_NATIVE_IPC)`"" | Out-Null
} else {
    $results['python-tests'] = @{ rc = 'missing venv'; log = '' }
}

Write-Host "`nSummary:"
$failed = $false
foreach ($k in $results.Keys) {
    $rc = $results[$k].rc
    if ($rc -ne 0) { $failed = $true }
    Write-Host ("  {0,-18} {1}" -f $k, $(if ($rc -eq 0) { 'PASS' } else { "FAIL ($rc)" }))
}
exit $(if ($failed) { 1 } else { 0 })
