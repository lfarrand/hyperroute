# Reuse the audited sparse-seed Radeon binary and build a weighted scalar replay.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-chance-tiles-v1'
$j = [int](Get-Content "$prior/work.pid")
$p = Get-CimInstance Win32_Process -Filter "ProcessId=$j"
if ($p -and $p.CommandLine -like '*-File after-partition.ps1 -ChanceTiles*') { Wait-Process -Id $j -ErrorAction SilentlyContinue }
if (!(Select-String -Path "$prior/work.log" -Pattern 'Second chance node layout screen finished' -SimpleMatch) -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Preceding screen incomplete' }
$lock = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$lock.WaitOne(0)) { throw 'Timing host occupied' }
try {
    if (Get-Process -Name hyperroute,cpu,seeds,refill-hip -ErrorAction SilentlyContinue) { throw 'Timed process active' }
    foreach ($file in 'source-pins.json','../native-indexed-seed-list-v1/pins.json','../native-nightly-20261126/install-pins.json','../native-nightly-20261126/sdk-pins.json') {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash -LiteralPath $pin.Path).Hash -ne $pin.Hash) { throw "Changed pin $($pin.Path)" }
        }
    }
    & 'C:/TheRock/HyperRoute/20261126-gfx1201/enable-sdk.ps1'
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    if (!(Test-Path cpu-pin.json)) {
        if ((Test-Path cpu.exe) -or (Test-Path runs)) { throw 'Partial build requires inspection' }
        & 'C:/Program Files/LLVM/bin/clang++.exe' -O3 -ffp-contract=off -std=c++20 -I. cpu.cpp -o cpu.exe
        if ($LASTEXITCODE) { throw 'Scalar build failed' }
        Get-FileHash cpu.exe | ConvertTo-Json | Set-Content -Encoding ASCII cpu-pin.json
    }
    if ((Get-FileHash cpu.exe).Hash -ne (Get-Content cpu-pin.json -Raw | ConvertFrom-Json).Hash) { throw 'Scalar image changed' }
    & C:/Python311/python.exe -u long_entry_screen.py
    if ($LASTEXITCODE -or @(Get-Content runs/runs.jsonl).Count -ne 84) { throw 'Long-window trials incomplete' }
    'Four long-window audits and 84 timing processes finished'
} finally {
    $lock.ReleaseMutex()
    $lock.Dispose()
}
