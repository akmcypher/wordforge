# Background pagination (0.6.24)

## Change

Until 0.6.23 the desktop view paginated the rest of a long document in 12 ms slices on
the interface thread, between events. Each slice delayed any input that arrived during
it. The rest is now composed on a background thread (`apps/desktop/page_view.cpp`):

- The thread continues from copies of the document and the shown layout, made when it
  starts. Both share their unchanged parts with the originals: paragraphs through the
  copy-on-write paragraph list, and lines through the layout's copy-on-write chunks.
- It composes in slices of about 100 ms and hands each slice back through the event
  queue. A slice is shown only if its run is still current and the document revision
  is unchanged. Slices from a stopped run are ignored.
- While it runs, the thread alone uses the shaper and the layout engine. The interface
  thread reaches them only through `PageView::shaper()` and `PageView::engine()`. These
  stop the thread at the next paragraph boundary and continue from its latest result,
  which is for the same document as the shown layout. Edits, Ctrl+End, the table of
  contents, printing and PDF export therefore compose incrementally as before.
- A chunk of layout lines (`ChunkedVector`) or of paragraphs (`ParagraphList`) is
  changed in place only by a copy that holds it alone. An acquire fence now follows
  each such check, so the other thread's last reads come before the change.
- An exception on the thread is reported like a failed slice: the engine is cleared,
  the view recomposed and the error shown.

## Test

`DesktopTest::longDocumentsArePaginatedOnABackgroundThreadWhileEditing` opens a
document of 6,000 paragraphs. The test then blocks the interface thread, handling no
events, until two background slices are counted, and checks that the shown layout then
advances. It types five times during pagination, and checks that the complete layout
equals a full composition in page count, line count and sampled line positions.

The test needs the new slice counter, so it was not run against the old code. On the old
code pagination cannot advance while the interface thread handles no events. The test
passed 20 of 20 repeated runs, together with the existing long-document test.

## Measurements

Windows ARM64 Release, offscreen. `wordforge_desktop_benchmark --long N 100`, three
alternating runs each. The baseline is main at a68bedf (0.6.23) with only the benchmark
change. The benchmark now times every pass of the event loop while the document is
paginated. The longest pass is how long input could have waited.

| Pages | Build | P99 pass while paginating | Longest pass | Paginated in | Keystroke P50 | Peak memory |
| --- | --- | --- | --- | --- | --- | --- |
| 1,067 | 0.6.23 | 14.0–14.7 ms | 49.6–69.4 ms | 2,984–3,102 ms | 1.72–2.01 ms | 284–285 MiB |
| 1,067 | background | 0.00–0.01 ms | 40.8–45.9 ms | 2,844–2,967 ms | 1.75–1.90 ms | 295–297 MiB |
| 5,334 | 0.6.23 | 14.5–14.7 ms | 49.6–54.6 ms | 15,085–15,248 ms | 2.02–2.27 ms | 892–893 MiB |
| 5,334 | background | 0.00–0.01 ms | 36.7–40.4 ms | 14,110–14,219 ms | 2.05–2.15 ms | 938–942 MiB |

- **Input wait:** the 99th percentile of input wait during pagination falls from about one
  slice (14 ms) to nothing.
- **Longest pass:** the longest pass, 37–46 ms, now comes from work that is not
  pagination. Showing the window and a slice's renderer update are candidates; it is not
  yet attributed.
- **Pagination time:** whole-document pagination is 4–7% faster.
- **Memory:** peak memory is 10–12 MiB higher at 1,067 pages and 45–49 MiB higher at 5,334.
  Pages the thread recomposes while the interface still shows the previous slice exist
  twice until the slice is taken.
- **Keystrokes:** keystrokes after pagination are unchanged.

## Not done

- Opening (building the paragraph list and per-paragraph inputs, and the first screen)
  is still on the interface thread and linear in the document.
- Not measured on Ubuntu or with tables, pictures and notes at this scale.
