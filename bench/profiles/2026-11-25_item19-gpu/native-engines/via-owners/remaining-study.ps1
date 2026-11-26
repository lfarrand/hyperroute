# Continue the same four-arm screen on the remaining boards with the pinned StudyPC images.
param([int]$PriorPid)

$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$screen = '../native-via-owners-v1'
if ($PriorPid) {
    $prior = Get-CimInstance Win32_Process -Filter "ProcessId=$PriorPid"
    if ($prior -and $prior.CommandLine -like '*-File after-width.ps1*') {
        Wait-Process -Id $PriorPid -ErrorAction SilentlyContinue
    }
}
if (!(Select-String -Path "$screen/work.log" -SimpleMatch -Pattern '36 timing rows reopened against independent scalar routes')) {
    throw 'The three-board timing screen has not passed'
}
$mutex = New-Object System.Threading.Mutex($false, 'Local\HyperRoute-Item19-HostScreen')
if (!$mutex.WaitOne(0)) { throw 'A timing screen already owns the host' }
try {
    if (Get-Process -Name hyperroute,batched,queue,oracle,sample,sample-v2 -ErrorAction SilentlyContinue) {
        throw 'A timed process is active'
    }
    foreach ($file in (Get-Content "$screen/pinned.json" -Raw | ConvertFrom-Json)) {
        if ((Get-FileHash $file.Path).Hash -ne $file.Hash) { throw "Binary changed: $($file.Path)" }
    }
    Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors
    $env:Path = 'C:/TheRock/build/bin;' + $env:Path
    $python = 'C:/Python311/python.exe'
    $saved = '../native-deferred-all29/src'
    $inputs = "$saved/inputs"
    $manifest = Get-Content "$inputs/input-manifest.json" -Raw | ConvertFrom-Json
    $boards = @($manifest.boards.PSObject.Properties.Name)
    $toVerify = @($boards | Where-Object { $_ -ne 'video' })
    $toTime = @($boards | Where-Object { $_ -notin 'video','StickHub','ecc83-pp' })
    if ($toVerify.Count -ne 28 -or $toTime.Count -ne 26) { throw 'Unexpected board manifest' }
    $suite = "$saved/bench/profiles/2026-11-25_item19-gpu/native-engines/current_suite.py"
    & $python -u $suite "$screen/audit/hyperroute.exe" hip $inputs checks --boards @toVerify --resume
    if ($LASTEXITCODE -ne 0) { throw 'Audit failed' }
    $reference = Get-Content metal-reference.json -Raw | ConvertFrom-Json
    foreach ($board in $boards) {
        $stem = if ($board -eq 'video') { "$screen/video-audit" } else { "checks/$board-0-hip" }
        $log = Get-Content "$stem.log" -Raw
        $expected = $reference.$board
        $fields = @([regex]::Matches($log,'(?m)^via owner field checked (\d+) sites\r?$') |
            ForEach-Object { [int]$_.Groups[1].Value })
        $report = Get-Content "$stem.json" -Raw | ConvertFrom-Json
        if (!$expected -or ($fields -join ',') -ne ($expected.field_sizes -join ',') -or
            $report.work.via_checks -ne $expected.via_checks -or
            $report.stopped_early -or $report.large_pages.status -ne 'ok' -or
            $log -notmatch 'AMD Radeon RX 9070 XT') { throw "Via owner audit differs for $board" }
    }
    Write-Output 'All 29 Radeon field and route audits passed'
    & $python -u "$screen/src/experiments/native_gpu/bench.py" "$screen/control/hyperroute.exe" $inputs timings hip @toTime --compare-router "$screen/candidate/hyperroute.exe" --resume
    if ($LASTEXITCODE -ne 0) { throw 'Remaining timing screen failed' }
    Write-Output 'Remaining 26 boards finished timing'
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
