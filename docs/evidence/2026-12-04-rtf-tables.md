# RTF tables, 2026-12-04

RTF tables are read and written as editable tables instead of being flattened into paragraphs.

- **Import:**
  - Each `\trowd … \cellx` row definition and its `\intbl … \cell … \row` contents become
    one table row. Paragraphs inside a cell keep their formatting.
  - Columns come from the cell edges of every row. A cell wider than the cells above or
    below spans several columns and becomes a merge across, as Word writes one.
    `\clmgf`/`\clmrg` (merges across from older writers) and `\clvmgf`/`\clvmrg` (merges
    down) are read too. Text in a merged cell joins its first cell; empty merged cells are
    dropped.
  - Column widths, cell shading (`\clcbpat`), vertical alignment (`\clvertalc`/`\clvertalb`),
    cell borders (single, double, dashed, dotted, with width and colour), heading rows
    (`\trhdr`), row heights (`\trrh`, at least or exact) and rows that may not split
    (`\trkeep`) are kept.
  - Gaps, padding, autofit and width types are resolved by Wordforge's own table layout
    and ignored silently. Other row and cell words report "Some RTF table formatting was
    ignored".
  - Nested tables, and tables over 10 columns or 1000 rows, are flattened into paragraphs
    with a warning. Text after the last complete row stays as ordinary paragraphs, with a
    warning.
- **Export:**
  - Tables are written as Word writes them: row definitions with padding, heading rows,
    `\trkeep`, row heights, merges down (`\clvmgf`/`\clvmrg`), merges across as one wide
    cell, vertical alignment, cell padding when it differs, borders, shading and `\cellx`.
  - Column widths are relative in Wordforge and are written scaled to the text width.
  - Diagonal cell borders are refused before anything is written.

## Evidence

`tools/fidelity/make-rtf-table-fixture.ps1` had Word 16.0.20625 build
`tests/fixtures/rtf-tables-word.rtf`: a 4 × 3 table between two paragraphs, with a
heading row, column widths of 72, 144 and 216 pt, a merge down (column 1, rows 2–3), a merge
across (row 4, columns 2–3), a shaded cell, a centred cell, a 36 pt exact row and two
paragraphs in one cell. `rtf-tables-word.word.json` records what Word reads from that file.

- `Rtf.ImportsAWordTableWithItsMergesShadingAndRows` checks the import against Word's
  reading. Word's file reports no table warnings; its fonts, styles and language settings
  bring their own.
- `Rtf.TablesRoundTripThroughTheRtfWriter` exports that table and reads it back.
- `tools/fidelity/check-rtf-table-export.ps1` had Word read the exported RTF
  ([readback](2026-12-04-rtf-tables-word-readback.json)). Word found the same cells, text,
  merges, shading, centred cell, 36 pt exact row, heading row and body paragraphs as in its
  own file. Widths were 80.3, 160.65 and 240.95 pt, and the wide cell 401.6 pt: the same 1:2:3
  proportions, scaled to the 481.9 pt text width.
- A first export wrote merges across as `\clmgf`/`\clmrg`. Word read them as a 0.05 pt cell
  beside a wide empty one, so the writer now writes one wide cell.

## Limits

RTF lists, images, notes, fields and section breaks are still not exported. Lists import as plain
paragraphs without their numbers, and pictures, notes and comments are omitted with a warning. Table width types, cell padding on import, text direction and nested tables
are not kept. This is not full RTF compatibility.
