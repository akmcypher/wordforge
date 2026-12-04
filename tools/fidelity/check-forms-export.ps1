<#
Opens forms Wordforge saved in Microsoft Word and writes what Word reads back: each content
control's kind, title, tag, text, placeholder state, check box, locks and list items, the
editable paragraphs and the protection.

    powershell -ExecutionPolicy Bypass -File tools\fidelity\check-forms-export.ps1 -Files a.docx,b.docx -Out report.json

Only the WINWORD.EXE /Automation process this script starts is stopped.
#>
param([Parameter(Mandatory)][string[]]$Files, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
# powershell -File passes the list as one comma-separated string.
$Files = @($Files | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$startedAt = Get-Date
$before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$failed = $false
$reports = @()
try {
    foreach ($file in $Files) {
        $path = [string](Resolve-Path -LiteralPath $file).Path
        $doc = $word.Documents.Open($path, $false, $true)
        $controls = @()
        foreach ($control in $doc.ContentControls) {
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
        foreach ($paragraph in $doc.Paragraphs) {
            if ($paragraph.Range.Editors.Count -gt 0) { $editable += [string]$paragraph.Range.Text.TrimEnd("`r") }
        }
        $reports += [ordered]@{ file = [IO.Path]::GetFileName($path); protection = [int]$doc.ProtectionType
                                controls = $controls; editableParagraphs = $editable }
        $doc.Close(0)
    }
    [ordered]@{ schema = 'word-forms-check/1'; word = [string]$word.Build; documents = $reports } |
        ConvertTo-Json -Depth 6 | Out-File -Encoding utf8 $Out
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
