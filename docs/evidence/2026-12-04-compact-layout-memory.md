# Compact layout and renderer memory (2026-12-04)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is main
5eaaf9d; after is the change that introduced this record.

## Where the memory was

A probe (not committed) composed 300,000 one-line paragraphs (10,000 pages) and summed
each part's capacity. The process held 2,777 MiB once the renderer had synchronized:

| Part | MiB |
|---|---|
| Document model | 351 |
| Glyphs (40 bytes each, 16.5 million) | 629 |
| Caret stops (16 bytes each, two per character) | 504 |
| Glyph runs, lines and their strings | 220 |
| Measurement cache (bounded) | 64 |
| Renderer page keys (every glyph of every page again) | about 550 |
| Renderer pictures (reported 32 MiB) | about 300 |

## What changed

- **Page digests.** The renderer compared a page's content with its previous content
  through a key string holding every glyph, position, cluster and character of the page,
  kept for every page: a second copy of the layout. It now keeps a 128-bit digest of that
  string (MurmurHash3 x64-128 with fixed seeds). The string is built for one page at a
  time and dropped. Pages with equal digests are taken to have equal content.
- **Picture sizes.** `SkPicture::approximateBytesUsed` leaves out the text blobs a
  picture refers to, so a text page reported about 3 KB and the 128 MiB picture budget
  never applied: every page was recorded. Each recording now adds an estimate of its text
  blobs (glyph ids, positions, clusters, the UTF-8 text and 128 bytes per blob), and the
  budget holds.
- **Caret stops** are a 32-bit offset and a `float` x (8 bytes instead of 16). The x is
  relative to the line, so `float` keeps it within about 0.0001 pt.
- **Glyphs** keep their `double` positions and advances; the cluster offset is 32-bit, so
  a glyph is 32 bytes instead of 40. Layout values are unchanged.

With the probe, the same 10,000 pages held 1,614 MiB afterwards: glyphs 504 MiB, caret
stops 252 MiB, and the renderer about 100 MiB within its budget.

## Measurements

`wordforge_desktop_benchmark --long <paragraphs> 100`, three runs per build, alternating
before and after, on an otherwise quiet machine. Peak is the process's peak working set.

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Peak MiB | 420.1–421.1 | 318.7–318.8 |
| | Every page composed, s | 3.39–3.48 | 3.47–3.53 |
| | Keystroke P50 / P99 ms (medians) | 2.1 / 7.9 | 2.2 / 8.2 |
| 160,000 (5,334) | Peak MiB | 1,492.5–1,581.8 | 1,012.6–1,013.0 |
| | Every page composed, s | 17.7–18.4 | 18.0–18.2 |
| | Keystroke P50 / P99 ms (medians) | 3.8 / 10.3 | 4.2 / 9.8 |
| 300,000 (10,000) | Peak MiB | 2,238.5–2,528.9 | 1,931.1–1,961.4 |
| | First pages shown, ms | 800–839 | 836–858 |
| | Every page composed, s | 36.9–38.3 | 35.7–37.2 |
| | Keystroke P50 / P99 ms (medians) | 5.6 / 12.1 | 5.6 / 11.3 |

Peak memory falls by 24% at 1,067 pages and 36% at 5,334 pages, and by 300–600 MiB at
10,000 pages. Timings are unchanged. These quieter runs also show the long-document
numbers recorded earlier today were slowed by other work on the machine: at 10,000 pages
whole-document pagination takes about 37 s, not 74 s.

Memory is still linear in pages: about 200 KiB per page of plain text (with the document), most of it glyphs
and caret stops. Bounding it needs pages whose lines can be dropped and measured again,
which this change does not do.

## Verification

- `Rendering.TextPictureSizesIncludeTheirGlyphs`: a text document's reported picture
  size covers at least each glyph's id, position and cluster. It fails with the previous
  accounting.
- `Layout.GlyphsAndCaretStopsStayCompact`: `Glyph` stays within 32 bytes and `CaretStop`
  within 8.
- The existing rendering tests check that edited pages are recorded again and unchanged
  pages are kept, through the digest
  (`Rendering.IncrementalEditsRerecordOnlyChangedPagesAndMatchAFreshRenderer`,
  `Rendering.RetainedPagesInvalidateWhenPdfTextOrClustersChange` and others). The picture
  budget test draws every page with a two-page budget and matches an unbounded renderer's
  pixels.
- All seven ctest suites pass offscreen in a new build directory, and the 114-document
  corpus opens with 0 warnings.

## Not covered

- Memory remains linear in pages; the layout result is not bounded.
- The document model (351 MiB for 300,000 short paragraphs) is unchanged.
- A digest collision would show a page's previous picture; with a 128-bit digest of
  non-adversarial page content this is not expected, and the page is recorded again on
  its next change.
