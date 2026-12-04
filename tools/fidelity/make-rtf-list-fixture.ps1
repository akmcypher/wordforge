<#
With -Out, builds tests/fixtures/rtf-lists-word.rtf with Microsoft Word: a paragraph, a bulleted list
with a second level, a paragraph, a numbered list with a second level, and a closing paragraph.
With -Rtf, reads an existing RTF file instead (for example one Wordforge exported).
Either way, what Word reads (each paragraph's text, list label, list level and indents) is
written as JSON: rtf-lists-word.word.json beside the fixture, or the -Json path.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-rtf-list-fixture.ps1 -Out tests\fixtures
    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-rtf-list-fixture.ps1 -Rtf out\lists.rtf -Json out\lists.word.json

Personal information is removed before saving. Only the WINWORD.EXE /Automation process this
script starts is stopped.
#>
param([string]$Out, [string]$Rtf, [string]$Json)
$ErrorActionPreference = 'Stop'
if (-not $Out -and -not ($Rtf -and $Json)) { throw 'Give -Out, or -Rtf and -Json.' }
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
try {
    if ($Out) {
        $Out = [string](Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $Out)).Path
        $doc = $word.Documents.Add()
        $lines = @('Before the lists', 'Apples', 'Green apples', 'Pears', 'Between the lists', 'First step',
                   'Detail of the first step', 'Second step', 'After the lists')
        $doc.Content.Text = ($lines -join "`r")
        $bullets = $word.ListGalleries.Item(1).ListTemplates.Item(1)   # wdBulletGallery
        $numbers = $word.ListGalleries.Item(3).ListTemplates.Item(1)   # wdOutlineNumberGallery: 1. a. i.
        $range = $doc.Range($doc.Paragraphs.Item(2).Range.Start, $doc.Paragraphs.Item(4).Range.End)
        $range.ListFormat.ApplyListTemplate($bullets, $false, 0)
        $doc.Paragraphs.Item(3).Range.ListFormat.ListIndent()
        $range = $doc.Range($doc.Paragraphs.Item(6).Range.Start, $doc.Paragraphs.Item(8).Range.End)
        $range.ListFormat.ApplyListTemplate($numbers, $false, 0)
        $doc.Paragraphs.Item(7).Range.ListFormat.ListIndent()
        $doc.RemovePersonalInformation = $true
        $Rtf = [string][IO.Path]::Combine($Out, 'rtf-lists-word.rtf')
        $Json = [string][IO.Path]::Combine($Out, 'rtf-lists-word.word.json')
        $doc.SaveAs2($Rtf, 6)   # wdFormatRTF
        $doc.Close(0)
    }
    $Rtf = [string](Resolve-Path -LiteralPath $Rtf).Path
    $saved = $word.Documents.Open($Rtf, $false, $true)
    $paragraphs = @()
    foreach ($p in $saved.Paragraphs) {
        $list = $p.Range.ListFormat
        $paragraphs += [ordered]@{ text = [string]$p.Range.Text.TrimEnd([char]13); label = [string]$list.ListString
                                   level = [int]$list.ListLevelNumber; type = [int]$list.ListType
                                   left = [double]$p.LeftIndent; first = [double]$p.FirstLineIndent }
    }
    [ordered]@{ schema = 'word-rtf-lists/1'; word = [string]$word.Build; paragraphs = $paragraphs } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 $Json
    $saved.Close(0)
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
