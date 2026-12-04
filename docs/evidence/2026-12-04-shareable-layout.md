# Shareable layout (2026-12-04)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is main
1ea7b78; after is the change that introduced this record. Other programs kept the machine
79–100% busy throughout, so only alternating runs are compared and the noisiest rounds
are marked.

## What changed

- **Layouts are kept in shared chunks.** A layout's lines, cells, notes, header and
  footer lines (now kept apart from the notes as `Layout::notes` and `Layout::bands`) and
  page settings are held in `ChunkedVector`, a copy-on-write vector of fixed-size
  chunks. Copying a layout copies a pointer per chunk; a copy that changes copies only
  the chunks it changes. Reading never copies.
- **A composition can continue from a copy.** `LayoutEngine::compose(document,
  Layout(shown), ...)` leaves `shown` unchanged and shares every chunk the composition
  does not change. This is what a worker thread needs: it can paginate from a copy while
  the view keeps drawing the layout it has. The worker itself is not part of this change.
- **Unchanged output after an edit is taken over in whole chunks.** Where nothing after
  the change moves (no paragraph inserted or removed, the same number of lines, cells
  and notes, the same pages), the old lines, cells, notes and page settings after the
  change are appended chunk by chunk instead of line by line. Header and footer lines of
  unchanged leading pages stay in place instead of being merged into a new vector on every
  composition.
- **Painting spelling marks and selections reads only the pages on screen.** Both walked
  every line of the document on each repaint; `Layout::linesOnPages` finds the lines by
  binary search.

## Measurements

A probe (temporary, not committed) built 32,000 or 160,000 one-line paragraphs with a
page-number footer, composed them, then timed copying the layout (median of 5) and typing
one character at the start of the middle paragraph (median of 21 compositions). Two
alternating runs each.

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Copy a layout | 23–25 ms, holding 85–103 MiB | 0.007 ms, 0 MiB |
| | Edit, previous layout handed over | 0.90–1.25 ms | 0.17–0.19 ms |
| | Edit, composed from a copy | (a copy costs 23–25 ms first) | 0.64–0.68 ms |
| 160,000 (5,334) | Copy a layout | 260–729 ms, holding 523–529 MiB | 0.07 ms, 0 MiB |
| | Edit, previous layout handed over | 15.3–27.3 ms | 1.1–1.8 ms |
| | Edit, composed from a copy | (a copy costs 260–729 ms first) | 2.6–2.7 ms |

`wordforge_desktop_benchmark --long <paragraphs> 100`, three alternating rounds:

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Keystroke P50 / P99, ms | 3.13–3.48 / 13.8–16.2 | 2.97–3.35 / 12.3–13.5 |
| | Every page composed, s | 5.35–5.72 | 5.34–5.40 |
| | Peak MiB | 283.8–284.0 | 283.7–283.9 |
| 160,000 (5,334), first round | Keystroke P50 / P99, ms | 5.26 / 17.4 | 3.94 / 14.4 |
| | Every page composed, s | 27.3 | 28.1 |
| | Peak MiB | 890.2 | 892.0 |

The later 5,334-page rounds ran with the machine at 100% and varied by up to 3× between
runs of the same build; they show no consistent difference and are left out. Pagination
time and peak memory are unchanged within that noise; edits that leave later lines in
place are several times cheaper, and a layout can now be copied for another thread at
no measurable cost.

## Verification

- `ChunkedVector.CopiesShareChunksUntilOneChanges`: copies share chunks until one
  changes; shrinking, splitting and appending keep the other copy intact; a vector that
  holds its chunks alone moves elements instead of copying them; lined-up appends share
  chunks.
- `SharedLayout.CompositionsFromACopyLeaveTheShownLayoutUnchanged`: paginating slice by
  slice and editing early, in the middle and late, each from a copy of the shown layout;
  the shown layout stays equal to a deep copy taken before (lines, cells, notes, bands,
  page settings and stamps), each result equals a fresh full composition, and slices and
  edits share the unchanged chunks. It fails when unchanged output after an edit is
  copied line by line.
- `SharedLayout.LinesOnPagesMatchAScanOfEveryLine`.
- The existing incremental, progressive and rendering tests pass unchanged apart from
  using `Layout::furniture()` (notes and bands merged) and `edit()` where tests change a
  layout in place.
- All seven ctest suites pass offscreen in a new build directory, and the 114-document
  corpus opens with 0 warnings.

## Not covered

- No worker thread yet: pagination still runs on the UI thread between events.
- An edit that moves later lines (a new line, an inserted or removed paragraph, a page
  added) still copies every later line when composed from a copy, because line, page and
  paragraph indices are absolute. Handed over (as the view does today) it moves them, as
  before.
- Only Windows ARM64 was measured.
