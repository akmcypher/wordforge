<#
Checks Wordforge's equation export in Microsoft Word: Wordforge imports
tests/fixtures/equations-word.docx and saves it again as DOCX, then Word opens the copy and
reads back each equation's type and linear form, which must equal what Word read from its own
file (tests/fixtures/equations-word.word.json).

    powershell -ExecutionPolicy Bypass -File tools\fidelity\check-equation-export.ps1 -Roundtrip build\wordforge_roundtrip.exe -Out out\equations

Only the WINWORD.EXE /Automation process this script starts is stopped.
#>
param([Parameter(Mandatory)][string]$Roundtrip, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$fixture = Join-Path $root 'tests\fixtures\equations-word.docx'
$expected = (Get-Content -Raw -Encoding utf8 (Join-Path $root 'tests\fixtures\equations-word.word.json') | ConvertFrom-Json).equations
$Out = [string](Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $Out)).Path
$copy = Join-Path $Out 'equations-wordforge.docx'
& $Roundtrip roundtrip $fixture $copy (Join-Path $Out 'equations-wordforge.json') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "wordforge_roundtrip failed ($LASTEXITCODE)" }

$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failures = @()
try {
    $doc = $word.Documents.Open($copy, $false, $true)
    if ($doc.OMaths.Count -ne $expected.Count) { $failures += "Word found $($doc.OMaths.Count) equations, expected $($expected.Count)" }
    for ($i = 1; $i -le [Math]::Min($doc.OMaths.Count, $expected.Count); $i++) {
        $math = $doc.OMaths.Item($i)
        $type = [int]$math.Type
        $math.Linearize()
        $linear = [string]$doc.OMaths.Item($i).Range.Text
        $want = $expected[$i - 1]
        if ($type -ne [int]$want.type -or $linear -ne [string]$want.linear) {
            $failures += "equation ${i}: Word read type $type '$linear', expected type $($want.type) '$($want.linear)'"
        }
    }
    $doc.Close(0)   # read-only; linearising was only to read
}
finally {
    $started = @(Get-Process WINWORD -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id -and $_.StartTime -ge $startedAt } | ForEach-Object Id)
    try { $word.Quit() } catch {}
    [Runtime.InteropServices.Marshal]::ReleaseComObject($word) | Out-Null
    foreach ($id in $started) {
        $p = Get-CimInstance Win32_Process -Filter "ProcessId=$id" -ErrorAction SilentlyContinue
        if ($p -and $p.CommandLine -match '/Automation') { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    }
}
if ($failures) { $failures | ForEach-Object { [Console]::Error.WriteLine($_) }; exit 1 }
Write-Output "Word read all $($expected.Count) equations of the Wordforge copy as it wrote them"
