# SPDX-License-Identifier: AGPL-3.0-or-later
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-rekey-bits-v1'
$wrapper = [int](Get-Content "$prior/work.pid")
$process = Get-CimInstance Win32_Process -Filter "ProcessId=$wrapper"
if ($process -and $process.CommandLine -like '*-File after-live.ps1 -RekeyBits*') {
    Wait-Process -Id $wrapper -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Rekey bitmap timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Rekey bitmap screen incomplete' }

$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing mutex busy' }
try {
    if (Get-Process hyperroute,residency,control,private,packed,lazy,seeds,predict,fence,indexed-hip -ErrorAction SilentlyContinue) {
        throw 'Timed process active'
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $night = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $base = '../native-indexed-winner-lane-v1'
    foreach ($file in 'source-pins.json','../native-nightly-20261126/install-pins.json',"$base/pins.json") {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Input changed: $($pin.Path)" }
        }
    }
    $src = 'native-engines/indexed-search'
    if (!(Test-Path pins.json)) {
        if (Test-Path runs) { throw 'Existing trials missing binary pins' }
        & "$night/enable-sdk.ps1"
        & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 -DHR_INDEXED_PRIVATE_ROOT -DHR_INDEXED_PACKED_MIN -DHR_INDEXED_DEFER_EXPANDED_FENCE "$src/check_hip.hip" -o fence.exe
        if ($LASTEXITCODE) { throw 'HIP fence build failed' }
        Copy-Item "$base/control.exe","$base/amdhip64_7.dll","$base/amd_comgr.dll" .
        Get-FileHash control.exe,fence.exe,amdhip64_7.dll,amd_comgr.dll | ConvertTo-Json | Set-Content -Encoding ASCII pins.json
    }
    foreach ($pin in (Get-Content pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Image changed: $($pin.Path)" }
    }
    & C:/Python311/python.exe -u "$src/root_screen.py" . ../native-forward/data ../native-hip-mapped-v1/refill-replay/weighted expected.json runs --candidate fence --control-audit "$base/runs"
    if ($LASTEXITCODE) { throw 'Fence comparison failed' }
    'Expanded fence timings finished'
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
