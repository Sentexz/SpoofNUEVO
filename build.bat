@echo off
setlocal
cd /d "%~dp0"

echo === [1/4] Standalone driver ===
call driver\build.bat || exit /b 1

echo === [2/4] Standalone mapper ===
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "MSBUILD="
if exist "%VSWHERE%" for /f "usebackq tokens=*" %%M in (`"%VSWHERE%" -latest -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe`) do if not defined MSBUILD set "MSBUILD=%%M"
if not defined MSBUILD set "MSBUILD=MSBuild.exe"
"%MSBUILD%" mapper.sln /p:Configuration=Release /p:Platform=x64 /m || exit /b 1

echo === [3/4] Standalone application ===
call app\build.bat || exit /b 1

echo === [4/4] Offline tests ===
call tests\build_and_run.bat || exit /b 1
rem The product manifest requests elevation. Run only the offline self-test as
rem the current build user; real apply/restore operations still require admin.
set "OLD_COMPAT_LAYER=%__COMPAT_LAYER%"
set "__COMPAT_LAYER=RunAsInvoker"
"dist\FeloniousSpoofer.exe" selftest
set "SELFTEST_RC=%ERRORLEVEL%"
set "__COMPAT_LAYER=%OLD_COMPAT_LAYER%"
if not "%SELFTEST_RC%"=="0" exit /b %SELFTEST_RC%

echo.
echo ALL_BUILDS_AND_OFFLINE_TESTS_OK
echo Product: dist\FeloniousSpoofer.exe
exit /b 0
