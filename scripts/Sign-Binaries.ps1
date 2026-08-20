[CmdletBinding()]
param(
    [string]$BinaryPath = (Join-Path $PSScriptRoot "..\build-profile\HardwareMonitor.exe"),
    [string]$CertificateSubject = "CN=HardwareMonitor Local Development"
)

$ErrorActionPreference = "Continue"

if ($env:SKIP_SIGNING -eq "1" -or $env:DISABLE_CODE_SIGNING -eq "1") {
    Write-Output "Code signing skipped via environment configuration."
    exit 0
}

if (-not (Test-Path $BinaryPath)) {
    Write-Warning "Binary path not found: $BinaryPath. Skipping signing."
    exit 0
}

$certificate = $null
if ($env:CI_SIGNING_THUMBPRINT) {
    $certificate = Get-ChildItem Cert:\CurrentUser\My, Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Thumbprint -eq $env:CI_SIGNING_THUMBPRINT -and $_.HasPrivateKey } |
        Select-Object -First 1
}

if (-not $certificate) {
    $certificate = Get-ChildItem Cert:\CurrentUser\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $CertificateSubject -and $_.HasPrivateKey } |
        Select-Object -First 1
}

if (-not $certificate) {
    try {
        $certificate = New-SelfSignedCertificate -Type CodeSigningCert `
            -Subject $CertificateSubject -CertStoreLocation Cert:\CurrentUser\My -ErrorAction Stop
    } catch {
        Write-Warning "Unable to create self-signed test certificate; skipping signing: $_"
        exit 0
    }
}

try {
    $certificatePath = Join-Path $env:TEMP "HardwareMonitor-Local.cer"
    Export-Certificate -Cert $certificate -FilePath $certificatePath -Force | Out-Null
    $publicCertificate = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($certificatePath)
    foreach ($storeName in @("Root", "TrustedPublisher")) {
        $store = New-Object System.Security.Cryptography.X509Certificates.X509Store(
            $storeName, [System.Security.Cryptography.X509Certificates.StoreLocation]::CurrentUser)
        $store.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
        try {
            $store.Add($publicCertificate)
        } catch {
            # Ignore store addition errors in restricted environments
        } finally {
            $store.Close()
        }
    }
} catch {
    Write-Warning "Certificate export/trust setup encountered a non-fatal issue: $_"
}

$signTool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" `
    -Filter signtool.exe -Recurse -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1

if (-not $signTool) {
    Write-Warning "signtool.exe was not found in the Windows SDK; skipping signing."
    exit 0
}

# Attempt signing with timestamp server first
& $signTool.FullName sign /fd SHA256 /sha1 $certificate.Thumbprint `
    /tr http://timestamp.digicert.com /td SHA256 $BinaryPath 2>$null

if ($LASTEXITCODE -ne 0) {
    # Fallback to signing without timestamp server if network/server is unavailable
    & $signTool.FullName sign /fd SHA256 /sha1 $certificate.Thumbprint $BinaryPath 2>$null
}

if ($LASTEXITCODE -eq 0) {
    Write-Output "Successfully signed $BinaryPath with $($certificate.Thumbprint)."
} else {
    Write-Warning "signtool.exe exited with code $LASTEXITCODE; skipping signing for local build."
}
exit 0

