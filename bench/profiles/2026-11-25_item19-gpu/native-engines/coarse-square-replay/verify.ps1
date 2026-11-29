# Functional verification only. Run outside timed comparisons.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$install = 'C:/TheRock/HyperRoute/20261126-gfx1201'
& "$install/enable-sdk.ps1"
if ($LASTEXITCODE -ne 0) { throw 'SDK setup failed' }
$checks = @('fixture-0.bin','fixture-1.bin','build-161.bin','build-530.bin','build-540.bin','build-560.bin','build-1121.bin','build-1164.bin')
$manifest = Get-Content inputs.json -Raw | ConvertFrom-Json
foreach($name in $checks) {
    if ((Get-FileHash $name).Hash -ne $manifest.$name) { throw "Input differs: $name" }
}
Copy-Item "$install/amdhip64_7.dll","$install/amd_comgr.dll" -Destination .
& "$env:HIP_PATH/bin/hipcc.exe" -std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1201 -x hip check_hip.hip -o check-hip.exe
if ($LASTEXITCODE) { throw 'HIP compile failed' }
Get-FileHash check-hip.exe,amdhip64_7.dll,amd_comgr.dll | ConvertTo-Json | Set-Content binary-pins.json
& ./check-hip.exe @checks
if ($LASTEXITCODE) { throw 'HIP square verification failed' }
