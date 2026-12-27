# Current status

Condensed 2026-11-23. Dated entries before this, with their evidence, are in
`docs/history/status-to-2026-11-23.md`. `COMPATIBILITY_MATRIX.md` holds the
per-feature support table.

## Repository reconciliation (2026-11-30)

- Reconciled the two branches with commits outside main into existing PR #43,
  preserving their history and bringing the branch onto main through 0.6.18.
  Current handoff/status win over the old documents; the 2026-11-23 handoff is
  explicitly historical. No application code differs from the main baseline.
- Five worktrees were inventoried. Historical fidelity changes were backed up;
  the inspection/export/round-trip files match main by Git blob ID. Active
  0.6.19 cell-spacing changes and their running build were left untouched.
- The live PR inventory contained one open documentation PR, not seven pending
  feature PRs. Public GitHub-hosted CI is configured; no private billing blocker
  or GCP multi-tenant deployment is established for this native application.
- Fresh Windows ARM64 Release build and all six CTest suites passed; 13 fidelity
  tests and 39 matrix entries passed. Local Ubuntu verification was blocked by
  `Wsl/Service/WSAETIMEDOUT`; hosted native CI passed on the exact main baseline.
- Merge and deletion remain subject to owner approval. Verification results and
  retained worktrees: `docs/evidence/2026-11-30-worktree-consolidation.md`.

## Release state

| Channel | Version | Source | Notes |
|---|---|---|---|
| GitHub release (Windows x64/ARM64) | 0.6.32 | 008e473 | Published 2026-12-28 with tag v0.6.32 (run 52164996966), checksums verified |
| Snap edge (amd64 210 / arm64 209) | 0.6.32-preview | 008e473 | Publication run 52164986602 passed |
| Snap stable (amd64 210 / arm64 209) | 0.6.32-preview | 008e473 | Verified promotion run 52167088696 |

Published channels read WFG1–30. Previous release: 0.6.31 (d422ceb), which reads the same files.
Release notes are in `docs/releases/v0.6.32.md`. Open items carry over to 0.6.33 (see
`docs/compat/0.6.33.md`).

## 0.6.33 (in development)

- **Tables in headers and footers** are read from Word, laid out on every page with their
  borders, fills, merged cells, row heights and nested tables, edited on the page with the table
  commands, and written back. They were lines of text before. WFG31 stores them, only when
  used. See `docs/evidence/2026-12-28-header-tables.md`.

## 0.6.32

- 0.6.32 is released (2026-12-28); its open items carry over to 0.6.33, tracked in
  `docs/compat/0.6.33.md`.

- **Headers and footers are edited on the page** with their formatting, pictures and page
  numbers: double-click one, or use the Insert menu. Tables, lists and links are still not
  editable there. See `docs/evidence/2026-12-28-header-editing.md`.
- **Lines with a tab** use the text's own font height, as in Word; the corpus now has Word's
  page count in 113 of 114 documents.

- **Help > Send feedback** opens a new GitHub issue in the browser, filled in with the version
  and operating system. Nothing is sent until the user submits it.

## 0.6.31

- 0.6.31 is released (2026-12-28); its open items carry over to 0.6.32, tracked in
  `docs/compat/0.6.32.md`.

- Tracked formatting changes ([evidence](docs/evidence/2026-12-27-tracked-formatting.md)): text and
  paragraph formatting changes are read from Word, recorded with Track Changes on, shown with a
  change bar and hover text, accepted or rejected, and written back. WFG30 stores them, only when
  used. Tracked changes to tables, sections and paragraph marks are still only kept in the original.

## 0.6.30

- 0.6.30 is released (2026-12-27); its open items carry over to 0.6.31, tracked in
  `docs/compat/0.6.31.md`.

- **Tables inside table cells:** read from Word, laid out as Word does, edited, and written back;
  they used to be flattened. WFG29 stores them, only when used. HTML, Markdown, RTF, ODT and .doc
  refuse to save them rather than lose them. See `docs/evidence/2026-12-27-nested-tables.md`.
