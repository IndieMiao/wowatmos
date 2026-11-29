@echo off
rem Builds build\wowatmos.dll (32-bit) with the VS 2022 x86 toolchain and its bundled CMake/Ninja.
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo || exit /b 1
cmake --build build || exit /b 1
echo built: %~dp0build\wowatmos.dll
