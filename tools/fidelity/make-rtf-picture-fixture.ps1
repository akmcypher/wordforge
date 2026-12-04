<#
With -Out, builds tests/fixtures/rtf-picture-word.rtf with Microsoft Word: a paragraph with an inline
PNG picture (40 x 20 pixels, shown 60 x 30 pt) between two words, then a closing paragraph.
With -Rtf, reads an existing RTF file instead (for example one Wordforge exported).
Either way, what Word reads (paragraph text and each inline picture's size) is written as JSON:
rtf-picture-word.word.json beside the fixture, or the -Json path.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-rtf-picture-fixture.ps1 -Out tests\fixtures
    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-rtf-picture-fixture.ps1 -Rtf out\picture.rtf -Json out\picture.word.json

Personal information is removed before saving. Only the WINWORD.EXE /Automation process this
script starts is stopped.
#>
param([string]$Out, [string]$Rtf, [string]$Json)
$ErrorActionPreference = 'Stop'
if (-not $Out -and -not ($Rtf -and $Json)) { throw 'Give -Out, or -Rtf and -Json.' }
Add-Type -AssemblyName System.Drawing
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
$png = [IO.Path]::Combine([IO.Path]::GetTempPath(), "wordforge-rtf-picture-$PID.png")
try {
    if ($Out) {
        $Out = [string](Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $Out)).Path
        $bitmap = New-Object System.Drawing.Bitmap 40, 20
        for ($x = 0; $x -lt 40; $x++) { for ($y = 0; $y -lt 20; $y++) {
            $bitmap.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $x * 6, $y * 12, 128)) } }
        $bitmap.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
        $bitmap.Dispose()
        $doc = $word.Documents.Add()
        $doc.Content.Text = "Before  after`rClosing paragraph"
        $at = $doc.Range(7, 7)
        $shape = $doc.InlineShapes.AddPicture($png, $false, $true, $at)
        $shape.LockAspectRatio = 0
        $shape.Width = 60
        $shape.Height = 30
        $doc.RemovePersonalInformation = $true
        $Rtf = [string][IO.Path]::Combine($Out, 'rtf-picture-word.rtf')
        $Json = [string][IO.Path]::Combine($Out, 'rtf-picture-word.word.json')
        $doc.SaveAs2($Rtf, 6)   # wdFormatRTF
        $doc.Close(0)
    }
    $Rtf = [string](Resolve-Path -LiteralPath $Rtf).Path
    $saved = $word.Documents.Open($Rtf, $false, $true)
    $pictures = @()
    foreach ($s in $saved.InlineShapes) { $pictures += [ordered]@{ type = [int]$s.Type; width = [double]$s.Width; height = [double]$s.Height } }
    $paragraphs = @()
    foreach ($p in $saved.Paragraphs) { $paragraphs += [string]$p.Range.Text.TrimEnd([char]13) }
    [ordered]@{ schema = 'word-rtf-picture/1'; word = [string]$word.Build; pictures = $pictures; paragraphs = $paragraphs } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 $Json
    $saved.Close(0)
    Write-Output "wrote $Json"
}
catch {
    [Console]::Error.WriteLine($_.ToString() + "`n" + $_.InvocationInfo.PositionMessage); $failed = $true
}
finally {
    Remove-Item -LiteralPath $png -ErrorAction SilentlyContinue
    $started = @(Get-Process WINWORD -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id -and $_.StartTime -ge $startedAt } | ForEach-Object Id)
    try { $word.Quit() } catch {}
    [Runtime.InteropServices.Marshal]::ReleaseComObject($word) | Out-Null
    foreach ($id in $started) {
        $p = Get-CimInstance Win32_Process -Filter "ProcessId=$id" -ErrorAction SilentlyContinue
        if ($p -and $p.CommandLine -match '/Automation') { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    }
}
if ($failed) { exit 1 }
