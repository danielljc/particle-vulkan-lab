param([switch]$CpuOnly, [switch]$BuildOnly)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$build = Join-Path $root "build-windows"
$gpu = if ($CpuOnly) { "OFF" } else { "ON" }
if (!$CpuOnly -and !$env:VULKAN_SDK) {
    throw "Install the Vulkan SDK and open a new shell, or pass -CpuOnly."
}
cmake -S $root -B $build -G "Visual Studio 17 2022" -A x64 "-DPARTICLE_VULKAN=$gpu"
if ($LASTEXITCODE) { throw "CMake configuration failed" }
cmake --build $build --config Release --parallel 4
if ($LASTEXITCODE) { throw "C++ build failed" }
if (!$BuildOnly) {
    ctest --test-dir $build -C Release -V --output-on-failure
    if ($LASTEXITCODE) { throw "Tests failed" }
}
