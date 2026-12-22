@echo off
setlocal enabledelayedexpansion
set R=D:\hr-item32-2026-11-22
set D=D:\hr-clang-2026-11-21\round_1
:wait
if not exist %R%\ab1.exit (
  ping -n 31 127.0.0.1 >nul
  goto wait
)
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cl 2> %R%\cl-version.txt
set COMMON=-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl -DCMAKE_C_COMPILER=cl -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
del %R%\msvc.exit 2>nul
cmake -S %R%\src -B %R%\m-base %COMMON% > %R%\m-base.log 2>&1
cmake --build %R%\m-base >> %R%\m-base.log 2>&1
echo mbase %errorlevel% >> %R%\msvc.exit
cmake -S %R%\src -B %R%\m-lto %COMMON% -DKR_LTO=ON > %R%\m-lto.log 2>&1
cmake --build %R%\m-lto >> %R%\m-lto.log 2>&1
echo mlto %errorlevel% >> %R%\msvc.exit
cmake -S %R%\src -B %R%\m-pgo %COMMON% -DKR_PGO=GENERATE -DKR_PGO_DATA=D:/hr-item32-2026-11-22/m-pgo/hyperroute.pgd > %R%\m-pgogen.log 2>&1
cmake --build %R%\m-pgo >> %R%\m-pgogen.log 2>&1
echo mpgogen %errorlevel% >> %R%\msvc.exit
mkdir %R%\m-train 2>nul
for %%B in (pic_programmer StickHub interf_u) do (
  %R%\m-pgo\hyperroute.exe --input %D%\%%B.dsn --output %R%\m-train\%%B.ses --report %R%\m-train\%%B.json --threads 32 > %R%\m-train\%%B.out 2>&1
  echo mtrain %%B !errorlevel! >> %R%\msvc.exit
)
copy /y %R%\m-pgo\hyperroute.exe %R%\m-pgo\hyperroute-instrumented.exe >nul
cmake -S %R%\src -B %R%\m-pgo %COMMON% -DKR_PGO=USE -DKR_PGO_DATA=D:/hr-item32-2026-11-22/m-pgo/hyperroute.pgd > %R%\m-pgo.log 2>&1
cmake --build %R%\m-pgo >> %R%\m-pgo.log 2>&1
echo mpgo %errorlevel% >> %R%\msvc.exit
python %R%\src\tools\ab_bench.py --variant clang=%R%\b-base\hyperroute.exe --variant msvc=%R%\m-base\hyperroute.exe --variant msvc-ltcg=%R%\m-lto\hyperroute.exe --variant msvc-pgo=%R%\m-pgo\hyperroute.exe --dsn-dir %D% --rounds 3 --require-identical --timeout 1800 --out %R%\ab2 --json %R%\ab2.json -- --threads 32 > %R%\ab2.out 2> %R%\ab2.err
echo ab2 exit %errorlevel% > %R%\ab2.exit
