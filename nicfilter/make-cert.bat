@echo off
rem Creates the local code-signing certificate used by the NIC filter.
rem Run once, elevated, then call build.bat and reboot with test signing on.
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$name='CN=HWID Spoofer Dev, O=HWIDSpoofer, C=US';" ^
  "$c=Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object {$_.Subject -eq $name} | Select-Object -First 1;" ^
  "if(-not $c){$c=New-SelfSignedCertificate -Type CodeSigningCert -Subject $name -KeyAlgorithm RSA -KeyLength 4096 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10) -CertStoreLocation Cert:\CurrentUser\My};" ^
  "Export-Certificate -Cert $c -FilePath '%~dp0dev.cer' -Force | Out-Null;" ^
  "Import-Certificate -FilePath '%~dp0dev.cer' -CertStoreLocation Cert:\LocalMachine\Root | Out-Null;" ^
  "Import-Certificate -FilePath '%~dp0dev.cer' -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null;" ^
  "Write-Host ('THUMBPRINT ' + $c.Thumbprint)"
if errorlevel 1 exit /b 1
call build.bat || exit /b 1
echo.
echo Now enable test signing once, then reboot:
echo     bcdedit /set testsigning on
exit /b 0
