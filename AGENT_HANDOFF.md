# Wordforge handoff — start here

Condensed on 2026-11-23. The full earlier notes are kept verbatim in
`docs/history/` (`agent-handoff-to-2026-11-23.md`, `status-to-2026-11-23.md`,
`2026-11-22-agent-continuation.md`). Where they disagree with this file, this file wins.

## Current state

- 0.6.33 is in development (`docs/compat/0.6.33.md`). It adds WFG31, tables in headers and
  footers. A header's tables are in `BandContent::tables`, not `Document::tables`, numbered from
  1. `LayoutEngine::composeBandTables` lays such a header out with an engine of its own, so it
  shares all table layout with the body. Its cells are in `Layout::bandCells`; a band line's
  `box` counts from its page's first band cell. The DOCX reader puts the body aside and reads a
  header's tables with the body's `readTable`; `enterCells` writes both.

- 0.6.32 is released (2026-12-28, tag v0.6.32, commit 008e473): GitHub release with
  Windows x64/ARM64 installers (run 52164996966), and Snap stable amd64 210 / arm64 209
  (promotion run 52167088696). It adds headers and footers edited in place
  (`docs/evidence/2026-12-28-header-editing.md`) and Help > Send feedback. `PageView::editor_` is always the document;
  while a header is edited, `active()` is the header's draft and `edit()` commits it through
  `Editor::setBand`. New commands that use the caret must go through `edit()` and say whether
  they work in a header. No new native format: WFG30 is still the latest and frozen.
  Remaining items: `docs/compat/0.6.33.md`.

- 0.6.31 is released (2026-12-28, tag v0.6.31, commit d422ceb): GitHub release with
  Windows x64/ARM64 installers (run 52153764713), and Snap stable amd64 205 / arm64 206
  (promotion run 52155850763). It adds WFG30 (tracked formatting changes), which is now
  frozen: new format changes need WFG31. `Run::formatChange` and `Paragraph::formatChange`
  hold the formatting before a tracked change. Commands that format call
  `Editor::noteFormat`; new ones must too, and code that changes styles must keep the earlier
  formatting consistent (`inheritPrevious`, `keepPrevious`). `Run` is 248 bytes on Ubuntu,
  against a limit of 256. Remaining items carried over to 0.6.32: `docs/compat/0.6.32.md`.

- 0.6.30 is released (2026-12-27, tag v0.6.30, commit 0aa095d): GitHub release with
  Windows x64/ARM64 installers (run 52020736684), and Snap stable amd64 203 / arm64 204
  (promotion run 52147255917). It adds WFG29 (tables inside table cells). In `Document::tables` an outer table comes before
  the ones inside it (`Table::parent`). Remaining
  items carried over to 0.6.31: `docs/compat/0.6.31.md`.

- 0.6.29 is released (2026-12-27, tag v0.6.29, commit 1d0e113): GitHub release with
  Windows x64/ARM64 installers (run 52010688415), and Snap stable amd64 200 / arm64 199
  (promotion run 52012983181). It adds WFG28 (formatted headers and footers). Remaining
  items carried over to 0.6.30: `docs/compat/0.6.30.md`.

- 0.6.28 is released (2026-12-27, tag v0.6.28, commit 4264d78): GitHub release with
  Windows x64/ARM64 installers (run 52002213747), and Snap stable amd64 197 / arm64 196
  (promotion run 52004910171). It adds WFG27. Remaining items carried over to
  0.6.29: `docs/compat/0.6.29.md`.

- 0.6.27 is released (2026-12-27, tag v0.6.27, commit 8244bfc): GitHub release with
  Windows x64/ARM64 installers (run 51991580149), and Snap stable amd64 190 / arm64 191
  (promotion run 51994271444). It adds theme fonts (WFG26). Remaining items
  carried over to 0.6.28: `docs/compat/0.6.28.md`.

- 0.6.26 is released (2026-12-12, tag v0.6.26, commit 51fd1d9): GitHub release with
  Windows x64/ARM64 installers (run 48863212176), and Snap stable amd64 189 / arm64 188
  (promotion run 48866238759). Remaining items carry over to 0.6.27 as listed in
  `docs/compat/0.6.27.md`. Release notes: `docs/releases/v0.6.26.md`. The native format
  is unchanged, but 0.6.25 and earlier refuse native files over 64 MiB of XML.

