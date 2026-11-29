# Extend a completed three-board screen with the same pinned binaries.
param([switch]$BoundedNeighbour, [switch]$CombinedFlags, [switch]$TerminalBox)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$priorJournal = 'timings/runs.jsonl'
$priorCount = 36
if (([int]$BoundedNeighbour.IsPresent + [int]$CombinedFlags.IsPresent + [int]$TerminalBox.IsPresent) -gt 1) {
    throw 'Select one candidate'
}
if ($TerminalBox) {
    $prior = '../native-search-modes-v1'
    $priorCommand = '*-File after-combined-all29.ps1*'
    $marker = 'Specialised search modes finished'
    $screen = '../native-terminal-box-v1'
    $image = "$screen/release/image"
    $pins = @("$screen/source-pins.json", "$screen/release/pins.json")
    $label = 'terminal-box'
} elseif ($CombinedFlags) {
    $prior = '../native-long-entry-replay-v1'
    $priorCommand = '*-File after-chance-tiles.ps1*'
    $marker = 'Four long-window audits and 84 timing processes finished'
    $priorJournal = 'runs/runs.jsonl'
    $priorCount = 84
    $screen = '../native-combined-flags-reject-v1'
    $image = "$screen/release/image"
    $pins = @("$screen/source-pins.json", "$screen/release/pins.json")
    $label = 'combined-flags'
} elseif ($BoundedNeighbour) {
    $prior = '../native-terminal-box-v1'
    $priorCommand = '*-File after-partition.ps1 -TerminalBox*'
    $marker = 'Terminal box timing screen finished'
    $screen = '../native-bounded-neighbour-v1'
    $image = "$screen/release/image"
    $pins = @("$screen/source-pins.json", "$screen/release/pins.json")
    $label = 'bounded-neighbour'
} else {
    $prior = '../native-batch-refill-v1'
    $priorCommand = '*-File after-early-bound.ps1 -BatchRefill*'
    $marker = 'Batch refill timing screen finished'
    $screen = '../native-early-bound-v1'
    $image = "$screen/candidate"
    $pins = @("$screen/candidate-pins.json")
    $label = 'early-bound'
}
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -like $priorCommand) {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch -Pattern $marker) -or
    @(Get-Content "$prior/$priorJournal").Count -ne $priorCount) { throw 'Preceding screen incomplete' }
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,residency -ErrorAction SilentlyContinue) {
        throw 'Another timed process is active'
    }
    $night = '../native-nightly-20261126'
    $install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
    $settings = Get-Content "$screen/timings/settings.json" -Raw | ConvertFrom-Json
    foreach ($file in (@("$night/install-pins.json") + $pins)) {
        foreach ($pin in (Get-Content $file -Raw | ConvertFrom-Json)) {
            if ((Get-FileHash $pin.Path).Hash -ne $pin.Hash) { throw "Changed image: $($pin.Path)" }
        }
    }
    $control = "$install/hyperroute.exe"
    $candidate = "$image/hyperroute.exe"
    if ((Get-FileHash $control).Hash -ne $settings.router -or
        (Get-FileHash $candidate).Hash -ne $settings.candidate_router -or
        (Get-FileHash "$install/hr_gpu_hip.dll").Hash -ne $settings.module) { throw 'Timing pins changed' }
    foreach ($dll in 'hr_gpu_hip.dll','amdhip64_7.dll','amd_comgr.dll') {
        if ((Get-FileHash "$install/$dll").Hash -ne (Get-FileHash "$image/$dll").Hash) { throw "Runtime differs: $dll" }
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
    if (@(Get-Content 'checks/runs.jsonl').Count -ne 26 -or
        @(Get-Content 'timings/runs.jsonl').Count -ne 312) { throw 'Remaining board journals incomplete' }
    "Remaining 26 $label boards finished timing"
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
