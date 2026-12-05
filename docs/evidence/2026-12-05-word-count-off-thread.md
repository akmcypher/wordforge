# Word count off the interface thread (0.6.24)

## Finding

At 10,000 pages, `PageView::setDocument` took 846–883 ms on the interface thread. Timing each
step showed where:

| Step | Time |
| --- | --- |
| `Editor::reset` (pruning unused images and `validateDocument`) | about 148 ms |
| Composing the first screen | about 93 ms |
| `contentChanged` handlers | about 608 ms, of which the status bar's word count took 618 ms in a separate run |
| Everything else | under 15 ms |

The status bar counts the document's words through `DocumentCounter`, which recounts only
paragraphs that changed since the last count. A newly opened document shares no paragraphs
with the previous count, so ICU word breaking ran over all 300,000 paragraphs before the
window could respond.

## Change

- **`DocumentCounter::uncounted`:** reports how many paragraphs the next count of a
  document would read.
- **Main window:** when a count would read more than 5,000 paragraphs (about 10 ms), the
  window copies the document and counts it on a worker thread. The copy shares the
  paragraphs, and an edit made meanwhile copies only what it changes. The worker owns the
  counter until it hands back. The status bar shows "Counting words…", or "N selected,
  counting words…" when there is a selection. On hand-back, the window counts the edits
  made since the copy on the interface thread and shows the total.
- **Word count dialog:** waits for a count in progress, so it never shows a partial count.
  Closing the window also waits for it.
- **Small changes:** typing and other edits still count on the interface thread, as before.

## Tests

- **`SharedParagraphs.DocumentCounterMatchesAFullCountAcrossEdits`:** also checks
  `uncounted`: every paragraph before the first count, none after it, and one after a
  single edit.
- **`DesktopTest::longDocumentsAreCountedOffTheInterfaceThread`:** in the real window:
  - A 20,000-paragraph document opens with "Counting words…" in the status bar.
  - An edit made while counting is included in the total when it arrives (60,001 words).
  - A selection made while counting is counted at once.
  - The word count dialog, opened straight after a 40,000-paragraph document, reports the
    exact 120,000.
- **Mutation check:** counting every document on the interface thread fails the desktop
  test at the first status check.

All seven CTest suites pass on Windows ARM64; the desktop suite passed three runs in a
row. The 114 corpus documents open without warnings.

## Measurements

Windows ARM64 Release, offscreen. `wordforge_desktop_benchmark --long N 100`, three
alternating runs each against main bb2aeaf. `open_ms` is the time spent in `setDocument`.

| Pages | Open before → after | Keystroke P50 before → after | Paginated in before → after | Peak memory before → after |
| --- | --- | --- | --- | --- |
| 1,067 | 99.7–102.2 → 37.2–39.5 ms | 1.91–2.02 → 1.91–2.00 ms | 2,875–2,958 → 2,700–2,828 ms | 201.1–201.7 → 197.9–202.6 MiB |
| 5,334 | 451.6–475.8 → 148.3–157.0 ms | 2.24–2.28 → 2.22–2.61 ms | 13,996–14,122 → 13,830–14,131 ms | 461.5–465.5 → 462.8–464.7 MiB |
| 10,000 | 846.1–882.5 → 263.2–296.8 ms | 2.78–2.92 → 2.88–4.15 ms | 26,619–26,863 → 26,063–26,209 ms | 746.5–749.8 → 746.0–747.8 MiB |

- **Opening:** takes about a third of the time it did.
- **Keystrokes, pagination time and peak memory:** unchanged within noise. The 4.15 ms
  keystroke P50 was the first run at 10,000 pages, while the background count was still
  running on another core. The other two runs were 2.88 and 2.90 ms.

## Still linear, and not done

- **Validation:** `validateDocument` (about 150 ms at 10,000 pages) still runs on the
  interface thread before a document replaces the active one. It has to finish before the
  swap, because a failed import must leave the active document as it was.
- **First-screen composition:** composing the first screen still prepares per-paragraph
  inputs for the whole document (about 95 ms at 10,000 pages).
- **Reading and parsing the file:** `MainWindow::openFile` reads and parses a file (DOCX,
  ODT, native) on the interface thread. The benchmark builds its document in memory, so
  this time is not part of the numbers above. Moving parsing and validation to a worker,
  with the active document kept until the result is ready, is the next step for opening.
- **Selections:** counting a large selection for the status bar still happens on the
  interface thread.
