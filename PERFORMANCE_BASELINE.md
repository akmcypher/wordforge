# Performance evidence register

## Smaller measurement cache (2026-12-12, 0.6.26)

The layout measurement cache keeps 16 MiB instead of 64 MiB. Committed memory after
paginating 10,000 pages fell from 438 to 387 MiB and the export peak from 493–496 to
435 MiB; at 1,067 pages the peak fell from 176–177 to 125–127 MiB. Export, pagination and
keystroke times overlap (`wordforge_desktop_benchmark --pdf / --reflow / --long N`). See
`docs/evidence/2026-12-12-smaller-measurement-cache.md`.

## Edits stop near the view (2026-12-11, 0.6.26)

Enter at the start of a paginated document (`wordforge_desktop_benchmark --reflow N`)
blocked the interface thread for 2.7 s at 1,067 pages and 25–67 s at 10,001 pages; it now
takes 65–71 ms and 122–217 ms, and the rest is paginated in the background (longest pass
62 ms). See `docs/evidence/2026-12-11-edits-stop-near-the-view.md`.

## Native documents past 64 MiB (2026-12-11, 0.6.26)

Native packages may expand to 256 MiB of XML. For 450,000 short paragraphs (15,000 pages,
1.29 MiB stored), which were refused before: the recovery snapshot is written in 4.6–5.9 s
on its worker, saving takes 4.5–4.6 s on the worker and opening shows the document after
2.99–3.02 s; the longest interface pass is 61 ms (`wordforge_desktop_benchmark --recovery
/ --save / --open 450000`). See `docs/evidence/2026-12-11-native-past-64-mib.md`.

## Smaller layout checkpoints (2026-12-11, 0.6.25)

The engine's per-paragraph checkpoint keeps 32-bit counts and its waiting footnotes on the
heap: 80 instead of 128 bytes. Committed memory after paginating fell from 452 to 439 MiB
at 10,000 pages and from 303–304 to 295–297 MiB at 5,334; export time is unchanged
(`wordforge_desktop_benchmark --pdf N`). See `docs/evidence/2026-12-11-smaller-checkpoints.md`.

## Plain-text export on a worker (2026-12-11, 0.6.25)

Export as plain text encodes and writes on the save worker. For 300,000 paragraphs (13.7
MiB) the interface thread was blocked 195–210 ms; its longest pass is now 1.3–2.3 ms
(`wordforge_desktop_benchmark --save 300000 txt`). See
`docs/evidence/2026-12-11-text-export-off-thread.md`.

## Smaller paragraphs and runs (2026-12-10, 0.6.25)

Section breaks and floating picture placements are kept on the heap (`HeapOptional`): a
paragraph is 216 instead of 728 bytes and a run 216 instead of 288. Committed memory
after paginating fell from 390–391 to 304 MiB at 5,334 pages and from 614–615 to 452–453
MiB at 10,000; export time is unchanged (`wordforge_desktop_benchmark --pdf N`). See
`docs/evidence/2026-12-10-smaller-paragraphs.md`.

## Saving on a worker (2026-12-10, 0.6.25)

Save and Save As serialize and write on a worker thread, and clearing the recovery
snapshot no longer waits for one being written. The longest event-loop pass fell from
2,870–5,355 to 44–62 ms at 300,000 native paragraphs, from 646–686 to 9.7–27.3 ms at
80,000, and from 627–805 to 2.1–2.3 ms at 80,000 DOCX paragraphs; time to save is about
the same (`wordforge_desktop_benchmark --save N format`). See
`docs/evidence/2026-12-10-background-save.md`.

## Drafts recovered on a worker (2026-12-10, 0.6.25)

Restoring an abandoned draft reads, validates and prepares it on the opening worker and
keeps its file as the window's snapshot. At 80,000 paragraphs the longest event-loop pass
fell from 1,160–1,176 to 20.6–21.7 ms and the draft is shown in 506–527 instead of
1,160–1,176 ms; at 40,000, 581–632 to 17.5–19.9 ms
(`wordforge_desktop_benchmark --recover-draft N`). See
`docs/evidence/2026-12-10-draft-recovery.md`.

## Command-line files opened after the window is shown (2026-12-10, 0.6.25)

A file named on the command line opens in the background once the window is shown. At
80,000 native paragraphs (15.17 MiB) start-up used to wait 479–543 ms; the longest
event-loop pass is now 14.6–18.2 ms, and the document appears as soon as before
(`wordforge_desktop_benchmark --open 80000 wfg`). See
`docs/evidence/2026-12-10-command-line-opening.md`.

## First screen prepared on the opening worker (2026-12-07, 0.6.24)

