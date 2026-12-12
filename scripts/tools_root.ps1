# Prints the tools root (vcpkg, Qt, Qwt, llama.cpp, the local models): $env:EDA_TOOLS_ROOT, else the
# first folder named "tools" with a vcpkg folder in it, next to the repository or in any folder above it
# (the same rule as cmake/ToolsRoot.cmake). No path of a particular PC is written here.
if ($env:EDA_TOOLS_ROOT) { return $env:EDA_TOOLS_ROOT }
$dir = Split-Path -Parent $PSScriptRoot
while ($dir) {
    $candidate = Join-Path $dir 'tools'
    if (Test-Path (Join-Path $candidate 'vcpkg')) { return ($candidate -replace '\\', '/') }
    $up = Split-Path -Parent $dir
    if (-not $up -or $up -eq $dir) { break }
    $dir = $up
}
return ((Join-Path (Split-Path -Parent $PSScriptRoot) '..\tools') -replace '\\', '/')
