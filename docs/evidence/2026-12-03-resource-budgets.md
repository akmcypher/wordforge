# Layout and renderer memory budgets (2026-12-03)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is
f0e1aef (visible-page-first pagination); after is the change that introduced this record.

## What changed

- **Layout measurement cache.** `LayoutEngine` keeps measured paragraph lines for reuse up
  to a byte budget (`LayoutEngine::defaultMeasurementBudget`, 64 MiB, or the constructor
  argument). Each entry records its approximate size (lines, glyph runs, glyphs, clusters
  and text) and when it was last measured or reused. During a composition the cache is
  trimmed between paragraphs to 75% of the budget once it passes 125%, and to the budget
  at the end, least recently used first. A dropped entry only costs measuring again;
  `measurementBytes()` reports the current size. Before, the cache kept every paragraph's
  lines for the engine's lifetime, a second copy of the layout's lines.
- **Renderer pictures.** `PageRenderer` keeps recorded page pictures up to a byte budget
  (`defaultPictureBudget`, 128 MiB, or the constructor argument), measured with
  `SkPicture::approximateBytesUsed`. `synchronize` records changed pages only while under
  the budget. Pages beyond it keep their stamp and content key, and
  `drawPage(canvas, layout, page)` records them when first drawn and drops the least
  recently drawn pictures. The desktop view, thumbnails, printing, PDF and PNG export use
  that overload. The old `drawPage(canvas, page)` throws `std::logic_error` for a page
  without a picture instead of drawing nothing. `pictureBytes()` reports the current size.
- The shaper's font-choice cache already had entry and key-size limits; it is unchanged.

## Measurements

`wordforge_desktop_benchmark --long <paragraphs> 100`, alternating before and after, two
runs each. Times are from the same runs; peak is the process's peak working set.

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Peak MiB | 526.2–526.5 | 422.5–423.7 |
| | First pages shown, ms | 90.0–96.0 | 91.0–94.6 |
| | Every page composed, ms | 3,352–3,417 | 3,428–3,481 |
| | Keystroke P50 / P95 ms | 5.22–5.36 / 10.57–11.47 | 4.92–5.54 / 10.45–10.90 |
| 160,000 (5,334) | Peak MiB | 2,308.9–2,391.8 | 1,638.7–1,639.3 |
| | First pages shown, ms | 438.2–441.1 | 431.5–446.1 |
| | Every page composed, ms | 26,429–26,705 | 27,088–27,276 |
| | Keystroke P50 / P95 ms | 24.38–25.08 / 30.24–31.24 | 24.54–24.55 / 29.73–30.21 |

At 5,334 pages the peak falls by about 700 MiB, because the measurement cache stops at
64 MiB instead of holding every paragraph's lines. Timings are unchanged within noise.
The rest of the peak is the layout itself (about 300 bytes per glyph across lines, runs,
glyphs and clusters), the document and Qt; it grows linearly with pages and is not yet
bounded. Pictures (about 22 MiB per 1,000 pages of text) stay under their budget in these
runs, so the renderer budget matters for picture-heavy documents and larger ones.

## Verification

- `LayoutResources.MeasurementCacheStaysWithinItsBudgetAndLayoutIsUnchanged`: a
  1,200-paragraph annotated document (footnotes, a table with a repeated header row, a
  section break, page fields) composed with a 256 KiB budget, about an eighth of what it
  measures. The cache stays within the budget after the composition and after edits early
  and late in the document. Every composition equals an unbounded engine's. A zero budget
  gives the same layout and keeps nothing, and `clear()` empties the cache.
- `Rendering.PicturesStayWithinTheirBudgetAndEvictedPagesRenderTheSame`: a budget of about
  two pages' pictures over a multi-page document. Every page, drawn forwards and then
  backwards, is pixel-identical to an unbounded renderer's while the kept pictures stay
  within the budget plus the page being drawn. A dropped page is not drawn stale by the
  old overload, and after an edit the bounded renderer still matches page for page.
- All six ctest suites and the 114-file DOCX corpus with 0 warnings (see the 0.6.23
  ledger).

## Not covered

- The layout result itself (lines, runs, glyphs) is not budgeted; a 10,000-page document
  still needs a few GiB. Bounding it needs pages that can be dropped and recomposed, or a
  more compact line representation.
- The view's spelling cache and the image decode cache are bounded by the document
  (paragraphs and pictures), not by a byte budget.
