@echo off
set R=D:\hr-gcc-2026-11-28
set "S=%~dp0..\..\.."
python "%S%\tools\ab_bench.py" --variant clang=%R%\b-clang\hyperroute.exe --variant gcc=%R%\b-gcc\hyperroute.exe --dsn-dir D:\hr-clang-2026-11-21\round_1 --rounds 3 --require-identical --timeout 1800 --out %R%\ab --json %R%\ab.json -- --threads 32 --large-pages > %R%\ab.out 2> %R%\ab.err
echo ab exit %errorlevel% > %R%\ab.exit