- **Blank lines** keep their paragraph mark's font size from DOCX, and with it their height.

## 0.6.29

- 0.6.29 is released (2026-12-27); its open items carry over to 0.6.30, tracked in
  `docs/compat/0.6.30.md`.

- **Formatted headers and footers:** fonts, sizes, colours, alignment, tabs, several lines
  and pictures are read from Word, shown, and written back; they used to become plain text. A
  tall one moves the text on the pages that show it, as in Word. WFG28 stores
  them, only when used. See `docs/evidence/2026-12-27-formatted-headers.md`.

## 0.6.28

- **Fixed line heights:** Word's "Exactly" and "At least" line spacing are laid out as Word
  does and kept in DOCX, .doc, RTF, ODT and natively (WFG27, written only for documents that
  use them). They used to be replaced with a multiple, with a warning. Set them in Format →
  Line spacing → Line spacing: custom… or the panel.
- **Baselines:** a font's external leading is above the text, as in Word, not below it. Arial
  and Times New Roman text moves down 0.4–0.5 pt at 12 pt; line heights don't change.
- **Tables:** merged rows and headers taller than a page no longer stop a document from
  opening; rows break across pages as in Word, and borders take up their width. See
  `docs/evidence/2026-12-27-table-rows-across-pages.md`.
- **Sections:** each can have its own headers, footers, title page, page number start and
  format, and header distances; they used to be reduced to one set on opening and saving. See
  `docs/evidence/2026-12-27-section-headers.md`.
- **Speed:** wrapped text is laid out about eight times faster (500 pages of prose: 20.2 to
  2.4 s; the longest keystroke 0.94 to 0.12 s), with the same layout. See
  `docs/evidence/2026-12-27-line-breaking-cost.md`.
- See `docs/evidence/2026-12-27-fixed-line-heights.md`.

## 0.6.27 engineering hardening

- 0.6.27 is released (2026-12-27); its open items carry over to 0.6.28, tracked in
  `docs/compat/0.6.28.md`.
- 0.6.26 is released; its open items carry over to 0.6.27, tracked in
  `docs/compat/0.6.27.md`.
- **Theme fonts:** text and styles that take their font from the Word theme ("Body" and
  "Headings" fonts) keep that reference when saved as DOCX and natively (WFG26, written
  only for such documents; 0.6.26 cannot open them). They used to be saved with the font's
  plain name, so changing the theme in Word no longer changed them. Choosing another font
  drops the reference. See `docs/evidence/2026-12-26-theme-fonts.md`.

## 0.6.26 engineering hardening

- 0.6.25 is released; its open items carry over to 0.6.26, tracked in
  `docs/compat/0.6.26.md`. The release state table above is updated once the tag's
  Windows installers, edge snaps and stable promotion are verified.
- Native packages may expand to 256 MiB of XML (about 44,000 pages of short paragraphs)
  instead of 64 MiB; DOCX and ODT keep 64 MiB. 15,000 pages now save, get recovery
  snapshots and reopen. 0.6.25 cannot open these files. See
  `docs/evidence/2026-12-11-native-past-64-mib.md`.
- An edit that moves every later line (Enter near the start of a long document) no longer
  paginates the whole rest on the interface thread: it stops 20 pages past the edit and
  the rest is paginated in the background. Enter at the start of 10,001 pages blocked for
  25–67 s; it now takes 122–217 ms. See `docs/evidence/2026-12-11-edits-stop-near-the-view.md`.
- The layout measurement cache keeps 16 MiB instead of 64 MiB, so long documents hold
  about 50 MiB less (10,000 pages: 438 → 387 MiB after pagination) at the same speed.
  See `docs/evidence/2026-12-12-smaller-measurement-cache.md`.

## 0.6.25 engineering hardening

- 0.6.24 is released; its open items carry over to 0.6.25, tracked in
  `docs/compat/0.6.25.md`.
- A file named on the command line opens on the worker after the window is shown, and a
  file that cannot be opened no longer ends start-up. At 80,000 paragraphs start-up used
  to wait 479–543 ms; the longest pause is now 15–18 ms. See
  `docs/evidence/2026-12-10-command-line-opening.md`.
