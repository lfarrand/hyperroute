# Run the cached-rejection screen after the owner-field suite releases StudyPC.
param([string]$Experiment = 'Cached-rejection')
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$owners = '../native-via-owners-v1'
$prior = '../native-via-owners-all29-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$process = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($process -and $process.CommandLine -match '(after-indexed|remaining-study)\.ps1') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Remaining 26 boards finished timing') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 312) { throw 'Owner timing suite incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'StudyPC timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2 -ErrorAction SilentlyContinue) {
        throw 'A timed process is active'
    }
    $python = 'C:/Python311/python.exe'
    $env:Path = 'C:/TheRock/build/bin;' + $env:Path
    $control = "$owners/candidate/hyperroute.exe"
    foreach ($pin in (Get-Content "$owners/pinned.json" -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Owner binary changed: $($pin.Path)" }
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    if (!(Test-Path pinned.json)) {
        if ((Test-Path timings) -or (Test-Path checks)) { throw 'Missing pins for existing trials' }
        $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
        cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
        }
        if ((Get-FileHash "$owners/src/src/router_search.cpp").Hash -ne '5FE3A00FDD92F90F55CC18944B74DF1296503E53D2CBE1D646101851080BC4B0') {
            throw 'Owner search source changed'
        }
        # Refresh the private source copy if an earlier build was interrupted.
        New-Item src -ItemType Directory -Force | Out-Null
        Copy-Item "$owners/src/*" src -Recurse -Force
        & $python instrument.py src
        if ($LASTEXITCODE) { throw "$Experiment source preparation failed" }
        cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_OWNER_FIELD=ON -DHR_OWNER_HIP=ON -DHR_OWNER_AUDIT=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
        if ($LASTEXITCODE) { throw 'Configure failed' }
        cmake --build build --target hyperroute --parallel 8
        if ($LASTEXITCODE) { throw 'Build failed' }
        New-Item candidate -ItemType Directory -Force | Out-Null
        Copy-Item build/hyperroute.exe candidate/
        Copy-Item "$owners/candidate/hr_gpu_hip.dll" candidate/
        Get-FileHash candidate/hyperroute.exe,candidate/hr_gpu_hip.dll | ConvertTo-Json | Set-Content -Encoding ASCII pinned.json
    }
    foreach ($pin in (Get-Content pinned.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Candidate binary changed: $($pin.Path)" }
    }
    $inputs = '../native-deferred-all29/src/inputs'
    $suite = '../native-deferred-all29/src/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py'
    & $python -u $suite candidate/hyperroute.exe hip $inputs checks --boards ecc83-pp StickHub video --resume
    if ($LASTEXITCODE) { throw 'Scalar-reference check failed' }
    & $python -u "$owners/src/experiments/native_gpu/bench.py" $control $inputs timings hip ecc83-pp StickHub video --compare-router candidate/hyperroute.exe --resume
    if ($LASTEXITCODE) { throw "$Experiment screen failed" }
    Write-Output "$Experiment timing screen finished"
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