- 0.6.25 is released (2026-12-11, tag v0.6.25, commit 123c3c0): GitHub release with
  Windows x64/ARM64 installers (run 48783620690), and Snap stable amd64 179 / arm64 178
  (promotion run 48786833085). Remaining items carry over to 0.6.26 as listed in `docs/compat/0.6.26.md`.
  Release notes: `docs/releases/v0.6.25.md`. Native files are unchanged from 0.6.24.

- 0.6.24 is released (2026-12-07, tag v0.6.24, commit fec9c7b): GitHub release with
  Windows x64/ARM64 installers (run 47693453032), and Snap stable amd64 170 / arm64 169
  (promotion run 47695575102). Remaining items carry over to 0.6.25 as listed in `docs/compat/0.6.25.md`.
  Release notes: `docs/releases/v0.6.24.md`. 0.6.24 writes long native files (over 16
  MiB of XML) that 0.6.23 cannot open.

- 0.6.23 is released (2026-12-04, tag v0.6.23, commit 9f109cf): GitHub release with
  Windows x64/ARM64 installers, and Snap stable amd64 146 / arm64 145 (promotion run
  47356289493). It reads WFG1–25. Remaining items carry over to 0.6.24 as listed in
  `docs/compat/0.6.23.md`. The notes below predate the release.

- Owner requested pushing the 0.6.22 checkpoint and starting 0.6.23.
  The 0.6.22 checkpoint e9b91c9 includes the ODT/OTT adapter and regression
  fixes and is the head of draft PR #87.
  The `codex/word-navigation-0623` branch adds Go to page (Ctrl+G) and a
  Navigation pane with a heading tree and page thumbnails. The 0.6.23
  engineering-hardening ledger in `docs/compat/0.6.23.md` records current
  implementation, verification and release gaps.
  Do not mistake the checkpoint for full 22-target completion or a release.

- Published 0.6.21 supports WFG1–23. Snap stable is 0.6.21-preview, amd64 122
  and arm64 121, verified by run 46870715476. Development for 0.6.22 is on
  `codex/word-fidelity-0622`. The owner requires all 22 compatibility and
  editing targets before release. Track progress in `docs/compat/0.6.22.md`.
  The navigation target now includes the heading tree, page thumbnails,
  and Go to page. The remaining compatibility work stays open.
  The first table fix removes the shared-cut failure on mixed-spacing rows.
  The TXT increment adds encoding selection and source line-ending preservation.
  Add new file adapters through `core/formats/document_file.*`, shared by the
  desktop editor and fidelity CLI.
  HTML and HTM now open as editable copies through the same dispatcher. The
  shared HTML paste converter blocks external resource loads. MHTML and MHT
  use it to import the HTML root of a bounded multipart/related archive.
  Both formats can export documents within the supported text and formatting
  subset, with a re-import check before writing.
  PDF export writes web, email and internal bookmark links from the laid-out
  body text, shared by the editor and fidelity CLI.
  RTF and Markdown use this dispatch for editable import and guarded export.
  Unsupported structures and formatting remain documented in the release ledger.
  ODT now shares that dispatch for guarded editable import/export; OTT imports
  as a template copy. The File menu has New from template for DOTX and OTT.
  ODT tables with editable cells, leading header rows and rectangular merges
  import and export. The release ledger records Word fixture verification and
  the remaining table limitations.
  See `docs/evidence/2026-12-02-odt-checkpoint.md` for current verification.
  DOCM and DOTM use the guarded `DocxSource` save path and retain VBA parts as
  opaque bytes. Keep the package type check in `document_file.cpp`.
  Word editing restrictions use the same original-package retention path.
  The desktop opens protected files read-only and permits selection and copy.
  Picture replacement and compression share the bounded decoder in
  `apps/desktop/pictures.cpp` and the transactional image replacement command.
  Version 0.6.21 has 514 checksum-verified Word references (114 original, 400 new).
  The PDF comparison has separate counts for completed documents, page-count
  matches and render failures. See PR #85 for the measured scope and remaining
  gaps in placement and edit coverage.

