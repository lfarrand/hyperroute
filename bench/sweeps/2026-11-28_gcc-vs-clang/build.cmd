@echo off
setlocal
set R=D:\hr-gcc-2026-11-28
set S=C:\Users\lee\.t3\worktrees\hyperroute\t3-d4c16288-e4e08bae5e50fe71
del %R%\build.exit 2>nul
git -C %S% log --oneline -1 > %R%\src.txt
rem --- GCC 16.2.0 (MinGW-w64, libstdc++), static runtime, with tests ---
set "PATH=C:\ProgramData\mingw64\mingw64\bin;%PATH%"
cmake -S %S% -B %R%\b-gcc -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=C:/ProgramData/mingw64/mingw64/bin/g++.exe -DCMAKE_C_COMPILER=C:/ProgramData/mingw64/mingw64/bin/gcc.exe "-DCMAKE_EXE_LINKER_FLAGS=-static" -DKR_WERROR=ON -DKR_BUILD_TESTS=ON > %R%\b-gcc.log 2>&1
cmake --build %R%\b-gcc >> %R%\b-gcc.log 2>&1
echo gcc %errorlevel% >> %R%\build.exit
endlocal
setlocal
set R=D:\hr-gcc-2026-11-28
set S=C:\Users\lee\.t3\worktrees\hyperroute\t3-d4c16288-e4e08bae5e50fe71
rem --- Clang 23.1.6 with MSVC STL, same flags as item 32 ---
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cmake -S %S% -B %R%\b-clang -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe" "-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe" -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF > %R%\b-clang.log 2>&1
cmake --build %R%\b-clang >> %R%\b-clang.log 2>&1
echo clang %errorlevel% >> %R%\build.exit
echo done >> %R%\build.exit
