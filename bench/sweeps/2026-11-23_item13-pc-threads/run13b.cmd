@echo off
setlocal
set R=D:\hr-item13b-2026-11-23
if not exist %R% mkdir %R%
if not exist %R%\dsn mkdir %R%\dsn
copy /y D:\hr-clang-2026-11-21\round_1\video.* %R%\dsn\ >nul
copy /y D:\hr-clang-2026-11-21\round_1\kit-dev-coldfire-xilinx_5213.* %R%\dsn\ >nul
copy /y D:\hr-clang-2026-11-21\round_1\interf_u.* %R%\dsn\ >nul
del /q %R%\dsn\*.ses %R%\dsn\*.json 2>nul
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist %R%\src git clone -q -b item-13-later-phases-parallel https://github.com/lfarrand/hyperroute.git %R%\src > %R%\clone.log 2>&1
git -C %R%\src pull -q >> %R%\clone.log 2>&1
git -C %R%\src log --oneline -1 >> %R%\clone.log
if not exist %R%\main git clone -q https://github.com/lfarrand/hyperroute.git %R%\main >> %R%\clone.log 2>&1
git -C %R%\main fetch -q >> %R%\clone.log 2>&1
git -C %R%\main checkout -q a89feea >> %R%\clone.log 2>&1
git -C %R%\main log --oneline -1 >> %R%\clone.log
set CM=-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe" -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake -S %R%\src -B %R%\b-branch %CM% > %R%\build.log 2>&1
cmake --build %R%\b-branch >> %R%\build.log 2>&1
echo branch %errorlevel% > %R%\build.exit
cmake -S %R%\main -B %R%\b-main %CM% >> %R%\build.log 2>&1
cmake --build %R%\b-main >> %R%\build.log 2>&1
echo main %errorlevel% >> %R%\build.exit
python %R%\src\tools\ab_bench.py --variant "main8=%R%\b-main\hyperroute.exe" --variant "br8=%R%\b-branch\hyperroute.exe::--speculate 0" --variant "br8off=%R%\b-branch\hyperroute.exe::--speculate 1" --dsn-dir %R%\dsn --rounds 5 --require-identical --timeout 1800 --out %R%\ab --json %R%\ab.json -- --threads 8 --large-pages > %R%\ab.out 2> %R%\ab.err
echo ab exit %errorlevel% > %R%\ab.exit
