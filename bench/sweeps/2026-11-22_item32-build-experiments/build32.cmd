@echo off
setlocal enabledelayedexpansion
set R=D:\hr-item32-2026-11-22
set D=D:\hr-clang-2026-11-21\round_1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist %R%\src git clone -q -b item-32-build-experiments https://github.com/lfarrand/hyperroute.git %R%\src > %R%\clone.log 2>&1
git -C %R%\src pull -q >> %R%\clone.log 2>&1
git -C %R%\src log --oneline -1 >> %R%\clone.log
set COMMON=-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe" "-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe" -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
del %R%\build.exit 2>nul
cmake -S %R%\src -B %R%\b-base %COMMON% > %R%\b-base.log 2>&1
cmake --build %R%\b-base >> %R%\b-base.log 2>&1
echo base %errorlevel% >> %R%\build.exit
cmake -S %R%\src -B %R%\b-mi %COMMON% -DKR_MIMALLOC=ON > %R%\b-mi.log 2>&1
cmake --build %R%\b-mi >> %R%\b-mi.log 2>&1
echo mi %errorlevel% >> %R%\build.exit
cmake -S %R%\src -B %R%\b-lto %COMMON% -DKR_LTO=ON > %R%\b-lto.log 2>&1
cmake --build %R%\b-lto >> %R%\b-lto.log 2>&1
echo lto %errorlevel% >> %R%\build.exit
cmake -S %R%\src -B %R%\b-pgogen %COMMON% -DKR_PGO=GENERATE -DKR_PGO_DATA=D:/hr-item32-2026-11-22/prof > %R%\b-pgogen.log 2>&1
cmake --build %R%\b-pgogen >> %R%\b-pgogen.log 2>&1
echo pgogen %errorlevel% >> %R%\build.exit
mkdir %R%\train 2>nul
for %%B in (pic_programmer StickHub interf_u) do (
  %R%\b-pgogen\hyperroute.exe --input %D%\%%B.dsn --output %R%\train\%%B.ses --report %R%\train\%%B.json --threads 32 > %R%\train\%%B.out 2>&1
  echo train %%B !errorlevel! >> %R%\build.exit
)
"C:\Program Files\LLVM\bin\llvm-profdata.exe" merge -o %R%\train.profdata %R%\prof > %R%\profdata.log 2>&1
echo profdata %errorlevel% >> %R%\build.exit
cmake -S %R%\src -B %R%\b-pgo %COMMON% -DKR_PGO=USE -DKR_PGO_DATA=D:/hr-item32-2026-11-22/train.profdata > %R%\b-pgo.log 2>&1
cmake --build %R%\b-pgo >> %R%\b-pgo.log 2>&1
echo pgo %errorlevel% >> %R%\build.exit
echo done >> %R%\build.exit
