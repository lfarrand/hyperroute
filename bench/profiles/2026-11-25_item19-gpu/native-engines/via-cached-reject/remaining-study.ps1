# Complete the cached via-rejection comparison using the original three-board binaries.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-compact-owners-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -like '*-File after-profile.ps1*') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Compact-owner timing screen finished') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 36) { throw 'Compact screen incomplete' }
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'Host timing lock held' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2,sampler -ErrorAction SilentlyContinue) {
        throw 'Another timed process is active'
    }
    $owners = '../native-via-owners-v1'
    $shortcut = '../native-cached-via-reject-v1'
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
    Write-Output 'Remaining 26 cached-rejection boards finished timing'
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
