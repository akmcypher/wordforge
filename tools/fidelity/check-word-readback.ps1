<#
Opens a document (ODT, RTF, DOCX, HTML...) in Microsoft Word read-only and writes what Word reads as
JSON: each paragraph's text, list label and level and indents, each inline picture's size, each
footnote's and endnote's text, and each table's size.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\check-word-readback.ps1 -Path out\export.odt -Json out\export.word.json

Only the WINWORD.EXE /Automation process this script starts is stopped.
#>
param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][string]$Json)
$ErrorActionPreference = 'Stop'
$Path = [string](Resolve-Path -LiteralPath $Path).Path
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
try {
    $doc = $word.Documents.Open($Path, $false, $true)
    $paragraphs = @()
    foreach ($p in $doc.Paragraphs) {
        $list = $p.Range.ListFormat
        $paragraphs += [ordered]@{ text = [string]$p.Range.Text.TrimEnd([char]13, [char]7); label = [string]$list.ListString
                                   level = [int]$list.ListLevelNumber; type = [int]$list.ListType
                                   left = [double]$p.LeftIndent; first = [double]$p.FirstLineIndent }
    }
    $pictures = @(); foreach ($s in $doc.InlineShapes) { $pictures += [ordered]@{ type = [int]$s.Type; width = [double]$s.Width; height = [double]$s.Height } }
    $footnotes = @(); foreach ($n in $doc.Footnotes) { $footnotes += [string]$n.Range.Text }
    $endnotes = @(); foreach ($n in $doc.Endnotes) { $endnotes += [string]$n.Range.Text }
    $tables = @(); foreach ($t in $doc.Tables) { $tables += [ordered]@{ rows = [int]$t.Rows.Count; columns = [int]$t.Columns.Count } }
    [ordered]@{ schema = 'word-readback/1'; word = [string]$word.Build; paragraphs = $paragraphs; pictures = $pictures
                footnotes = $footnotes; endnotes = $endnotes; tables = $tables } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 $Json
    $doc.Close(0)
    Write-Output "wrote $Json"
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
