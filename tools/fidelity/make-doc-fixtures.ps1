<#
Builds the Word 97-2003 (.doc) test fixtures with Microsoft Word itself and records what
Word reads back from each saved file (paragraph text, style, alignment, indents, spacing,
first-run character formatting, tables) in <name>.word.json next to it.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-doc-fixtures.ps1 -Out tests\fixtures\doc

Personal information is removed before saving (author, company, user name), so the
fixtures can be committed. Only the WINWORD.EXE /Automation process this script starts is
stopped. Pass plain [string]s to COM: a cmdlet result such as Join-Path can hang Word.
#>
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Out = [string](Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $Out)).Path

$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0

function Add-Paragraph($doc, [string]$text, [scriptblock]$format) {
    $doc.Content.InsertParagraphAfter()
    $p = $doc.Paragraphs.Last
    $p.Range.InsertBefore($text)
    $p = $doc.Paragraphs.Last
    # A new paragraph inherits the previous one's formatting: start from Normal.
    $p.Style = -1   # wdStyleNormal
    $p.Range.ParagraphFormat.Reset()
    $p.Range.Font.Reset()
    if ($format) { & $format $p }
}

function Save-Fixture($doc, [string]$name) {
    $doc.RemovePersonalInformation = $true
    $path = [string][IO.Path]::Combine($Out, "$name.doc")
    $doc.SaveAs2($path, 0)   # wdFormatDocument97
    $doc.Close(0)
    # What Word itself reads from the saved file.
    $saved = $word.Documents.Open($path, $false, $true)
    $paragraphs = @()
    foreach ($p in $saved.Paragraphs) {
        $first = $p.Range.Characters.Item(1)
        $paragraphs += [ordered]@{
            text        = $p.Range.Text.TrimEnd([char]13, [char]7)
            style       = [string]$p.Style.NameLocal
            alignment   = [int]$p.Alignment
            leftIndent  = [double]$p.LeftIndent
            rightIndent = [double]$p.RightIndent
            firstIndent = [double]$p.FirstLineIndent
            spaceBefore = [double]$p.SpaceBefore
            spaceAfter  = [double]$p.SpaceAfter
            inTable     = [bool]$p.Range.Information(12)
            listString  = [string]$p.Range.ListFormat.ListString
            font        = [string]$first.Font.Name
            size        = [double]$first.Font.Size
            bold        = [int]$first.Font.Bold
            italic      = [int]$first.Font.Italic
            underline   = [int]$first.Font.Underline
            color       = [int]$first.Font.Color
        }
    }
    $tables = @()
    foreach ($t in $saved.Tables) { $tables += [ordered]@{ rows = [int]$t.Rows.Count; columns = [int]$t.Columns.Count } }
    $facts = [ordered]@{
        schema = 'word-doc-fixture/1'; word = [string]$word.Build; pages = [int]$saved.Content.Information(4)
        paragraphs = $paragraphs; tables = $tables
    }
    $saved.Close(0)
    $facts | ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 ([IO.Path]::Combine($Out, "$name.word.json"))
    Write-Output "wrote $name.doc"
}

