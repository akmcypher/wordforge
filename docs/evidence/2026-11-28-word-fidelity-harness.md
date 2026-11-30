# Word fidelity harness, first measurements and fixes (2026-11-28)

Microsoft Word is the only reference here. Nothing below claims full Word compatibility:
it says how far Wordforge's pages are from Word's on one corpus, on one machine, with one
Word build, and which engine causes were found and fixed.

## Reference environment

- Microsoft Word 16.0.20625 (Microsoft 365, ARM64), COM automation in an interactive
  session; PDFs from Word's own export (`ExportAsFixedFormat`, print quality, document
  structure tags, bitmaps for missing fonts, no PDF/A).
- Windows 11 10.0.26300 ARM64, culture en-IN, UI en-US, references made
  2026-11-28T10:41Z.
- Fonts named by the corpus: Aptos and Aptos Display (Office cloud fonts; every file's
  SHA-256 is in the set's `environment.json`).
- Corpus: the 114 documents of `out/fidelity/corpus` (`tools/fidelity/make-word-corpus.ps1`).
  All 114 references verify (`reference_store.py verify`); none was blocked.
- Comparison: PyMuPDF 2.2 (MuPDF 1.28.6) rasterises both PDFs at 150, 200 and 300 dpi;
  NumPy 2.5.5.

The reference set and runs are in `out/` (not in git): they hold machine paths and fonts'
files. `run_corpus.py` records each run's tool SHA-256 and the reference environment.

## Before and after

"Before" is `main` at 58ee4f5 with only the new headless CLI added (so it can be measured);
"after" is this branch. Both against the same 114 references, same rasteriser.

Measured 2026-11-29 (`out/fidelity/runs/corpus-before`, `corpus-after`):

| Measure (mean over 114 documents) | Before | After |
|---|---|---|
| Words in the same font as Word | 3.4% | 99.9% |
| Line starts kept (a word starts a line in both) | 52.5% | 98.9% |
| Documents with every line start kept | 0 | 85 |
| Words on the same page | 95.9% | 96.8% |
| Paragraphs on the same page (Word's facts vs layout JSON) | 95.7% | 96.1% |
| Lowest page SSIM at 150 dpi | 0.800 | 0.879 |
| Baseline offset p95, pt (median over documents) | 41.4 | 34.2 |
| Documents with baseline p95 ≤ 2 pt | 0 | 39 |
| Same page count as Word | 107 | 107 |

Root-cause categories (documents):

| Category | Before | After |
|---|---|---|
| page-geometry | 114 | 114 |
| font-resolution | 114 | 0 |
| line-breaking | 114 | 18 |
| vertical-metrics | 114 | 75 |
| horizontal-position | 114 | 42 |
| pagination | 41 | 39 |
| missing-content | 3 | 4 |
| extra-content | 2 | 2 |
| font-size | 1 | 1 |

Every document is still `critical`, because of page-geometry (below) and because the
severity takes the worst cause. The page counts that differ changed: before, the long
documents ran a page short (067, 069, 104, 110: one page fewer than Word); after, they run
a page long (067, 068, 069, 104 and 077: one more). Lines are now very slightly taller
than Word's, and the difference accumulates over 20 pages.

## Root causes found and fixed

Each is a cause in the engine, fixed for every document, with a permanent test
(`tests/unit/layout_test.cpp`, `WordFidelity.*`).

1. **Font resolution (`font-resolution`).** Wordforge matched a family by its typographic
   family name and broke ties arbitrarily: "Arial" picked Arial Narrow, "Aptos" picked
   Aptos Display, and Office cloud fonts (where Aptos lives) weren't searched. Word means
   the Windows family name (name ID 1) and its normal-width, regular-weight face. Fixed in
   `shaper.cpp`; tests `FamilyMeansItsNormalWidthFace`,
   `WindowsFamilyNameWinsOverTypographicFamily`.
2. **Line heights (`vertical-metrics`).** Wordforge used FreeType's rounded size metrics
   and seeded empty lines at 0.9/0.3 of the size. Word uses unrounded font metrics: typo
   ascender/descender/line gap when the font sets USE_TYPO_METRICS, otherwise win ascent
   plus win descent plus GDI's external leading. Aptos 12 pt: 11.27 + 3.38; at
   `w:line=278` the pitch is 16.97 pt, Word's PDF shows 16.94. Empty lines are as tall as
   their font's lines. Tests `LineHeightsUseWordsUnroundedFontMetrics`,
   `EmptyLinesAreAsTallAsTheirFontsLines`.
3. **Line breaking (`line-breaking`).** Spaces ending a line counted against the width,
   so lines broke a word early. In Word they hang past the margin. Test
   `SpacesEndingALineHangPastTheMargin`.
4. **PDF text of ligatures (`missing-content`/`extra-content`).** The document asks for
   ligatures (`w14:ligatures`) and both draw them; but Wordforge's PDF text said U+FB01
   where Word's says "fi", so 81 documents looked like they had missing and extra words.
   Glyph runs now carry their characters and are drawn as text blobs with clusters. Test
   `GlyphRunsCarryTheTextTheyShow`.

Three fixtures depended on the old seeded line heights (2.5 lines at 13.8 pt no longer fit
the 36 pt minimum text area) and now use 1.1 line spacing; one incremental-layout test
depended on a font-specific line count and now keeps lines together. Their intent is
unchanged.

Measuring problems found and fixed:

- `word-fidelity.ps1` compared page counts from `ComputeStatistics(wdStatisticPages)`, which
  returns 1 for a hidden document. Pages now come from `Information(4)` after
  `Repaginate()`, so earlier "same page count" results from that script are void.
- A PowerShell `Join-Path` result passed to `ExportAsFixedFormat` reaches COM as a
  PSObject and Word never returns; arguments are now plain strings.
- Word's header is first in its PDF text, Wordforge's last; such words are now paired as
  moved, not counted as missing and extra.

## Still open (measured, not fixed)

- **Vertical drift (75 documents).** The largest baseline offsets are in the long
  documents (069: p95 463 pt, 104: 430 pt, 110: 319 pt), where small per-line and
  per-paragraph differences accumulate into a page break in another place. Next suspects,
  in order: Aptos at `w:line=278` measures 16.97 pt against Word's 16.94 pt; heading spacing
  and keep-with-next; table row heights and cell margins (112, 080, 086).
- **Line breaking (18 documents).** Almost all have headings, tracked changes or
  character formatting (004, 050, 051, 072–114): likely deleted text taking width, or
  heading fonts. Not yet diagnosed.
- **Horizontal position (42 documents).** Not yet diagnosed; tables and alignment are the
  common features.
- **Pagination (39 documents)** follows from the drift; 7 documents have another page count
  (004 1→2, 067/068/069 20→21, 077 2→3, 104 22→23, 111 2→3).

## Blockers and limits

- Skia's PDF backend writes whole-point page boxes (595×842 for A4, Word 595.32×841.92),
  so every document gets `page-geometry`. The drawing is at the right scale; the box
  rounding is in Skia m143.
- One machine, one Word build, one corpus of generated documents, Aptos only. No
  real-world documents, no other fonts, no Ubuntu rendering measured.
- LibreOffice wasn't measured.
- No DOCX feature is round-trip certified: certification needs Word to verify the saved
  file, which this wave doesn't do yet (`docs/compat/docx-matrix.json`).
- Where Word puts the external leading (above or below the line) isn't verified; only the
  total pitch is.
- Debugging left Word `/Automation` processes that were not stopped from this session;
  close them in Task Manager before the next reference run.