- Drafts left by an earlier session are recovered on the worker, and the draft's file
  becomes the window's snapshot instead of being written again. At 80,000 paragraphs the
  window used to freeze for 1,160–1,176 ms; the longest pause is now 21–22 ms. See
  `docs/evidence/2026-12-10-draft-recovery.md`.
- Save and Save As serialize and write on a worker; edits made meanwhile keep the
  document unsaved. Saving 300,000 paragraphs used to freeze the window for 2.9–5.4 s; the
  longest pause is now 44–62 ms. See `docs/evidence/2026-12-10-background-save.md`.
- Section breaks and floating picture placements are kept on the heap, so a paragraph is
  216 instead of 728 bytes. Committed memory after paginating 10,000 pages fell from 615 to
  452 MiB. See `docs/evidence/2026-12-10-smaller-paragraphs.md`.
- Export as plain text encodes and writes on the save worker: the window's longest pause
  for 300,000 paragraphs is 1.3–2.3 ms instead of 195–210 ms. See
  `docs/evidence/2026-12-11-text-export-off-thread.md`.
- The layout engine's per-paragraph checkpoint is 80 instead of 128 bytes, so committed
  memory after paginating 10,000 pages is 439 MiB (452 before, 615 at the start of 0.6.25).
  See `docs/evidence/2026-12-11-smaller-checkpoints.md`.

## 0.6.24 engineering hardening

- Branch `codex/engineering-0624` starts 0.6.24, tracked in `docs/compat/0.6.24.md`.
  The rest of a long document is now paginated on a background thread with
  revision-checked hand-off, so input no longer waits for pagination slices.
  See `docs/evidence/2026-12-04-background-pagination.md`.
- Lines away from the view keep no glyphs and are measured again when drawn, roughly
  halving peak memory (464 MiB instead of 944 at 5,334 pages). Memory is still linear in
  pages. See `docs/evidence/2026-12-04-bounded-layout.md`.
- A newly opened document's word count runs on a worker thread, so opening 10,000 pages
  takes 263–297 ms on the interface thread instead of 846–883. Validation, first-screen
  preparation and file parsing are still linear there. See
  `docs/evidence/2026-12-05-word-count-off-thread.md`.
- Files opened from the File menu are read, parsed and validated on a worker thread while
  the current document stays. The longest pause opening an 80,000-paragraph native file
  fell from 478–512 to 35–36 ms. See `docs/evidence/2026-12-05-background-opening.md`.
- The 30-second recovery snapshot is written on a worker thread. It caused the
  occasional 0.7–3.4 s pause at 10,000 pages; its handler now takes under 0.2 ms.
  Documents over the 16 MiB native limit still get no snapshot. See
  `docs/evidence/2026-12-05-recovery-off-thread.md`.
- Documents over 16 MiB of native XML (about 2,800 pages and up) can now be saved as
  `.wfg` and get recovery snapshots: they are written as a package, with XML up to 64 MiB.
  Shorter documents are written exactly as before. See
  `docs/evidence/2026-12-06-long-native-documents.md`.
- Printing and PDF export restore and release one page at a time from the shown layout,
  and the table of contents composes without glyphs. Exporting 5,334 pages now peaks at
  429–443 MiB instead of 1,063, in the same 16 s; the PDF is unchanged byte for byte. See
  `docs/evidence/2026-12-06-released-print-and-export.md`.
- Line records are 184 instead of 280 bytes: a list paragraph's lines share its label and
  marker. Committed memory after paginating 5,334 pages fell from 408 to 391 MiB. The
  document model now dominates what remains. See
  `docs/evidence/2026-12-06-compact-lines.md`.
- Spelling results are kept to 4 MiB, dropping the least recently shown paragraphs. The
  renderer reads pictures' PNG bytes from the document instead of copying them: with 40
  pictures, renderer memory fell from 82–87 to 32 MiB. See
  `docs/evidence/2026-12-06-cache-bounds.md`.
