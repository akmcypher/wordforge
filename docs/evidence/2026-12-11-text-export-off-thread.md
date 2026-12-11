# Plain-text export on a worker (0.6.25)

## Finding

[Saving on a worker](2026-12-10-background-save.md) moved Save and Save As off the
interface thread, but **Export as plain text** still encoded and wrote the file there. A
300,000-paragraph document blocked the window for about 200 ms.

## Change

- **The export:** after its options and file dialogs, it calls
  `MainWindow::saveFileInBackground(path, &options)`. The worker encodes and writes a copy of
  the document with the chosen encoding, line endings and byte-order mark.
- **Result:** the export does not mark the document saved, as before, and shows
  "Exported <name>" when the file is written. An error is reported as a save error is.
- **Closing and other saves:** a running export is finished first, like a save.
- **Benchmark:** `wordforge_desktop_benchmark --save N txt` measures it.

## Test

`DesktopTest::documentsSaveInTheBackgroundWithoutLosingEdits` now exports the edited
document as UTF-16LE on the worker. It checks four things:

- the export runs in the background;
- the status message;
- that the document stays unsaved and keeps its name;
- the encoded bytes.

**Mutation check:** an export that marks the document saved fails the test. All seven CTest
suites pass on Windows ARM64, and the 114 corpus documents open without warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --save 300000 txt`, three runs.

| | Interface thread |
| --- | --- |
| Writing on the interface thread (before) | blocked 195–210 ms |
| Exporting on the worker (after) | longest pass 1.3–2.3 ms; the file is written 185–187 ms later |

The file is 13.7 MiB.
