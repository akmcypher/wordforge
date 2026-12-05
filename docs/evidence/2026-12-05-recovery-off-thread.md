# Recovery snapshots off the interface thread (0.6.24)

## Finding

At 10,000 pages, the desktop benchmark sometimes showed one event-loop pass of 0.7–3.4 s
while paginating. The bounded-layout evidence had recorded it as not yet attributed.
Sampling committed memory on every pass placed it at about 30 s after opening, together
with a jump of about 200 MiB. That is the recovery timer: every 30 s, if the document has
unsaved changes, `MainWindow::checkpointRecovery` serialized the whole document and
wrote it on the interface thread. When pagination finished before 30 s, the benchmark did
not see the pause, which is why it came and went. Free memory on the machine (2.3 of 16
GB at one point) made it longer.

The pause is not limited to the benchmark: anyone editing a long unsaved document had it
every 30 s. From about 5,000 short paragraphs per 1,000 pages upwards it was also wasted.
At 5,334 and 10,000 pages the serialized document is over the 16 MiB native-file limit,
so the write fails after the serialization ("Recovery unavailable: Native document
exceeds 16 MiB limit").

## Change

- **Worker thread:** the snapshot is serialized and written on a worker thread, from a copy
  of the document that shares its paragraphs. The worker owns the recovery file until it
  hands back, and the status bar then shows the result as before. If a snapshot is still
  being written when the timer fires again, that tick is skipped.
- **Clearing, restoring and closing:** clearing the snapshot (after a formatted save or a
  new document), restoring a draft and closing the window wait for a snapshot in progress.
  A snapshot started before a save cannot reappear after it.

## Tests

- **`DesktopTest::recoverySnapshotsAreWrittenOffTheInterfaceThread`:**
  - With a 20,000-paragraph unsaved document, the timer's handler returns while the
    snapshot is still being written, and editing continues.
  - The snapshot is the document as it was when the timer fired.
  - A save made while a snapshot is being written removes the snapshot, which stays removed.
- **`periodicRecoveryIsRemovedOnlyAfterFormattedSave`:** now waits for the snapshot.
- **Mutation check:** clearing without waiting for the snapshot fails the new test.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen. `wordforge_desktop_benchmark --recovery N` paginates an
unsaved N-paragraph document, fires the recovery timer and times the handler. It then
times every event-loop pass for the next 2 s. Before is main 0028a59 built with the same
benchmark. Three runs each.

| Pages | Handler before → after | Longest pass after | Snapshot |
| --- | --- | --- | --- |
| 1,067 | 397–517 → 0.08–0.13 ms | 5.2–9.8 ms | saved |
| 5,334 | 584–650 → 0.07–0.18 ms | 2.2–5.8 ms | over the 16 MiB limit |
| 10,000 | 724–1,228 → 0.07 ms | 2.7–25.3 ms | over the 16 MiB limit |

With the plain `--long 300000` benchmark, a run in which the timer fired during
pagination had a longest pass of 82 ms instead of 0.7–3.4 s.

## Still not done

- **Long documents get no recovery.** Documents over the 16 MiB native limit (about 3,000
  pages of short paragraphs) have no recovery snapshot at all. Serializing them is now
  cheap for the interface thread, but the result is still refused. Recovery needs a
  compressed or streamed format, or a higher limit for its own files.
- **Memory while writing.** The serialized snapshot still briefly takes about 200 MiB at
  10,000 pages, now on the worker.
- **Saving.** Saving (Ctrl+S) still serializes on the interface thread.
