[CmdletBinding()]
param(
    [string]$BinaryPath = (Join-Path $PSScriptRoot "..\build-profile\HardwareMonitor.exe"),
    [string]$CertificateSubject = "CN=HardwareMonitor Local Development"
)

$ErrorActionPreference = "Stop"
$certificate = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object { $_.Subject -eq $CertificateSubject -and $_.HasPrivateKey } |
    Select-Object -First 1

if (-not $certificate) {
    $certificate = New-SelfSignedCertificate -Type CodeSigningCert `
        -Subject $CertificateSubject -CertStoreLocation Cert:\CurrentUser\My
}

$certificatePath = Join-Path $env:TEMP "HardwareMonitor-Local.cer"
Export-Certificate -Cert $certificate -FilePath $certificatePath -Force | Out-Null
$publicCertificate = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($certificatePath)
foreach ($storeName in @("Root", "TrustedPublisher")) {
    $store = New-Object System.Security.Cryptography.X509Certificates.X509Store(
        $storeName, [System.Security.Cryptography.X509Certificates.StoreLocation]::CurrentUser)
    $store.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
    try {
        $store.Add($publicCertificate)
    } finally {
        $store.Close()
    }
}

$signTool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" `
    -Filter signtool.exe -Recurse -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $signTool) {
    throw "signtool.exe was not found in the Windows SDK."
}

& $signTool.FullName sign /fd SHA256 /sha1 $certificate.Thumbprint `
    /tr http://timestamp.digicert.com /td SHA256 $BinaryPath
if ($LASTEXITCODE -ne 0) {
    throw "signtool.exe failed with exit code $LASTEXITCODE."
}
Write-Output "Signed $BinaryPath with $($certificate.Thumbprint)."
