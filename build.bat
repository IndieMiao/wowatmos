@echo off
rem Builds wowatmos.dll (32-bit) with the VS 2022 x86 toolchain and its bundled CMake/Ninja.
rem   build.bat           -> build\wowatmos.dll          (RelWithDebInfo, for development)
rem   build.bat release   -> build-release\wowatmos.dll  (Release)
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0"
set CFG=RelWithDebInfo
set OUT=build
if /i "%~1"=="release" (
  set CFG=Release
  set OUT=build-release
)
cmake -S . -B %OUT% -G Ninja -DCMAKE_BUILD_TYPE=%CFG% || exit /b 1
cmake --build %OUT% || exit /b 1
echo built: %~dp0%OUT%\wowatmos.dll (%CFG%)
