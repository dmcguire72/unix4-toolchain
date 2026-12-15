@echo off
setlocal EnableExtensions
pushd "%~dp0" || exit /b 1

set "DO_CLEAN="
set "DO_DEBUG="
set "RESULT=0"

:parse
if "%~1"=="" goto :parsed
if /i "%~1"=="clean" goto :a_clean
if /i "%~1"=="debug" goto :a_debug
if /i "%~1"=="-h" goto :usage
if /i "%~1"=="--help" goto :usage
if /i "%~1"=="/?" goto :usage
echo build-v4win-msvc: unknown argument "%~1" 1>&2
goto :usage_err
:a_clean
set "DO_CLEAN=1"
shift
goto :parse
:a_debug
set "DO_DEBUG=1"
shift
goto :parse
:parsed

if defined DO_CLEAN goto :clean

where cl.exe >nul 2>&1
if not errorlevel 1 goto :have_cl

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :no_vs
set "VSDIR="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%I"
if not defined VSDIR goto :no_vs
if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto :no_vs
echo Using Visual Studio at %VSDIR%
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl.exe >nul 2>&1
if errorlevel 1 goto :no_vs
:have_cl

set "EMU=tools\emulator"
set "SRC="
for %%F in (cpu fpu hooks loader memory state symbols trace) do call set "SRC=%%SRC%% %EMU%\%%F.c"
for %%F in (host image filesystem main path process signals syscalls) do call set "SRC=%%SRC%% %EMU%\win32\%%F.c"

set "OBJ=tmp\obj\v4win"
set "EXE=bin\v4win.exe"

set "CFLAGS=/nologo /W3 /MP /utf-8 /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS"
set "LFLAGS=/SUBSYSTEM:CONSOLE"
if defined DO_DEBUG goto :flags_debug
set "CFLAGS=%CFLAGS% /O2 /MT /DNDEBUG"
goto :flags_done
:flags_debug
set "CFLAGS=%CFLAGS% /Od /Zi /MTd /D_DEBUG /Fd%OBJ%\vc.pdb"
set "LFLAGS=%LFLAGS% /DEBUG /PDB:bin\v4win.pdb"
:flags_done

if not exist bin mkdir bin
if not exist %OBJ% mkdir %OBJ%

echo   RC      %OBJ%\v4win.res
rc /nologo /I%EMU%\win32 /fo %OBJ%\v4win.res %EMU%\win32\v4win.rc
if errorlevel 1 goto :fail

echo   CL      %EXE%
cl %CFLAGS% /I%EMU% /I%EMU%\win32 /Fo%OBJ%\ /Fe%EXE% %SRC% %OBJ%\v4win.res /link %LFLAGS% kernel32.lib shell32.lib advapi32.lib
if errorlevel 1 goto :fail

echo.
echo Built %EXE%
goto :done

:clean
echo   CLEAN   %EXE% tmp\obj\v4win
if exist bin\v4win.exe del /q bin\v4win.exe
if exist bin\v4win.pdb del /q bin\v4win.pdb
if exist tmp\obj\v4win rmdir /s /q tmp\obj\v4win
goto :done

:no_vs
echo build-v4win-msvc: cl.exe not found. 1>&2
echo   Install Visual Studio 2017 or later with the "Desktop development with C++" 1>&2
echo   workload, or run this from an "x64 Native Tools Command Prompt for VS". 1>&2
echo   (For MinGW/LLVM-mingw use build-v4win-clang.bat or Makefile.v4win.) 1>&2
set "RESULT=1"
goto :done

:usage
echo Usage: build-v4win-msvc.bat [debug^|clean]
goto :done

:usage_err
echo Usage: build-v4win-msvc.bat [debug^|clean] 1>&2
set "RESULT=2"
goto :done

:fail
echo. 1>&2
echo build-v4win-msvc: build failed. 1>&2
set "RESULT=1"

:done
popd
endlocal & exit /b %RESULT%
