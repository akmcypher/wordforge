<#
Builds tests/fixtures/equations-word.docx with Microsoft Word: Word converts each linear
equation to its professional (built-up) form, as when typing one, and saves the file. What
Word reads back from the saved file (each equation's type and its linear form) is written to
equations-word.word.json beside it.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-equation-fixture.ps1 -Out tests\fixtures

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

# Display equations, one per paragraph, in Word's linear format.
$display = @(
    ('x=(-b' + [char]0x00B1 + [char]0x221A + '(b^2-4ac))/2a'),
    ([char]0x2211 + '_(i=1)^n' + [char]0x2592 + 'i=(n(n+1))/2'),
    ([char]0x222B + '_0^1' + [char]0x2592 + 'x^2 dx=1/3'),
    ('(' + [char]0x25A0 + '(a&b@c&d))'),
    ([char]0x221A + '(3&x+1)')
)
try {
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Equations made by Word'
    foreach ($linear in $display) {
        $doc.Content.InsertParagraphAfter()
        $range = $doc.Paragraphs.Last.Range
        $range.MoveEnd(1, -1) | Out-Null
        $range.Text = [string]$linear
        $math = $doc.OMaths.Add($range)
        $doc.OMaths.Item($doc.OMaths.Count).BuildUp()
    }
    # An inline equation inside a sentence.
    $doc.Content.InsertParagraphAfter()
    $p = $doc.Paragraphs.Last.Range
    $p.InsertBefore('The area is  square units.')
    $at = $doc.Paragraphs.Last.Range.Start + 12
    $range = $doc.Range($at, $at)
    $range.Text = ([string][char]0x03C0 + 'r^2')
    $doc.OMaths.Add($range) | Out-Null
    $doc.OMaths.Item($doc.OMaths.Count).BuildUp()

    $doc.RemovePersonalInformation = $true
    $path = [string][IO.Path]::Combine($Out, 'equations-word.docx')
    $doc.SaveAs2($path, 16)   # wdFormatXMLDocument
    $doc.Close(0)

    $saved = $word.Documents.Open($path, $false, $false)
    $equations = @()
    for ($i = 1; $i -le $saved.OMaths.Count; $i++) {
        $math = $saved.OMaths.Item($i)
        $type = [int]$math.Type   # 0 display, 1 inline
        $math.Linearize()
        $equations += [ordered]@{ type = $type; linear = [string]$saved.OMaths.Item($i).Range.Text }
    }
    $saved.Close(0)   # not saved: linearising was only to read
    [ordered]@{ schema = 'word-equation-fixture/1'; word = [string]$word.Build; equations = $equations } |
        ConvertTo-Json -Depth 4 | Out-File -Encoding utf8 ([IO.Path]::Combine($Out, 'equations-word.word.json'))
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
