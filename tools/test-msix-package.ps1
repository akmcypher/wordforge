# Checks an MSIX the way a user's machine installs it. The Store signs uploaded packages, so
# this signs a copy with a throwaway certificate for the manifest's publisher, trusts it,
# installs the copy, runs Wordforge --self-test through its execution alias (with package
# identity), checks the .wfg association is declared, then removes the package and certificate.
# Needs an administrator shell (to trust the certificate), as on CI runners.
# Usage: tools\test-msix-package.ps1 -Package out\Wordforge-0.6.26-windows-x64.msix
param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference = 'Stop'
$file = (Resolve-Path -LiteralPath $Package).Path
$expected = (Get-Content -LiteralPath "$file.sha256" -ErrorAction SilentlyContinue) -split '\s+' | Select-Object -First 1
if ($expected) {
    $actual = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $expected) { throw "checksum mismatch: $actual, expected $expected" }
    Write-Output "checksum ok"
}
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
$signtool = Get-ChildItem -LiteralPath $kits -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
    Where-Object { $_.Directory.Name -eq 'x64' } | Sort-Object FullName -Descending | Select-Object -First 1
if (-not $signtool) { throw "signtool.exe not found under $kits" }

# The report is written outside AppData, which packaged apps see redirected.
$root = Join-Path (Get-Location).Path ('msix-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $root | Out-Null
$certificate = $null
$installed = $null
try {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($file)
    try {
        $entry = $zip.GetEntry('AppxManifest.xml')
        $reader = [IO.StreamReader]::new($entry.Open())
        [xml]$manifest = $reader.ReadToEnd()
        $reader.Dispose()
    } finally { $zip.Dispose() }
    $identity = $manifest.Package.Identity
    $types = $manifest.Package.Applications.Application.Extensions.Extension.FileTypeAssociation.SupportedFileTypes.FileType
    if ($types -notcontains '.wfg') { throw ".wfg is not declared" }
    Write-Output "identity $($identity.Name) $($identity.Version) $($identity.ProcessorArchitecture); .wfg declared"

    $signed = Join-Path $root (Split-Path -Leaf $file)
    Copy-Item -LiteralPath $file -Destination $signed
    $certificate = New-SelfSignedCertificate -Type Custom -Subject $identity.Publisher -KeyUsage DigitalSignature `
        -FriendlyName 'Wordforge MSIX test' -CertStoreLocation Cert:\CurrentUser\My `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    $cer = Join-Path $root 'test.cer'
    Export-Certificate -Cert $certificate -FilePath $cer | Out-Null
    Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null
    & $signtool.FullName sign /fd SHA256 /sha1 $certificate.Thumbprint /s My $signed | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "signtool failed with exit code $LASTEXITCODE" }

    Add-AppxPackage -Path $signed
    $installed = Get-AppxPackage -Name $identity.Name
    if (-not $installed) { throw "package not installed" }
    Write-Output "installed to $($installed.InstallLocation)"

    $alias = Join-Path $env:LOCALAPPDATA 'Microsoft\WindowsApps\wordforge.exe'
    if (-not (Test-Path -LiteralPath $alias)) { throw "execution alias missing: $alias" }
    $report = Join-Path $root 'self-test.txt'
    $process = Start-Process -FilePath $alias -ArgumentList @('--self-test', "`"$report`"") -PassThru -Wait
    if (Test-Path -LiteralPath $report) { Get-Content -LiteralPath $report -Encoding UTF8 }
    else { Write-Output "no report written (exit code $($process.ExitCode))" }
    if ($process.ExitCode -ne 0) { throw "self-test failed with exit code $($process.ExitCode)" }

    Remove-AppxPackage -Package $installed.PackageFullName
    $installed = $null
    if (Get-AppxPackage -Name $identity.Name) { throw "package still installed after removal" }
    Write-Output "removal ok"
    Write-Output "package test passed: $file"
} finally {
    if ($installed) { Remove-AppxPackage -Package $installed.PackageFullName -ErrorAction SilentlyContinue }
    if ($certificate) {
        Get-ChildItem Cert:\LocalMachine\TrustedPeople | Where-Object Thumbprint -eq $certificate.Thumbprint |
            Remove-Item -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($certificate.Thumbprint)" -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
