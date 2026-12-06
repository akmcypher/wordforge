# First screen without whole-document preparation on the interface thread (0.6.24)

## Finding

Opening a file in the background left one pause linear in the document: the hand-back.
To compose the first screen, the layout engine first derived, for every paragraph, its
pagination inputs and cache keys, the sections, contextual spacing and list labels, and
room for its checkpoints. Adopting the document also stamped every paragraph with a new
revision, which copied each shared chunk of paragraphs. At 300,000 short paragraphs the
pause was 154–158 ms; about 100 ms of it was this preparation and stamping.

## Change

- **`LayoutEngine::prepare(document)`** derives those inputs from the document alone (no
  fonts, no engine state), so the file-opening worker runs it right after validating the
  document. `MainWindow` hands the result to `PageView::setDocument` with the document.
- **`LayoutEngine::adopt(prepared)`:** the next composition takes the prepared inputs over
  instead of deriving them, as if the latest composition had been of this document with
  nothing to reuse. It does so only if the document is still the one they were prepared
  from: the same shared paragraph chunks, page, tables, notes, lists and global inputs.
  Otherwise they are dropped and the result is the same as without them.
- **Revisions:** a `ValidatedDocument` now stamps its paragraphs with a fresh revision when
  it is validated (on the worker), instead of `Editor::reset` stamping them on adoption.
  These revisions are counted down from the top of the range, process-wide, so no editor
  edit and no other validated document ever has the same one. Adopting the document no
  longer copies its paragraphs.
- The preparation code in `paginate` moved into helpers that `prepare` shares; composing
  without prepared inputs is unchanged.

## Tests

- **`BoundedLayout.PreparedInputsComposeTheSameLayout`:** a 400-paragraph document with
  lists, justification, tabs, footnotes, a table, sections and columns.
  - Composed in slices after `adopt(prepare(document))`, by a fresh engine and by one that
    composed another document first, it equals a full composition line for line and glyph
    for glyph, and the engine reports it took the inputs over.
  - Inputs prepared before a paragraph was edited, or before the page was resized, are
    dropped, and the changed document composes as without them.
- **`DesktopTest::filesOpenInTheBackgroundWithoutLosingTheCurrentDocument`** now also
  checks that a background open's first screen took over the inputs prepared on the
  worker, and that setting a document directly does not.
- **`Editor.ValidatedDocumentsAreAdoptedAsResetWouldAdoptThem`** now checks that each
  validated document's paragraphs have one fresh revision of their own, and are otherwise
  what `reset(Document)` adopts.
- **Mutation checks:**
  - Never taking prepared inputs fails the layout and desktop tests.
  - Ignoring a changed page, or changed paragraphs, fails the layout test.
  - Stamping revisions on adoption again (the old behaviour) fails the desktop test,
    because the stamped paragraphs no longer match the prepared ones.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --open N format`, offscreen. Before is
main e452264; runs alternated, three each. The longest pass is the longest event-loop pass
during a background open, which is how long input could wait.

| File | Size | Longest pass before | Longest pass after | Shown before | Shown after |
| --- | --- | --- | --- | --- | --- |
| Native, 80,000 paragraphs | 15.17 MiB | 55.1–62.2 ms | 23.2–27.3 ms | 850–894 ms | 837–916 ms |
| Native, 300,000 paragraphs | 0.86 MiB | 153.7–157.7 ms | 67.5–81.2 ms | 3,379–3,556 ms | 3,386–3,422 ms |
| DOCX, 80,000 paragraphs | 0.20 MiB | 56.5–63.4 ms | 18.7–36.3 ms | 4,173–4,475 ms | 4,120–4,394 ms |

- **Responsiveness:** the hand-back pause is halved or better at every size.
- **Total time:** the time until the document is shown is unchanged; preparation moved to
  the worker rather than being added.

## Still linear, and not done

- **Hand-back:** what remains of the pause still grows with the document (68–81 ms at
  300,000 paragraphs). It has not been broken down again; before this change, presenting
  the adopted document in the view took 24–28 ms of it.
- **Other ways in:** files named on the command line, recovery files and drafts still open
  on the interface thread, so they compose their first screen without prepared inputs.
- **Edits:** this applies to opening only. An edit composes as before.
