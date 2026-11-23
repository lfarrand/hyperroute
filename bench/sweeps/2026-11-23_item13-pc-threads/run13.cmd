@echo off
setlocal
set R=D:\hr-item13-2026-11-22
if not exist %R% mkdir %R%
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist %R%\src git clone -q -b item-13-later-phases-parallel https://github.com/lfarrand/hyperroute.git %R%\src > %R%\clone.log 2>&1
git -C %R%\src pull -q >> %R%\clone.log 2>&1
git -C %R%\src log --oneline -1 >> %R%\clone.log
if not exist %R%\main git clone -q https://github.com/lfarrand/hyperroute.git %R%\main >> %R%\clone.log 2>&1
git -C %R%\main checkout -q 54edc04 >> %R%\clone.log 2>&1
git -C %R%\main log --oneline -1 >> %R%\clone.log
set CM=-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe" -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake -S %R%\src -B %R%\b-branch %CM% > %R%\build.log 2>&1
cmake --build %R%\b-branch >> %R%\build.log 2>&1
echo branch %errorlevel% > %R%\build.exit
cmake -S %R%\main -B %R%\b-main %CM% >> %R%\build.log 2>&1
cmake --build %R%\b-main >> %R%\build.log 2>&1
echo main %errorlevel% >> %R%\build.exit
python %R%\src\tools\ab_bench.py --variant "main1=%R%\b-main\hyperroute.exe::--threads 1" --variant "main8=%R%\b-main\hyperroute.exe::--threads 8" --variant "br1=%R%\b-branch\hyperroute.exe::--threads 1" --variant "br8=%R%\b-branch\hyperroute.exe::--threads 8 --speculate 0" --variant "br8off=%R%\b-branch\hyperroute.exe::--threads 8 --speculate 1" --dsn-dir D:\hr-clang-2026-11-21\round_1 --rounds 3 --require-identical --timeout 1800 --out %R%\ab --json %R%\ab.json -- --large-pages > %R%\ab.out 2> %R%\ab.err
echo ab exit %errorlevel% > %R%\ab.exit
