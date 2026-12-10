# Saving on a worker (0.6.25)

## Finding

Saving (Ctrl+S, Save As) serialized and wrote the document on the interface thread. At
80,000 paragraphs that froze the window for about 0.65 s, and at 300,000 for 2.9 s or
more. Measuring the background save showed one more wait: clearing the recovery snapshot
after a save joined any snapshot still being written by the 30-second timer. At 300,000
paragraphs that wait alone took 2.1–2.4 s.

## Change

- **`MainWindow::saveFileInBackground(path)`:** Save and Save As take a copy of the
  document, which shares its paragraphs and so is cheap. They serialize and write it
  with `QSaveFile` on a worker while the window keeps responding.
  - On success, the window marks the document saved and clears the recovery snapshot,
    unless it was edited meanwhile. Then it stays unsaved, because those edits are not
    in the file.
  - Errors are shown, and the document stays unsaved.
- **Waiting for the result:** anything that needs it first waits for a save in progress.
  That is closing, the unsaved-changes question (including its Save button), adopting
  another document or draft, New, and another save. `saveFile` still saves before
  returning, for callers that need that.
- **Recovery snapshot:** clearing it while a snapshot is being written no longer waits.
  The snapshot is removed once written, and its "saved" message is not shown.

## Tests

- **`DesktopTest::documentsSaveInTheBackgroundWithoutLosingEdits`** (4,000 paragraphs):
  - A background save keeps the window responding, then shows the file saved.
  - An edit made during a save leaves the document unsaved, and the next save (from the
    Save action, also in the background) writes it.
  - An unwritable path shows the error and leaves the document unsaved.
  - Closing during a save waits for it without asking about its changes.
- **`DesktopTest::savingDoesNotWaitForARecoverySnapshotBeingWritten`** (20,000
  paragraphs):
  - Saving while a snapshot is written returns without waiting, and the snapshot is
    removed once written.
  - Later snapshots of new edits are written as usual.
- **Updated:** `recoverySnapshotsAreWrittenOffTheInterfaceThread` now expects the
  snapshot to be removed once written, not before `saveFile` returns.
- **Mutation checks**, each failing a test:
  - ignoring edits made during a save;
  - closing without waiting for a save;
  - Save writing on the interface thread;
  - clearing that waits for the snapshot again;
  - never removing a deferred snapshot.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --save N format` (new). It first
saves with `saveFile`, which is what Save did before (blocked). It then edits and saves in
the background, timing each event-loop pass (the call counts as one) until the window
shows the document saved. Three runs each.

| Document | File | Blocked before | Longest pass after | Saved after |
| --- | --- | --- | --- | --- |
| Native, 80,000 paragraphs | 14.71 MiB | 646–686 ms | 9.7–27.3 ms | 609–915 ms |
| Native, 300,000 paragraphs | 0.86 MiB | 2,870–5,355 ms | 44.0–62.0 ms | 3,206–3,578 ms |
| DOCX, 80,000 paragraphs | 0.20 MiB | 627–805 ms | 2.1–2.3 ms | 592–620 ms |

- **Responsiveness:** saving no longer freezes the window.
- **Total time:** the time until the document is saved is about the same.
- **Variation:** the 5,355 ms blocked run at 300,000 paragraphs included waiting for a
  recovery snapshot; that wait is now deferred.
- **What remains:** the 44–62 ms left at 300,000 paragraphs is not broken down.

## Still linear, and not done

- **Copy:** the copy taken at the start of a save is cheap, but not free (one entry per
  paragraph chunk).
- **Plain-text export** (Export text) still writes on the interface thread.
