@echo off
setlocal
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "delims=" %%i in ('.\vswhere.exe -latest -all -prerelease -products * -property installationPath') do set "VSDIR=%%i"
popd
if not defined VSDIR (
    echo Visual Studio with C++ tools not found.
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /EHsc /utf-8 /std:c++17 /DUNICODE /D_UNICODE showspeed.cpp /Fe:showspeed.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:showspeed.manifest
