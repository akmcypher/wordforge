# Edits that move every later line stop near the view (0.6.26)

## Finding

The new `wordforge_desktop_benchmark --reflow N` benchmark presses Enter at the start of
a paginated document of N short paragraphs.

- **Small documents:** at 534 pages the window waited 20–80 ms.
- **From about 800 pages:** it froze for seconds, 2.7 s at 1,067 pages and 25–67 s at
  10,001 pages.

**Cause:** a limited composition (`ComposeLimit`, used for every edit) stopped once the
pages in view were complete. The exception was when it could still converge with the
previous composition's later pages; then it continued until it did, so a complete layout
stayed complete after a local edit.

- **Edits that never converge:** a new paragraph shifts every later line by one line. In
  a document of paragraphs with equal line counts, pagination never falls back into step,
  so the whole rest of the document was composed on the interface thread.
- **Why it was fast below 800 pages:** every paragraph's measurement was still in the
  64 MiB measurement cache. Beyond that, every paragraph was shaped again.

## Change

`LayoutEngine::compose` with a limit (`core/layout/layout.cpp`) now stops an incremental
composition as well.

- **While it can still converge:** it continues up to
  `LayoutEngine::convergencePages` (20) pages past both its limit and the page where it
  resumed. A local edit usually converges within a page or two, so it still reuses the
  later pages and the layout stays complete.
- **An edit that does not converge by then:** it stops at the next valid checkpoint. The
  layout is left incomplete and the rest is composed on the background pagination thread,
  as for an opened document. Nothing after the stop is reused from the previous
  composition. This was already the rule for continuing an incomplete layout.
- **Unchanged:** documents with floating pictures are still composed in full. Results
  equal a full composition.

## Tests

**`ProgressiveLayout.EditsThatMoveEveryLaterLineStopNearTheView`** covers four cases:

- **Enter near the start** of 3,000 equal paragraphs stops within 2 + 20 + 1 pages, having
  composed fewer than half of the paragraphs. Its pages equal a full composition's, and
  continuing it reaches the full layout.
- **The same far into the document** stops within 22 pages of the edit.
- **A local edit there** still converges and leaves the layout complete.
- **Page breaks every 100 paragraphs:** an Enter on page 100 converges at the next break
  and leaves the layout complete. This shows the extra pages are counted from the edit.

**Mutation checks:**

- The old rule, never stopping while convergence is possible, fails the new test.
- Counting the extra pages from the first page fails it.
- Dropping the extra pages fails it and
  `EditsAndStopsWhileIncompleteStillReachTheFullLayout`.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen, `wordforge_desktop_benchmark --reflow N`. The before
build is main 6af116a with the same benchmark; runs alternated, three each.

| Document | Enter handled, before | After | Rest paginated in the background after | Longest pass meanwhile |
| --- | --- | --- | --- | --- |
| 534 pages (16,000 paragraphs) | 19.7–79.9 ms | 3.8–4.0 ms | 21.2–23.2 ms | 2.5–2.9 ms |
| 1,067 pages (32,000 paragraphs) | 2,668–2,760 ms | 64.6–71.0 ms | 2.71–2.74 s | 2.3–3.7 ms |
| 10,001 pages (300,000 paragraphs) | 25.0–66.8 s | 122–217 ms | 25.7–48.7 s | 26–62 ms |

**Before:** the window could not respond until the whole document was paginated again.

**After:** the pages around the caret are ready when Enter returns, and the window stays
responsive while the rest is paginated. Committed memory once pagination is complete is
unchanged: 137, 165 and 443–448 MiB. One before run at 10,001 pages read 983 MiB and took
67 s.

## Still not done

- **Background time:** paginating the rest still takes as long as before, because every
  later paragraph is shaped again once the measurement cache is exceeded. Until it
  finishes, the page count and later pages are those of an incomplete layout.
- **The 30-page window:** the interface thread still composes up to about 30 pages around
  the edit, which takes 120–220 ms at 10,001 pages.
