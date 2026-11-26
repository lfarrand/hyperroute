# Extend the original three-board early-bound screen with its exact pinned binaries.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-batch-refill-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -like '*-File after-early-bound.ps1 -BatchRefill*') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern 'Batch refill timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Preceding screen incomplete' }
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,residency -ErrorAction SilentlyContinue) {
        throw 'Another timed process is active'
    }
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $screen = '../native-early-bound-v1'
    $settings = Get-Content "$screen/timings/settings.json" -Raw | ConvertFrom-Json
    foreach ($file in @("$night/install-pins.json", "$screen/candidate-pins.json")) {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Changed image: $($pin.Path)" }
        }
    }
    $control = "$install/hyperroute.exe"
    $candidate = "$screen/candidate/hyperroute.exe"
    if ((Get-FileHash $control).Hash -ne $settings.router -or
        (Get-FileHash $candidate).Hash -ne $settings.candidate_router -or
        (Get-FileHash "$install/hr_gpu_hip.dll").Hash -ne $settings.module) { throw 'Timing pins changed' }
    foreach ($dll in 'hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll') {
        if ((Get-FileHash "$install/$dll").Hash -ne (Get-FileHash "$screen/candidate/$dll").Hash) { throw "Runtime differs: $dll" }
    }
    & "$install/enable-sdk.ps1"
    $python = 'C:/Python311/python.exe'
    $saved = '../native-deferred-all29/src'
    $inputs = "$saved/inputs"
    $manifest = Get-Content "$inputs/input-manifest.json" -Raw | ConvertFrom-Json
    $boards = @($manifest.boards.PSObject.Properties.Name | Where-Object { $_ -notin $settings.boards.PSObject.Properties.Name })
    if ($boards.Count -ne 26 -or @(Get-Content "$screen/timings/runs.jsonl").Count -ne 36) { throw 'Unexpected remaining board set' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    & $python -u "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py" $candidate hip $inputs checks --boards @boards --resume
    if ($LASTEXITCODE) { throw 'Radeon checks failed' }
    & $python -u "$night/src/experiments/native_gpu/bench.py" $control $inputs timings hip @boards --compare-router $candidate --resume
    if ($LASTEXITCODE) { throw 'Timing failed' }
    'Remaining 26 early-bound boards finished timing'
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
