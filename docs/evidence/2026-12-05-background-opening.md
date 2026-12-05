# Opening files on a worker thread (0.6.24)

## Finding

Opening a file from the File menu read it, parsed it and validated the result on the
interface thread. Then `setDocument` validated it a second time. Nothing could be typed,
scrolled or repainted meanwhile:
- 224–241 ms for an 8,000-paragraph DOCX;
- 659–823 ms for 24,000 paragraphs, about the largest DOCX whose document part fits the
  16 MiB part limit;
- 478–512 ms for an 80,000-paragraph native file, close to the 16 MiB file limit.

## Change

- **`ValidatedDocument` (core):** a document already pruned of unreferenced images, notes
  and revisions, and validated. `Editor::reset(ValidatedDocument)` adopts it without
  validating again. `Editor::reset(Document)` now prepares one first, so its behaviour is
  unchanged. Preparing one touches nothing shared, so it can run on any thread. An invalid
  document is refused at that point, before any editor sees it.
- **`MainWindow::openFileInBackground`:** Open, Open text with encoding and New from
  template now go through it.
  - **Worker thread:** reads, parses and validates the file into a `ValidatedDocument`.
    The formats code keeps no mutable static state, and picture conversion uses `QImage`,
    which is reentrant.
  - **While it runs:** the window keeps working. The status bar says "Opening name…", and
    the current document stays as it is.
  - **Hand-back:** an error is shown and the current document is kept. If the document was
    edited after the open began, the window asks Save, Discard or Cancel again before
    replacing it. Cancel keeps the edits. The import-limitations consent for partial
    imports is unchanged.
  - **Overlap and closing:** a second open abandons the first, whose result is never
    adopted. Closing the window waits for an open in progress.
- **Unchanged:** `MainWindow::openFile` still opens before returning and throws on failure.
  Tests use it, and so does opening a file named on the command line.
- **Benchmark:** `wordforge_desktop_benchmark --open N [docx|odt|wfg]` writes an
  N-paragraph file. It then times `openFile`, and the background open with every
  event-loop pass, until the document is shown.

## Tests

- **`Editor.ValidatedDocumentsAreAdoptedAsResetWouldAdoptThem`:** a prepared document is
  adopted with the same paragraphs, images (an unreferenced one pruned) and typing style,
  and with no undo history. A document with a duplicate paragraph id is refused when it
  is prepared.
- **`DesktopTest::filesOpenInTheBackgroundWithoutLosingTheCurrentDocument`:**
  - While a 4,000-paragraph native file opens, the current document and the "Opening" status
    stay. The file is then adopted with its path.
  - A broken file shows an error and keeps the document.
  - Edits made while a file opens are kept on Cancel and replaced on Discard.
  - When a second open replaces the first, only the second is adopted.
- **Mutation check:** adopting without asking about edits made meanwhile fails the desktop
  test.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen, three runs each.
- **Blocked before:** `openFile`, which is the path the menus used before this change.
- **Longest pass after:** the longest event-loop pass during a background open.
- **Shown after:** the time until the document is shown, which equals the old blocking
  time.

| File | Size | Blocked before | Longest pass after | Shown after |
| --- | --- | --- | --- | --- |
| DOCX, 8,000 paragraphs | 0.02 MiB | 224–241 ms | 12.6–14.2 ms | 217–225 ms |
| DOCX, 16,000 paragraphs | 0.04 MiB | 436–446 ms | 15.0–17.1 ms | 433–449 ms |
| DOCX, 24,000 paragraphs | 0.06 MiB | 659–823 ms | 17.5–19.8 ms | 647–919 ms |
| ODT, 16,000 paragraphs | 0.01 MiB | 184–254 ms | 13.2–23.8 ms | 177–279 ms |
| Native, 40,000 paragraphs | 7.58 MiB | 230–271 ms | 22.1–25.4 ms | 241–256 ms |
| Native, 80,000 paragraphs | 15.17 MiB | 478–512 ms | 35.4–36.3 ms | 472–492 ms |

- **Responsiveness:** the window now stays responsive while a file opens. The longest
  pause is the hand-back itself: composing the first screen and adopting the document.
- **Total time:** the time until the document appears is unchanged. The second run at
  24,000 DOCX paragraphs was slower in both columns, so the machine was busy then.

## Still linear, and not done

- **First screen:** the hand-back still composes the first screen on the interface thread,
  and that prepares per-paragraph inputs for the whole document (35 ms at 80,000
  paragraphs).
- **Command line:** a file named on the command line still opens before the window is
  shown. Errors then stop start-up, and `--snapshot` relies on that.
- **Size limits:** the 16 MiB file and part limits bound how large a file can be opened.
  A long DOCX reaches the part limit at about 25,000 short paragraphs. (Since raised: one
  part may use the 64 MiB expanded limit; see `2026-12-06-long-native-documents.md`.)
- **Recovery:** recovery files and drafts still open on the interface thread.
