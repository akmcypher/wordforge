# Microsoft Word reference generator. For each DOCX, Word itself (COM automation in an
# interactive session) opens the file read-only, exports a PDF with Word's own PDF export and
# records what Word measured: page count, sections with their page setup, and for each
# paragraph its page, position, line count and style. Microsoft Word is the only reference;
# nothing here uses another application.
#
#   powershell -ExecutionPolicy Bypass -File tools\fidelity\word-reference.ps1 `
#       -Corpus out\fidelity\corpus [-Out out\fidelity\references] [-Set <name>] [-Filter 0*]
#
# Writes <Out>\<Set>\environment.json (Word build, Windows version, locale, date, the fonts
# the documents name with their files and versions), and for each document <name>\word.pdf,
# <name>\word-facts.json and <name>\manifest.json, each artifact with its SHA-256. A
# reference set made on another machine is imported and verified with
# tools\fidelity\reference_store.py.
#
# Word runs in a separate worker process with a per-document timeout; a stalled Word is
# stopped (only the WINWORD.EXE /Automation process this script started) and the run
# continues with the next document. Without Microsoft Word or outside an interactive desktop
# session the script writes environment.json with "status": "blocked" and exits 3.
param(
    [string]$Corpus = "out\fidelity\corpus",
    [string]$Out = "out\fidelity\references",
    [string]$Set = "",
    [string]$Filter = "*.docx",
    [int]$TimeoutSeconds = 180,
    [int]$MaxParagraphs = 400,
    # Internal: run as the Word worker over the documents listed in this file.
    [string]$WorkerList = "",
    [string]$WorkerStatus = ""
)
$ErrorActionPreference = "Stop"
$utf8 = New-Object System.Text.UTF8Encoding $false
function Write-Json([string]$path, $value) {
    [IO.File]::WriteAllText($path, ($value | ConvertTo-Json -Depth 8), $utf8)
}
function Get-Sha256([string]$path) { return (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLower() }

if ($WorkerList) {
    # ---- Worker: one hidden Word instance for the listed documents. ----
    $before = @(Get-Process WINWORD -ErrorAction SilentlyContinue | ForEach-Object Id)
    $word = New-Object -ComObject Word.Application
    $word.AutomationSecurity = 3 # msoAutomationSecurityForceDisable
    $mine = @(Get-Process WINWORD -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id } | ForEach-Object Id)
    Add-Content -LiteralPath $WorkerStatus -Value ("pid {0}" -f ($mine -join ","))
    $word.Visible = $false
    $word.DisplayAlerts = 0
    $word.Options.CheckSpellingAsYouType = $false
    $word.Options.CheckGrammarAsYouType = $false
    Add-Content -LiteralPath $WorkerStatus -Value ("word {0}|{1}" -f $word.Version, $word.Build)
    foreach ($line in Get-Content -LiteralPath $WorkerList -Encoding UTF8) {
        $parts = $line -split "`t"
        [string]$source = $parts[0]
        [string]$target = $parts[1]
        Add-Content -LiteralPath $WorkerStatus -Value "start $source"
        try {
            $d = $word.Documents.Open($source, $false, $true, $false)
            Add-Content -LiteralPath $WorkerStatus -Value "step opened"
            try {
                $d.Repaginate()
                Add-Content -LiteralPath $WorkerStatus -Value "step paginated"
                # A cmdlet's result (Join-Path) reaches COM wrapped in a PSObject, and Word's
                # ExportAsFixedFormat then never returns; COM gets plain [string]s only.
                [string]$pdf = [IO.Path]::Combine([string]$target, "word.pdf")
                # PDF, print quality, whole document, content without markup, document
                # structure tags, bitmaps for fonts that cannot be embedded, not PDF/A.
                $d.ExportAsFixedFormat($pdf, 17, $false, 0, 0, 1, 1, 0, $true, $true, 0, $true, $true, $false)
                Add-Content -LiteralPath $WorkerStatus -Value "step exported"
                $sections = @()
                foreach ($s in $d.Sections) {
                    $ps = $s.PageSetup
                    $sections += [ordered]@{ start = $s.Range.Start; width = $ps.PageWidth; height = $ps.PageHeight
                        top = $ps.TopMargin; bottom = $ps.BottomMargin; left = $ps.LeftMargin; right = $ps.RightMargin
                        headerDistance = $ps.HeaderDistance; footerDistance = $ps.FooterDistance
                        columns = $ps.TextColumns.Count; orientation = $ps.Orientation }
                }
                $paragraphs = @()
                $count = [Math]::Min($d.Paragraphs.Count, $MaxParagraphs)
                for ($i = 1; $i -le $count; $i++) {
                    $p = $d.Paragraphs.Item($i)
                    $r = $p.Range
                    $at = $d.Range($r.Start, $r.Start)
                    $text = ($r.Text -replace "[\x00-\x1f]", " ").Trim()
                    if ($text.Length -gt 80) { $text = $text.Substring(0, 80) }
                    $paragraphs += [ordered]@{ index = $i - 1; page = $at.Information(3)
                        x = $at.Information(5); y = $at.Information(6); lines = $r.ComputeStatistics(1)
                        inTable = [bool]$r.Information(12); style = $p.Style.NameLocal; text = $text }
                }
                $facts = [ordered]@{ schema = "word-facts/1"; pages = $d.Content.Information(4)
                    paragraphCount = $d.Paragraphs.Count; measuredParagraphs = $count
                    words = $d.ComputeStatistics(0); tables = $d.Tables.Count; inlineShapes = $d.InlineShapes.Count
                    shapes = $d.Shapes.Count; footnotes = $d.Footnotes.Count; endnotes = $d.Endnotes.Count
                    comments = $d.Comments.Count; revisions = $d.Revisions.Count; fields = $d.Fields.Count
                    sections = $sections; paragraphs = $paragraphs }
                Write-Json (Join-Path $target "word-facts.json") $facts
            } finally {
                $d.Close(0)
            }
            Add-Content -LiteralPath $WorkerStatus -Value "done $source"
        } catch {
            $message = ($_.Exception.Message -replace "[\r\n]+", " ")
            Add-Content -LiteralPath $WorkerStatus -Value "fail $source`t$message"
        }
    }
    $word.Quit()
    [void][Runtime.InteropServices.Marshal]::ReleaseComObject($word)
    exit 0
}

