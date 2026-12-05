@echo off
setlocal
cd /d "%~dp0"
set "VS="
for %%P in (
    "G:\Program Files\Microsoft Visual Studio\2019\BuildTools"
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"

if not defined VS ( echo [ERROR] vcvars64.bat not found. & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set "UCRT=F:\Windows Kits\10\include\10.0.26100.0\ucrt"
set "UCRTLIB=F:\Windows Kits\10\lib\10.0.26100.0\ucrt\x64"
if not exist "%UCRT%\ctype.h" ( echo [ERROR] ucrt headers not found. & exit /b 1 )
if not exist "%UCRTLIB%\ucrt.lib" ( echo [ERROR] ucrt libs not found. & exit /b 1 )
set "INCLUDE=%UCRT%;%INCLUDE%"
set "LIB=%UCRTLIB%;%LIB%"

if not exist "..\mapper\build\kdmapper.exe" ( echo [ERROR] Build the standalone mapper first. & exit /b 1 )
if not exist "..\driver\felonious.sys" ( echo [ERROR] Build the standalone driver first. & exit /b 1 )
if not exist "build" mkdir "build"
if not exist "..\dist" mkdir "..\dist"

set "CFLAGS=/nologo /O2 /W3 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%UCRT%" /I.. /I..\shared"

echo [1/14] resources
rc /nologo /fo build\app.res app.rc || goto fail
echo [2/14] main.c
cl %CFLAGS% /c main.c /Fo:build\main.obj || goto fail
echo [3/14] state.c
cl %CFLAGS% /c state.c /Fo:build\state.obj || goto fail
echo [4/14] bios.c
cl %CFLAGS% /c bios.c /Fo:build\bios.obj || goto fail
echo [5/14] transport.c
cl %CFLAGS% /c transport.c /Fo:build\transport.obj || goto fail
echo [6/14] volume.c
cl %CFLAGS% /c volume.c /Fo:build\volume.obj || goto fail
echo [7/14] nic.c
cl %CFLAGS% /c nic.c /Fo:build\nic.obj || goto fail
echo [8/14] nicfilt.c
cl %CFLAGS% /c nicfilt.c /Fo:build\nicfilt.obj || goto fail
echo [9/14] gpu.c
cl %CFLAGS% /c gpu.c /Fo:build\gpu.obj || goto fail
echo [10/14] monitor.c
cl %CFLAGS% /c monitor.c /Fo:build\monitor.obj || goto fail
echo [11/14] winid.c
cl %CFLAGS% /c winid.c /Fo:build\winid.obj || goto fail
echo [12/14] gui.c
cl %CFLAGS% /c gui.c /Fo:build\gui.obj || goto fail
echo [13/14] machinesid.c
cl %CFLAGS% /c machinesid.c /Fo:build\machinesid.obj || goto fail
echo [14/14] link FeloniousSpoofer.exe
link /nologo /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /INCREMENTAL:NO ^
  /LIBPATH:"%UCRTLIB%" ^
  /OUT:..\dist\FeloniousSpoofer.exe ^
  build\main.obj build\state.obj build\bios.obj build\transport.obj build\volume.obj build\nic.obj build\nicfilt.obj build\gpu.obj build\monitor.obj build\winid.obj build\machinesid.obj build\gui.obj build\app.res ^
  advapi32.lib bcrypt.lib user32.lib gdi32.lib comctl32.lib uxtheme.lib dwmapi.lib shell32.lib msimg32.lib setupapi.lib iphlpapi.lib uuid.lib || goto fail
echo BUILD_OK -^> dist\FeloniousSpoofer.exe
exit /b 0
:fail
echo BUILD_FAIL
exit /b 1