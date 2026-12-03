# Long documents from 1,000 to 10,000 pages (2026-12-04)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is PR #88
head 70e476d; after is the change that introduced this record.

## What changed

- **Caret lookup.** `Layout::caret` scanned every line of the layout to find the caret's
  line, and the view asks for the caret several times per keystroke (scrolling it into
  view, the selection and content signals, the input method). At 5,334 pages that is
  about 900,000 lines per lookup and about 5 ms per keystroke. Body lines run in paragraph
  order, so a body paragraph's lines are now found by binary search. A paragraph in a
  table (whose repeated header rows break the order), or a search that lands anywhere
  unexpected, still takes the full scan, so the result is the same.
- **Typing into one paragraph.** Each composition rebuilt every paragraph's section,
  contextual spacing, list label and pagination key, and validated every table. When the
  edited paragraphs and the ones they replaced are all body paragraphs outside lists,
  tables and section ends, and the page, tables, notes and lists are unchanged, these are
  now spliced: the vectors from the previous composition are kept (filled in place when
  the edit does not change the paragraph count) and only the edited paragraphs and their
  neighbours (contextual spacing) are computed again; table validation is skipped. Any
  other edit takes the full path, as before.
- **Between slices of a long document.** When nothing changed since the previous slice,
  the derived vectors are kept instead of being recomputed, the keys and ids are moved
  instead of copied, and the measurement-cache cleanup is skipped. The cleanup after an
  edit hashes only the paragraphs that differ at either end of the changed range.
- Whether the document holds a floating picture is counted as paragraphs change instead
  of scanning every run of every paragraph.

## Measurements

`wordforge_desktop_benchmark --long <paragraphs> 100`: open the document, paginate every
page between events, then type 100 characters at the end with Ctrl+End, rendering the
viewport after each. Five runs per build, alternating before and after: two in one series
and three in a second. Ranges are over the five runs, median in brackets. Peak is the
process's peak working set.

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Keystroke P50 ms | 5.4–16.1 (8.1) | 1.8–4.1 (2.0) |
| | Keystroke P95 / P99 ms (medians) | 15.0 / 16.0 | 7.4 / 7.7 |
| | First pages shown, ms | 93–269 (166) | 92–179 (143) |
| | Every page composed, s | 3.2–10.6 (6.6) | 3.2–6.6 (4.8) |
| | Peak MiB | 418–419 | 418–420 |
| 160,000 (5,334) | Keystroke P50 ms | 23.9–35.2 (31.9) | 3.3–12.1 (6.0) |
| | Keystroke P95 / P99 ms (medians) | 43.0 / 49.9 | 15.4 / 16.4 |
| | First pages shown, ms | 418–819 (553) | 417–855 (723) |
| | Every page composed, s | 16.7–33.8 (33.0) | 18.5–39.5 (31.1) |
| | Peak MiB | 1,576–1,702 | 1,431–1,761 |
| 300,000 (10,000) | Keystroke P50 ms | 54.4–60.7 (58.9) | 5.6–8.8 (7.6) |
| | Keystroke P95 / P99 ms (medians) | 72.8 / 144.5 | 15.8 / 19.2 |
| | First pages shown, ms | 826–1,555 (1,404) | 1,335–5,169 (1,451) |
| | Every page composed, s | 45.9–75.8 (72.6) | 66.1–82.1 (74.2) |
| | Peak MiB | 2,799–2,912 | 2,255–2,960 |

Typing latency now grows slowly with length: the P50 is 2.0, 6.0 and 7.6 ms at 1,067,
5,334 and 10,000 pages, against 8.1, 31.9 and 58.9 ms before, and the P99 stays under
30 ms in every run (before: up to 317 ms). With per-phase timing (temporary, not
committed) at 5,334 pages, a keystroke's composition took 0.4–0.5 ms instead of about
15 ms, renderer synchronization about 0.4 ms, and the view's caret, selection and
input-method updates 0.5 ms instead of 5.7 ms.

Pagination of the whole document, the time to show the first pages and peak memory are
unchanged within noise. This machine's timings varied by up to a factor of two between
runs of the same build (other workloads were running), so the composition times above are
not a precise comparison; the slice changes save repeated per-slice work but the
measurement of each paragraph dominates. The time to show the first pages grows with the
document (about 1.4 s at 10,000 pages) because building the paragraph list and its
per-paragraph inputs is still linear. Peak memory grows linearly, to about 2.8 GiB at
10,000 pages: the layout result itself (lines, glyph runs and clusters) is not bounded.

## Verification

- `IncrementalLayout.PlainEditsBesideStructuresMatchFullLayout`: typing and deleting in
  the paragraphs just before, at and after a table with a header row, a numbered list, a
  section break, a contextual-spacing run and a footnote, then splitting and joining
  paragraphs there, with undo and redo. Every incremental composition equals a fresh full
  composition.
- `IncrementalLayout.PlainEditsInADocumentWithAFloatingPictureMatchFullLayout`: typing
  around a square-wrapped floating picture and after it becomes inline again.
- `LayoutCaret.MatchesAScanOfEveryLine`: every caret position (over 800) in a document
  with body paragraphs, a table whose header row repeats on later pages and a row split
  across pages gives the same page and line as a scan of every line.
- The existing incremental and progressive layout tests pass unchanged. Narrowing the
  spliced contextual-spacing range to the edited paragraphs alone makes
  `IncrementalLayout.ContextualAndCharacterSpacingMatchFullLayout` fail, so the splice is
  exercised.
- All seven ctest suites pass offscreen in a new build directory, and the 114-document
  corpus opens with 0 warnings.

## Not covered

- Pagination still runs on the UI thread in slices; a worker thread is not implemented.
- Opening a document is linear in its paragraphs, and peak memory is linear in its pages.
- Only one kind of long document was measured (identical plain paragraphs). Tables,
  pictures and notes at this scale, and Ubuntu, are not measured here.
