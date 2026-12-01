# Microsoft Word fidelity framework

Microsoft Word is the only reference. LibreOffice may be measured for comparison but is
never a reference. Nothing here claims full Word compatibility; the measurements say how far
Wordforge is from Word, document by document.

## Pieces

| Tool | What it does |
|---|---|
| `word-reference.ps1` | Word itself (COM automation, interactive session) opens each DOCX read-only, exports a PDF with Word's own PDF export, and records page count, sections and each paragraph's page, position, line count and style (`word-facts.json`). `environment.json` records the Word build, Windows version, locale, date and the fonts the documents name with their files, versions and SHA-256. Every artifact has a SHA-256 in its `manifest.json`. A stalled Word is stopped after `-TimeoutSeconds` (only the `WINWORD.EXE /Automation` process the script started). Without Word or outside an interactive session it writes `"status": "blocked"` and exits 3. |
| `reference_store.py` | Verifies a reference set's checksums (and, with `--corpus`, that the corpus files are the ones Word measured), and imports a set made on another machine. Sets are never overwritten. |
| `wordforge_roundtrip` (`roundtrip.cpp`) | Headless Wordforge. Uses the editor's own `LayoutEngine` and `PageRenderer`: `render-pdf`, `render-png --dpi N --pages 1-3`, `inspect-layout` (JSON: pages, margins, sections, lines with baselines and runs with fonts, table cells, pictures, header/footer/note lines), `inspect-package` (parts, sizes, SHA-256, content types, relationships), and `roundtrip` (the original 3-argument form still works). |
| `compare.py` | One document: rasterises both PDFs with the same renderer (PyMuPDF) at 150, 200 and 300 dpi; changed pixels, changed ink, SSIM, difference boxes, severity, heatmap and side-by-side images. Aligns the words of both PDFs and reports page assignment, line-start agreement, x and baseline offsets (pt and mm), drift per page, fonts and the first divergence. With Word's facts and Wordforge's layout it compares each paragraph's page and line count. Assigns root-cause categories. Writes `report.json` and `report.html`. Nothing is normalised away. |
| `run_corpus.py` | A whole reference set: renders each document with a frozen copy of the CLI, compares it and writes `summary.json` and `index.html` with category counts. |
| `matrix.py` | Validates `docs/compat/docx-matrix.json` (eight levels per feature, kept apart) and renders it into `COMPATIBILITY_MATRIX.md`. |
| `word-fidelity.ps1` | The older structural check (text, structures and formatting after a Wordforge save, measured in Word). |
| `make-word-corpus.ps1` | Builds the corpus with Word. |
| `expand_word_corpus.py` | Generates 400 controlled inputs across 20 scenario families and writes a manifest with feature labels and source checksums. Its `--check` mode validates the generated set. |
| `table_pagination_fixtures.py` | Generates five small inputs for measuring row splits, split restrictions and repeated table headers. |

## Running it

```powershell
# Python with PyMuPDF and NumPy (any venv; out/ is ignored by git)
python -m venv out\fidelity-venv
out\fidelity-venv\Scripts\python -m pip install --only-binary=:all: pymupdf numpy

# 1. Word references (Word must be installed; run alone, not next to a build)
powershell -ExecutionPolicy Bypass -File tools\fidelity\word-reference.ps1 -Corpus out\fidelity\corpus -Set corpus-<build>

# 2. Measure a Wordforge build against them
out\fidelity-venv\Scripts\python tools\fidelity\run_corpus.py --references out\fidelity\references\corpus-<build> `
    --corpus out\fidelity\corpus --tool build\<dir>\wordforge_roundtrip.exe --out out\fidelity\runs\<name>

# Framework tests (no Word needed)
out\fidelity-venv\Scripts\python -m unittest discover -s tools\fidelity -p "test_*.py"
```

For the expanded run, generate inputs with
`python tools/fidelity/expand_word_corpus.py --out out/fidelity/expanded`.
Run `word-reference.ps1` on `out/fidelity/expanded` as a separate set, then use
`reference_store.py verify <set> --corpus out/fidelity/expanded` before comparing.
Add the count of successful, checksum-verified references to the verified
count from the original corpus. Input manifests record the scenario family so
comparison results can be reviewed by feature as well as in aggregate.

## Root-cause categories

`page-geometry`, `font-resolution`, `font-size`, `line-breaking`, `vertical-metrics`,
`horizontal-position`, `pagination`, `missing-content`, `extra-content`, `rendering`,
`tool-failure`. They are listed most fundamental first: a font difference explains the
line-breaking, drift and pagination after it, so fix from the top.

## Word automation pitfalls found here

- A cmdlet's result (`Join-Path`) passed to `ExportAsFixedFormat` reaches COM wrapped in a
  PSObject and Word never returns. Pass plain `[string]`s.
- `ComputeStatistics(wdStatisticPages)` returns 1 for a hidden document; use
  `Content.Information(wdNumberOfPagesInDocument)` after `Repaginate()`.
