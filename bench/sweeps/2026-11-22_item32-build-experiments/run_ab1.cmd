@echo off
set R=D:\hr-item32-2026-11-22
python %R%\src\tools\ab_bench.py --variant base=%R%\b-base\hyperroute.exe --variant mimalloc=%R%\b-mi\hyperroute.exe --variant lto=%R%\b-lto\hyperroute.exe --variant pgo=%R%\b-pgo\hyperroute.exe --dsn-dir D:\hr-clang-2026-11-21\round_1 --rounds 3 --require-identical --timeout 1800 --out %R%\ab1 --json %R%\ab1.json -- --threads 32 > %R%\ab1.out 2> %R%\ab1.err
echo ab1 exit %errorlevel% > %R%\ab1.exit
