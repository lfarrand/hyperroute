# Copy via-cached-reject/study.ps1 and this experiment's source patch to this directory.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-field-profile-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -match '-File study\.ps1') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
$profile = Get-Content "$prior/observations/checked.json" -Raw | ConvertFrom-Json
if (!$profile.session -or $profile.active_samples -lt 1) { throw 'Preceding video profile incomplete' }
& ./study.ps1 -Experiment 'Compact-owner'
exit $LASTEXITCODE
