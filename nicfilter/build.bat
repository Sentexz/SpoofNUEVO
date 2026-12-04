@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

set "WINSDK=C:\Program Files (x86)\Windows Kits\10"
set "SDK=10.0.26100.0"
if not exist "%WINSDK%\Include\%SDK%\km\ndis.h" (
    for /d %%D in ("%WINSDK%\Include\10.*") do (
        if not exist "%WINSDK%\Include\%SDK%\km\ndis.h" set "SDK=%%~nxD"
    )
)

set "VS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
) do if not defined VS if exist "%%~P\VC\Tools\MSVC" set "VS=%%~P"
if not defined VS (
    echo [ERROR] Visual Studio with the MSVC toolset was not found.
    exit /b 1
)

set "MSVC="
for /d %%D in ("%VS%\VC\Tools\MSVC\*") do set "MSVC=%%~nxD"
if not defined MSVC (
    echo [ERROR] No MSVC toolset was found.
    exit /b 1
)
set "CLX=%VS%\VC\Tools\MSVC\%MSVC%\bin\Hostx64\x64\cl.exe"
set "LNKX=%VS%\VC\Tools\MSVC\%MSVC%\bin\Hostx64\x64\link.exe"
set "INC_KM=%WINSDK%\Include\%SDK%\km"
set "INC_SH=%WINSDK%\Include\%SDK%\shared"
set "INC_CRT=%WINSDK%\Include\%SDK%\km\crt"
set "LIB_KM=%WINSDK%\Lib\%SDK%\km\x64"

if not exist "%CLX%" echo [ERROR] cl.exe missing: %CLX% & exit /b 1
if not exist "%INC_KM%\ndis.h" echo [ERROR] WDK headers missing: %INC_KM% & exit /b 1
if not exist x64 mkdir x64

set "CFLAGS=/c /nologo /W3 /O2 /D_WIN64 /D_AMD64_ /DAMD64 /DNDEBUG /MT /GS- /Zc:wchar_t /Zc:forScope /GR- /kernel /DNDIS630 /DNDIS_SUPPORT_NDIS630"

echo [1/2] nicfilter.c
"%CLX%" %CFLAGS% /I"%INC_KM%" /I"%INC_SH%" /I"%INC_CRT%" /Fo"x64\nicfilter.obj" nicfilter.c || goto fail

echo [2/2] link nicfilter.sys
"%LNKX%" /OUT:"x64\nicfilter.sys" /NOLOGO /NODEFAULTLIB /LIBPATH:"%LIB_KM%" ndis.lib ntoskrnl.lib BufferOverflowK.lib ^
  /SUBSYSTEM:NATIVE /DRIVER /ENTRY:DriverEntry /MACHINE:X64 /KERNEL "x64\nicfilter.obj" || goto fail

copy /Y "x64\nicfilter.sys" "nicfilter.sys" >nul || goto fail

rem Sign the binary first so the catalog hash covers the final image.
set "INF2CAT=%WINSDK%\bin\%SDK%\x86\Inf2Cat.exe"
set "SIGNTOOL=%WINSDK%\bin\%SDK%\x64\signtool.exe"
if exist "%SIGNTOOL%" "%SIGNTOOL%" sign /q /fd SHA256 /n "HWID Spoofer Dev" nicfilter.sys >nul 2>&1
if exist "%INF2CAT%" "%INF2CAT%" /driver:"%~dp0." /os:10_X64 >nul
if exist "%SIGNTOOL%" if exist "rrspoofernic.cat" "%SIGNTOOL%" sign /q /fd SHA256 /n "HWID Spoofer Dev" rrspoofernic.cat >nul 2>&1

echo BUILD_OK -^> nicfilter.sys
exit /b 0

:fail
echo BUILD_FAIL
exit /b 1
