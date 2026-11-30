@echo off
rem Copies wowatmos.dll and the WowAtmos addon into the client folder and makes sure dlls.txt loads the dll.
rem   deploy.bat [gamedir] [builddir]   (defaults: D:\tw\twmoa_1172_new2, build)
setlocal
set GAME=%~1
if "%GAME%"=="" set GAME=D:\tw\twmoa_1172_new2
set SRC=%~2
if "%SRC%"=="" set SRC=build
copy /y "%~dp0%SRC%\wowatmos.dll" "%GAME%\wowatmos.dll" || exit /b 1
xcopy /y /i /q "%~dp0addon\WowAtmos" "%GAME%\Interface\AddOns\WowAtmos" >nul || exit /b 1
findstr /x /c:"wowatmos.dll" "%GAME%\dlls.txt" >nul || echo wowatmos.dll>>"%GAME%\dlls.txt"
echo deployed %SRC%\wowatmos.dll to %GAME%
