@echo off
setlocal
cd /d "%~dp0"
if not defined VSCMD_VER (
  for /f "tokens=*" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "VS=%%i"
)
if defined VS call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build mkdir build
set "CXX=/nologo /EHsc /std:c++20 /W4 /utf-8 /O2 /MT /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Ithird_party\vise"
cl %CXX% /LD fish_market.cpp /Fobuild\fish_market.obj /link /OUT:build\fish-market.asi /IMPLIB:build\fish-market.lib user32.lib || exit /b 1
cl %CXX% tests.cpp /Fobuild\tests.obj /Febuild\tests.exe /link user32.lib || exit /b 1
build\tests.exe || exit /b 1
dumpbin /nologo /exports build\fish-market.asi | findstr /i "vise_plugin"
dumpbin /nologo /dependents build\fish-market.asi
