# Qualify the remaining boards using the original three-board binaries.
param([switch]$CoarseFlags)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = if ($CoarseFlags) { '../native-square-residency-v1' } else { '../native-compact-owners-v1' }
$priorScript = if ($CoarseFlags) { 'after-board-masks.ps1' } else { 'after-profile.ps1' }
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -like "*-File $priorScript*") {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if ($CoarseFlags) {
    if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Residency timings finished') -or
        @(Get-ChildItem "$prior/runs" -File | Where-Object { $_.Name -match '^[1-7]-[0-9]+-(cpu|staged|resident)\.json$' }).Count -ne 126) { throw 'Residency screen incomplete' }
} elseif (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Compact-owner timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Compact screen incomplete' }
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,sampler,residency -ErrorAction SilentlyContinue) {
        throw 'Another timed process is active'
    }
    $owners = '../native-via-owners-v1'
    $shortcut = if ($CoarseFlags) { '../native-coarse-flags-v1' } else { '../native-cached-via-reject-v1' }
    $settings = Get-Content "$shortcut/timings/settings.json" -Raw | ConvertFrom-Json
    foreach ($image in $owners,$shortcut) {
        $expected = if ($image -eq $owners) { $settings.router } else { $settings.candidate_router }
        if ((Get-FileHash "$image/candidate/hyperroute.exe").Hash -ne $expected -or
            (Get-FileHash "$image/candidate/hr_gpu_hip.dll").Hash -ne $settings.module) { throw "Binary changed in $image" }
    }
    $saved = '../native-deferred-all29/src'
    $inputs = "$saved/inputs"
    $manifest = Get-Content "$inputs/input-manifest.json" -Raw | ConvertFrom-Json
    $boards = @($manifest.boards.PSObject.Properties.Name | Where-Object { $_ -notin $settings.boards.PSObject.Properties.Name })
    if ($boards.Count -ne 26) { throw 'Unexpected board list' }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $env:Path = 'C:/TheRock/build/bin;' + $env:Path
    $python = 'C:/Python311/python.exe'
    $suite = "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py"
    & $python -u $suite "$shortcut/candidate/hyperroute.exe" hip $inputs checks --boards @boards --resume
    if ($LASTEXITCODE) { throw 'Remaining Radeon verification failed' }
    & $python -u "$owners/src/experiments/native_gpu/bench.py" "$owners/candidate/hyperroute.exe" $inputs timings hip @boards --compare-router "$shortcut/candidate/hyperroute.exe" --resume
    if ($LASTEXITCODE) { throw 'Remaining timing screen failed' }
    if ($CoarseFlags) { Write-Output 'Remaining 26 coarse-flag boards finished timing' }
    else { Write-Output 'Remaining 26 cached-rejection boards finished timing' }
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
