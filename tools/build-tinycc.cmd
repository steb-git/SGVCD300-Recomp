@echo off
rem Rebuild third_party\tinycc-x86 (libtcc.dll, include\tccdefs.h, lib\libtcc1.a) from TinyCC's source, instead of
rem using the copy in this repository. TinyCC is under the GNU LGPL 2.1; SGVCD300 uses it unmodified.
rem
rem   tools\build-tinycc.cmd              clone https://repo.or.cz/tinycc.git (needs git) at the commit below
rem   tools\build-tinycc.cmd <folder>     use a TinyCC source folder you already have
rem
rem Needs the same C++ tools as build.cmd. Then run build.cmd again.
setlocal
set COMMIT=79ba990875c3c316f8cd06672896063e38f40887
cd /d "%~dp0.."
set ROOT=%CD%
set SRCDIR=%~1
if "%SRCDIR%"=="" (
    set SRCDIR=%ROOT%\build\tinycc-src
    if not exist "%ROOT%\build\tinycc-src\win32" (
        where git >nul 2>nul || (echo git is needed to download TinyCC, or pass a source folder. & exit /b 1)
        git clone https://repo.or.cz/tinycc.git "%ROOT%\build\tinycc-src" || exit /b 1
        git -C "%ROOT%\build\tinycc-src" checkout %COMMIT% || exit /b 1
    )
)
if not exist "%SRCDIR%\win32\build-tcc.bat" (echo Not a TinyCC source folder: %SRCDIR% & exit /b 1)

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
set VS=
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
if "%VS%"=="" (echo Visual Studio C++ tools not found. & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>nul || exit /b 1

rem build-tcc.bat runs tools from its own folder by bare name
set "NoDefaultCurrentDirectoryInExePath="
rem store only the .pdb's name in libtcc.dll, not this PC's folder names (LINK = extra options for link.exe)
set "LINK=/PDBALTPATH:%%_PDB%%"
pushd "%SRCDIR%\win32"
call build-tcc.bat -c cl -t i386 || (popd & exit /b 1)
@echo off
popd

set OUT=%ROOT%\third_party\tinycc-x86
copy /y "%SRCDIR%\win32\libtcc.dll" "%OUT%\" >nul || exit /b 1
copy /y "%SRCDIR%\win32\include\tccdefs.h" "%OUT%\include\" >nul || exit /b 1
copy /y "%SRCDIR%\win32\lib\libtcc1.a" "%OUT%\lib\" >nul || exit /b 1
echo TinyCC rebuilt into third_party\tinycc-x86
