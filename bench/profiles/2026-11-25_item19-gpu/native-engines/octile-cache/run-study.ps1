$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Set-Location $PSScriptRoot
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-Octile')
if (!$mutex.WaitOne(0)) { throw 'Octile screen already running' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2 -ErrorAction SilentlyContinue) {
        throw 'A timed process is already active'
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $env:Path = 'C:/TheRock/build/bin;' + $env:Path
    $python = 'C:/Python311/python.exe'
    if (!(Test-Path pinned.json)) {
        if (Test-Path timings) { throw 'Cannot rebuild an unpinned timing screen' }
        $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
        cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') {
                [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
            }
        }
        if (!(Test-Path src)) { Expand-Archive octile-base.zip src }
        if (!(Select-String -Path src/src/router_search.cpp -SimpleMatch 'struct OctileCache')) {
            & $python instrument.py src
            if ($LASTEXITCODE -ne 0) { throw 'Instrumentation failed' }
        }
        foreach ($arm in 'control','candidate','audit') {
            $cache = if ($arm -eq 'control') { 'OFF' } else { 'ON' }
            $audit = if ($arm -eq 'audit') { 'ON' } else { 'OFF' }
            cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 "-DHR_OCTILE_CACHE=$cache" "-DHR_OCTILE_AUDIT=$audit" '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
            if ($LASTEXITCODE -ne 0) { throw "Configure failed: $arm" }
            cmake --build build --target hyperroute --parallel 8
            if ($LASTEXITCODE -ne 0) { throw "Build failed: $arm" }
            New-Item $arm -ItemType Directory -Force | Out-Null
            Copy-Item build/hyperroute.exe,build/hr_gpu_hip.dll $arm
        }
        $modules = Get-FileHash control/hr_gpu_hip.dll,candidate/hr_gpu_hip.dll,audit/hr_gpu_hip.dll
        if (@($modules.Hash | Sort-Object -Unique).Count -ne 1) { throw 'GPU module changed between builds' }
        $hostPrograms = Get-FileHash control/hyperroute.exe,candidate/hyperroute.exe,audit/hyperroute.exe
        if (@($hostPrograms.Hash | Sort-Object -Unique).Count -ne 3) { throw 'Host executables are identical' }
        @($modules) + @($hostPrograms) | ConvertTo-Json | Set-Content -Encoding ASCII pinned.json
    }
    foreach ($f in (Get-Content pinned.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $f.Path).Hash -ne $f.Hash) { throw "Binary changed: $($f.Path)" }
    }
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2 -ErrorAction SilentlyContinue) {
        throw 'A timed process started during the build'
    }
    & $python -u screen.py
    exit $LASTEXITCODE
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
