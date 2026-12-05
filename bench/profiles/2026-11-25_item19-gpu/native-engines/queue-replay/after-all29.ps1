# Time one exact redistribution on host or device from the same eight saved source buckets.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-early-bound-all29-v1'
$idval = [int](Get-Content "$prior/work.pid")
$prev = Get-CimInstance Win32_Process -Filter "ProcessId=$idval"
if ($prev -and $prev.CommandLine -like '*-File remaining-early-bound.ps1*') {
    Wait-Process -Id $idval -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -Pattern 'Remaining 26 early-bound boards finished timing' -SimpleMatch) -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 312) { throw 'Preceding timing suite incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing host occupied' }
try {
    if (Get-Process -Name hyperroute,refill-hip,queue,residency,sample,sample-v2 -ErrorAction SilentlyContinue) { throw 'Timing process active' }
    $old = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    foreach ($file in 'source-pins.json',"$old/install-pins.json","$old/sdk-pins.json") {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Changed source or SDK: $($pin.Path)" }
        }
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    & "$install/enable-sdk.ps1"
    if (!(Test-Path pins.json)) {
        if (Test-Path runs) { throw 'Missing executable pins for saved runs' }
        & "$env:HIP_PATH/bin/hipcc.exe" -x hip -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 refill_hip.hip -o refill-hip.exe
        if ($LASTEXITCODE) { throw 'HIP partition compile failed' }
        Copy-Item "$install/amdhip64_7.dll","$install/amd_comgr.dll" .
        Get-FileHash refill-hip.exe,amdhip64_7.dll,amd_comgr.dll | ConvertTo-Json | Set-Content -Encoding ASCII pins.json
    }
    foreach ($pin in (Get-Content pins.json -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Image changed: $($pin.Path)" }
    }
    & C:/Python311/python.exe -u refill_screen.py .
    if ($LASTEXITCODE -or @(Get-Content runs/runs.jsonl).Count -ne 192) { throw 'Refill trials incomplete' }
    'Radix partition trials finished'
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