# ---- Driver ----
$Corpus = (Resolve-Path $Corpus).Path
if (-not $Set) { $Set = "word-" + (Get-Date -Format "yyyyMMdd-HHmmss") }
$root = Join-Path $Out $Set
New-Item -ItemType Directory -Force $root | Out-Null
$root = (Resolve-Path $root).Path

$os = Get-CimInstance Win32_OperatingSystem
$environment = [ordered]@{
    schema = "word-reference-environment/1"; status = "ok"; reason = ""
    generator = "tools/fidelity/word-reference.ps1"
    createdUtc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    windows = [ordered]@{ caption = $os.Caption; version = $os.Version; build = $os.BuildNumber; architecture = $os.OSArchitecture }
    locale = [ordered]@{ culture = (Get-Culture).Name; uiCulture = (Get-UICulture).Name; system = (Get-WinSystemLocale).Name
        timeZone = (Get-TimeZone).Id }
    word = $null; export = [ordered]@{ format = "pdf"; optimizeFor = "print"; item = "content without markup"
        docStructureTags = $true; bitmapMissingFonts = $true; pdfA = $false }
    corpus = $Corpus; fonts = @(); documents = @()
}
function Block([string]$reason) {
    $environment.status = "blocked"; $environment.reason = $reason
    Write-Json (Join-Path $root "environment.json") $environment
    Write-Output "BLOCKED: $reason"
    exit 3
}
if (-not (Test-Path "Registry::HKEY_CLASSES_ROOT\Word.Application")) { Block "Microsoft Word is not installed (no Word.Application COM class)" }
if (-not [Environment]::UserInteractive -or (Get-Process -Id $PID).SessionId -eq 0) {
    Block "Word automation needs an interactive desktop session (this is session 0 or non-interactive)"
}

