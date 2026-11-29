# Serialize private radix screens using the same owner-field control and pricing runtime.
param([switch]$BatchRefill)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = if ($BatchRefill) { '../native-retained-pivot-v1' } else { '../native-early-bound-v1' }
$priorScript = if ($BatchRefill) { 'after-early-bound.ps1' } else { 'after-live.ps1 -EarlyBound' }
$marker = if ($BatchRefill) { 'Retained pivot timing screen finished' } else { 'Early bound timing screen finished' }
$previous = [int](Get-Content "$prior/work.pid")
$proc = Get-CimInstance Win32_Process -Filter "ProcessId=$previous"
if ($proc -and $proc.CommandLine -like "*-File $priorScript*") {
    Wait-Process -Id $previous -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -Pattern $marker -SimpleMatch) -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw "Preceding screen incomplete: $prior" }

function Confirm-Pins($file) {
    foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash -LiteralPath $pin.Path).Hash -ne $pin.Hash) { throw "File changed: $($pin.Path)" }
    }
}
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing host occupied' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,residency -ErrorAction SilentlyContinue) { throw 'Timed process active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $saved = '../native-deferred-all29/src'
    $python = 'C:/Python311/python.exe'
    Confirm-Pins 'source-pins.json'
    Confirm-Pins "$night/install-pins.json"
    & "$install/enable-sdk.ps1"
    $images = @('hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll')
    if (!(Test-Path 'candidate-pins.json')) {
        if ((Test-Path 'checks') -or (Test-Path 'timings')) { throw 'Missing binary pins for existing rows' }
        if ((Get-FileHash "$night/src/src/astar_heap.hpp").Hash -ne 'E47BA48348EA1DDAC4D148EE039B5E49739E1DE5BE4BF87FE6069ED694E90CDB') { throw 'Control heap changed' }
        New-Item -ItemType Directory -Force source,candidate | Out-Null
        Copy-Item "$night/src/*" source -Force -Recurse
        Copy-Item 'astar_heap.hpp' 'source/src/astar_heap.hpp' -Force
        cmake -S source -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip "-DKR_ROCM_ROOT=$env:HIP_PATH" -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
        if ($LASTEXITCODE) { throw 'Configure failed' }
        cmake --build build --target hyperroute --parallel 8
        if ($LASTEXITCODE) { throw 'Build failed' }
        Copy-Item build/hyperroute.exe candidate
        foreach ($name in $images) { Copy-Item "$install/$name" candidate }
        Get-ChildItem candidate -File | Get-FileHash | ConvertTo-Json | Set-Content -Encoding ASCII candidate-pins.json
    }
    Confirm-Pins 'candidate-pins.json'
    foreach ($name in $images) {
        if ((Get-FileHash "candidate/$name").Hash -ne (Get-FileHash "$install/$name").Hash) { throw "Runtime differs: $name" }
    }
    $suite = "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py"
    & $python -u $suite candidate/hyperroute.exe hip "$saved/inputs" checks --boards ecc83-pp StickHub video --resume
    if ($LASTEXITCODE) { throw 'HIP scalar checks failed' }
    & $python -u "$night/src/experiments/native_gpu/bench.py" "$install/hyperroute.exe" "$saved/inputs" timings hip ecc83-pp StickHub video --compare-router candidate/hyperroute.exe --resume
    if ($LASTEXITCODE) { throw 'Whole-route comparison failed' }
    if ($BatchRefill) { 'Batch refill timing screen finished' } else { 'Retained pivot timing screen finished' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