Opening a file in the background prepares the first screen's layout inputs and stamps
paragraph revisions on the worker. The longest event-loop pass fell from 154–158 to
68–81 ms at 300,000 native paragraphs, from 55–62 to 23–27 ms at 80,000, and from 56–63
to 19–36 ms at 80,000 DOCX paragraphs; total opening time is unchanged
(`wordforge_desktop_benchmark --open N format`). See
`docs/evidence/2026-12-07-first-screen.md`.

## Spelling and picture cache bounds (2026-12-06, 0.6.24)

Spelling results are kept to 4 MiB. The renderer no longer copies pictures' PNG bytes:
with 40 distinct pictures (48 MiB of PNG), its committed memory fell from 82–87 to 32 MiB,
which is Skia's decoded-pixel cache at its limit. See
`docs/evidence/2026-12-06-cache-bounds.md`.

## Compact line records (2026-12-06, 0.6.24)

A line record is 184 instead of 280 bytes. Committed memory after pagination fell from
408 to 391 MiB at 5,334 pages and from 647–654 to 623 MiB at 10,000; export and pagination
time are unchanged (`wordforge_desktop_benchmark --pdf N`). See
`docs/evidence/2026-12-06-compact-lines.md`.

## Printing and PDF export without every page's glyphs (2026-12-06, 0.6.24)

Export and print restore one page at a time from the shown layout instead of composing
the document again with every glyph. Committed memory during export peaked at 205–209
instead of 329–330 MiB at 1,067 pages and 429–443 instead of 1,063 MiB at 5,334; at 10,000
pages 675–686 instead of 1,290–1,765 MiB stays committed afterwards. Export time is
unchanged (`wordforge_desktop_benchmark --pdf N`). See
`docs/evidence/2026-12-06-released-print-and-export.md`.

## Recovery snapshots off the interface thread (2026-12-05, 0.6.24)

The periodic recovery snapshot is serialized and written on a worker thread. The timer's
handler fell from 397–517 to 0.08–0.13 ms at 1,067 pages and from 724–1,228 to 0.07 ms at
10,000 (`wordforge_desktop_benchmark --recovery N`). This was the long, intermittent pass
seen while paginating 10,000 pages. See `docs/evidence/2026-12-05-recovery-off-thread.md`.

## Files open on a worker thread (2026-12-05, 0.6.24)

Opening from the File menu reads, parses and validates on a worker thread. The longest
event-loop pass while opening fell from 224–241 to 12.6–14.2 ms for an 8,000-paragraph
DOCX, from 659–823 to 17.5–19.8 ms for 24,000 paragraphs, and from 478–512 to 35.4–36.3
ms for an 80,000-paragraph native file. The time until the document is shown is
unchanged. See `docs/evidence/2026-12-05-background-opening.md`.

## Word count off the interface thread (2026-12-05, 0.6.24)

The status bar's first word count of a newly opened document runs on a worker thread.
Time in `setDocument` fell from 99.7–102.2 to 37.2–39.5 ms at 1,067 pages, from
451.6–475.8 to 148.3–157.0 ms at 5,334, and from 846.1–882.5 to 263.2–296.8 ms at 10,000.
Keystrokes, pagination time and memory are unchanged. See
`docs/evidence/2026-12-05-word-count-off-thread.md`.

## Bounded layout result (2026-12-04, 0.6.24)

Lines away from the view are composed without glyphs and caret stops, and measured again
when drawn. Peak memory fell from 298 to 200 MiB at 1,067 pages, from 944 to 464 MiB at
5,334 and from 1,920–1,942 to 1,131–1,143 MiB at 10,000. Keystrokes and pagination time
are unchanged. Memory is still linear, at about 110 KiB per page. See
`docs/evidence/2026-12-04-bounded-layout.md`.

## Background pagination (2026-12-04, 0.6.24)

The rest of a long document is paginated on a background thread. While the document was
paginated, the 99th-percentile event-loop pass fell from 14.0–14.7 ms to 0.01 ms at
1,067 and 5,334 pages, and the longest pass from 50–69 to 37–46 ms. Whole-document
pagination is 4–7% faster, and peak memory is 10–12 MiB (1,067 pages) and 45–49 MiB
(5,334 pages) higher. See `docs/evidence/2026-12-04-background-pagination.md`.

## Shareable layout (2026-12-04)

Copy-on-write chunks for layout lines, cells, notes, bands and page settings. Copying a
layout 23–25 ms → 0.007 ms at 1,067 pages and 260–729 ms → 0.07 ms at 5,334 (it held
85–529 MiB; now 0). Typing in the middle with the layout handed over 0.90–1.25 → 0.17–0.19
ms and 15.3–27.3 → 1.1–1.8 ms; from a copy 0.64–0.68 and 2.6–2.7 ms. Desktop benchmark:
keystroke P50 3.13–3.48 → 2.97–3.35 ms at 1,067 pages, pagination and peak memory unchanged
(machine 79–100% busy). Evidence: `docs/evidence/2026-12-04-shareable-layout.md`.

