$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-demand-width-v1'
$wrapperId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$wrapperId"
if ($wrapper -and $wrapper.CommandLine -like '*-File after-via.ps1*') {
    Wait-Process -Id $wrapperId -ErrorAction SilentlyContinue
}
foreach ($round in 1..3) {
    foreach ($width in 2,8) {
        $checked = Get-Content "$prior/video-$round-width-$width.checked" -Raw | ConvertFrom-Json
        if ($checked.round -ne $round -or $checked.speculate -ne $width -or !$checked.profile_residual) {
            throw "Missing verified width trial for round $round, width $width"
        }
    }
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Six profiled video routes reopened')) {
    throw 'Prior width diagnostic did not complete'
}
if (!(Test-Path octile-base.zip)) { Copy-Item ../native-octile-cache-v1/octile-base.zip . }
& .\run-study.ps1 -ViaOwners
exit $LASTEXITCODE
