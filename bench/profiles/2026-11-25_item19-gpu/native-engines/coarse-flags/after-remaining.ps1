# Queue the four-arm comparison after all cached-rejection timings on StudyPC.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$prior = '../native-cached-via-reject-all29-v1'
$priorId = [int](Get-Content "$prior/work.pid")
$wrapper = Get-CimInstance Win32_Process -Filter "ProcessId=$priorId"
if ($wrapper -and $wrapper.CommandLine -like '*-File remaining-study.ps1*') {
    Wait-Process -Id $priorId -ErrorAction SilentlyContinue
}
if (!(Select-String -Path "$prior/work.log" -SimpleMatch 'Remaining 26 cached-rejection boards finished timing') -or
    @(Get-Content "$prior/timings/runs.jsonl").Count -ne 312) { throw 'Prior timing suite incomplete' }
& ./study.ps1 -Experiment 'Coarse-flags'
exit $LASTEXITCODE