## Cheaper pagination slices (2026-12-04)

`wordforge_desktop_benchmark --long <paragraphs> 100`, alternating runs. Whole-document
pagination 3.32–3.39 → 3.10–3.14 s at 32,000 paragraphs (1,067 pages) and
23.39–23.60 → 20.18–20.43 s at 160,000 (5,334 pages, machine about 30% busy; 17.7 →
15.7 s on a quiet run). Peak 318 → 284 MiB and 1,012 → 889 MiB. Keystrokes unchanged.
Evidence: `docs/evidence/2026-12-04-cheaper-pagination-slices.md`.

## Compact layout and renderer memory (2026-12-04)

`wordforge_desktop_benchmark --long <paragraphs> 100`, three alternating runs per build on
a quiet machine. Peak working set: 420.1–421.1 → 318.7–318.8 MiB at 32,000 paragraphs
(1,067 pages), 1,492.5–1,581.8 → 1,012.6–1,013.0 MiB at 160,000 (5,334 pages) and
2,238.5–2,528.9 → 1,931.1–1,961.4 MiB at 300,000 (10,000 pages). Timings are unchanged:
whole-document pagination 3.5, 18 and 37 s, keystroke P50 2.2, 4.2 and 5.6 ms. Evidence:
`docs/evidence/2026-12-04-compact-layout-memory.md`.

## Long documents, 1,000 to 10,000 pages (2026-12-04)

`wordforge_desktop_benchmark --long <paragraphs> 100`, five alternating runs per build;
medians, with the keystroke P50 range in brackets.

| Paragraphs (pages) | Keystroke P50 ms before → after | P99 ms before → after | Peak MiB |
|---:|---|---|---|
| 32,000 (1,067) | 8.1 (5.4–16.1) → 2.0 (1.8–4.1) | 16.0 → 7.7 | 418–420, unchanged |
| 160,000 (5,334) | 31.9 (23.9–35.2) → 6.0 (3.3–12.1) | 49.9 → 16.4 | 1,431–1,761, unchanged |
| 300,000 (10,000) | 58.9 (54.4–60.7) → 7.6 (5.6–8.8) | 144.5 → 19.2 | 2,255–2,960, unchanged |

Whole-document pagination (about 74 s at 10,000 pages) and the time to show the first
pages are unchanged within this machine's noise. Evidence:
`docs/evidence/2026-12-04-long-documents.md`.

## Incremental validation and chunked paragraphs (2026-12-03)

`wordforge_transaction_benchmark --typing`, Windows ARM64 Release, one run per row; P50
over 200–300 keystrokes typed mid-document. Anchors: that many comments, bookmarks and
fields each.

| Paragraphs | Anchors | Keystroke P50 ms before → after | Validation P50 ms before → after |
|---:|---:|---|---|
| 34,000 | 0 | 0.617 → 0.037 | 1.693 → 0.005 |
| 340,000 | 0 | 6.083 → 0.067 | 22.579 → 0.014 |
| 340,000 | 100 | 55.224 → 0.082 | 393.604 → 0.052 |

Incremental layout at 36,000 paragraphs went from 3.6–4.2 ms to 4.2–5.2 ms. Evidence and
the full distributions: `docs/evidence/2026-12-03-incremental-validation.md`.

## Layout and renderer memory budgets (2026-12-03)

`wordforge_desktop_benchmark --long <paragraphs> 100`, peak working set, two alternating
runs each: 526.2–526.5 → 422.5–423.7 MiB at 32,000 paragraphs (1,067 pages) and
2,308.9–2,391.8 → 1,638.7–1,639.3 MiB at 160,000 paragraphs (5,334 pages). Timings are
unchanged within noise. Evidence: `docs/evidence/2026-12-03-resource-budgets.md`.

## Visible-page-first pagination (2026-12-03)

`wordforge_desktop_benchmark --long 38000 100` (1,267 pages): the first three pages show
107–109 ms after `setDocument` (whole-document composition before: 3,399–3,525 ms); the
rest is composed in about 12 ms slices between events, complete at 4,179–4,188 ms.
Evidence: `docs/evidence/2026-12-03-progressive-pagination.md`.

## Incremental pagination (2026-11-23, Phase 2A)

`wordforge_benchmark`, Windows ARM64 Release, one run; the edit is typing in the middle
paragraph. The figures are layout composition only.

| Pages | Full edit layout ms | Incremental edit layout ms | Steps recomposed |
|---:|---:|---:|---:|
| 100 | 5.41 | 0.46 | 2 |
| 500 | 40.24 | 2.28 | 2 |
| 1000 | 75.33 | 3.36 | 2 |

These don't cover the editor's document copy. Since page stamps were added (2026-11-23),
renderer sync after the same edit takes 0.27 ms instead of 56–60 ms, re-recording 1 page
(`docs/evidence/2026-11-23-page-stamps.md`). Evidence: `docs/evidence/2026-11-23-incremental-pagination.md`.

