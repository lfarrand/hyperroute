$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-cached-via-reject-v1'
$idBefore = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$idBefore"
if ($wrapper -and $wrapper.CommandLine -match '-File study\.ps1') {
    Wait-Process -Id $idBefore -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Cached-rejection timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Preceding comparison incomplete' }
$lock = New-Object System.Threading.Mutex($false,'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,sampler -ErrorAction SilentlyContinue) {
        throw 'A timed router or profiler is active'
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $owners = '../native-via-owners-v1'
    $python = 'C:/Python311/python.exe'
    $env:Path = 'C:/TheRock/build/bin;' + $env:Path
    if (!(Test-Path observations/settings.json)) {
        if (Test-Path observations) { throw 'Inspect an unpinned observation before rebuilding' }
        $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
        cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
        }
        if ((Get-FileHash "$owners/src/src/router_search.cpp").Hash -ne '5FE3A00FDD92F90F55CC18944B74DF1296503E53D2CBE1D646101851080BC4B0') {
            throw 'Field-enabled search source changed'
        }
        New-Item src -ItemType Directory -Force | Out-Null
        Copy-Item "$owners/src/*" src -Recurse -Force
        & $python prepare.py src sample.cpp sampler.cpp
        if ($LASTEXITCODE) { throw 'Failed to prepare profile' }
        $clang = 'C:/Program Files/LLVM/bin/clang++.exe'
        & $clang -O2 -std=c++20 sampler.cpp -lpsapi -o sampler.exe
        if ($LASTEXITCODE) { throw 'Sampler build failed' }
        cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF "-DCMAKE_CXX_COMPILER=$clang"
        if ($LASTEXITCODE) { throw 'Configure failed' }
        cmake --build build --target hyperroute --parallel 8
        if ($LASTEXITCODE) { throw 'Router build failed' }
        $dll = "$owners/candidate/hr_gpu_hip.dll"
        $pins = Get-Content "$owners/pinned.json" -Raw | ConvertFrom-Json
        $pin = @($pins | Where-Object { $_.Path -like '*\candidate\hr_gpu_hip.dll' })
        if ($pin.Count -ne 1 -or (Get-FileHash $dll).Hash -ne $pin[0].Hash) { throw 'HIP module pin changed' }
        Copy-Item $dll build/hr_gpu_hip.dll -Force
    }
    & $python -u study.py
    if ($LASTEXITCODE) { throw 'Profile collection or validation failed' }
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
