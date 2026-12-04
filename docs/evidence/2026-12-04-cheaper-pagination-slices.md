# Cheaper pagination slices (2026-12-04)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, offscreen Qt. Before is main
77e54e5; after is the change that introduced this record.

## Where the time went

With per-slice timing (temporary, not committed), paginating 160,000 paragraphs (5,334
pages) in the desktop view took 18.4 s: composition 15.4 s over 1,170 slices of about
12 ms, renderer synchronization 0.8 s, other per-slice work 0.1 s, and 1.6 s in the event
loop between slices. Composing the same document in one pass took 15.2 s, and in 12 ms
slices without the view 15.5 s, so the slices themselves no longer cost composition time;
the view's work around them did.

## What changed

- **No repaint for pages out of view.** A slice adds pages after the complete ones, but
  each slice marked the whole view for repainting, so the visible pages were drawn again
  about 80 times a second. The view now compares what it shows (the first page in view,
  the widest page's width and each page's stamp) before and after the slice and repaints
  only when it differs.
- **Renderer synchronization keeps leading pages in place.** It moved every page entry
  and rebuilt a stamp map of all pages on each slice. Leading pages whose stamps are
  unchanged now stay where they are; only the rest are matched as before.
- **New pages are recorded when drawn.** `PageRenderer::synchronize(layout, false)`
  leaves new and changed pages to be recorded when first drawn; pagination slices use
  it. A page's content key is made only when it is recorded or when an old picture
  could be reused, and drawing a page records its key so that a later recomposition that
  leaves it unchanged reuses the picture. Edits still synchronize eagerly.

With the same timing, renderer synchronization fell from 805 to 10 ms in total and the
time between slices from 1.6 to about 0.7 s.

## Measurements

`wordforge_desktop_benchmark --long <paragraphs> 100`, alternating before and after.

| Paragraphs (pages) | Measure | Before | After |
|---|---|---|---|
| 32,000 (1,067) | Every page composed, s | 3.32–3.39 | 3.10–3.14 |
| | Peak MiB | 317.7–318.9 | 283.6–284.0 |
| 160,000 (5,334) | Every page composed, s (quiet) | 17.7 | 15.7 |
| | Every page composed, s (three runs, machine about 30% busy) | 23.39–23.60 | 20.18–20.43 |
| | Peak MiB | 1,011.7–1,013.4 | 888.7–889.7 |
| 300,000 (10,000) | Every page composed, s (noisy) | 46.9–59.6 | 42.0–51.7 |
| | Peak MiB | 1,676–1,771 | 1,608–1,701 |

Whole-document pagination is 6% faster at 1,067 pages and 11–13% faster at 5,334 pages,
and peak memory falls by 11–12% because pictures are kept only for pages that were
shown. The 10,000-page runs overlapped other work on the machine and only show the same
direction. Keystroke latency and the time to show the first pages are unchanged
(keystroke P50 1.9, 4.2 and 6.0 ms).

What remains is composition itself, mostly measuring each paragraph; it runs on the UI
thread between events. A worker thread needs a layout the view and the worker can share
without copying, which is not done.

## Verification

- `Rendering.DeferredRecordingDrawsTheSamePagesAndReusesDrawnOnes`: slices synchronized
  without recording keep the drawn page's picture and record nothing; every page then
  draws pixel-identically to an eagerly recorded renderer; after a fresh engine gives
  every page a new stamp, the drawn pictures are reused by content. It fails when drawing
  does not record the page's content key.
- The existing rendering tests (edits re-record only changed pages, the picture budget,
  stamps moved by edits) pass unchanged, as do the desktop tests of progressive
  pagination.
- All seven ctest suites pass offscreen in a new build directory, and the 114-document
  corpus opens with 0 warnings.

## Not covered

- Whether a slice repaints is not tested through the desktop view directly; it is a
  comparison of the pages in view before and after.
- Pagination still runs on the UI thread.