# Fonts: every family a document names (font table, theme, styles), with the files Windows
# and Office have installed for it and their versions.
Add-Type -AssemblyName PresentationCore
Add-Type -AssemblyName System.IO.Compression.FileSystem
$installed = @{}
foreach ($key in @("HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts", "HKCU:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts")) {
    if (-not (Test-Path $key)) { continue }
    $props = Get-ItemProperty $key
    foreach ($p in $props.PSObject.Properties) {
        if ($p.Name -like "PS*") { continue }
        $file = [string]$p.Value
        if (-not [IO.Path]::IsPathRooted($file)) { $file = Join-Path "$env:WINDIR\Fonts" $file }
        $installed[$file] = 1
    }
}
foreach ($dir in Get-ChildItem "$env:LOCALAPPDATA\Microsoft\FontCache\*\CloudFonts" -Directory -ErrorAction SilentlyContinue) {
    foreach ($f in Get-ChildItem $dir.FullName -Recurse -Include *.ttf, *.otf, *.ttc -File) { $installed[$f.FullName] = 1 }
}
$byFamily = @{}
foreach ($file in $installed.Keys) {
    if (-not (Test-Path -LiteralPath $file)) { continue }
    try {
        $face = New-Object System.Windows.Media.GlyphTypeface (New-Object Uri $file)
        foreach ($name in $face.FamilyNames.Values) {
            $k = $name.ToLower()
            if (-not $byFamily[$k]) { $byFamily[$k] = @() }
            $byFamily[$k] += [ordered]@{ file = $file; version = $face.Version.ToString(); face = ($face.FaceNames.Values | Select-Object -First 1)
                sha256 = (Get-Sha256 $file) }
        }
    } catch { }
}
function Get-NamedFonts([string]$docx) {
    $names = @{}
    $zip = [IO.Compression.ZipFile]::OpenRead($docx)
    try {
        foreach ($entry in $zip.Entries) {
            if ($entry.FullName -notmatch "^word/(styles|document|theme/theme\d*)\.xml$") { continue }
            $reader = New-Object IO.StreamReader ($entry.Open())
            $xml = $reader.ReadToEnd(); $reader.Close()
            # Fonts runs ask for (rFonts) and the theme's Latin major and minor fonts.
            foreach ($m in [regex]::Matches($xml, '<w:rFonts\b[^>]*>')) {
                foreach ($a in [regex]::Matches($m.Value, 'w:(?:ascii|hAnsi|cs|eastAsia)="([^"]+)"')) { $names[$a.Groups[1].Value] = 1 }
            }
            foreach ($m in [regex]::Matches($xml, '<a:(?:major|minor)Font>\s*<a:latin typeface="([^"]+)"')) { $names[$m.Groups[1].Value] = 1 }
        }
    } finally { $zip.Dispose() }
    return @($names.Keys | Sort-Object)
}

$files = @(Get-ChildItem $Corpus -Filter $Filter -File | Where-Object { $_.Extension -match "^\.(docx|docm|dotx|dotm)$" } | Sort-Object Name)
if (-not $files) { Block "no documents match $Filter in $Corpus" }
$familiesSeen = @{}
$pending = New-Object System.Collections.Generic.List[object]
foreach ($file in $files) {
    $target = Join-Path $root $file.BaseName
    New-Item -ItemType Directory -Force $target | Out-Null
    foreach ($n in Get-NamedFonts $file.FullName) { $familiesSeen[$n] = 1 }
    $pending.Add([pscustomobject]@{ file = $file; target = $target })
}

