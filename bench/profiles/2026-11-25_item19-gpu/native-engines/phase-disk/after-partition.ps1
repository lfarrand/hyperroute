# Two independent private owner-field builds, with and without the per-call oracle.
param([switch]$BoundedNeighbour, [switch]$CombinedFlags, [switch]$TerminalBox, [switch]$ViaEmpty, [switch]$ChanceTiles)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (([int]$CombinedFlags.IsPresent + [int]$BoundedNeighbour.IsPresent + [int]$TerminalBox.IsPresent + [int]$ViaEmpty.IsPresent + [int]$ChanceTiles.IsPresent) -gt 1) {
    throw 'Select one experiment'
}
if ($ChanceTiles) {
    $prior = '../native-via-empty-v1'
    $script = 'after-partition.ps1'
    $marker = 'Previously empty via screen finished'
    $journal = 'timings/runs.jsonl'
    $expected = 36
    $instrument = 'chance_tiles.py'
} elseif ($ViaEmpty) {
    $prior = '../native-window-clock-v1'
    $script = 'after-bounded-all29.ps1'
    $marker = 'Video window measurements finished'
    $journal = 'timings/runs.jsonl'
    $expected = 6
    $instrument = 'via_dominance.py'
} elseif ($TerminalBox) {
    $prior = '../native-combined-flags-reject-v1'
    $script = 'after-partition.ps1'
    $marker = 'Combined flags and cached rejection screen finished'
    $journal = 'timings/runs.jsonl'
    $expected = 36
    $instrument = 'terminal_box.py'
} elseif ($CombinedFlags) {
    $prior = '../native-bounded-neighbour-v1'
    $script = 'after-partition.ps1'
    $marker = 'Bounded neighbour timing screen finished'
    $journal = 'timings/runs.jsonl'
    $expected = 36
    $instrument = 'phase-disk/combined.py'
} elseif ($BoundedNeighbour) {
    $prior = '../native-phase-disk-v1'
    $script = 'after-partition.ps1'
    $marker = 'Phase disk timing screen finished'
    $journal = 'timings/runs.jsonl'
    $expected = 36
    $instrument = 'bounded_neighbour.py'
} else {
    $prior = '../native-refill-partition-v1'
    $script = 'after-all29.ps1'
    $marker = 'Radix partition trials finished'
    $journal = 'runs/runs.jsonl'
    $expected = 192
    $instrument = 'instrument.py'
}
$wrapper = [int](Get-Content "$prior/work.pid")
$proc = Get-CimInstance Win32_Process -Filter "ProcessId=$wrapper"
if ($proc -and $proc.CommandLine -like "*-File $script*") {
    Wait-Process -Id $wrapper -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -Pattern $marker -SimpleMatch) -or
    @(Get-Content "$prior/$journal").Count -ne $expected) { throw "Preceding study incomplete: $prior" }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing host occupied' }
function Confirm-Pins($file) {
    foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash -LiteralPath $pin.Path).Hash -ne $pin.Hash) { throw "Changed input: $($pin.Path)" }
    }
}
try {
    if (Get-Process -Name hyperroute,refill-hip,queue,residency,sample,sample-v2 -ErrorAction SilentlyContinue) {
        throw 'Timed process active'
    }
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $saved = '../native-deferred-all29/src'
    $python = 'C:/Python311/python.exe'
    Confirm-Pins 'source-pins.json'
    Confirm-Pins "$night/install-pins.json"
    Confirm-Pins "$night/sdk-pins.json"
    & "$install/enable-sdk.ps1"
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    foreach ($arm in 'audit','release') {
        if (!(Test-Path "$arm/pins.json")) {
            if (Test-Path $arm) { throw "Partial build requires inspection: $arm" }
            New-Item -ItemType Directory "$arm/source","$arm/image" | Out-Null
            Copy-Item "$night/src/*" "$arm/source" -Recurse -Force
            $argsForArm = @($instrument,"$arm/source")
            if ($arm -eq 'audit') { $argsForArm += '--audit' }
            & $python @argsForArm
            if ($LASTEXITCODE) { throw 'Instrumentation failed' }
            cmake -S "$arm/source" -B "$arm/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip "-DKR_ROCM_ROOT=$env:HIP_PATH" -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
            if ($LASTEXITCODE) { throw 'Configure failed' }
            cmake --build "$arm/build" --target hyperroute --parallel 8
            if ($LASTEXITCODE) { throw 'Build failed' }
            Copy-Item "$arm/build/hyperroute.exe" "$arm/image"
            foreach ($name in 'hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll') { Copy-Item "$install/$name" "$arm/image" }
            Get-ChildItem "$arm/image" -File | Get-FileHash | ConvertTo-Json | Set-Content -Encoding ASCII "$arm/pins.json"
        }
        Confirm-Pins "$arm/pins.json"
        foreach ($name in 'hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll') {
            if ((Get-FileHash "$arm/image/$name").Hash -ne (Get-FileHash "$install/$name").Hash) { throw "Runtime differs: $name" }
        }
        & $python -u "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py" "$arm/image/hyperroute.exe" hip "$saved/inputs" "$arm/checks" --boards ecc83-pp StickHub video --resume
        if ($LASTEXITCODE) { throw 'Radeon reference checks failed' }
    }
    & $python -u "$night/src/experiments/native_gpu/bench.py" "$install/hyperroute.exe" "$saved/inputs" timings hip ecc83-pp StickHub video --compare-router release/image/hyperroute.exe --resume
    if ($LASTEXITCODE -or @(Get-Content timings/runs.jsonl).Count -ne 36) { throw 'Whole-route timings incomplete' }
    if ($ChanceTiles) { 'Second chance node layout screen finished' }
    elseif ($ViaEmpty) { 'Previously empty via screen finished' }
    elseif ($TerminalBox) { 'Terminal box timing screen finished' }
    elseif ($CombinedFlags) { 'Combined flags and cached rejection screen finished' }
    elseif ($BoundedNeighbour) { 'Bounded neighbour timing screen finished' }
    else { 'Phase disk timing screen finished' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