- A file opened in the background also has its first screen's layout inputs prepared on
  the worker, and its paragraph revisions stamped there. The longest pause opening
  300,000 paragraphs fell from 154–158 to 68–81 ms, and at 80,000 from 55–62 to 23–27 ms;
  the rest of the hand-back is still linear. See `docs/evidence/2026-12-07-first-screen.md`.
- Every native version WFG1–25 has a frozen file checked against what it opens as, and
  builds refuse any Skia but the tested m143 build (`docs/compat/skia-matrix.md`).

## 0.6.23 engineering hardening

- Branch `codex/word-navigation-0623` adds Go to page through Edit,
  the command palette and Ctrl+G. It uses retained pagination and preserves
  the caret, selection and document. The new desktop regression failed
  before implementation and passed afterward, including first/last page
  navigation and invalid-range rejection. The ODT edit/save/reopen regression
  still passes. The View menu also opens a Navigation pane with a live heading
  tree and page thumbnails. This is the first development checkpoint. The
  requirements and evidence for the engineering-hardening release are tracked
  in `docs/compat/0.6.23.md`.
- All six CTest suites passed on Windows and Ubuntu ARM64.
- Hardening increments on the same branch (2026-12-03/04), each with evidence
  under `docs/evidence/`: incremental validation, visible-page-first
  pagination, byte budgets for measured lines and page pictures, parser
  fuzzing with sanitizer and hardened-container CI jobs and an SBOM (a new
  seventh `fuzz` CTest suite), and long-document measurements at 1,067-10,000
  pages (keystroke P50 7.6 ms at 10,000 pages; peak memory about 2.8 GiB,
  still linear in pages). Accessibility proof, Windows signing and
  collaboration semantics remain open.
- Layouts are now kept in copy-on-write chunks, so a copy is nearly free and a
  composition can continue from a copy while the view keeps the original: the
  groundwork for paginating on a worker thread, which is not done yet.
  Edits that leave later lines in place take them over in whole chunks.
  See `docs/evidence/2026-12-04-shareable-layout.md`.
- 0.6.23 was released on 2026-12-04 (tag v0.6.23, commit 9f109cf).

## 0.6.22 checkpoint

- RTF tables: Word's RTF tables open as editable tables with merges across and
  down, column widths, shading, borders, vertical alignment, heading rows and
  row heights, and are saved the way Word writes them. Word 16.0.20625 read an
  exported table back with the same cells, merges and formatting. Nested tables
  are flattened. RTF bulleted and numbered lists (with levels) and inline PNG and
  JPEG pictures now open and save too, and Word read them back; notes, fields
  and floating pictures remain unsupported. See
  `docs/evidence/2026-12-04-rtf.md`.
- ODT: lists (with levels and Word-style indents), inline PNG pictures, and
  footnotes and endnotes as one-line plain text now open and save. Word
  16.0.20625 read back the labels, picture size and notes. See
  `docs/evidence/2026-12-04-odt.md`.
- Markdown: nested lists (mixed bullets and numbers, nine levels), inline code
  and fenced or indented code blocks now open and save. See
  `docs/evidence/2026-12-04-markdown.md`.
- HTML and MHTML: tables open and save as editable tables with merged cells,
  heading rows and column widths; nested tables are kept as text, and borders
  and shading are not saved. Word 16.0.20625 read an exported table back. See
  `docs/evidence/2026-12-04-html-tables.md`.
- WPS: Microsoft Works documents (Works 2 for DOS to Works 9) open as editable
  copies through libwps, keeping text, formatting, lists and page setup;
  omitted parts are named in the import warning. Kingsoft `.wps` files are
  Word documents and use the DOC or DOCX reader. Nine real Works samples were
  checked; Works 8/9 and Kingsoft-made files were not. See
  `docs/evidence/2026-12-04-wps.md`.
- Form controls and editing restrictions: rich text, plain text, check box,
  drop-down list, combo box and date content controls; Word's read-only,
  comments, tracked-changes and forms protection; regions everyone may edit.
  Protected Word documents now open with their restrictions instead of
  read-only. Word 16.0.20625 read back a Word-made form after export and after
  filling it in. Legacy form fields and data binding are not handled. See
  `docs/evidence/2026-12-04-forms.md`.
