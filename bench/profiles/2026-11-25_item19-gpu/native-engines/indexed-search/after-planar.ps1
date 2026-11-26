param([switch]$PackedMin, [switch]$LazyState, [switch]$SeedList, [switch]$PredictLane)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (([int]$PackedMin.IsPresent + [int]$LazyState.IsPresent + [int]$SeedList.IsPresent + [int]$PredictLane.IsPresent) -gt 1) { throw 'Select one study' }
$prior = if ($PredictLane) { '../native-indexed-seed-list-v1' } elseif ($SeedList) { '../native-edge-miss-time-v1' } elseif ($LazyState) { '../native-rekey-scan-v1' } elseif ($PackedMin) { '../native-indexed-private-root-v1' } else { '../native-planar-bounds-v1' }
$priorScript = if ($PredictLane) { 'after-planar.ps1 -SeedList' } elseif ($SeedList) { 'after-lazy.ps1' } elseif ($LazyState) { 'after-live.ps1 -RekeyScan' } elseif ($PackedMin) { 'after-planar.ps1' } else { 'after-live.ps1 -PlanarBounds' }
$job = [int](Get-Content "$prior/work.pid")
$p = Get-CimInstance Win32_Process -Filter "ProcessId=$job"
if ($p -and $p.CommandLine -like "*-File $priorScript*") {
    Wait-Process -Id $job -ErrorAction SilentlyContinue
}
if ($PredictLane) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Seed list timings finished') -or
        @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Seed list study incomplete' }
} elseif ($SeedList) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Geometry miss sampling finished')) { throw 'Edge sampling incomplete' }
    foreach ($n in 0,1,2) {
        $check = Get-Content "$prior/checked-$n.json" -Raw | ConvertFrom-Json
        if ($check.round -ne $n -or $check.misses -ne 1867939) { throw "Invalid edge sample $n" }
    }
} elseif ($LazyState) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Rekey scan timing screen finished') -or
        @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Rekey scan timing incomplete' }
} elseif ($PackedMin) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Private-root timings finished') -or
        @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Private-root study incomplete' }
} elseif (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Planar bound timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Preceding planar timings incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing mutex busy' }
try {
    if (Get-Process hyperroute,residency,control,private,packed,lazy,seeds,predict,indexed-hip -ErrorAction SilentlyContinue) { throw 'Timed process active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    foreach ($pin in (Get-Content ../native-nightly-20261126/install-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Nightly pin changed: $($pin.Path)" }
    }
    foreach ($pin in (Get-Content source-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Source pin changed: $($pin.Path)" }
    }
    $src = 'native-engines/indexed-search'
    $candidate = if ($PredictLane) { 'predict' } elseif ($SeedList) { 'seeds' } elseif ($LazyState) { 'lazy' } elseif ($PackedMin) { 'packed' } else { 'private' }
    if (!(Test-Path pins.json)) {
        if (Test-Path runs) { throw 'Existing study without binary pins' }
        & "$night/enable-sdk.ps1"
        foreach ($arm in 'control',$candidate) {
            if (($PackedMin -or $LazyState -or $SeedList) -and $arm -eq 'control') {
                $base = if ($SeedList) { '../native-indexed-lazy-state-v1' } elseif ($LazyState) { '../native-indexed-packed-min-v1' } else { $prior }
                $image = if ($SeedList) { 'lazy.exe' } elseif ($LazyState) { 'packed.exe' } else { 'private.exe' }
                $priorPin = Get-Content "$base/runs/settings.json" -Raw | ConvertFrom-Json
                foreach ($n in 'amdhip64_7.dll','amd_comgr.dll') {
                    if ((Get-FileHash "$night/$n").Hash -ne $priorPin.images.$n) { throw "Previous runtime differs: $n" }
                }
                if ((Get-FileHash "$base/$image").Hash -ne $priorPin.images.$image) { throw "Previous control changed: $image" }
                Copy-Item "$base/$image" control.exe
                continue
            }
            $flags = @()
            if ($PredictLane -or $arm -ne 'control') { $flags += '-DHR_INDEXED_PRIVATE_ROOT' }
            if ($PredictLane -or $PackedMin -or $LazyState -or $SeedList) { $flags += '-DHR_INDEXED_PACKED_MIN' }
            if ($PredictLane -and $arm -eq 'predict') { $flags += '-DHR_INDEXED_PREDICT_LANE' }
            if ($LazyState -or $SeedList) { $flags += '-DHR_INDEXED_LAZY_STATE' }
            if ($SeedList) { $flags += '-DHR_INDEXED_SEED_LIST' }
            & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 @flags "$src/check_hip.hip" -o "$arm.exe"
            if ($LASTEXITCODE) { throw "HIP build failed: $arm" }
        }
        Copy-Item "$night/amdhip64_7.dll","$night/amd_comgr.dll" .
        Get-FileHash control.exe,"$candidate.exe",amdhip64_7.dll,amd_comgr.dll | ConvertTo-Json | Set-Content -Encoding ASCII pins.json
    }
    foreach ($pin in (Get-Content pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Image pin changed: $($pin.Path)" }
    }
    $auditArgs = @()
    if ($SeedList) { $auditArgs = @('--control-audit','../native-indexed-lazy-state-v1/runs') }
    & C:/Python311/python.exe -u "$src/root_screen.py" . ../native-forward/data ../native-hip-mapped-v1/refill-replay/weighted expected.json runs --candidate $candidate @auditArgs
    if ($LASTEXITCODE) { throw 'Private-root screen failed' }
    if ($PredictLane) { 'Predicted lane timings finished' } elseif ($SeedList) { 'Seed list timings finished' } elseif ($LazyState) { 'Lazy state timings finished' } elseif ($PackedMin) { 'Packed minimum timings finished' } else { 'Private-root timings finished' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
