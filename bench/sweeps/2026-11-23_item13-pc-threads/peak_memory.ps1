$R='D:\hr-item13-2026-11-22'; $out="$R\mem.txt"; mkdir "$R\mem" -Force | Out-Null
"start " + [DateTime]::UtcNow.ToString('o') | Set-Content $out
$runs = @(
 @('main8','b-main','video',@('--threads','8')),
 @('br8off','b-branch','video',@('--threads','8','--speculate','1')),
 @('br8','b-branch','video',@('--threads','8','--speculate','0')),
 @('br8s8','b-branch','video',@('--threads','8','--speculate','8')),
 @('main8','b-main','kit-dev-coldfire-xilinx_5213',@('--threads','8')),
 @('br8','b-branch','kit-dev-coldfire-xilinx_5213',@('--threads','8','--speculate','0'))
)
foreach($run in $runs){
  $v=$run[0]; $b=$run[2]
  $a = @('--input',"D:\hr-clang-2026-11-21\round_1\$b.dsn",'--output',"$R\mem\$v-$b.ses",'--report',"$R\mem\$v-$b.json",'--large-pages') + $run[3]
  $sw=[Diagnostics.Stopwatch]::StartNew()
  $p = Start-Process "$R\$($run[1])\hyperroute.exe" -ArgumentList $a -PassThru -NoNewWindow -RedirectStandardError "$R\mem\$v-$b.err"
  $pw=0; $pp=0
  if(-not $p){ "start failed $v $b" | Add-Content $out; continue }; while(-not $p.HasExited){ try { $p.Refresh(); if($p.PeakWorkingSet64 -gt $pw){$pw=$p.PeakWorkingSet64}; if($p.PeakPagedMemorySize64 -gt $pp){$pp=$p.PeakPagedMemorySize64} } catch {}; Start-Sleep -Milliseconds 250 }
  "{0,-7} {1,-30} exit={2} wall={3:N1}s peak_working_set_MB={4:N0} peak_private_MB={5:N0}" -f $v,$b,$p.ExitCode,$sw.Elapsed.TotalSeconds,($pw/1MB),($pp/1MB) | Add-Content $out
}
"done " + [DateTime]::UtcNow.ToString('o') | Add-Content $out


