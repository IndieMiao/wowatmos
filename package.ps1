# Builds the Release DLL and packs dist\wowatmos-v<version>.zip:
#   wowatmos.dll                     -> next to WoW.exe
#   Interface\AddOns\WowAtmos\       -> settings addon (/watmos)
#   README.md, INSTALL.txt
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
cmd /c "`"$root\build.bat`" release"
if ($LASTEXITCODE -ne 0) { throw 'build failed' }
$version = (Select-String -Path "$root\CMakeLists.txt" -Pattern 'project\(wowatmos VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$stage = Join-Path $root "dist\wowatmos-v$version"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force "$stage\Interface\AddOns" | Out-Null
Copy-Item "$root\build-release\wowatmos.dll" $stage
Copy-Item -Recurse "$root\addon\WowAtmos" "$stage\Interface\AddOns\WowAtmos"
Copy-Item "$root\README.md" $stage
@"
wowatmos v$version - WoW 1.12.1 (5875), DXVK d3d9.dll, VanillaFixes loader

1. Copy everything in this folder into the game folder (next to WoW.exe):
   wowatmos.dll and Interface\AddOns\WowAtmos.
2. Add a line   wowatmos.dll   to dlls.txt in the game folder (VanillaFixes loads it).
3. In WTF\Config.wtf set   SET gxMultisample "1"   (MSAA off: the depth buffer must be readable).
4. Start the game. wowatmos.ini is written next to WoW.exe on the first start, the log goes to wowatmos.log.
   /watmos opens the settings; F11 reloads the ini, Ctrl+F11 toggles all effects.
"@ | Set-Content -Encoding ASCII "$stage\INSTALL.txt"
$zip = Join-Path $root "dist\wowatmos-v$version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path "$stage\*" -DestinationPath $zip
Write-Output "packed $zip"
