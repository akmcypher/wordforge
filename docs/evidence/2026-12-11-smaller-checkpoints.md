# Smaller layout checkpoints (0.6.25)

## Finding

After [smaller paragraphs](2026-12-10-smaller-paragraphs.md), the layout engine's
per-paragraph checkpoint was 128 bytes. A checkpoint is the pagination state where a
paragraph starts, which incremental layout resumes from and converges on. It held a full
`State` with `size_t` counts and an inline vector of the footnotes waiting for the page,
which nearly every paragraph has none of.

## Change

- **`LayoutEngine::SavedState`** (`core/layout/layout.hpp`) is the state as a checkpoint
  keeps it:
  - the four positions as doubles;
  - the page, column, note and endnote counts as 32 bits;
  - the waiting footnotes in a `HeapOptional`, which takes one pointer when there are none.
- **Conversion:** it converts from and to `State`. Convergence compares the running state
  with it directly, without copying.
- **Output counts:** lines, cells, notes and separators are 32 bits as well. A document's
  pages, lines and notes stay far below 2^32.
- **Size:** a checkpoint is 80 bytes on 64-bit builds. A `static_assert` keeps it there.

Layout results are unchanged.

## Tests

- **Mutation check:** dropping the waiting footnotes from a checkpoint fails
  `IncrementalLayout.RandomEditsMatchFullLayout` and
  `IncrementalLayout.PlainEditsBesideStructuresMatchFullLayout`.
- **Size:** the `static_assert` fails the build if the checkpoint grows past 80 bytes.

All seven CTest suites pass on Windows ARM64, and the 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --pdf N`, alternating with main
b99611d, three runs each.

| Document | Committed before | Committed after | Peak during export before | Peak after |
| --- | --- | --- | --- | --- |
| 5,334 pages (160,000 paragraphs) | 302.6–304.0 MiB | 295.2–297.0 MiB | 325.1–339.0 MiB | 317.4–331.7 MiB |
| 10,000 pages (300,000 paragraphs) | 452.3–452.4 MiB | 438.4–438.8 MiB | 511.0–511.2 MiB | 496.6–497.2 MiB |

- **Saving:** about 13.8 MiB at 10,000 pages, the expected 48 bytes per paragraph.
- **Export time:** unchanged (16.2–20.4 s and 29.9–30.7 s).

## Still linear

Across 0.6.25, committed memory at 10,000 pages fell from 615 to 439 MiB, about 44 KiB per
page of short paragraphs. The paragraphs and runs, the engine's inputs and each line's
geometry (184 bytes) remain linear in the document.
