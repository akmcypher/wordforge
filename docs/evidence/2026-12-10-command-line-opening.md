# Files named on the command line open after the window is shown (0.6.25)

## Finding

A file named on the command line (as when a document is opened from a file manager)
was read, parsed, validated and composed before the window was shown. Start-up waited for
all of it, and a file that could not be opened ended start-up with an error box and exit
status 1, without a window.

## Change

- **`MainWindow::openOnStartup(path, forSnapshot)`:** the window is shown first, then the
  file opens in the background as from the File menu: read, parsed, validated and its
  first screen's layout inputs prepared on a worker
  ([background opening](2026-12-05-background-opening.md),
  [first screen](2026-12-07-first-screen.md)).
- **Errors:** a file that cannot be opened shows why in the window, which stays open
  with an empty document.
- **`--snapshot`:** a snapshot captures the window as soon as it is shown, so with
  `--snapshot` the file still opens before the window is shown, and an error still ends
  start-up.

## Tests

- **`DesktopTest::filesNamedOnTheCommandLineOpenOnceTheWindowIsShown`:** a 4,000-paragraph
  native file.
  - It opens on the worker while the window is shown, and its first screen takes over
    the inputs prepared there.
  - A broken file shows an error and leaves the window open and empty.
  - For a snapshot, the file opens before the call returns, and a broken file throws.
  - Mutation check: opening before returning in every case fails the test.
- **Manual check:** the Release `wordforge.exe` given a broken `.docx` kept running with its
  window. Before, it exited. `wordforge.exe --snapshot` with a native fixture wrote the
  PNG and exited 0.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --open 80000 wfg` (15.17 MiB file),
three runs. Before this change, start-up waited for the whole open, which is the
benchmark's `openFile` time. After it, the window waits at most for the longest
event-loop pass of a background open.

| | Three runs |
| --- | --- |
| Start-up held before (whole open) | 479–543 ms |
| Longest pass after | 14.6–18.2 ms |
| Document shown after | 475–533 ms |

The document appears as soon as before; the window appears and responds meanwhile.

## Still linear, and not done

- **Recovery drafts** still open on the interface thread.
- **Snapshots** (`--snapshot`) still open before the window is shown, by design.
