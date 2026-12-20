# Profile the geometry portion of exact default-class cache misses on the field-enabled router.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-indexed-lazy-state-v1'
$job = [int](Get-Content "$prior/work.pid")
$p = Get-CimInstance Win32_Process -Filter "ProcessId=$job"
if ($p -and $p.CommandLine -like '*-File after-planar.ps1 -LazyState*') {
    Wait-Process -Id $job -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Lazy state timings finished') -or
    @(Get-ChildItem "$prior/runs" -Filter '*-*-*.json').Count -ne 28) { throw 'Preceding study incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing mutex held' }
try {
    if (Get-Process hyperroute,private,packed,lazy,control -ErrorAction SilentlyContinue) { throw 'Timing process active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $python = 'C:/Python311/python.exe'
    foreach ($file in 'source-pins.json',"$night/install-pins.json") {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Pin changed: $($pin.Path)" }
        }
    }
    if (!(Test-Path pins.json)) {
        if (Get-ChildItem -Name -Filter 'round-*') { throw 'Existing measurements without pins' }
        if ((Get-FileHash "$night/src/src/router_search.cpp").Hash -ne '5FE3A00FDD92F90F55CC18944B74DF1296503E53D2CBE1D646101851080BC4B0') { throw 'Router source changed' }
        & "$install/enable-sdk.ps1"
        New-Item -Type Directory -Force private-src,image | Out-Null
        Copy-Item "$night/src/*" private-src -Recurse -Force
        & $python miss_time.py private-src
        if ($LASTEXITCODE) { throw 'Source preparation failed' }
        cmake -S private-src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip "-DKR_ROCM_ROOT=$env:HIP_PATH" -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
        if ($LASTEXITCODE) { throw 'Configure failed' }
        cmake --build build --target hyperroute --parallel 8
        if ($LASTEXITCODE) { throw 'Build failed' }
        Copy-Item build/hyperroute.exe image
        foreach ($name in 'hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll') { Copy-Item "$install/$name" image }
        Get-ChildItem image -File | Get-FileHash | ConvertTo-Json | Set-Content -Encoding ASCII pins.json
    }
    foreach ($pin in (Get-Content pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw 'Pinned image changed' }
    }
    $base = '../native-deferred-all29/src'
    $suite = "$base/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py"
    $env:HR_EDGE_ORACLE = (Resolve-Path oracle.bin).Path
    foreach ($round in 0,1,2) {
        $env:HR_EDGE_SAMPLE_ROUND = [string]$round
        $env:HR_EDGE_SAMPLES = "$PSScriptRoot/samples-$round.tsv"
        & $python -u $suite image/hyperroute.exe hip "$base/inputs" "round-$round" --boards video --resume
        if ($LASTEXITCODE) { throw "Route failed: $round" }
        & $python time_evidence.py check oracle.bin $env:HR_EDGE_SAMPLES "checked-$round.json" $round
        if ($LASTEXITCODE) { throw "Invalid sample: $round" }
    }
    'Geometry miss sampling finished'
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