- The interrupted ODT/OTT adapter is integrated with desktop and CLI dispatch.
  Nine ODT tests and desktop open/edit/save/reopen passed on Windows ARM64.
  Two regressions cover partial underline inheritance and disabling double
  underline. The 114 original DOCX inputs round-trip without warnings or
  layout errors. A Word-generated multilingual ODT converts with explicit
  warnings for omitted structures. Fresh Word COM and WSL checks are blocked
  by access denied in this session. See
  `docs/evidence/2026-12-02-odt-checkpoint.md` for scope and validation limits.
- RTF and Markdown can be opened, edited and saved from the desktop editor.
  Unsupported import features report warnings and open as copies. Export
  refuses unsupported model features before writing to the destination.
  Word found all 67 expected text lines after RTF-to-DOCX conversion and all
  four targeted lines after RTF export. Structural limits remain.
  All six Windows CTest suites passed and 114 original DOCX round-trips
  completed without warnings.
- Picture replacement and DPI-based compression are available in Format.
  Both are undoable and preserve the selected picture's size and floating
  placement. Compression only applies if the PNG payload gets smaller.
  The desktop test reopens compressed pictures in WFG and DOCX. All six
  Windows CTest suites passed and 114 DOCX fixtures reported zero warnings.
- DOCM and DOTM open as warned copies and save back to their corresponding
  formats for an unchanged package or a uniquely mapped plain-text edit.
  VBA parts stay inert. Tests use synthetic macro bytes and check that payloads,
  relationships and content types survive. Two Word-generated macro-enabled
  containers without VBA projects survived byte-for-byte saves. Word
  16.0.20625 reopened both with macro execution disabled and exported four
  pages each. Reopen with actual VBA projects remains unverified.
  Windows and Ubuntu ARM64 passed all six CTest suites. The 114 original
  DOCX round-trips still report zero warnings.
- The desktop editor and fidelity CLI now share document-format dispatch.
  TXT supports automatic or explicit encoding on open and preserves the
  encoding, byte-order mark and line endings on export. Unsupported controls
  warn on import. Invalid input and unrepresentable output fail without
  replacing the open document or destination file.
  All six Windows CTest suites passed, and the original 114 DOCX fixtures
  round-tripped with zero warnings.
- Mixed-spacing table rows now paginate each cell at its own line boundaries
  with aligned borders across fragments. One Word fixture went from a render
  error to matching the five-page reference. Exact word placement still
  differs. See `docs/evidence/2026-12-02-mixed-spacing-table-rows.md`.
- The [0.6.22 compatibility ledger](docs/compat/0.6.22.md) tracks the full
  release scope and its current evidence.

## In 0.6.21

- Ordinary table rows can continue onto later pages and leading headers repeat.
  DOCX and WFG23 represent the row and header properties. Five controlled Word
  comparisons match word pagination. PDF placement differences remain. See
  `docs/evidence/2026-12-02-table-pagination.md`.
- Detected opaque DOCX content can survive unchanged export byte for byte. A
  controlled edit to uniquely mapped plain text preserves the opaque payloads
  and relationships. Tests cover exact saves, a safe edit, rejected ambiguous
  edits and undo. Microsoft Word reopened the source and controlled edit and
  exported four pages for each. Formatting and paragraph-mark revisions use
  the guarded DOCX path. Broader edit coverage and automated repair-prompt
  detection remain open. See `docs/evidence/2026-12-02-opaque-docx-preservation.md`.
- The expanded corpus adds 400 inputs across 20 scenario families. Word
  16.0.20625 produced 396 checksum-verified references on the first pass and
  four on retry. There are now 514 verified references including the original 114.
  All 514 completed PDF geometry comparison, with 405 matching Word's page
  count. The three-resolution pixel comparisons covered ten targeted fixtures.
- Floating pictures have basic body wrapping and an editable placement command.
  Word comparisons show remaining line breaking and pagination differences.
  See `docs/evidence/2026-12-02-floating-pictures.md`.