$results = @{}
$work = Join-Path $root ".work"
New-Item -ItemType Directory -Force $work | Out-Null
$attempt = 0
while ($pending.Count -gt 0) {
    $attempt++
    $list = Join-Path $work "list-$attempt.txt"
    $status = Join-Path $work "status-$attempt.txt"
    [IO.File]::WriteAllLines($list, [string[]]($pending | ForEach-Object { "$($_.file.FullName)`t$($_.target)" }), $utf8)
    [IO.File]::WriteAllText($status, "", $utf8)
    $worker = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass",
        "-File", "`"$PSCommandPath`"", "-WorkerList", "`"$list`"", "-WorkerStatus", "`"$status`"", "-MaxParagraphs", $MaxParagraphs)
    $lastChange = Get-Date; $lastLength = 0; $current = $null; $wordPids = @()
    while (-not $worker.HasExited) {
        Start-Sleep -Milliseconds 500
        $lines = @(Get-Content -LiteralPath $status -Encoding UTF8 -ErrorAction SilentlyContinue)
        if ($lines.Count -ne $lastLength) { $lastLength = $lines.Count; $lastChange = Get-Date }
        foreach ($l in $lines) {
            if ($l -like "pid *") { $wordPids = @(($l.Substring(4) -split ",") | Where-Object { $_ } | ForEach-Object { [int]$_ }) }
            if ($l -like "word *" -and -not $environment.word) {
                $v = $l.Substring(5) -split "\|"
                $environment.word = [ordered]@{ version = $v[0]; build = $v[1]
                    path = (Get-ItemProperty "Registry::HKEY_CLASSES_ROOT\CLSID\$((Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\Word.Application\CLSID').'(default)')\LocalServer32" -ErrorAction SilentlyContinue).'(default)' }
            }
        }
        if (((Get-Date) - $lastChange).TotalSeconds -gt $TimeoutSeconds) {
            $current = ($lines | Where-Object { $_ -like "start *" } | Select-Object -Last 1)
            foreach ($wp in $wordPids) {
                $cmd = (Get-CimInstance Win32_Process -Filter "ProcessId=$wp" -ErrorAction SilentlyContinue).CommandLine
                if ($cmd -and $cmd -match "/Automation") { Stop-Process -Id $wp -Force -ErrorAction SilentlyContinue }
            }
            Stop-Process -Id $worker.Id -Force -ErrorAction SilentlyContinue
            break
        }
    }
    $lines = @(Get-Content -LiteralPath $status -Encoding UTF8 -ErrorAction SilentlyContinue)
    foreach ($l in $lines) {
        if ($l -like "done *") { $results[$l.Substring(5)] = [ordered]@{ status = "ok"; error = "" } }
        elseif ($l -like "fail *") { $s, $m = $l.Substring(5) -split "`t", 2; $results[$s] = [ordered]@{ status = "failed"; error = $m } }
    }
    if ($current) { $results[$current.Substring(6)] = [ordered]@{ status = "timeout"; error = "Word did not finish within $TimeoutSeconds s" } }
    $remaining = New-Object System.Collections.Generic.List[object]
    foreach ($p in $pending) { if (-not $results.ContainsKey($p.file.FullName)) { $remaining.Add($p) } }
    if ($remaining.Count -eq $pending.Count) {
        foreach ($p in $remaining) { $results[$p.file.FullName] = [ordered]@{ status = "failed"; error = "the Word worker stopped before this document" } }
        $remaining.Clear()
    }
    $pending = $remaining
}

$ok = 0
foreach ($file in $files) {
    $target = Join-Path $root $file.BaseName
    $r = $results[$file.FullName]
    $manifest = [ordered]@{ schema = "word-reference/1"; document = $file.Name; status = $r.status; error = $r.error
        source = [ordered]@{ name = $file.Name; bytes = $file.Length; sha256 = (Get-Sha256 $file.FullName) }
        fonts = @(Get-NamedFonts $file.FullName); artifacts = [ordered]@{} }
    foreach ($a in @("word.pdf", "word-facts.json")) {
        $path = Join-Path $target $a
        if (Test-Path -LiteralPath $path) { $manifest.artifacts[$a] = [ordered]@{ bytes = (Get-Item -LiteralPath $path).Length; sha256 = (Get-Sha256 $path) } }
    }
    if ($r.status -eq "ok" -and $manifest.artifacts.Count -eq 2) { $ok++ } elseif ($r.status -eq "ok") { $manifest.status = "failed"; $manifest.error = "missing artifacts" }
    Write-Json (Join-Path $target "manifest.json") $manifest
    $environment.documents += [ordered]@{ name = $file.BaseName; status = $manifest.status; manifestSha256 = (Get-Sha256 (Join-Path $target "manifest.json")) }
}
foreach ($family in ($familiesSeen.Keys | Sort-Object)) {
    $environment.fonts += [ordered]@{ family = $family; installed = @($byFamily[$family.ToLower()]) }
}
if (-not $environment.word) { $environment.status = "blocked"; $environment.reason = "Word did not start through COM automation" }
Write-Json (Join-Path $root "environment.json") $environment
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
Write-Output ("Word references: {0} of {1} documents in {2}" -f $ok, $files.Count, $root)
if ($environment.status -ne "ok") { exit 3 }
