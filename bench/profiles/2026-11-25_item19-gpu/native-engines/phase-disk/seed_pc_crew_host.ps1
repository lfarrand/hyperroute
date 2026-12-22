$ErrorActionPreference = 'Stop'
$script:seenHarness = @{}
function Read-CrewState {
    $census = @(Get-CimInstance Win32_Process)
    $byId = @{}
    foreach($p in $census){$byId[[int]$p.ProcessId] = $p}
    # Only descendants of our PowerShell guard are considered owned.
    if (!$byId.ContainsKey([int]$PID)) {throw 'Incomplete process inventory'}
    $jobs = @(foreach ($p in $census) {
        $isWorker = $p.Name -match '^(hyperroute|fused-router|kicad-cli|freeroutingIA|freerouting|kr_tests|resident-.*)\.exe$'
        $isHarness = $p.Name -match '^(python(?:w|[0-9.]*)?|py|cmd|powershell|pwsh|javaw?|processmonitor|s?clang)\.exe$' -and
            (!$p.CommandLine -or $p.CommandLine -match '(?i)([\\/]hr-|hyperroute|bench(?:mark)?\.py|_gate\.py|_runner\.py|driver\.py|start-host|run-suite|resume(?:-lanes\.ps1|\.py)|calibrate\.py|repeat\.py|continue\.py|affinity-|time_board\.py|current_suite\.py|time-lanes\.py|check-lanes\.py|amd-load-stall-|seen-history-ab-|other_routers\.py|kicad[-_]|kicad_roundtrip|qualify\.py|import[_-]|\bpcb\s+drc\b|negotia(?:tion|te).*snapshot|build-and-check\.ps1|measure_process\.py|bin[\\/]ctest|freerouting-.*\.jar)')
        $key = [string]$p.ProcessId + '/' + $p.CreationDate.ToUniversalTime().Ticks
        if (!$isWorker -and !$isHarness -and !$script:seenHarness.ContainsKey($key)) {continue}
        $chain = @()
        $node = $p
        $seen = @{}
        while ($node -and !$seen.ContainsKey($node.ProcessId)) {
            $seen[$node.ProcessId] = $true
            $scripts = @([regex]::Matches([string]$node.CommandLine,'(?i)[\w.-]+\.(?:py|ps1|cmd|bat|kicad_pcb|dsn|ses)\b') | ForEach-Object {$_.Value})
            $verb = [regex]::Match([string]$node.CommandLine,'(?i)\bpcb\s+(drc|export|render)\b').Value
            $chain += [pscustomobject]@{pid=$node.ProcessId;kind=$node.Name;scripts=$scripts;verb=$verb}
            if ($node.ProcessId -eq $PID) {break}
            $next = $byId[[int]$node.ParentProcessId]
            if (!$next -or $next.CreationDate -gt $node.CreationDate) {break}
            if ($isWorker -and $next.Name -match '^(python(?:w|[0-9.]*)?|py|cmd|powershell|pwsh|javaw?)\.exe$') {
                $script:seenHarness[([string]$next.ProcessId + '/' + $next.CreationDate.ToUniversalTime().Ticks)] = $true
            } else {break}
            $node = $next
        }
        $ancestor = $p
        while ($null -ne $ancestor -and $ancestor.ProcessId -ne $PID -and $ancestor.ParentProcessId -ne 0) {
            $next = $byId[[int]$ancestor.ParentProcessId]
            if (!$next -or $next.CreationDate -gt $ancestor.CreationDate) { $ancestor = $null; break }
            $ancestor = $next
        }
        [pscustomobject]@{pid=$p.ProcessId; parent=$p.ParentProcessId; kind=$p.Name; ancestry=$chain; is_owned=[bool]($ancestor -and $ancestor.ProcessId -eq $PID)}
    })
    if ($jobs -isnot [system.array]) { throw 'Invalid process census' }
    [pscustomobject]@{utc=[DateTime]::UtcNow.ToString('o');jobs=$jobs}
}

$root = Split-Path -Parent $PSCommandPath
Set-Location $root
[System.IO.File]::WriteAllText((Join-Path $root 'owner.pid'), [string]$PID)
$localLock = New-Object System.Threading.Mutex($false,'Local\HyperRoute-Item19-HostScreen')
$globalLock = New-Object System.Threading.Mutex($false,'Global\HyperRoute-Item19-HostScreen')
if (!$globalLock.WaitOne(0)) {throw 'Cross-session lane busy'}
try {
    if (!$localLock.WaitOne(0)) {throw 'Timing lane busy'}
    try {
        $cpu = Get-CimInstance Win32_Processor | Select-Object Name, NumberOfCores, NumberOfLogicalProcessors
        if ($env:COMPUTERNAME -ne 'StudyPC' -or $cpu.Name -notmatch '9950X3D2' -or $cpu.NumberOfCores -ne 16 -or $cpu.NumberOfLogicalProcessors -ne 32) {throw 'CPU mismatch'}
        $cpu | ConvertTo-Json | Set-Content cpu.json -Encoding ASCII
        function Check-State {
            $state = Read-CrewState
            $state | ConvertTo-Json -Depth 7 -Compress | Add-Content samples.jsonl -Encoding ASCII
            if (@($state.jobs | Where-Object {!$_.is_owned}).Count) {throw 'Foreign harness or worker running'}
        }
        Check-State
        $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
        cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1],$matches[2],'Process') }
        }
        if ($LASTEXITCODE) {throw 'Visual Studio environment failed'}
        $driver = 'C:/Python311/python.exe'
        & $driver -B seed_pc_crew_run.py build
        if ($LASTEXITCODE) {throw 'Build failed'}
        foreach ($trial in 'r1-d2','r1-d14','r2-d14','r2-d2','r3-d2','r3-d14') {
            Check-State
            $child = Start-Process $driver -ArgumentList '-B','seed_pc_crew_run.py','route',$trial -NoNewWindow -PassThru
            $null = $child.Handle
            $foreign = $false
            while (!$child.WaitForExit(5000)) {
                $state = Read-CrewState
                $state | ConvertTo-Json -Depth 7 -Compress | Add-Content samples.jsonl -Encoding ASCII
                if (@($state.jobs | Where-Object {!$_.is_owned}).Count) { $foreign = $true }
            }
            if ($foreign) {throw "Foreign work observed during $trial. Inspect samples before resuming."}
            if ($child.ExitCode -ne 0) {throw "Route failed in $trial"}
        }
        $kiBin = Join-Path $env:ProgramFiles 'KiCad/10.0/bin'
        $env:Path = "$kiBin;$env:Path"
        foreach ($trial in 'r1-d2','r1-d14') {
            Check-State
            & "$kiBin/python.exe" -B seed_pc_crew_run.py import $trial
            if ($LASTEXITCODE) {throw "KiCad import failed in $trial"}
        }
        Check-State
        & $driver -B seed_pc_crew_run.py seal
        if ($LASTEXITCODE) {throw 'Output packaging failed'}
    } finally {$localLock.ReleaseMutex()}
} finally {$globalLock.ReleaseMutex()}