## In 0.6.20

- Cell padding (four sides), top/centre/bottom vertical alignment, and automatic,
  minimum/exact row heights in Table → Cell and row properties, with grouped undo.
  DOCX resolves inherited geometry; WFG22 stores the additions. Old native files
  retain their legacy defaults and remain readable.
- Word-measured fixes: imported table defaults, row-shared vertical insets, the
  synthetic 8 pt gap after tables, and an over-reserved three-line widow tail
  that prevented Word's valid 3+2 split of five-line paragraphs. Exact row
  overflow is clipped while the text remains editable. Narrow padded cells wrap.
- Evidence and limits: `docs/evidence/2026-12-01-table-geometry.md`. Rows remain
  unsplit, and full Word visual parity is not certified.
- All six suites pass on Windows and Ubuntu ARM64; 114 corpus round-trips have
  zero warnings. Matching Word page counts rise 111→112/114; median document
  baseline p95 falls 3.3005→1.8355 pt. One note/table document worsens and remains
  explicitly recorded in the evidence.

## In 0.6.19

- Paragraph spacing now overlaps inside each visible table cell, extending the
  body fix from 0.6.18. Row measurement uses the same gap as text placement.
  Contextual spacing and covered empty merge paragraphs are respected.
- WFG21 unchanged. Word evidence and limits:
  `docs/evidence/2026-11-30-cell-paragraph-spacing.md`.
- Verification: six suites pass on Windows/Ubuntu ARM64; 114 corpus round-trips
  have zero warnings and unchanged geometry. Two targeted Word fixtures improve
  mean baseline p95 from 51.602 to 11.603 pt. Cell positioning remains partial.

## In 0.6.18

- Body paragraph spacing overlaps as in Word: the larger of the preceding after
  and following before spacing wins. The first paragraph retains its before
  spacing. Keep groups reserve the same gap; incremental pagination keys include
  it. Contextual spacing applies before overlap. Table cell spacing is unchanged.
- Native format remains WFG21. Evidence and limits:
  `docs/evidence/2026-11-30-body-paragraph-spacing.md`.

## In 0.6.17 (since 0.6.16)

Release notes: `docs/releases/v0.6.17.md`. Version 0.6.17 / `0.6.17-preview`.

- **Word fidelity framework (PRs #78 and #80):**
  Word references from Word's own PDF export, a headless CLI (render-pdf, render-png,
  inspect-layout, inspect-package), visual and layout comparison and a DOCX feature matrix
  with eight separate levels (`docs/compat/docx-matrix.json`). Fixed from its measurements:
  font faces (Arial no longer Arial Narrow, Aptos no longer Aptos Display, cloud fonts
  found), Word's line heights, spaces hanging at line ends, ligature text in PDFs. On 114
  documents against Word 16.0.20625: same font 3% → 99.9%, line starts 53% → 99%, words on
  the same page 96% → 97%; 107 of 114 have Word's page count, before and after. Vertical
  drift is the main gap; no feature is round-trip certified.
  See `docs/evidence/2026-11-28-word-fidelity-harness.md`.
- No native format change: WFG21 is unchanged; a new one would need WFG22.
- Evidence: `docs/evidence/2026-11-28-word-fidelity-harness.md`; release benchmark in
  `docs/evidence/2026-11-29-release-0.6.17.md`.

## In 0.6.16 (since 0.6.15)

Release notes: `docs/releases/v0.6.16.md`. Version 0.6.16 / `0.6.16-preview`.

- **Unequal page margins:** top, bottom, left and right margins are kept apart, for the
  document and each section. Word files used to show every margin at the top margin's
  value, with a warning; now their text area, headers and footers sit where Word puts
  them, and DOCX export writes each side. Set them in Page setup → Margins: custom…
  (centimetres); the presets still set all four. Headers and footers stay halfway into
  the top and bottom margins, so Word's own header distance isn't kept.
