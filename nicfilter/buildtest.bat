@echo off
setlocal
cd /d "%~dp0"
set "WINSDK=C:\Program Files (x86)\Windows Kits\10"
set "SDK=10.0.26100.0"
set "VS=C:\Program Files\Microsoft Visual Studio\18\Community"
set "MSVC="
for /d %%D in ("%VS%\VC\Tools\MSVC\*") do set "MSVC=%%~nxD"
set "CLX=%VS%\VC\Tools\MSVC\%MSVC%\bin\Hostx64\x64\cl.exe"
set "LNKX=%VS%\VC\Tools\MSVC\%MSVC%\bin\Hostx64\x64\link.exe"
set "INC_KM=%WINSDK%\Include\%SDK%\km"
set "INC_SH=%WINSDK%\Include\%SDK%\shared"
set "INC_CRT=%WINSDK%\Include\%SDK%\km\crt"
set "LIB_KM=%WINSDK%\Lib\%SDK%\km\x64"
"%CLX%" /c /nologo /W3 /O2 /D_WIN64 /D_AMD64_ /DAMD64 /DNDEBUG /MT /GS- /kernel /I"%INC_KM%" /I"%INC_SH%" /I"%INC_CRT%" /Fo:x64\testdrv.obj testdrv.c || exit /b 1
"%LNKX%" /OUT:x64\testdrv.sys /NOLOGO /NODEFAULTLIB /LIBPATH:"%LIB_KM%" ntoskrnl.lib hal.lib BufferOverflowK.lib /SUBSYSTEM:NATIVE /DRIVER /ENTRY:DriverEntry /MACHINE:X64 /KERNEL x64\testdrv.obj || exit /b 1
"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe" sign /q /fd SHA256 /n "HWID Spoofer Dev" x64\testdrv.sys || exit /b 1
echo TESTDRV_OK
