@echo off
rem Build SGVCD300 Recompiled from source: bin\SGVCD300-Recompiled-Classic.exe and bin\SGVCD300-Recompiled-Modern.exe
rem (single 32-bit x86 files; they run on x86, x64 and ARM64 Windows).
rem
rem   build.cmd            both programs
rem   build.cmd classic    only the Classic program (needs only the C++ tools)
rem   build.cmd modern     only the Modern program
rem
rem Needs: Visual Studio 2022 or later, or its Build Tools, with "Desktop development with C++" (MSVC x86/x64 tools
rem and a Windows SDK); for Modern also the .NET 10 SDK (the first build downloads the Windows App SDK and Win2D
rem from NuGet). Everything else is in third_party\. Work files go to build\.
setlocal
cd /d "%~dp0"
set ROOT=%~dp0
set ROOT=%ROOT:~0,-1%
set WHAT=%~1
if "%WHAT%"=="" set WHAT=all
if not "%WHAT%"=="all" if not "%WHAT%"=="classic" if not "%WHAT%"=="modern" (echo usage: build.cmd [classic^|modern] & exit /b 1)

rem relative to this folder (the script runs from it), so a path with spaces works
set CORE=src\core
set BY=src\byod
set SDL=third_party\SDL2
set TCC=third_party\tinycc-x86
set MPEG=third_party\pl_mpeg
for %%d in (bin build build\classic build\engine) do if not exist %%d mkdir %%d

rem ---- the MSVC tools for 32-bit x86 ----
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not exist "%VSWHERE%" (echo Visual Studio or its Build Tools were not found. & exit /b 1)
set VS=
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
if "%VS%"=="" (echo The C++ tools are missing: add "Desktop development with C++" in the Visual Studio Installer. & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>nul || exit /b 1

set SOURCES=%CORE%\nes.c %CORE%\disc_game.c %CORE%\native_hook.c %CORE%\recomp.c %CORE%\recomp_rt.c %CORE%\filters.c %CORE%\pack.c %BY%\disc_import.c %BY%\byod_core.c
set INC=/D_CRT_SECURE_NO_WARNINGS /I%SDL%\include /I%CORE% /I%BY% /I%MPEG%

if "%WHAT%"=="modern" goto modern

rem ---- SGVCD300-Recompiled-Classic.exe: SDL2 window; SDL2.dll and TinyCC are packed inside the .exe ----
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I%CORE% /Fobuild\ /Fe:build\packtool.exe tools\packtool.c /link cabinet.lib bcrypt.lib >nul || exit /b 1
build\packtool.exe build\classic.pak - - %SDL%\lib\x86\SDL2.dll %TCC% || exit /b 1
> build\classic.rc echo 1 ICON "%ROOT:\=\\%\\icon.ico"
>> build\classic.rc echo SGVPACK RCDATA "%ROOT:\=\\%\\build\\classic.pak"
rc /nologo /fo build\classic.res build\classic.rc || exit /b 1
cl /nologo /W3 /O2 /DBYOD %INC% /Fobuild\classic\ %CORE%\menu_viewer.c %CORE%\winmenu.c %SOURCES% %BY%\byod_win.c build\classic.res ^
   /link /MACHINE:X86 /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /MANIFEST:EMBED /MANIFESTUAC:"level='asInvoker' uiAccess='false'" ^
   /MANIFESTDEPENDENCY:"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" ^
   /LIBPATH:%SDL%\lib\x86 SDL2.lib user32.lib gdi32.lib shell32.lib comdlg32.lib comctl32.lib cabinet.lib bcrypt.lib delayimp.lib /DELAYLOAD:SDL2.dll ^
   /OUT:bin\SGVCD300-Recompiled-Classic.exe >build\classic.log || (type build\classic.log & exit /b 1)
echo built bin\SGVCD300-Recompiled-Classic.exe
if "%WHAT%"=="classic" goto done

:modern
rem ---- SGVCD300-Recompiled-Modern.exe: engine.dll (the same C core), then the WinUI 3 app as one .NET file ----
where dotnet >nul 2>nul || (echo The .NET 10 SDK is needed for the Modern program: https://dotnet.microsoft.com/download & exit /b 1)
cl /nologo /W3 /O2 /LD /DBYOD /DNO_NATIVE %INC% /Fobuild\engine\ src\engine\engine.c %SOURCES% ^
   /link /MACHINE:X86 /LIBPATH:%SDL%\lib\x86 SDL2.lib cabinet.lib bcrypt.lib gdi32.lib user32.lib ^
   /IMPLIB:build\engine\engine.lib /OUT:build\engine\engine.dll >build\engine.log || (type build\engine.log & exit /b 1)
if exist build\modern rmdir /s /q build\modern
pushd src\winui
dotnet publish -c ReleaseBYOD -r win-x86 -p:Platform=x86 -p:Edition=BYOD -p:SingleFile=true ^
   -p:EngineDir="%ROOT%\build\engine\\" -p:SdlDll="%ROOT%\%SDL%\lib\x86\SDL2.dll" -p:TccDir="%ROOT%\%TCC%\\" -p:ControlsTxt="%ROOT%\CONTROLS.txt" ^
   -p:AssemblyName=SGVCD300-Recompiled-Modern -o "%ROOT%\build\modern" >"%ROOT%\build\modern.log" || (popd & type "%ROOT%\build\modern.log" & exit /b 1)
popd
copy /y build\modern\SGVCD300-Recompiled-Modern.exe bin\ >nul || exit /b 1
echo built bin\SGVCD300-Recompiled-Modern.exe

:done
