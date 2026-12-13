param([int]$PriorPid)
$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
$base='D:/hr-gpu-item19-a6b3dc2'
if ($PriorPid) {
    $prior=Get-CimInstance Win32_Process -Filter "ProcessId=$PriorPid"
    if ($prior -and $prior.CommandLine -like '*-File remaining-study.ps1*') {
        Wait-Process -Id $PriorPid -ErrorAction SilentlyContinue
    }
    if (!(Select-String -Path "$base/native-via-owners-all29-v1/work.log" -SimpleMatch -Pattern 'Remaining 26 boards finished timing')) {
        throw 'The preceding StudyPC job did not complete'
    }
}
$mutex=New-Object System.Threading.Mutex($false,'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'Another timing screen owns StudyPC' }
try {
    if (Get-Process hyperroute,batched,queue,oracle,indexed-hip,indexed-cpu -ErrorAction SilentlyContinue) {
        throw 'Another timed process is active'
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $vswhere="${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
    $vs= & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vcvars=Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
    cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { [System.Environment]::SetEnvironmentVariable($matches[1],$matches[2],'Process') }
    }
    $env:Path='C:/TheRock/build/bin;'+$env:Path
    if (!(Test-Path src)) { Expand-Archive source.zip src }
    $search='src/native-engines/indexed-search'
    if (!(Test-Path indexed-hip.exe)) {
        & C:/TheRock/build/lib/llvm/bin/amdclang++.exe -x hip --rocm-path=C:/TheRock/build --offload-arch=gfx1201 -std=c++20 -O3 -ffp-contract=off "$search/check_hip.hip" -LC:/TheRock/build/lib -lamdhip64 -o indexed-hip.exe
        if ($LASTEXITCODE -ne 0) { throw 'HIP build failed' }
    }
    if (!(Test-Path indexed-cpu.exe)) {
        & 'C:/Program Files/LLVM/bin/clang++.exe' -O3 -std=c++20 -ffp-contract=off -Isrc src/forward-batches/cpu.cpp -o indexed-cpu.exe
        if ($LASTEXITCODE -ne 0) { throw 'CPU build failed' }
    }
    foreach ($suite in 'first_pass','congested') {
        $inputs=if($suite -eq 'first_pass'){"$base/native-forward/data"}else{"$base/native-hip-mapped-v1/refill-replay/weighted"}
        & C:/Python311/python.exe -u "$search/screen.py" $suite $inputs src/pc-refill-replay.json "src/checked-mini-$suite.json" indexed-cpu.exe indexed-hip.exe $suite
        if ($LASTEXITCODE -ne 0) { throw "Window screen failed: $suite" }
    }
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
