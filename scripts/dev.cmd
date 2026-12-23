@echo off
rem Runs any command inside the MSVC environment of this computer (x64 or ARM64) with VS's bundled CMake and Ninja on PATH.
rem   scripts\dev.cmd cmake --preset release
setlocal
set "TOOLS=x86.x64" & set "VARS=vcvars64.bat"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "TOOLS=ARM64" & set "VARS=vcvarsarm64.bat"
set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.%TOOLS% -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT echo No Visual Studio with C++ tools found.& exit /b 1
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSROOT%\VC\Auxiliary\Build\%VARS%" >nul || exit /b 1
set "PATH=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%VSROOT%\VC\Tools\Llvm\x64\bin;%PATH%"
%*
exit /b %ERRORLEVEL%
