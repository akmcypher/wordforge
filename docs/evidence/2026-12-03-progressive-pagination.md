# Visible-page-first pagination (2026-12-03)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is PR #88
head 1676efe; after is the change that introduced this record.

## What changed

- `ComposeLimit` bounds a composition: it stops at the first valid paragraph checkpoint
  (never inside a table row group) after `pages` pages are complete and paragraph
  `through` is composed, when the optional `stop` predicate agrees. The result has
  `complete == false` and `completePages`. Passing it back continues from the stop with
  the existing incremental machinery, and the complete result equals a fresh full
  composition. A composition that can still converge with the previous layout's later
  pages does not stop, so a local edit keeps a complete layout complete. Documents with
  floating pictures are always composed in full.
- Header and footer lines have a key per page (geometry, first or even page, page
  number for `{PAGE}`, page count for `{NUMPAGES}`). A page keeps its band lines and,
  when its body is reused, its stamp unless its own key changed. Before, any change to
  the page count redrew every page's bands. Incomplete compositions leave out band
  text that shows the page count.
- When neither the paragraphs nor the parts they refer to changed since the last
  composition, pagination reuses its keys and skips the table and floating-picture scans.
- `PageView::setDocument` composes the first screen plus two pages. Edits compose as far
  as the view and the selection need. A zero-interval timer then continues in slices of
  about 12 ms on the UI thread, so input and painting run between slices. The
  continuation is cooperative and single-threaded, not a worker thread. Each slice
  continues the current document and revision. Edits made between slices go through
  the incremental path, which discards work after the edit, so no stale work is kept.
  Moving the selection past the composed pages (Ctrl+End) composes through it first.

## Measurements

`wordforge_desktop_benchmark --long 38000 100` (38,000 paragraphs, 1,267 pages), two runs
each:

| Measure | Before | After |
|---|---|---|
| `setDocument` until the first pages show, ms | 3,399–3,525 (whole document) | 106.5–108.9 (3 pages) |
| Until every page is composed, ms | same as above | 4,179–4,188 |
| Keystroke P50 / P95 ms (100 keystrokes at the end) | 6.43–6.90 / 12.09–13.18 | 5.81–5.89 / 11.07–11.21 |
| Peak MiB | not recorded | 689–690 |

Completing pagination in slices takes about 23% longer than one pass, because each slice
repeats O(paragraphs) setup (retained-input splicing, spacing and label passes, renderer
sync over the pages so far). Before the key reuse and the floating-picture cache, the
same run took 5,617–5,681 ms. That work is now about 2–3 ms per slice at this size.

`wordforge_benchmark 1000` is unchanged within run-to-run noise. Incremental edit layout
was 4.03–5.09 ms after and 4.16–4.50 ms before.

## Verification

- `ProgressiveLayout.LimitedCompositionsContinueToTheFullLayout`: 1,200 paragraphs with
  footnotes, a 30-row table with a repeated header row, a section break and a
  `{PAGE} of {NUMPAGES}` footer. Composed 3 pages first, then 7 more pages per slice.
  After every slice, the complete pages equal the full layout's (lines, cells, notes,
  page styles), and earlier pages keep their stamps. The final result equals a fresh
  composition in every observable part.
- `ProgressiveLayout.EditsAndStopsWhileIncompleteStillReachTheFullLayout`: a stop
  predicate ends the first composition after 40 checkpoints. Then come edits before the
  stop, after it and across it, an unlimited continuation equal to a fresh composition,
  and a limited edit of a complete layout that stays complete.
- Desktop `longDocumentsShowTheirFirstPagesAndPaginateTheRestBetweenEvents`: 6,000
  paragraphs are incomplete after `setDocument`. Typing on page 1 works, Ctrl+End
  composes through the last paragraph, and event processing completes a layout equal to
  a fresh composition.
- All 94 layout tests and all six CTest suites passed. All 114 corpus DOCX files
  round-tripped with no warnings.
