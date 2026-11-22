@echo off
set R=D:\hr-item32-2026-11-22
set D=D:\hr-clang-2026-11-21\round_1
:wait
if not exist %R%\ab2.exit (
  ping -n 31 127.0.0.1 >nul
  goto wait
)
python %R%\src\tools\ab_bench.py --variant base=%R%\b-base\hyperroute.exe --variant pgo=%R%\b-pgo\hyperroute.exe --rounds 5 --require-identical --timeout 1800 --out %R%\ab3 --json %R%\ab3.json %D%\interf_u.dsn %D%\kit-dev-coldfire-xilinx_5213.dsn %D%\video.dsn -- --threads 32 > %R%\ab3.out 2> %R%\ab3.err
echo ab3 exit %errorlevel% > %R%\ab3.exit
