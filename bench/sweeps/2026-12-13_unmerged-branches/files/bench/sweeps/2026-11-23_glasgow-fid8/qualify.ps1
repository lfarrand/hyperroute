# Run in the coordinator's exclusive PC slot. The default prints the plan.
[CmdletBinding()]
param([switch]$Run, [string]$OutputRoot, [string]$Repository = 'D:/github/hyperroute')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$candidate = '815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb'
$tree = '72ba80a5e9a04e0a730a6df1193a916331c58714'
$kicad = 'C:/Program Files/KiCad/10.0/bin'
$python = Join-Path $kicad 'python.exe'
$clang = 'C:/Program Files/LLVM/bin/clang++.exe'
$ninja = 'C:/ProgramData/chocolatey/bin/ninja.exe'
if (!$Run) {
    Write-Output "Prepared $candidate, tree $tree. Eight demos, then 21 KRT boards, then Glasgow determinism. KiCad 10.0.8, Clang 23.1.6 Release, 32 workers and large pages."
    return
}
function Invoke-Checked([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Executable exited $LASTEXITCODE" }
}
if (!$OutputRoot) { $OutputRoot = 'D:/hr-pr103-100-pc-' + (Get-Date -Format 'yyyyMMdd-HHmmss') }
if (Test-Path -LiteralPath $OutputRoot) { throw "Use a fresh capture directory: $OutputRoot" }
$env:PATH = "$kicad;$env:PATH"
$cpu = Get-CimInstance Win32_Processor
if ($cpu.Name -notmatch '9950X3D2' -or $cpu.NumberOfLogicalProcessors -ne 32) { throw "Unexpected PC: $($cpu.Name)" }
$version = (& "$kicad/kicad-cli.exe" version).Trim()
if ($version -ne '10.0.8') { throw "KiCad $version differs from the hosted comparison" }
$compiler = (& $clang --version | Select-Object -First 1)
if ($compiler -notmatch 'clang version 23\.1\.6\b') { throw "PC baseline compiler differs: $compiler" }
# The evidence ref keeps the exact combined source reachable even if the PR branches move.
Invoke-Checked git @('-C', $Repository, 'fetch', 'origin', 'refs/heads/evidence/pr103-100-fid8-23b06be-3cc3823')
$sourceTree = (& git -C $Repository rev-parse "$candidate^{tree}").Trim()
if ($sourceTree -ne $tree) { throw "Pinned combined tree failed verification" }
$OutputRoot = (New-Item -ItemType Directory -Path $OutputRoot).FullName
$source = Join-Path $OutputRoot 'source'
$build = Join-Path $OutputRoot 'build'
$originUrl = (& git -C $Repository remote get-url origin).Trim()
Invoke-Checked git @('init','--quiet',$source)
Invoke-Checked git @('-C',$source,'fetch','--depth','1',$originUrl,$candidate)
if ((& git -C $source rev-parse "FETCH_HEAD^{tree}").Trim() -ne $tree) { throw 'Fetched candidate tree differs from the qualified source' }
Invoke-Checked git @('-C',$source,'checkout','--detach',$candidate)
Push-Location $source
try {
    $vcvars = 'C:/Program Files/Microsoft Visual Studio/18/Community/VC/Auxiliary/Build/vcvars64.bat'
    $envLines = & $env:ComSpec /d /c "call `"$vcvars`" >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'Visual C++ build environment failed' }
    foreach ($line in $envLines) {
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2],'Process') }
    }
    Invoke-Checked cmake @('-S','.', '-B',$build,'-G','Ninja',"-DCMAKE_MAKE_PROGRAM=$ninja","-DCMAKE_CXX_COMPILER=$clang",'-DCMAKE_BUILD_TYPE=Release','-DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS','-DKR_WERROR=ON','-DKR_BUILD_TESTS=OFF','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON')
    Invoke-Checked cmake @('--build',$build,'--target','hyperroute','--parallel','4')
    $exe = Join-Path $build 'hyperroute.exe'
    $argsCommon = @('--router',"hyperroute=$exe",'--route-timeout','1200')
    $routeOptions = @('--','--large-pages','--threads','32')
    $jobs = [ordered]@{
        'demos' = @('--demos')
        'krt' = @('--boards','bench/corpus/krt')
    }
    $receipt = [ordered]@{source=$candidate;tree=$tree;compiler=$compiler;kicad=$version;cpu=$cpu.Name;threads=32;binary=(Get-FileHash $exe).Hash;started=(Get-Date -Format o);argv=@{}}
    $receiptPath = Join-Path $OutputRoot 'provenance.json'
    foreach ($name in $jobs.Keys) {
        $dir = Join-Path $OutputRoot $name
        $json = Join-Path $OutputRoot "$name.json"
        $argsForSuite = @('tools/bench.py') + $jobs[$name] + $argsCommon + @('--out',$dir,'--json',$json,'--md',"$dir.md") + $routeOptions
        $receipt.argv[$name] = $argsForSuite
        $receipt | ConvertTo-Json -Depth 6 | Set-Content $receiptPath
        Invoke-Checked $python $argsForSuite
    }
    $expectedDemos = @('ecc83-pp','interf_u','pic_programmer','StickHub','multichannel_mixer-unrouted','complex_hierarchy','kit-dev-coldfire-xilinx_5213','video')
    $expectedKrt = @(Get-ChildItem -Recurse -File bench/corpus/krt -Filter '*.kicad_pcb' | ForEach-Object BaseName)
    if ($expectedKrt.Count -ne 21) { throw 'The pinned KRT corpus must contain 21 boards' }
    foreach ($name in $jobs.Keys) {
        $expected = if ($name -eq 'krt') { $expectedKrt } else { $expectedDemos }
        $rows = @(Get-Content -Raw (Join-Path $OutputRoot "$name.json") | ConvertFrom-Json)
        if (@(Compare-Object ($expected | Sort-Object) ($rows.board | Sort-Object)).Count -gt 0 -or $rows.Count -ne $expected.Count) { throw "Board set differs for $name" }
        foreach ($row in $rows) {
            if ($row.PSObject.Properties['error'] -or $row.timed_out -or $row.router.stopped_early) { throw "Incomplete capture on $($row.board)" }
        }
    }
    Invoke-Checked $python @('tools/ci_regression.py','--baselines','full',"$OutputRoot/demos.json")
    Invoke-Checked $python @('tools/determinism.py','--router',$exe,'--project-rules','--threads','2','--timeout','1800','--json',"$OutputRoot/glasgow-determinism.json","$OutputRoot/krt/glasgow_revC.dsn",'--','--large-pages')
    Invoke-Checked $python @((Join-Path $PSScriptRoot 'audit-pc.py'),$OutputRoot)
    $receipt['capture_finished'] = (Get-Date -Format o)
    $receipt | ConvertTo-Json -Depth 6 | Set-Content $receiptPath
    Write-Output "Capture retained in $OutputRoot for per-board native DRC, connectivity and record review."
} finally {
    Pop-Location
}
