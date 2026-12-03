<#
Builds tests/fixtures/forms-word.docx with Microsoft Word: a form with content controls of each
kind Wordforge edits (plain text, check box, drop-down list, date, combo box and a locked block
of rich text), a paragraph anyone may edit, and read-only protection without a password. What
Word reads back from the saved file is written to forms-word.word.json beside it.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-forms-fixture.ps1 -Out tests\fixtures

Personal information is removed before saving. Only the WINWORD.EXE /Automation process this
script starts is stopped.
#>
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Out = [string](Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $Out)).Path
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false

function Add-Paragraph($doc, [string]$text) {
    $doc.Content.InsertParagraphAfter()
    $range = $doc.Paragraphs.Last.Range
    $range.MoveEnd(1, -1) | Out-Null
    $range.Text = $text
    return $doc.Paragraphs.Last.Range
}
# A control of `type` at the end of the last paragraph.
function Add-Control($doc, [int]$type) {
    $end = $doc.Paragraphs.Last.Range.End - 1
    return $doc.ContentControls.Add($type, $doc.Range($end, $end))
}

try {
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Application form'

    Add-Paragraph $doc 'Name: ' | Out-Null
    $name = Add-Control $doc 1          # wdContentControlText
    $name.Title = 'Name'; $name.Tag = 'name'

    Add-Paragraph $doc 'Agree: ' | Out-Null
    $agree = Add-Control $doc 8         # wdContentControlCheckBox
    $agree.Title = 'Agree'; $agree.Tag = 'agree'; $agree.Checked = $true

    Add-Paragraph $doc 'Colour: ' | Out-Null
    $colour = Add-Control $doc 4        # wdContentControlDropdownList
    $colour.Title = 'Colour'; $colour.Tag = 'colour'
    $colour.DropdownListEntries.Clear()
    $colour.DropdownListEntries.Add('Red', 'red') | Out-Null
    $green = $colour.DropdownListEntries.Add('Green', 'green')
    $colour.DropdownListEntries.Add('Blue', 'blue') | Out-Null
    $green.Select()

    Add-Paragraph $doc 'Date: ' | Out-Null
    $date = Add-Control $doc 6          # wdContentControlDate
    $date.Title = 'Date'; $date.Tag = 'date'; $date.DateDisplayFormat = 'yyyy-MM-dd'
    $date.Range.Text = '2026-12-03'

    Add-Paragraph $doc 'Size: ' | Out-Null
    $size = Add-Control $doc 3          # wdContentControlComboBox
    $size.Title = 'Size'; $size.Tag = 'size'
    $size.DropdownListEntries.Clear()
    $size.DropdownListEntries.Add('Small', 'small') | Out-Null
    $size.DropdownListEntries.Add('Large', 'large') | Out-Null
    $size.Range.Text = 'Medium'

    # A locked block of rich text around two paragraphs.
    $first = Add-Paragraph $doc 'First block paragraph.'
    $second = Add-Paragraph $doc 'Second block paragraph.'
    $notes = $doc.ContentControls.Add(0, $doc.Range($first.Start, $second.End))   # wdContentControlRichText
    $notes.Title = 'Notes'; $notes.Tag = 'notes'; $notes.LockContentControl = $true

    $free = Add-Paragraph $doc 'Comments: anyone may edit this paragraph.'
    $doc.Range($free.Start, $free.End - 1).Editors.Add(-1) | Out-Null   # wdEditorEveryone
    Add-Paragraph $doc 'The end.' | Out-Null

    $doc.Protect(3, $false, '')   # wdAllowOnlyReading, no password
    $doc.RemovePersonalInformation = $true
    $path = [string][IO.Path]::Combine($Out, 'forms-word.docx')
    $doc.SaveAs2($path, 16)   # wdFormatXMLDocument
    $doc.Close(0)

    $saved = $word.Documents.Open($path, $false, $true)
    $controls = @()
    foreach ($control in $saved.ContentControls) {
        $entries = @()
        if ($control.Type -eq 3 -or $control.Type -eq 4) {
            foreach ($entry in $control.DropdownListEntries) { $entries += [ordered]@{ text = [string]$entry.Text; value = [string]$entry.Value } }
        }
        $controls += [ordered]@{
            type = [int]$control.Type; title = [string]$control.Title; tag = [string]$control.Tag
            text = [string]$control.Range.Text; placeholder = [bool]$control.ShowingPlaceholderText
            checked = $(if ($control.Type -eq 8) { [bool]$control.Checked } else { $false })
            lockContents = [bool]$control.LockContents; lockControl = [bool]$control.LockContentControl
            entries = $entries
        }
    }
    $editable = @()
    foreach ($paragraph in $saved.Paragraphs) {
        if ($paragraph.Range.Editors.Count -gt 0) { $editable += [string]$paragraph.Range.Text.TrimEnd("`r") }
    }
    $protection = [int]$saved.ProtectionType
    $saved.Close(0)
    [ordered]@{ schema = 'word-forms-fixture/1'; word = [string]$word.Build; protection = $protection
                controls = $controls; editableParagraphs = $editable } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 ([IO.Path]::Combine($Out, 'forms-word.word.json'))
    Write-Output "wrote $path"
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