try {
    # Text, paragraph and character formatting, breaks, fields, Unicode.
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Document heading'
    $doc.Paragraphs.Item(1).Style = -2   # wdStyleHeading1
    Add-Paragraph $doc 'Plain body text with bold, italic and underlined words.' {
        param($p)
        $r = $p.Range
        $r.Style = -1   # wdStyleNormal
        $f = $r.Duplicate; $f.SetRange($r.Start + 21, $r.Start + 25); $f.Font.Bold = $true
        $f = $r.Duplicate; $f.SetRange($r.Start + 27, $r.Start + 33); $f.Font.Italic = $true
        $f = $r.Duplicate; $f.SetRange($r.Start + 38, $r.Start + 48); $f.Font.Underline = 1
    }
    Add-Paragraph $doc 'Large red Arial text, centred.' {
        param($p); $p.Style = -1; $p.Alignment = 1
        $p.Range.Font.Name = 'Arial'; $p.Range.Font.Size = 16; $p.Range.Font.Color = 255
    }
    Add-Paragraph $doc 'Right aligned paragraph.' { param($p); $p.Style = -1; $p.Alignment = 2 }
    Add-Paragraph $doc 'Justified paragraph with a left indent of 36 points, a first-line indent of 18 points, 12 points before and 6 points after, long enough to wrap across more than one line on the page.' {
        param($p); $p.Style = -1; $p.Alignment = 3; $p.LeftIndent = 36; $p.FirstLineIndent = 18
        $p.SpaceBefore = 12; $p.SpaceAfter = 6
    }
    Add-Paragraph $doc ("Line one" + [char]11 + "line two after a line break`tand a tab.") { param($p); $p.Style = -1 }
    Add-Paragraph $doc 'Subheading' { param($p); $p.Style = -3 }   # wdStyleHeading2
    Add-Paragraph $doc ('Unicode: ' + [char]0x0395 + [char]0x03BB + [char]0x03BB + [char]0x03B7 + [char]0x03BD + [char]0x03B9 + [char]0x03BA + [char]0x03AC + ' ' + [char]0x0939 + [char]0x093F + [char]0x0928 + [char]0x094D + [char]0x0926 + [char]0x0940 + ' ' + [char]0x05E2 + [char]0x05D1 + [char]0x05E8 + [char]0x05D9 + [char]0x05EA + ' caf' + [char]0x00E9) { param($p); $p.Style = -1 }
    Add-Paragraph $doc 'Field result: ' {
        param($p); $p.Style = -1
        $at = $p.Range.End - 1; $r = $doc.Range($at, $at)
        $doc.Fields.Add($r, -1, '= 2 + 3', $false) | Out-Null
    }
    Add-Paragraph $doc 'Superscript and subscript: E=mc2 and H2O.' {
        param($p); $p.Style = -1; $r = $p.Range
        $f = $r.Duplicate; $f.SetRange($r.Start + 31, $r.Start + 32); $f.Font.Superscript = $true
        $f = $r.Duplicate; $f.SetRange($r.Start + 38, $r.Start + 39); $f.Font.Subscript = $true
    }
    Add-Paragraph $doc 'Text after a page break.' {
        param($p); $p.Style = -1; $p.PageBreakBefore = $true
    }
    Save-Fixture $doc 'doc-text-formatting'

    # A table between paragraphs.
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Before the table.'
    $doc.Content.InsertParagraphAfter()
    $r = $doc.Paragraphs.Item(2).Range
    $t = $doc.Tables.Add($r, 3, 2)
    $cells = @('Name', 'Value', 'Alpha', '1', 'Beta', '2')
    for ($i = 0; $i -lt 6; $i++) { $t.Cell([math]::Floor($i / 2) + 1, ($i % 2) + 1).Range.Text = $cells[$i] }
    $t.Cell(1, 1).Range.Font.Bold = $true
    $doc.Content.InsertParagraphAfter()
    $doc.Paragraphs.Item($doc.Paragraphs.Count).Range.Text = 'After the table.'
    Save-Fixture $doc 'doc-table'

    # Bullet and numbered lists.
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Lists'
    foreach ($text in 'First bullet', 'Second bullet') { Add-Paragraph $doc $text { param($p); $p.Style = -1 } }
    foreach ($text in 'Step one', 'Step two', 'Step three') { Add-Paragraph $doc $text { param($p); $p.Style = -1 } }
    $doc.Range($doc.Paragraphs.Item(2).Range.Start, $doc.Paragraphs.Item(3).Range.End).ListFormat.ApplyBulletDefault()
    $doc.Range($doc.Paragraphs.Item(4).Range.Start, $doc.Paragraphs.Item(6).Range.End).ListFormat.ApplyNumberDefault()
    Save-Fixture $doc 'doc-lists'
}
catch {
    [Console]::Error.WriteLine($_.ToString() + "`n" + $_.InvocationInfo.PositionMessage); $failed = $true
}
finally {
    # COM may start Word a moment after New-Object returns: find it now.
    $started = @(Get-Process WINWORD -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id -and $_.StartTime -ge $startedAt } | ForEach-Object Id)
    try { $word.Quit() } catch {}
    [Runtime.InteropServices.Marshal]::ReleaseComObject($word) | Out-Null
    foreach ($id in $started) {
        $p = Get-CimInstance Win32_Process -Filter "ProcessId=$id" -ErrorAction SilentlyContinue
        if ($p -and $p.CommandLine -match '/Automation') { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    }
}
if ($failed) { exit 1 }