- `main` holds everything through PR #80 (release 0.6.16, then the Word fidelity framework
  and its first fixes, published as 0.6.17):
  - features: sections/columns, tab stops and TOC dot leaders, keep-with-next and
    keep-lines, widow/orphan control, superscript/subscript, and in 0.6.13 Word table
    styles (PR #59), Word's style defaults kept (PR #61), contextual and character
    spacing (PR #62), and list levels with Word numbering definitions (PR #63), and in
    0.6.14 Word bookmarks, even-page headers and footers, and cell borders (PR #66),
    and in 0.6.15 first-page headers and footers, dashed, dotted and double borders,
    and diagonal cell borders (PRs #69–#71), and in 0.6.16 unequal page margins,
    underline styles, and all caps and small caps (PRs #74–#76)
  - the long-document performance work of PRs #50–#54: incremental pagination, page
    stamps, copy-on-write paragraphs, incremental word count, O(1) page positions,
    and PR #57's per-paragraph pagination keys and in-place checkpoints

  Release 0.6.20 added WFG22 for table geometry and reads WFG1–22. Only
  documents needing the new geometry use WFG22. The table pagination work
  uses WFG23 for leading headers, row split restrictions and floating-picture
  placement. Opaque DOCX content uses its original package for guarded DOCX
  export.
- Since 0.6.15: `PageStyle` has `marginTop/Bottom/Left/Right` (no single `margin`); use
  `contentWidth()`/`contentHeight()`, `setMargins()` and `PageStyle::uniform()`, never
  brace-initialise a `PageStyle` with a third value.
- The Snap promotion's Store download can fail with TLS errors while the Store is
  throttling (HTTP 429). Rerun the failed job once the Store's info endpoint answers 200
  again; nothing is promoted until both archives verify.
- PR #43 (historical 0.6.9 publication evidence) is reconciled with main through
  0.6.18 on `codex/release-0.6.9-handoff`; it still requires green current CI and
  owner approval before merging. It contains documentation only relative to main.
  The old final handoff is archived in `docs/history/2026-11-23-final-handoff.md`.
  See `docs/evidence/2026-11-30-worktree-consolidation.md` for the worktree inventory.
  Preserve active 0.6.19 work; do not delete branches or worktrees without asking.
- Latest verification (2026-11-29):
  - Main e122fba (0.6.16) passed CI on PR #77, including both Windows installer builds and
    both strict-confinement Snap builds, and all six CTest suites locally on Windows ARM64.
  - Ubuntu ran in CI only for 0.6.16.
  - Keystroke benchmark 2026-11-28 not measured reliably (machine at 100% CPU); in the
    calmest round 0.6.15 had a 4.86 ms median against 5.31 ms for 0.6.16. No regression
    stood out, but 5–10% can't be ruled out. Remeasure on a quiet machine.
  - No new Word automation result exists for WFG16/17 features; the last attempt stalled.

## Next work (in order)

0. The 0.6.20 branch adds cell padding, row heights and vertical alignment, from
   the model through DOCX/WFG22, layout/rendering, controls and undo. Imported
   tables resolve Word's padding and natural row minimum instead of native 4/24.
   Row vertical insets share their maxima; no synthetic after-table gap. Exact
   rows clip overflow. Widow control allows a five-line paragraph to split 3+2
   rather than over-reserving its final three. See
   `docs/evidence/2026-12-01-table-geometry.md` for measurements and limits.

   Merged 0.6.19 extends overlap to paragraphs inside each visible cell.
   It keeps the first before/final after, skips covered empty merge paragraphs,
   and shares measurement for row sizing and placement. Cell insets, row-height
   properties and row splitting remain open. See
   `docs/evidence/2026-11-30-cell-paragraph-spacing.md`.

   Published 0.6.18 overlaps body paragraph spacing (max of after/before), retains
   the first paragraph's before spacing and uses the same rule in keep reservations.
   Pagination keys include the resulting gap. Cell gaps are measured for 0.6.19;
   section boundaries still need separate Word measurements. No WFG change. See
   `docs/evidence/2026-11-30-body-paragraph-spacing.md` for measured acceptance.

1. **Rest of M2 performance.** The first slice of 2A, incremental pagination, is done.
   See `docs/superpowers/plans/2026-11-23-incremental-pagination.md`. Next:
   - a 1000-page keystroke takes about 3.1–3.7 ms (`wordforge_desktop_benchmark --long`).
     What remains grows with paragraphs: moving and shifting reused lines after the edit, the per-edit
     list-of-pointers copy, and the full scans in `validateDocument`
   - 2C background, visible-page-first layout

   Write paragraphs only through `ParagraphList::edit`/`editEach`, never before
   `checkpoint()`. Keep `tests/unit/incremental_layout_test.cpp` and
   `tests/unit/shared_paragraphs_test.cpp` green. Any new pagination input must go
   into the paragraph or global key in `layout.cpp`.
2. Phase 1C/3/4 from `ENGINEERING_ROADMAP.md`:
   - numbering through styles (Word heading numbering), and Word's list continuation
     past other paragraphs for Wordforge's own lists (list levels and definitions are done)
   - table styles and row splitting
   - language and OpenType controls (character spacing is done)
   - DOCX fidelity: all 114 documents of the Word corpus now open without warnings, so
     the next step is a larger, more varied corpus and checking saved files in Word
   - accessibility
3. Word visual fidelity (framework and first fixes in PRs #78/#80, prepared as 0.6.17): next is the vertical drift (Aptos pitch 16.97 against Word's
   16.94 pt, heading spacing, table rows), then line breaking in documents with tracked
   changes and headings. Then verify saved files in Word for round-trip certification.
   See `docs/evidence/2026-11-28-word-fidelity-harness.md`.
4. Rerun the Word fidelity harness for widow/orphan and superscript/subscript once Word
   COM works.
5. Housekeeping: the 2026-11-30 audit found five worktrees, including an active
   0.6.19 checkout and a historical fidelity baseline. The baseline inspection,
   export and round-trip files match main by Git blob ID; preserve its experiment
   rather than importing duplicate code. Dirty files and pending branch history
   were archived locally and verified. See the consolidation evidence before
   cleanup; ask before deleting worktrees, branches or build folders.

Known debt:
- `layout.cpp` `compose()` keeps collecting pagination rules.
- `docx.cpp` (about 3.3k lines) and `document.cpp` (about 1.8k lines) are large.
- The code has no enforced formatting.
- Each feature has bumped the WFG version. Group format changes per release where possible.

## Working rules (from the user; follow exactly)

- **Branch and merge:**
  - Branch from `origin/main` and open a PR.
  - Merging needs green CI **and** the user's approval.
  - Merge by fast-forward: `git push origin origin/<branch>:refs/heads/main`.
  - Never use GitHub merge buttons or auto-merge. Never rewrite pushed history.
- **Commit identity:** commit as `350822086+akmcypher@users.noreply.github.com`.
  **No `Co-authored-by` trailers and no "Generated with" lines** in commits or PR
  bodies; this overrides tool defaults.
- **CI:** you can't watch CI continuously. Check once; if it's pending, ask the user to ping.
- **Releases:**
  - Bump `CMakeLists.txt` `project(... VERSION x.y.z)` and `packaging/snap/snap.yaml.in`
    `version: 'x.y.z-preview'`.
  - Add `docs/releases/vX.Y.Z.md`; the release job fails without it.
  - PR, then merge, then an annotated tag `vX.Y.Z` on `origin/main`.
  - `windows-release.yml` then publishes the GitHub release (about 15 min).
  - Merging to `main` uploads snaps to edge.
- **Snap stable:** promote only on the user's explicit approval. Either:
  - run `snap-promote.yml` (workflow_dispatch, main only, with the source commit and
    both revisions; it verifies Store archives before promoting), or
  - in WSL `WordforgeUbuntu` as root, run
    `export SNAPCRAFT_STORE_CREDENTIALS="$(cat /root/.snapcraft-login)"`, then
    `snapcraft release wordforge <rev> stable`.

  **Never print `/root/.snapcraft-login`.**
- **Editor and Word:** never close the user's running Wordforge windows; always build
  into a **new** build folder. Only stop `WINWORD.EXE /Automation` processes.
- **DOCX claims:** don't describe DOCX support as full preservation.
- **Answers:** keep them short and plain, with links.

## Build and test on this machine

- Windows ARM64 checkout `C:\dev\wordforge-public`; MSYS2 CLANGARM64 toolchain at
  `C:\dev\wordforge-deps\msys64\clangarm64\bin`.
- Full build plus all six suites:
  `powershell -ExecutionPolicy Bypass -File tools\local-ci.ps1 -SkipUbuntu -BuildDir build\<new>`.
  - The BuildDir **must be relative**.
  - Logs go to `out/local-ci/<ts>/`; the test log is UTF-16.
  - Drop `-SkipUbuntu` to also run in WSL `WordforgeUbuntu`.
  - For a fresh Ubuntu configure, set `PKG_CONFIG_PATH=/opt/wordforge-deps/pkgconfig`.
- Incremental build: put the MSYS2 bin on `PATH`, then run
  `cmake --build build/<dir> --parallel 3` and `ctest --test-dir build/<dir>`.
- One Qt test: set `QT_QPA_PLATFORM=offscreen`, then run
  `build\<dir>\desktop_tests.exe <name> -o out.txt,txt`.
- **Word fidelity (visual and layout):** see `tools/fidelity/README.md`.
  - Word references: `tools/fidelity/word-reference.ps1 -Corpus out\fidelity\corpus -Set <name>`
    (about 1 h for 114 documents). The current set is `out/fidelity/references/corpus-w20625`.
  - Measure a build: `tools/fidelity/run_corpus.py --references <set> --corpus <abs>
    --tool build/<dir>/wordforge_roundtrip.exe --out out/fidelity/runs/<name>` with a venv
    holding PyMuPDF 2.2 and NumPy (`out/fidelity-venv`). It copies the tool first. 114
    documents take about 70 minutes at 150/200/300 dpi.
  - Pass COM plain `[string]`s: a `Join-Path` result hangs `ExportAsFixedFormat`. Count pages
    with `Content.Information(4)` after `Repaginate()`; `ComputeStatistics(2)` returns 1 for
    a hidden document.
  - Aptos is an Office cloud font (`%LOCALAPPDATA%\Microsoft\FontCache\*\CloudFonts`);
    Wordforge now searches there.
  - Line heights follow Word's font metrics (see `wordMetrics` in `shaper.cpp`); test
    fixtures that assume a line height must set one.
- **Word fidelity (structure after a save):**
  - Command:
    `tools/fidelity/word-fidelity.ps1 -Tool <frozen exe copy> -Corpus <abs> -Out <abs>`.
  - Corpus: `out/fidelity/corpus`.
  - Run it alone; it runs out of memory next to builds.
  - Copy the exe first so a rebuild can't replace it mid-run.
- **CI workflows:**
  - `ci.yml`: Ubuntu x64 and Windows ARM64 tests.
  - `snap-release.yml`: strict-confinement self-test; uploads to edge on main.
  - `windows-release.yml`: installers on packaging PRs and `v*` tags.
  - `snap-promote.yml`: manual stable promotion.
  - `pages.yml`: website.
- **Editing gotcha:** in Git Bash, use the Write/Edit tools or Python script files
  rather than heredocs with escapes.

## Code map

- **`core/document/document.hpp`:**
  - Model types: `Run` (link, character style, tracked marks, baseline),
    `NoteReference` (endnote), `Field`, `SectionBreak`, `PageStyle` (columns), and
    paragraph tabs/keeps/widow.
  - `Editor` commands. Footnotes live in `images.cpp`, anchors and fields in `anchors.cpp`.
  - Invariant: every value not marked `direct` equals what the styles resolve to.
    `validateDocument` enforces it.
- **`core/document/styles.*`:** `StyleSheet`, resolution and masks, `ThemeColor`.
- **`core/layout/layout.cpp` `compose`:**
  - sections and columns, keeps and widow/orphan reservations
  - footnotes at the page bottom, endnotes after the text
  - headers and footers
- **`core/typography/shaper.cpp`:** shaping, the baseline offset, note labels.
- **`core/formats/docx.cpp`:**
  - import: `parseDocx`, `readGeometry`, `loadNotes`, fields, links
  - export: `serializeDocx`, `writeSection`, `writeNotes`, `writeColor`
- **`core/formats/native.cpp`:** WFG versions. Format changes are documented in
  `docs/WFG_SCHEMA.md`.
- **Desktop app (`apps/desktop/`):**
  - `page_view.*`: page geometry, links, TOC and sections.
  - `commands.cpp`: dialogs and commands.
  - `main_window.cpp`: menus.
  - `shell.cpp`: the Format panel.
  - `clipboard.cpp`: HTML copy and paste.
- **`tools/fidelity/`:** the Word harness, format compatibility, `roundtrip.cpp`.
- Evidence for each feature is in `docs/evidence/`; plans are in `docs/superpowers/plans/`.
