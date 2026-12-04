<#
Opens an RTF file in Microsoft Word read-only and writes what Word reads from its first table
(cells with their text, width, shading, vertical alignment and row height, the heading row) and the
body paragraphs as JSON, the same shape as tests/fixtures/rtf-tables-word.word.json.

    $env:WORDFORGE_RTF_TABLES_EXPORT = "$PWD\out\rtf-tables-export.rtf"
    build\fidelity\format_tests.exe --gtest_filter=Rtf.TablesRoundTripThroughTheRtfWriter
    powershell -ExecutionPolicy Bypass -File tools\fidelity\check-rtf-table-export.ps1 -Rtf out\rtf-tables-export.rtf -Out out\rtf-tables-export.word.json

Only the WINWORD.EXE /Automation process this script starts is stopped.
#>
param([Parameter(Mandatory)][string]$Rtf, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Rtf = [string](Resolve-Path -LiteralPath $Rtf).Path
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
try {
    $saved = $word.Documents.Open($Rtf, $false, $true)
    $t = $saved.Tables.Item(1)
    $cells = @()
    foreach ($cell in $t.Range.Cells) {
        $cells += [ordered]@{ row = [int]$cell.RowIndex; column = [int]$cell.ColumnIndex
                              text = [string]$cell.Range.Text.TrimEnd([char]13, [char]7); width = [double]$cell.Width
                              shading = [int]$cell.Shading.BackgroundPatternColor; vertical = [int]$cell.VerticalAlignment
                              heightRule = [int]$cell.HeightRule; height = [double]$cell.Height }
    }
    $heading = [int]$t.Cell(1, 1).Range.Rows.HeadingFormat -eq -1
    $paragraphs = @()
    foreach ($p in $saved.Paragraphs) { if (-not $p.Range.Information(12)) { $paragraphs += [string]$p.Range.Text.TrimEnd([char]13) } }  # wdWithInTable
    [ordered]@{ schema = 'word-rtf-tables/1'; word = [string]$word.Build; tables = [int]$saved.Tables.Count
                headingRow = $heading; cells = $cells; bodyParagraphs = $paragraphs } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 $Out
    $saved.Close(0)
    Write-Output "wrote $Out"
}
catch {
    [Console]::Error.WriteLine($_.ToString() + "`n" + $_.InvocationInfo.PositionMessage); $failed = $true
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
if ($failed) { exit 1 }