- **Underline styles:** Word's double, thick, dotted, dashed and wavy underlines are drawn
  as such, kept in DOCX and native files, and chosen in Format → Underline style. Heavy
  and long variants map to the nearest; dot-dash and words-only underlines are
  approximated with a warning. They used to be single lines with a warning. Copy and paste
  carry dotted, dashed and wavy underlines.
- **All caps and small caps:** Word's `caps` and `smallCaps` are shown as capitals (small
  caps as capitals at 80% of the size, synthesised, as no small-caps font feature is
  used), kept in DOCX and native files, and set in Format → All caps (Ctrl+Shift+A, as in Word) and
  Small caps (no shortcut: Word's Ctrl+Shift+K is Insert link here) or the Text panel. The text stays as typed, so search and
  copy see the original letters; a letter whose capital is two letters (ß) stays as
  typed. They used to be dropped with a warning (or kept unshown in styles). Copy and
  paste carry them as CSS text-transform/font-variant.
- Native format WFG21 is written only for documents with unequal margins, underline
  styles or capitals; it needs this newer reader.
- Evidence: `docs/evidence/2026-11-28-margins-underlines-capitals.md`.

## In 0.6.15 (since 0.6.14)

Release notes: `docs/releases/v0.6.15.md`. Version 0.6.15 / `0.6.15-preview`.

- **First-page headers and footers:** Word's "different first page" header and footer
  text is shown on the first page, kept when saving as DOCX, and can be edited in the
  Header and footer dialog. It used to be dropped with a warning.
- **Dashed, dotted and double table borders:** drawn as such (they used to be single
  lines with a warning), kept in DOCX and native files (WFG20), and chosen in Table
  borders. Other Word styles (wavy, triple, 3-D...) still warn and are drawn as single
  lines.
- **Diagonal cell borders:** Word's diagonal lines across a cell are drawn and kept in DOCX
  and native files (WFG20) instead of being dropped with a warning. They can't be set in
  Wordforge yet.
- Native format WFG20 is written only for documents using these; it needs this newer
  reader.
- Evidence: `docs/evidence/2026-11-27-first-page-headers-border-styles.md`.

## In 0.6.14 (since 0.6.13)

Release notes: `docs/releases/v0.6.14.md`. Version 0.6.14 / `0.6.14-preview`.

- **Bookmarks, even-page headers and cell borders:**
  - Word bookmarks are read and saved as places or named ranges. Saving a document with
    bookmarks as DOCX no longer fails.
  - Even-page headers and footers are shown with Word's "different odd and even pages"
    switch, and can be edited in the Header and footer dialog.
  - Each side of a table cell can have its own line, from the cell, the table and the
    style's regions.
  - All 114 Word documents in the corpus now open without the import-limitations dialog,
    up from 88.
  - Native format WFG19 is written only for documents using these; it needs this newer
    reader.
  - Evidence: `docs/evidence/2026-11-26-bookmarks-even-headers-cell-borders.md`.

## In 0.6.13 (since 0.6.12)

Release notes: `docs/releases/v0.6.13.md`. Version 0.6.13 / `0.6.13-preview`.

- **Word table styles** applied on import (PR #59).
- **Word's style defaults kept** instead of warning on every DOCX (PR #61).
- **Contextual spacing and character spacing:**
  - Covered through styles, direct formatting, WFG18, DOCX both ways, layout and the
    Format panel.
  - 74 of 114 Word documents now open without the import-limitations dialog, up from 51.
  - Evidence: `docs/evidence/2026-11-24-contextual-character-spacing.md`.
  - WFG18 needs this newer reader.
- **List levels and numbering definitions:**
  - Nine list levels, each with its own format (1, a, A, i, I, bullets, none), label template
    (`%1)`, `%1.%2.`) and start.
  - Separate Word lists number separately, and nested levels restart under each parent.
  - Increase and Decrease indent move a list item between levels.
  - 88 of 114 Word documents now open without the import-limitations dialog.
  - Evidence: `docs/evidence/2026-11-24-list-levels.md`.

## In 0.6.12 (since 0.6.11; performance only)

- **Per-paragraph pagination keys and in-place checkpoints (PR #57):** a keystroke's
  layout no longer hashes every paragraph or copies every checkpoint. A 1000-page
  keystroke takes a median of 3.1–3.7 ms instead of about 5.6 ms.
  - Evidence: `docs/evidence/2026-11-23-keystroke-profile.md` (follow-up section).

## In 0.6.10 (since 0.6.9)

- **Widow/orphan control** (PR #44):
  - Covers styles, direct formatting, WFG16, DOCX and the Format panel.
  - Measured reservations work across columns, continuous sections and notes.
  - Evidence: `docs/evidence/2026-11-22-widow-orphan.md`.
- **Superscript/subscript** (PR #45):
  - Covers styles, direct formatting, WFG17, DOCX `vertAlign`, HTML clipboard, menu,
    panel, palette and shortcuts.
  - Drawn at 65% size with offsets that approximate Word's.
  - Evidence: `docs/evidence/2026-11-22-baseline-text.md`.
- **Manual verified Snap promotion workflow** (PR #46). Records: PR #47, `docs/SNAP.md`.

## In 0.6.11 (since 0.6.10; performance only)

- **Incremental pagination (Phase 2A, first slice; PRs #50, #51):** editing re-paginates from the
  checkpoint before the change and reuses the rest once pagination converges.
  - It matches a full-layout oracle across edits, keeps, widow/orphan control, notes,
    tables, sections and random edits.
  - At 1000 pages, layout after an edit takes 3.4 ms instead of 75 ms.
  - Page stamps let the renderer redraw only changed pages: sync after an edit takes
    0.27 ms instead of about 58 ms (`docs/evidence/2026-11-23-page-stamps.md`).
  - Evidence: `docs/evidence/2026-11-23-incremental-pagination.md`.
- **Copy-on-write paragraphs (PR #52):**
  - Copying a document or undo state shares its paragraphs; an edit clones only what it
    changes.
  - At 34,000 paragraphs, a model edit takes about 1 ms instead of 9–13 ms. Undo and redo
    take under 0.01 ms instead of about 20 ms, and peak memory is 36 MiB instead of 126 MiB.
  - Typing in a 1000-page document now spends about 3.7 ms in the editor.
  - Evidence: `docs/evidence/2026-11-23-shared-paragraphs.md`.
- **Incremental word count (PR #53):**
  - `DocumentCounter` recounts only the paragraphs an edit changed, for the status bar
    and the Word Count dialog.
  - A keystroke in a 1000-page document, including the viewport paint, takes about 25 ms
    instead of 95 ms.
- **Page positions in O(1) (PR #54):**
  - Spell-check underlining had been summing every earlier page's height for each line
    (17.6 ms of a 1000-page keystroke).
  - The keystroke now takes about 5.6 ms. The same keystroke takes a median of 181–185 ms in 0.6.10.
  - Evidence: `docs/evidence/2026-11-23-keystroke-profile.md`.

## Verification

- Main 76e32e6 (the 0.6.11 code): all six CTest suites pass on Windows ARM64 Release and
  Ubuntu ARM64 (WSL), and CI passed on PR #54 (2026-11-23).
- Main 56ab612, fresh Windows ARM64 Release build: all six CTest suites pass (2026-11-23).
- Feature code 66ce15f: all six suites pass on real Ubuntu ARM64 (WSL).
- Snap revisions 60/59 passed installed strict-confinement self-tests.
- **Not verified:**
  - No Word automation result for widow/orphan or superscript/subscript.
  - Offscreen tests don't prove screen-reader behaviour or installed-desktop behaviour.

## Not done

- Background pagination, renderer and model copy costs per edit (rest of M2).
- Numbering through styles, row splitting, theme fonts, language and OpenType controls.
- Border styles other than single, dashed, dotted and double lines; setting a cell's own
  borders in the editor.
- Fuller DOCX fidelity (formatting revisions, unknown body content is omitted with
  a warning, notes and comments are plain text).
- Balanced columns.
- Accessibility proof and code signing.

This is a developer preview, not a production Word replacement.
