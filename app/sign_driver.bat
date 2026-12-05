@echo off
setlocal
cd /d "%~dp0"
cd ..
set "ROOT=%CD%"
set "SIGNTOOL=G:\Program Files\Windows Kits\10\bin\10.0.19041.0\x64\signtool.exe"

if not exist "%SIGNTOOL%" goto :nosign
if not exist "%~dp0cert.thumbprint" goto :nocert
set /p CERT=<"%~dp0cert.thumbprint"
set "CERT=%CERT: =%"
if "%CERT%"=="" goto :nocert
if not exist "%ROOT%\driver\*.sys" goto :nosys

for %%F in ("%ROOT%\driver\*.sys") do (
    echo [sign] %%~nxF
    "%SIGNTOOL%" sign /fd SHA256 /sm /s My /sha1 %CERT% "%%F" || goto :fail
    "%SIGNTOOL%" verify /pa /v "%%F" >nul 2>&1 && echo [ok] %%~nxF || echo [warn] %%~nxF sin cadena de confianza
)
echo SIGN_OK
exit /b 0

:nosign
echo [ERROR] No encuentro signtool en %SIGNTOOL%
exit /b 1
:nocert
echo [ERROR] Falta el certificado. Ejecuta app\make_cert.ps1
exit /b 1
:nosys
echo [ERROR] No hay ningun .sys en %ROOT%\driver
exit /b 1
:fail
echo SIGN_FAIL
exit /b 1