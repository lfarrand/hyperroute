# Serialize the track-mask and fused via experiments behind their respective prerequisites.
param([switch]$FusedVia, [switch]$PlanarBounds, [switch]$RekeyScan, [switch]$RekeyBits, [switch]$EarlyBound)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (([int]$PlanarBounds.IsPresent + [int]$FusedVia.IsPresent + [int]$RekeyScan.IsPresent + [int]$RekeyBits.IsPresent + [int]$EarlyBound.IsPresent) -gt 1) { throw 'Select one study' }
$prior = if ($EarlyBound) { '../native-indexed-expanded-fence-v1' } elseif ($RekeyBits) { '../native-indexed-winner-lane-v1' } elseif ($RekeyScan) { '../native-indexed-packed-min-v1' } elseif ($PlanarBounds) { '../native-via-fused-writes-v1' } elseif ($FusedVia) { '../native-coarse-flags-all29-v1' } else { '../native-live-squares-v1' }
$priorScript = if ($EarlyBound) { 'after-bitmap.ps1' } elseif ($RekeyBits) { 'after-planar.ps1 -PredictLane' } elseif ($RekeyScan) { 'after-planar.ps1 -PackedMin' } elseif ($PlanarBounds) { 'after-live.ps1 -FusedVia' } elseif ($FusedVia) { 'remaining-study.ps1' } else { 'after-flags.ps1' }
$previous = [int](Get-Content "$prior/work.pid")
$proc = Get-CimInstance Win32_Process -Filter "ProcessId=$previous"
if ($proc -and $proc.CommandLine -like "*-File $priorScript*") {
    Wait-Process -Id $previous -ErrorAction SilentlyContinue
}
if ($EarlyBound) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Expanded fence timings finished') -or
        @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Fence study incomplete' }
    foreach ($pin in (Get-Content prepared-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Early-bound source changed: $($pin.Path)" }
    }
} elseif ($RekeyBits) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Predicted lane timings finished') -or
        @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Predicted lane study incomplete' }
    foreach ($pin in (Get-Content prepared-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Bitmap experiment source changed: $($pin.Path)" }
    }
} elseif ($RekeyScan) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Packed minimum timings finished') -or
        @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Packed minimum study incomplete' }
    foreach ($pin in (Get-Content prepared-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Rekey experiment source changed: $($pin.Path)" }
    }
} elseif ($PlanarBounds) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Fused via timing screen finished') -or
        @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Fused via suite incomplete' }
} elseif ($FusedVia) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Remaining 26 coarse-flag boards finished timing') -or
        @(Get-Content "$prior/timings/runs.jsonl").Count -ne 312) { throw 'Preceding board suite incomplete' }
} else {
    foreach ($tag in 'audit','control-1','gpu-1','gpu-2','control-2','control-3','gpu-3') {
        $row = Get-Content "$prior/runs/$tag/checked.json" -Raw | ConvertFrom-Json
        if ($row.session -ne '4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7') { throw "Prior row incomplete: $tag" }
    }
}
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,residency -ErrorAction SilentlyContinue) { throw 'Timed process active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $python = 'C:/Python311/python.exe'
    foreach ($pin in (Get-Content "$night/install-pins.json" -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Nightly installation changed: $($pin.Path)" }
    }
    & "$install/enable-sdk.ps1"
    $control = "$install/hyperroute.exe"
    if ($RekeyBits) {
        $control = '../native-rekey-scan-v1/candidate/hyperroute.exe'
        foreach ($pin in (Get-Content ../native-rekey-scan-v1/candidate-pins.json -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Scan-only control changed: $($pin.Path)" }
        }
    }
    $module = 'hr_gpu_hip.dll'
    $runtime = @('amdhip64_7.dll','amd_comgr.dll')
    $saved = '../native-deferred-all29/src'
    $suite = "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py"
    foreach ($arm in 'audit','candidate') {
        $src = "$arm-src"
        if (!(Test-Path "$arm-pins.json")) {
            if ((Test-Path "$arm-checks") -or (Test-Path timings)) { throw "Missing $arm pins for existing trials" }
            if ((Get-FileHash "$night/src/src/router_search.cpp").Hash -ne '5FE3A00FDD92F90F55CC18944B74DF1296503E53D2CBE1D646101851080BC4B0') { throw 'Owner source changed' }
            New-Item -Type Directory $src,$arm -Force | Out-Null
            Copy-Item "$night/src/*" $src -Recurse -Force
            $switches = @()
            if ($arm -eq 'audit') { $switches += '--audit' }
            if ($RekeyBits) {
                & $python experiment/prepare.py $src
                if ($LASTEXITCODE) { throw 'Scan preparation failed' }
            }
            $prepare = if ($RekeyBits) { 'experiment/prepare_bits.py' } elseif ($EarlyBound) { 'experiment/early_bound.py' } elseif ($PlanarBounds -or $RekeyScan) { 'experiment/prepare.py' } elseif ($FusedVia) { 'experiment/fused_via_hip.py' } else { 'experiment/integrate.py' }
            & $python $prepare $src @switches
            if ($LASTEXITCODE) { throw 'Private source preparation failed' }
            if (!$PlanarBounds -and !$RekeyScan -and !$RekeyBits -and !$EarlyBound) {
                $kernel = if ($FusedVia) { "$src/src/fused_via.hip" } else { 'experiment/board_masks.hip' }
                $outputDll = if ($FusedVia) { 'via-fused.dll' } else { 'board-masks.dll' }
                & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++17 -O3 --offload-arch=gfx1201 -shared $kernel -o "$arm/$outputDll"
                if ($LASTEXITCODE) { throw 'Board mask HIP build failed' }
            }
            cmake -S $src -B "$arm-build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip "-DKR_ROCM_ROOT=$env:HIP_PATH" -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
            if ($LASTEXITCODE) { throw 'CMake configure failed' }
            cmake --build "$arm-build" --target hyperroute --parallel 8
            if ($LASTEXITCODE) { throw 'Router build failed' }
            Copy-Item "$arm-build/hyperroute.exe" $arm
            foreach ($name in @($module)+$runtime) { Copy-Item "$install/$name" $arm }
            Get-ChildItem $arm -File | Get-FileHash | ConvertTo-Json | Set-Content -Encoding ASCII "$arm-pins.json"
        }
        foreach ($pin in (Get-Content "$arm-pins.json" -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Candidate artifact changed: $($pin.Path)" }
        }
        foreach ($name in @($module)+$runtime) {
            if ((Get-FileHash "$arm/$name").Hash -ne (Get-FileHash "$install/$name").Hash) { throw "Control runtime differs: $name" }
        }
        & $python -u $suite "$arm/hyperroute.exe" hip "$saved/inputs" "$arm-checks" --boards ecc83-pp StickHub video --resume
        if ($LASTEXITCODE) { throw "$arm correctness screen failed" }
    }
    if ($RekeyScan) {
        & $python experiment/audit.py audit-checks hip rekeys.json
        if ($LASTEXITCODE) { throw 'Rekey survivor audit failed' }
    }
    if ($RekeyBits) {
        & $python experiment/check_bits.py audit-checks ../native-rekey-scan-v1/audit-checks hip rekeys.json
        if ($LASTEXITCODE) { throw 'Bitmap audit failed' }
    }
    & $python -u "$night/src/experiments/native_gpu/bench.py" $control "$saved/inputs" timings hip ecc83-pp StickHub video --compare-router candidate/hyperroute.exe --resume
    if ($LASTEXITCODE) { throw 'Board mask timing screen failed' }
    if ($EarlyBound) { 'Early bound timing screen finished' } elseif ($RekeyBits) { 'Rekey bitmap timing screen finished' } elseif ($RekeyScan) { 'Rekey scan timing screen finished' } elseif ($PlanarBounds) { 'Planar bound timing screen finished' } elseif ($FusedVia) { 'Fused via timing screen finished' } else { 'Board mask timing screen finished' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
