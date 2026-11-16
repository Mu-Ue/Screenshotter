@echo off
rem Usage: build.bat        -> build\Screenshotter.exe
rem        build.bat test   -> build and run the self-test
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
if not exist build\obj mkdir build\obj
if not exist build\test mkdir build\test

rem /guard:cf + /CETCOMPAT: Control Flow Guard and CET shadow stack (exploit mitigation).
set FLAGS=/nologo /std:c++17 /O2 /GL /EHs-c- /GR- /MT /W4 /guard:cf /DUNICODE /D_UNICODE /D_HAS_EXCEPTIONS=0
rem d3d11/dxgi/gdiplus are delay-loaded: they (and GPU overlay hooks like RTSS) only load on the first screenshot.
rem DEPENDENTLOADFLAG 0x800: static imports resolve from System32 only (no DLL planting next to the exe).
set LIBS=user32.lib gdi32.lib shell32.lib advapi32.lib imm32.lib dwmapi.lib d3d11.lib dxgi.lib gdiplus.lib comdlg32.lib ole32.lib delayimp.lib /DELAYLOAD:d3d11.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:gdiplus.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:comdlg32.dll /DELAYLOAD:ole32.dll /guard:cf /CETCOMPAT /DEPENDENTLOADFLAG:0x800

if /i "%~1"=="test" goto test
cl %FLAGS% /Fobuild\obj\ /Febuild\Screenshotter.exe src\*.cpp /link /LTCG /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF %LIBS% || exit /b 1
exit /b 0

:test
cl %FLAGS% /Isrc /Fobuild\test\ /Febuild\selftest.exe tests\selftest.cpp src\toolbar.cpp src\ui.cpp /link /LTCG /SUBSYSTEM:CONSOLE user32.lib gdi32.lib gdiplus.lib || exit /b 1
build\selftest.exe
