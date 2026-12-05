@echo off
setlocal
cd /d "%~dp0"
set "APPDIR=%CD%"
cd ..
set "ROOT=%CD%"
cd "%APPDIR%"

set "VCTOOLS=G:\Program Files\Microsoft Visual Studio\2019\BuildTools\VC\Tools\MSVC\14.27.29110"
set "SDKROOT=G:\Program Files\Windows Kits\10"
set "SDKVER=10.0.19041.0"
set "CLX=%VCTOOLS%\bin\Hostx64\x64\cl.exe"
set "LNKX=%VCTOOLS%\bin\Hostx64\x64\link.exe"
set "RCX=%SDKROOT%\bin\%SDKVER%\x64\rc.exe"
set "OUT=%ROOT%\dist\Midnight.exe"
set "PRELUDE=%APPDIR%\prelude.h"

if not exist "%CLX%" goto :nocl
if not exist "%RCX%" goto :norc
if not exist "%PRELUDE%" goto :noprelude
if not exist "%ROOT%\bin\MidnightMapper.exe" goto :nomap
dir /b "%ROOT%\driver\*.sys" >nul 2>&1 || goto :nodrv

set "INC1=%APPDIR%"
set "INC2=%ROOT%"
set "INC3=%ROOT%\shared"
set "INC4=%SDKROOT%\Include\%SDKVER%\ucrt"
set "INC5=%SDKROOT%\Include\%SDKVER%\um"
set "INC6=%SDKROOT%\Include\%SDKVER%\shared"
set "VCINC=%VCTOOLS%\include"
set "INCLUDE=%INC1%;%INC2%;%INC3%;%INC4%"
set "INCLUDE=%INCLUDE%;%INC5%;%INC6%;%VCINC%;%INCLUDE%"

set "LIB1=%VCTOOLS%\lib\x64"
set "LIB2=%SDKROOT%\Lib\%SDKVER%\ucrt\x64"
set "LIB3=%SDKROOT%\Lib\%SDKVER%\um\x64"
set "LIB=%LIB1%;%LIB2%;%LIB3%;%LIB%"
set "PATH=%VCTOOLS%\bin\Hostx64\x64;%PATH%"

if not exist "build" mkdir "build"
if not exist "%ROOT%\dist" mkdir "%ROOT%\dist"

set "CFLAGS=/nologo /O2 /W3 /MT /DUNICODE /D_UNICODE"
set "CFLAGS=%CFLAGS% /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN"

"%RCX%" /nologo /fo build\app.res app.rc || goto :fail

for %%F in (main state bios transport volume nic nicfilt gpu monitor winid gui machinesid) do (
    echo [cc] %%F.c
    "%CLX%" %CFLAGS% /FI"%PRELUDE%" /c "%%F.c" /Fo:"build\%%F.obj" || goto :fail
)

echo [link] Midnight.exe
set "LNKLIBS=advapi32.lib bcrypt.lib user32.lib gdi32.lib comctl32.lib"
set "LNKLIBS=%LNKLIBS% uxtheme.lib dwmapi.lib shell32.lib msimg32.lib"
set "LNKLIBS=%LNKLIBS% setupapi.lib iphlpapi.lib uuid.lib"
rem The manifest lives in app.rc (id 24) so cvtres must not be handed a second one.
"%LNKX%" /nologo /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /INCREMENTAL:NO ^
  /OUT:"%OUT%" /MANIFEST:NO ^
  build\main.obj build\state.obj build\bios.obj build\transport.obj build\volume.obj ^
  build\nic.obj build\nicfilt.obj build\gpu.obj build\monitor.obj build\winid.obj ^
  build\machinesid.obj build\gui.obj build\app.res ^
  %LNKLIBS% || goto :fail

echo BUILD_OK
exit /b 0

:nocl
echo [ERROR] No encuentro cl.exe x64 en %CLX%
exit /b 1
:norc
echo [ERROR] No encuentro rc.exe en %RCX%
exit /b 1
:noprelude
echo [ERROR] No existe %PRELUDE%
exit /b 1
:nomap
echo [ERROR] Compila el mapper antes: no existe %ROOT%\bin\MidnightMapper.exe
exit /b 1
:nodrv
echo [ERROR] Compila el driver antes: no hay ningun .sys en %ROOT%\driver
exit /b 1
:fail
echo BUILD_FAIL
exit /b 1