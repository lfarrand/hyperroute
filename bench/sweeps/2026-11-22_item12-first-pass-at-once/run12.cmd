@echo off
setlocal
set R=D:\hr-item12-2026-11-22
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist %R%\src git clone -q -b item-12-snapshot-batches https://github.com/lfarrand/hyperroute.git %R%\src > %R%\clone.log 2>&1
git -C %R%\src pull -q >> %R%\clone.log 2>&1
git -C %R%\src log --oneline -1 >> %R%\clone.log
cmake -S %R%\src -B %R%\build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe" -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF > %R%\build.log 2>&1
cmake --build %R%\build >> %R%\build.log 2>&1
echo build %errorlevel% > %R%\build.exit
python %R%\src\tools\ab_bench.py --variant A=%R%\build\hyperroute.exe --variant "B=%R%\build\hyperroute.exe::--max-scratch-mb 16384" --variant "C=%R%\build\hyperroute.exe::--max-scratch-mb 16384 --first-pass-at-once" --dsn-dir D:\hr-clang-2026-11-21\round_1 --rounds 3 --require-identical --timeout 1800 --out %R%\ab --json %R%\ab.json -- --threads 32 --large-pages > %R%\ab.out 2> %R%\ab.err
echo ab exit %errorlevel% > %R%\ab.exit
