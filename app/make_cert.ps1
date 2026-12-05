$ErrorActionPreference = 'Stop'
$name = 'Midnight Test'

$cert = New-SelfSignedCertificate -Subject "CN=$name" -Type Custom `
    -KeyUsage DigitalSignature -KeySpec Signature `
    -KeyExportPolicy Exportable -KeyLength 2048 -HashAlgorithm SHA256 `
    -NotAfter (Get-Date).AddYears(10) `
    -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3,1.3.6.1.5.5.7.3.5") `
    -CertStoreLocation 'Cert:\LocalMachine\My'

foreach ($location in @('Root', 'TrustedPublisher')) {
    $store = New-Object System.Security.Cryptography.X509Certificates.X509Store($location, 'LocalMachine')
    $store.Open('ReadWrite')
    $store.Add($cert)
    $store.Close()
}

$cert.Thumbprint | Set-Content -Encoding ASCII (Join-Path $PSScriptRoot 'cert.thumbprint')
Write-Host "Certificado creado y confiado: $($cert.Thumbprint)"