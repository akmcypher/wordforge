<#
Builds tests/fixtures/rtf-tables-word.rtf with Microsoft Word: a paragraph, a 4 x 3 table with a
repeated header row, unequal column widths, a vertical merge (column 1, rows 2-3) and a horizontal one (row 4,
columns 2-3), a shaded cell, a
centred cell, an exact row height and two paragraphs in one cell, then a closing paragraph.
What Word reads back from the saved RTF is written to rtf-tables-word.word.json beside it.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\make-rtf-table-fixture.ps1 -Out tests\fixtures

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
try {
    $doc = $word.Documents.Add()
    $doc.Paragraphs.Item(1).Range.Text = 'Before the table'
    $doc.Content.InsertParagraphAfter()
    $range = $doc.Paragraphs.Last.Range
    $table = $doc.Tables.Add($range, 4, 3)
    $table.Borders.Enable = $true
    $table.Columns.Item(1).Width = 72
    $table.Columns.Item(2).Width = 144
    $table.Columns.Item(3).Width = 216
    $texts = @(@('Name', 'Role', 'Notes'), @('Ada', 'Analyst', 'First line'), @('', 'Admiral', 'Plain'), @('Alan', 'Wide cell', ''))
    for ($r = 1; $r -le 4; $r++) { for ($c = 1; $c -le 3; $c++) { $table.Cell($r, $c).Range.Text = $texts[$r - 1][$c - 1] } }
    $table.Cell(2, 3).Range.InsertParagraphAfter()
    $table.Cell(2, 3).Range.Paragraphs.Last.Range.InsertAfter('Second line')
    $table.Rows.Item(1).HeadingFormat = -1
    $table.Cell(1, 1).Shading.BackgroundPatternColor = 0xCCFFFF   # BGR: light yellow
    $table.Cell(2, 2).VerticalAlignment = 1                       # wdCellAlignVerticalCenter
    $table.Rows.Item(2).HeightRule = 2                            # wdRowHeightExactly
    $table.Rows.Item(2).Height = 36
    $table.Cell(2, 1).Merge($table.Cell(3, 1))                    # down: column 1, rows 2-3
    $table.Cell(4, 2).Merge($table.Cell(4, 3))                    # across: row 4, columns 2-3
    $doc.Content.InsertParagraphAfter()
    $doc.Paragraphs.Last.Range.Text = 'After the table'
    $doc.RemovePersonalInformation = $true
    $path = [string][IO.Path]::Combine($Out, 'rtf-tables-word.rtf')
    $doc.SaveAs2($path, 6)   # wdFormatRTF
    $doc.Close(0)

    $saved = $word.Documents.Open($path, $false, $true)
    $t = $saved.Tables.Item(1)
    $cells = @()
    foreach ($cell in $t.Range.Cells) {
        $cells += [ordered]@{ row = [int]$cell.RowIndex; column = [int]$cell.ColumnIndex
                              text = [string]$cell.Range.Text.TrimEnd([char]13, [char]7); width = [double]$cell.Width
                              shading = [int]$cell.Shading.BackgroundPatternColor; vertical = [int]$cell.VerticalAlignment
                              heightRule = [int]$cell.HeightRule; height = [double]$cell.Height }
    }
    # Word cannot list the rows of a table with vertical merges; each cell reports its row's height.
    $heading = [int]$t.Cell(1, 1).Range.Rows.HeadingFormat -eq -1
    $paragraphs = @()
    foreach ($p in $saved.Paragraphs) { if (-not $p.Range.Information(12)) { $paragraphs += [string]$p.Range.Text.TrimEnd([char]13) } }  # wdWithInTable
    [ordered]@{ schema = 'word-rtf-tables/1'; word = [string]$word.Build; tables = [int]$saved.Tables.Count
                headingRow = $heading; cells = $cells; bodyParagraphs = $paragraphs } |
        ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 ([IO.Path]::Combine($Out, 'rtf-tables-word.word.json'))
    $saved.Close(0)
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
