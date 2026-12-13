$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-board-masks-v1'
$wrapper = [int](Get-Content "$prior/work.pid")
$p = Get-CimInstance Win32_Process -Filter "ProcessId=$wrapper"
if ($p -and $p.CommandLine -like '*-File after-live.ps1*') { Wait-Process -Id $wrapper -ErrorAction SilentlyContinue }
if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Board mask timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Board mask timing suite incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing mutex already held' }
try {
    if (Get-Process -Name hyperroute,queue,batched,oracle,residency,sample -ErrorAction SilentlyContinue) { throw 'Timed process active' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    foreach ($pin in (Get-Content ../native-nightly-20261126/install-pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Nightly pin changed: $($pin.Path)" }
    }
    $capture = '../native-coarse-square-replay-v1'
    if (!(Test-Path runs/settings.json)) {
        if (Test-Path runs) { throw 'Existing study lacks pins' }
        & "$install/enable-sdk.ps1"
        # Reuse the qualified kernel, error handling and device buffers from the original checker.
        if ((Get-FileHash "$capture/check_hip.hip").Hash -ne 'F6EBDD085E46C4841DCB7F3135D335EDC7D9B8D4ADF832370104366A47D1150C' -or
            (Get-FileHash "$capture/replay.hpp").Hash -ne '1A9D713FFDCB05705AC38D1E9CE6510663D0F980C0F0EDCC4AE20B53FB4EA328') {
            throw 'Frozen kernel or CPU oracle source changed'
        }
        $code = Get-Content "$capture/check_hip.hip" -Raw
        $index = $code.IndexOf('int main(int argc, char** argv)')
        if ($index -lt 0 -or $index -ne $code.LastIndexOf('int main(int argc, char** argv)')) { throw 'Unexpected checker source' }
        ($code.Substring(0,$index) + '#include "residency_main.hpp"') | Set-Content -Encoding ASCII benchmark.hip
        Copy-Item "$capture/replay.hpp" .
        & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 benchmark.hip -o residency.exe
        if ($LASTEXITCODE) { throw 'HIP compile failed' }
        Copy-Item "$install/amdhip64_7.dll","$install/amd_comgr.dll" .
        Get-FileHash benchmark.hip,residency_main.hpp,replay.hpp,residency.py,residency.exe,amdhip64_7.dll,amd_comgr.dll | ConvertTo-Json | Set-Content -Encoding ASCII pins.json
    }
    foreach ($pin in (Get-Content pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Local study changed: $($pin.Path)" }
    }
    & C:/Python311/python.exe -u residency.py residency.exe $capture runs
    if ($LASTEXITCODE) { throw 'Residency screen failed' }
    'Residency timings finished'
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
