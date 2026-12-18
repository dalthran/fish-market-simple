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
dumpbin /nologo /exports build\fish-market.asi | findstr /i "vise_plugin" || exit /b 1
dumpbin /nologo /dependents build\fish-market.asi
rem Assemble the release package (install kit: ASI + README + source)
rem in a fresh staging directory, one copy per allowlisted file, and
rem publish it only after every check succeeds (M15). A missing input
rem fails packaging without publishing a partial directory, and the
rem repository root (.git, logs, inventories) is never archived.
set "STAGE=build\package-staging-%RANDOM%-%RANDOM%"
if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%\third_party\vise" || exit /b 1
copy /y build\fish-market.asi "%STAGE%\" >nul || goto :package_fail
for %%F in (README.md CHANGELOG.md LICENSE build.cmd fish_market.cpp plugin.hpp session.hpp inventory.hpp game.hpp markets.hpp tests.cpp) do (
    copy /y "%%F" "%STAGE%\%%F" >nul || goto :package_fail
)
xcopy /e /i /y third_party\vise "%STAGE%\third_party\vise" >nul || goto :package_fail
for %%F in (fish-market.asi README.md CHANGELOG.md LICENSE build.cmd fish_market.cpp plugin.hpp session.hpp inventory.hpp game.hpp markets.hpp tests.cpp third_party\vise\LICENSE third_party\vise\vise.h) do (
    if not exist "%STAGE%\%%F" goto :package_fail
)
if exist build\package rmdir /s /q build\package
move "%STAGE%" build\package >nul || goto :package_fail
echo Package assembled in build\package
exit /b 0
:package_fail
echo Packaging failed; no partial package published.
if exist "%STAGE%" rmdir /s /q "%STAGE%"
exit /b 1
