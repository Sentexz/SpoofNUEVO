@echo off
setlocal
cd /d "%~dp0"
set "VS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"

if not defined VS ( echo [ERROR] vcvars64.bat not found. & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist "build" mkdir "build"
cl /nologo /W4 /MT /D_CRT_SECURE_NO_WARNINGS /I..\shared test_smbios.c /Fo:build\test_smbios.obj /Fe:build\test_smbios.exe || exit /b 1
build\test_smbios.exe || exit /b 1
echo SMBIOS_OFFLINE_TESTS_OK
cl /nologo /W4 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c test_state.c /Fo:build\test_state.obj || exit /b 1
cl /nologo /W4 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c ..\app\state.c /Fo:build\state.obj || exit /b 1
link /nologo /OUT:build\test_state.exe build\test_state.obj build\state.obj advapi32.lib bcrypt.lib || exit /b 1
build\test_state.exe || exit /b 1
echo STATE_REPLACEMENT_TESTS_OK
cl /nologo /W4 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c test_msid.c /Fo:build\test_msid.obj || exit /b 1
link /nologo /OUT:build\test_msid.exe build\test_msid.obj advapi32.lib || exit /b 1
build\test_msid.exe || exit /b 1
echo MSID_TESTS_OK
cl /nologo /W3 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c test_nic.c /Fo:build\test_nic.obj || exit /b 1
cl /nologo /W3 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c ..\app\nic.c /Fo:build\nic_test.obj || exit /b 1
cl /nologo /W3 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c ..\app\nicfilt.c /Fo:build\nicfilt_test.obj || exit /b 1
cl /nologo /W3 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I.. /I..\shared /I..\app /c ..\app\transport.c /Fo:build\transport_test.obj || exit /b 1
link /nologo /OUT:build\test_nic.exe build\test_nic.obj build\nic_test.obj build\nicfilt_test.obj build\transport_test.obj build\state.obj advapi32.lib bcrypt.lib setupapi.lib iphlpapi.lib uuid.lib shell32.lib || exit /b 1
build\test_nic.exe || exit /b 1
echo NIC_REPLACEMENT_TESTS_OK
exit /b 0