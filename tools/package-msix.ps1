# Packs a staged Windows package folder (the unzipped Wordforge-<version>-windows-<arch>.zip)
# into an MSIX for the Microsoft Store. The package is left unsigned: the Store signs it.
# The identity values come from the app's Product identity page in Partner Center; without
# them a development identity is used, which installs for testing but the Store refuses.
# Usage: tools\package-msix.ps1 -Stage out\Wordforge-0.6.26-windows-x64 -Version 0.6.26 -Arch x64 `
#          [-IdentityName ...] [-Publisher "CN=..."] [-PublisherDisplayName ...] [-OutputDir out]
param(
    [Parameter(Mandatory)][string]$Stage,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][ValidateSet('x64', 'arm64')][string]$Arch,
    [string]$IdentityName = 'Wordforge.Development',
    [string]$Publisher = 'CN=Wordforge Development',
    [string]$PublisherDisplayName = 'Wordforge',
    [string]$OutputDir = 'out'
)
$ErrorActionPreference = 'Stop'
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "version must be major.minor.patch: $Version" }
$stageDir = (Resolve-Path -LiteralPath $Stage).Path
if (-not (Test-Path -LiteralPath (Join-Path $stageDir 'Wordforge.exe'))) { throw "Wordforge.exe missing from $stageDir" }
$source = Join-Path $PSScriptRoot '..\packaging\windows\msix'

$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
$makeappx = Get-ChildItem -LiteralPath $kits -Recurse -Filter makeappx.exe -ErrorAction SilentlyContinue |
    Where-Object { $_.Directory.Name -eq 'x64' } | Sort-Object FullName -Descending | Select-Object -First 1
if (-not $makeappx) { throw "makeappx.exe not found under $kits (install the Windows SDK)" }

$layout = Join-Path ([IO.Path]::GetTempPath()) ('wordforge-msix-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    Copy-Item -LiteralPath $stageDir -Destination $layout -Recurse
    Copy-Item -LiteralPath (Join-Path $source 'Assets') -Destination (Join-Path $layout 'Assets') -Recurse
    $escape = { param($text) [Security.SecurityElement]::Escape($text) }
    # The Store requires the fourth version part to be zero.
    $manifest = (Get-Content -LiteralPath (Join-Path $source 'AppxManifest.xml.in') -Raw -Encoding UTF8).
        Replace('@IDENTITY_NAME@', (& $escape $IdentityName)).
        Replace('@PUBLISHER@', (& $escape $Publisher)).
        Replace('@PUBLISHER_DISPLAY_NAME@', (& $escape $PublisherDisplayName)).
        Replace('@VERSION@', "$Version.0").
        Replace('@ARCH@', $Arch)
    if ($manifest -match '@[A-Z_]+@') { throw "unfilled manifest value: $($Matches[0])" }
    [IO.File]::WriteAllText((Join-Path $layout 'AppxManifest.xml'), $manifest, [Text.UTF8Encoding]::new($false))

    New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
    $msix = Join-Path (Resolve-Path -LiteralPath $OutputDir).Path "Wordforge-$Version-windows-$Arch.msix"
    & $makeappx.FullName pack /o /h SHA256 /d $layout /p $msix | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "makeappx failed with exit code $LASTEXITCODE" }
    $digest = (Get-FileHash -LiteralPath $msix -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText("$msix.sha256", "$digest  $(Split-Path -Leaf $msix)`n")
    "built $(Split-Path -Leaf $msix): $([math]::Round((Get-Item -LiteralPath $msix).Length / 1MB, 1)) MB ($IdentityName)"
} finally {
    Remove-Item -LiteralPath $layout -Recurse -Force -ErrorAction SilentlyContinue
}
