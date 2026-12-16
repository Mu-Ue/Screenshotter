@echo off
rem Usage: build.bat        -> build\Screenshotter.exe
rem        build.bat test   -> build and run the self-test
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
if not exist build\obj mkdir build\obj
if not exist build\test mkdir build\test

rem /guard:cf + /CETCOMPAT: Control Flow Guard and CET shadow stack (exploit mitigation).
set FLAGS=/nologo /std:c++17 /O2 /GL /EHs-c- /GR- /MT /W4 /sdl /guard:cf /guard:ehcont /DUNICODE /D_UNICODE /D_HAS_EXCEPTIONS=0
rem comctl32, gdiplus, comdlg32, ole32, oleaut32 and dwmapi are delay-loaded: they only load when first used.
rem DEPENDENTLOADFLAG 0x800: static imports resolve from System32 only (no DLL planting next to the exe).
set LIBS=user32.lib gdi32.lib shell32.lib advapi32.lib imm32.lib dwmapi.lib gdiplus.lib comdlg32.lib ole32.lib oleaut32.lib taskschd.lib comctl32.lib delayimp.lib /DELAYLOAD:comctl32.dll /DELAYLOAD:gdiplus.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:comdlg32.dll /DELAYLOAD:ole32.dll /DELAYLOAD:oleaut32.dll /guard:cf /guard:ehcont /CETCOMPAT /DEPENDENTLOADFLAG:0x800

if /i "%~1"=="test" goto test
rc /nologo /fo build\obj\app.res src\app.rc || exit /b 1
cl %FLAGS% /Fobuild\obj\ /Febuild\Screenshotter.exe src\*.cpp build\obj\app.res /link /LTCG /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF %LIBS% || exit /b 1
rem Keep an installed shortcut pointing to the protected copy.
if exist "%ProgramFiles%\Screenshotter\Screenshotter.exe" exit /b 0
set "APP_BUILD=%~dp0build"
powershell -NoProfile -Command "$s=(New-Object -ComObject WScript.Shell).CreateShortcut([Environment]::GetFolderPath('Programs')+'\Screenshotter.lnk'); $s.TargetPath=Join-Path $env:APP_BUILD 'Screenshotter.exe'; $s.WorkingDirectory=$env:APP_BUILD; $s.Save()" || exit /b 1
exit /b 0

:test
cl %FLAGS% /Isrc /Fobuild\test\ /Febuild\selftest.exe tests\selftest.cpp tests\clipboard.cpp src\save.cpp src\capture.cpp src\toolbar.cpp src\ui.cpp src\canvas.cpp /link /LTCG /SUBSYSTEM:CONSOLE dwmapi.lib ole32.lib shell32.lib comdlg32.lib uuid.lib user32.lib gdi32.lib gdiplus.lib comctl32.lib delayimp.lib /DELAYLOAD:comctl32.dll || exit /b 1
build\selftest.exe
