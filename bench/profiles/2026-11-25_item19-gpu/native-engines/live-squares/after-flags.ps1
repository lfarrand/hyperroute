$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-coarse-flags-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$proc = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($proc -and $proc.CommandLine -like '*-File after-remaining.ps1*') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Coarse-flags timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Preceding screen incomplete' }
$lock = New-Object System.Threading.Mutex($false,'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sampler -ErrorAction SilentlyContinue) { throw 'Router active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $python = 'C:/Python311/python.exe'
    foreach($pin in (Get-Content "$night/install-pins.json" -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Installation changed: $($pin.Path)" }
    }
    & "$install/enable-sdk.ps1"
    if (!(Test-Path runs/settings.json)) {
        if (Test-Path runs) { throw 'Unpinned existing run' }
        if ((Get-FileHash "$night/src/src/router_search.cpp").Hash -ne '5FE3A00FDD92F90F55CC18944B74DF1296503E53D2CBE1D646101851080BC4B0') { throw 'Unexpected search source' }
        New-Item -Type Directory src,build -Force | Out-Null
        Copy-Item "$night/src/*" src -Recurse -Force
        & $python experiment/live-squares/prepare.py src
        if ($LASTEXITCODE) { throw 'Prepare failed' }
        & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 -shared src/src/device.hip '-Wl,/implib:square-device.lib' -o build/square-device.dll
        if ($LASTEXITCODE -or !(Test-Path square-device.lib)) { throw 'Live HIP module build failed' }
        Add-Content -Path src/CMakeLists.txt -Value 'target_link_libraries(kr_core PRIVATE "${HR_SQUARE_IMPORT}")'
        $import=(Resolve-Path square-device.lib).Path.Replace('\','/')
        cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip "-DKR_ROCM_ROOT=$env:HIP_PATH" -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe' "-DHR_SQUARE_IMPORT=$import"
        if ($LASTEXITCODE) { throw 'CMake configure failed' }
        cmake --build build --target hyperroute --parallel 8
        if ($LASTEXITCODE) { throw 'Build failed' }
        Copy-Item "$install/hr_gpu_hip.dll","$install/amdhip64_7.dll","$install/amd_comgr.dll" build -Force
    }
    $saved='../native-deferred-all29/src'
    & $python -u experiment/live-squares/study.py build/hyperroute.exe "$saved/inputs" ../native-deferred-61f99a9/timings/video-1-cpu experiment/coarse-square-replay/video-squares.zip "$saved/tools" runs hip
    if ($LASTEXITCODE) { throw 'Live screen failed' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
