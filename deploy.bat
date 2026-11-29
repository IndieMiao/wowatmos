@echo off
rem Copies build\wowatmos.dll into the client folder and makes sure dlls.txt loads it.
setlocal
set GAME=%~1
if "%GAME%"=="" set GAME=D:\tw\twmoa_1172_new2
copy /y "%~dp0build\wowatmos.dll" "%GAME%\wowatmos.dll" || exit /b 1
findstr /x /c:"wowatmos.dll" "%GAME%\dlls.txt" >nul || echo wowatmos.dll>>"%GAME%\dlls.txt"
echo deployed to %GAME%
