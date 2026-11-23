@echo off
setlocal
set R=D:\hr-item32-2026-11-22
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if exist %R%\cl-src rmdir /s /q %R%\cl-src
git clone -q -b item-32-build-experiments https://github.com/lfarrand/hyperroute.git %R%\cl-src > %R%\cl.log 2>&1
copy /y D:\hr-review-2026-11-21\item32\CMakeLists.txt %R%\cl-src\CMakeLists.txt >> %R%\cl.log
if exist %R%\cl-prof rmdir /s /q %R%\cl-prof
if exist %R%\cl-gen rmdir /s /q %R%\cl-gen
if exist %R%\cl-use rmdir /s /q %R%\cl-use
mkdir %R%\clo\cl-gen %R%\clo\cl-use 2>nul
set CC="-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang-cl.exe"
cmake -S %R%\cl-src -B %R%\cl-gen -G Ninja -DCMAKE_BUILD_TYPE=Release %CC% -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF -DKR_PGO=GENERATE -DKR_PGO_DATA=%R%\cl-prof >> %R%\cl.log 2>&1
cmake --build %R%\cl-gen >> %R%\cl.log 2>&1
echo gen-build %errorlevel% > %R%\cl.exit
%R%\cl-gen\hyperroute.exe --input D:\hr-clang-2026-11-21\round_1\StickHub.dsn --output %R%\clo\cl-gen\out.ses --threads 32 >> %R%\cl.log 2>&1
echo gen-run %errorlevel% >> %R%\cl.exit
dir /b %R%\cl-prof >> %R%\cl.exit 2>&1
"C:\Program Files\LLVM\bin\llvm-profdata.exe" merge -o %R%\cl.profdata %R%\cl-prof >> %R%\cl.log 2>&1
echo merge %errorlevel% >> %R%\cl.exit
cmake -S %R%\cl-src -B %R%\cl-use -G Ninja -DCMAKE_BUILD_TYPE=Release %CC% -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF -DKR_PGO=USE -DKR_PGO_DATA=%R%\cl.profdata >> %R%\cl.log 2>&1
cmake --build %R%\cl-use >> %R%\cl.log 2>&1
echo use-build %errorlevel% >> %R%\cl.exit
%R%\cl-use\hyperroute.exe --input D:\hr-clang-2026-11-21\round_1\StickHub.dsn --output %R%\clo\cl-use\out.ses --threads 32 >> %R%\cl.log 2>&1
echo use-run %errorlevel% >> %R%\cl.exit
fc /b %R%\clo\cl-gen\out.ses %R%\clo\cl-use\out.ses > nul
echo ses-same %errorlevel% >> %R%\cl.exit
echo done >> %R%\cl.exit
