# A smaller measurement cache (0.6.26)

## Finding

`LayoutEngine` keeps each paragraph's measured lines for reuse by later compositions, up
to `defaultMeasurementBudget` bytes. The budget was 64 MiB.

- **Per paragraph:** short test paragraphs keep about 9.5 KB each, so the cache is full from
  about 7,000 paragraphs on, and every long document held about 64 MiB for it.
- **What it buys:** kept measurements only spare shaping a paragraph again when a later
  composition reaches it. Pagination of a document larger than the cache visits
  paragraphs in order and evicts the least recently used, so it gets no hits on a second
  pass either way. Edits recompose the paragraphs around the view, which fit in a much
  smaller cache.
- **Why now:** 0.6.26's [edits stop near the view](2026-12-11-edits-stop-near-the-view.md)
  removed the last case that recomposed the whole document on the interface thread, where
  re-measuring would have been seen as a pause.

## Change

`LayoutEngine::defaultMeasurementBudget` (`core/layout/layout.hpp`) is 16 MiB instead of
64 MiB. The editor's engine, PDF export and previews use the default. Nothing else
changes: the cache is still trimmed between paragraphs, and dropping a measurement only
costs measuring again.

## Tests

**`LayoutResources.DefaultMeasurementBudgetIsSmallAndBindsOnLongDocuments`** requires the
default to be at most 16 MiB. A 2,500-paragraph document whose measurements take about
23 MiB keeps no more than the budget and lays out the same as with an unlimited cache.
The existing `MeasurementCacheStaysWithinItsBudgetAndLayoutIsUnchanged` still covers edits
that recompose from dropped measurements.

**Mutation:** a 64 MiB default fails both assertions (the 23 MiB document no longer
exceeds the budget).

## Results

Windows on ARM, Release, offscreen, before = main `da9d3ca`, three alternating runs each.

| Benchmark | Measure | 64 MiB | 16 MiB |
| --- | --- | --- | --- |
| `--pdf 300000` (10,000 pages) | committed after pagination | 437.9–438.0 MiB | 387.0–387.9 MiB |
| | peak during export | 493.3–496.2 MiB | 434.9–435.4 MiB |
| | export time | 32.1–33.1 s | 31.3–33.0 s |
| `--reflow 300000` (10,001 pages) | committed | 444.6–446.7 MiB | 394.8–396.3 MiB |
| | Enter handled | 199–393 ms | 224–308 ms |
| | rest paginated | 58.5–79.4 s | 70.5–77.8 s |
| | longest pass | 54–74 ms | 55–97 ms |
| `--long 32000 100` (1,067 pages) | peak | 175.9–177.0 MiB | 124.8–127.0 MiB |
| | paginated | 7.66–7.93 s | 7.58–7.87 s |
| | p99 keystroke | 20.6–50.9 ms | 20.5–47.3 ms |
| `--long 300000 100` (10,000 pages) | peak | 1,408–1,422 MiB | 1,362–1,372 MiB |
| | paginated | 51.6–56.8 s | 47.3–58.0 s |
| | p99 keystroke | 21.0–34.2 ms | 18.3–47.7 ms |

- **Memory:** about 50 MiB less on every long document, from about 1,000 pages on.
- **Time:** the ranges overlap. Keystroke latency and the longest pass vary as much
  between runs of the same build as between builds on this machine.
- **Outlier:** one 64 MiB `--pdf` run read 1,380 MiB committed and took 46.5 s, like the
  unexplained 983 MiB `--reflow` reading in the previous increment; it is not included
  in the ranges above.

All 7 suites pass offscreen; the corpus is clean=114 other=0.

## Not covered

Memory is still linear in pages (about 39 KiB per page of short paragraphs at 10,000
pages): the paragraphs and runs, the engine's inputs and each line's geometry.