## Copy-on-write paragraphs (2026-11-23)

Windows ARM64 Release, single runs; before is main 7939d73 on the same machine.

| Workload | Before | After |
|---|---:|---:|
| 34,000 paragraphs: single edit ms | 8.9–13.4 | 0.9–1.9 |
| 34,000 paragraphs: grouped page break ms | 41 | 2.7–9 |
| 34,000 paragraphs: undo / redo ms | 19–21 | <0.01 |
| 34,000 paragraphs: peak MiB | 126 | 36 |
| 32,000 paragraphs, `PageView` keystroke + paint, median ms | 115.5 | 94–95 |

About 70 ms of that keystroke was the status bar's whole-document word count. With the
incremental `DocumentCounter` (same day), the median keystroke is 24–27 ms (P95 25–31 ms).
With page positions as prefix sums (same day), it is 5.4–5.8 ms (P95 6.7 ms);
`docs/evidence/2026-11-23-keystroke-profile.md`.
Evidence: `docs/evidence/2026-11-23-shared-paragraphs.md`.

## Anchor-heavy model workload (0.5)

`wordforge_transaction_benchmark --anchors`: one 100,000-character paragraph,
1000 point bookmarks; same model-only operation sequence as the Phase 1A benchmark.
Per-operation per-paragraph boundary caches prevent repeated scans for each anchor.

| Platform | Single edit ms | Grouped break ms | Undo ms | Redo ms | Final peak MiB |
|---|---:|---:|---:|---:|---:|
| Windows ARM64 | 3.42 | 5.32 | 0.30 | 0.20 | 9.94 |
| Ubuntu ARM64 | 3.76 | 4.86 | 0.08 | 0.02 | 7.50 |

Raw observations: `docs/evidence/2026-11-12-*-bookmarks-model.csv`. Single Release
runs, not distributions or end-to-end UI latency; no rendering/layout/disk costs.

Updated 2026-11-12. Targets in the directive are not current performance claims.
Full benchmark definitions and raw evidence links: `docs/PERFORMANCE.md` and
`docs/evidence/`. Latest DOCX code has functional tests but no DOCX latency baseline.

## Phase 1A model-only workload

34,000 short paragraphs, Release; one recorded observation per platform. No layout,
rendering, disk I/O or Qt. Grouped operation is the actual `insertPageBreak` path;
memory is cumulative process high-water, not exact per-history-entry accounting.

| Platform | Single edit ms | Grouped break ms | Undo ms | Redo ms | Peak after single MiB | After grouped MiB | Final peak MiB |
|---|---:|---:|---:|---:|---:|---:|---:|
| Windows ARM64 | 6.72 | 23.39 | 7.91 | 8.89 | 30.36 | 51.20 | 58.32 |
| Ubuntu ARM64 | 5.84 | 34.19 | 11.32 | 8.56 | 25.38 | 49.28 | 56.79 |

Raw: `docs/evidence/2026-11-12-*-phase1a-model.csv`. This is a new baseline,
not a before/after speedup or P95 measurement. The grouped scan/validation and
document/history copying are still O(N). Next optimization must retain the
rollback/identity tests while removing copies and introducing page convergence.

## Earlier layout and presentation workloads

| Executed workload | Observation | Important limit |
|---|---|---|
| 0.3 native Windows first widget paint | 419.61–817.25 ms across recorded runs | Starts inside main; excludes DLL/cold-file/compositor costs |
| 0.3 Ubuntu ARM64 X11/WSLg first paint | 233.14 ms | One recorded environment/run, not P95 |
| Windows 100 caret frames | ~40 ms total, zero page rasters | Synthetic forced paints, not every input path |
| Ubuntu 100 caret frames | 52.72 ms total, zero page rasters | Same narrow workload |
| 1000 pages/34000 short paragraphs, 0.3 | initial3011.18 ms; edit composition88.85 ms | Composition excludes model transaction/copy and presentation |
| Same workload native serialization/validation | 240.09 ms | Excludes disk I/O; no DOCX |
| Same workload peak process memory | 621 MiB | Synthetic text; retained layout/history/caches included |

No end-to-end P95/P99 objective has been certified. Missing: actual editing/undo
memory distributions, DOCX import/export, disk save, full search, long paragraphs,
real mixed-script corpus, images/tables and installed-platform measurements.
Do not reuse an old version's startup result as evidence for a newer UI.

Next measurements (roadmap1A/2A): run `wordforge_benchmark` and
`wordforge_desktop_benchmark` in Release before/after; add model-transaction time,
history bytes and recomposition scope. Later use repeated warm/cold runs and
median/P95/P99 with hardware, fonts, compiler, corpus and source SHA recorded.
