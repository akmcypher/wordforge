# Drafts recovered on a worker (0.6.25)

## Finding

When a previous session left a draft, restoring it ran entirely on the interface thread.
The window read and parsed the draft, then validated and composed it. It then serialized
the document again to write this window's recovery snapshot. At 80,000 paragraphs the
window was frozen for about 1.2 s after Restore was chosen.

## Change

- **On the worker:** after Restore (and the usual question about unsaved changes), the
  draft is read, parsed and validated on the opening worker, and its first screen's layout
  inputs are prepared there. This uses the same worker as opening a file
  (`MainWindow::openInBackground`), so a later open abandons it in the same way, and edits
  made meanwhile are not dropped silently.
- **Lock:** the draft keeps its lock until it is adopted. A draft that cannot be read
  stays for a later session, and the error is shown.
- **Snapshot:** the draft's file becomes this window's recovery snapshot by being moved
  over it (`RecoveryFile::takeOver`), instead of the document being serialized and written
  again. If the move fails, the snapshot is written as before.

## Tests

- **`DesktopTest::draftsAreRecoveredOnTheWorkerAndKeptAsTheWindowsSnapshot`**, using Qt's
  test-mode recovery directory:
  - A 4,000-paragraph draft is recovered on the worker, and the window keeps responding.
  - Its first screen takes over the prepared inputs. It opens unsaved.
  - The draft file is gone, and exactly one snapshot holds the document, still locked
    by the window.
  - A draft that cannot be parsed stays, after the restore question, the unsaved-changes
    question and the error.
- **Mutation checks:**
  - Keeping the old lock fails the test: the draft cannot be read.
  - Not taking over the draft's file fails the test: the draft stays.
  - Recovering on the interface thread fails the test.
- **Unchanged:** the existing recovery file tests (abandonment, live owners, a killed
  process, failed writes) still pass.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --recover-draft N`, offscreen. This
new mode writes a draft, restores it, and times every event-loop pass from answering
Restore until the draft is shown. The restore call counts as one pass. Before is main
4e97578 with the same benchmark; runs alternated, three each.

| Draft | Longest pass before | Longest pass after | Shown before | Shown after |
| --- | --- | --- | --- | --- |
| 40,000 paragraphs | 581–632 ms | 17.5–19.9 ms | 581–632 ms | 256–280 ms |
| 80,000 paragraphs | 1,160–1,176 ms | 20.6–21.7 ms | 1,160–1,176 ms | 506–527 ms |

- **Responsiveness:** the window no longer freezes while a draft is recovered.
- **Time to show:** the draft is shown in less than half the time, because its file is
  kept rather than written again.

## Still linear, and not done

- **Hand-back:** composing the first screen and presenting the document still grow with
  its length (about 21 ms at 80,000 paragraphs).
- **Drafts over 16 MiB:** drafts over 16 MiB on disk are still refused.
