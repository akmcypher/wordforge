<#
Opens Word 97-2003 (.doc) files written by Wordforge in Microsoft Word and writes what
Word reads from each (paragraph text, style, alignment, indents, list label, first-run
character formatting, tables, hyperlinks, sections, pages) to <name>.word.json beside it.
A file Word cannot open is reported and the script exits 1.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\check-doc-export.ps1 out\a.doc out\b.doc

Only the WINWORD.EXE /Automation process this script starts is stopped.
#>
param([Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$Paths)
$ErrorActionPreference = 'Stop'
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
try {
    foreach ($item in $Paths) {
        $path = [string](Resolve-Path -LiteralPath $item).Path
        try {
            # FileName, ConfirmConversions, ReadOnly, AddToRecentFiles, passwords..., Revert,
            # ..., Format, Encoding, Visible, OpenAndRepair, ..., NoEncodingDialog
            $doc = $word.Documents.Open($path, $false, $true, $false)
        } catch {
            [Console]::Error.WriteLine("Word could not open ${path}: $($_.Exception.Message)")
            $failed = $true
            continue
        }
        $paragraphs = @()
        foreach ($p in $doc.Paragraphs) {
            $first = $p.Range.Characters.Item(1)
            $paragraphs += [ordered]@{
                text        = $p.Range.Text.TrimEnd([char]13, [char]7, [char]12)
                style       = [string]$p.Style.NameLocal
                alignment   = [int]$p.Alignment
                leftIndent  = [double]$p.LeftIndent
                firstIndent = [double]$p.FirstLineIndent
                spaceBefore = [double]$p.SpaceBefore
                spaceAfter  = [double]$p.SpaceAfter
                inTable     = [bool]$p.Range.Information(12)
                listString  = [string]$p.Range.ListFormat.ListString
                font        = [string]$first.Font.Name
                size        = [double]$first.Font.Size
                bold        = [int]$first.Font.Bold
                italic      = [int]$first.Font.Italic
                color       = [int]$first.Font.Color
            }
        }
        $tables = @()
        foreach ($t in $doc.Tables) { $tables += [ordered]@{ rows = [int]$t.Rows.Count; columns = [int]$t.Columns.Count } }
        $links = @()
        foreach ($h in $doc.Hyperlinks) { $links += [ordered]@{ text = [string]$h.TextToDisplay; address = [string]$h.Address; subAddress = [string]$h.SubAddress } }
        $sections = @()
        foreach ($s in $doc.Sections) {
            $sections += [ordered]@{
                width = [double]$s.PageSetup.PageWidth; height = [double]$s.PageSetup.PageHeight
                left = [double]$s.PageSetup.LeftMargin; top = [double]$s.PageSetup.TopMargin
                columns = [int]$s.PageSetup.TextColumns.Count
            }
        }
        $facts = [ordered]@{
            schema = 'word-doc-export-check/1'; word = [string]$word.Build
            pages = [int]$doc.Content.Information(4); paragraphs = $paragraphs; tables = $tables
            hyperlinks = $links; sections = $sections
        }
        $doc.Close(0)
        $out = [IO.Path]::ChangeExtension($path, '.word.json')
        $facts | ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 $out
        Write-Output "opened $path"
    }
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
