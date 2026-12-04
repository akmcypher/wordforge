# HTML tables, 2026-12-04

- **Import:** HTML and MHTML tables open as editable tables. Rows and columns are capped at
  Wordforge's limits of 1000 and 10. The import keeps merges from `rowspan` and `colspan`,
  `thead` rows as heading rows, and column widths given as lengths or percentages (kept as
  relative widths). Covered cells keep one empty paragraph. A table nested in another table,
  or one past the limits, keeps its cells' text as body paragraphs. Qt's empty block after a
  table is kept only where Wordforge needs a body paragraph: between two tables and after a
  final table.
- **Export:** tables are written as `<table>` with `thead`/`tbody`, `rowspan`, `colspan`
  and percentage widths on the first row. The guarded export reopens its own output and
  refuses to save if any cell, merge, heading row or width ratio would change. It also
  refuses tables with borders, shading, padding, row heights or other cell formatting,
  which HTML export does not preserve.

## Evidence

`HtmlFormat.OpensAndSavesTablesWithMergedCellsAndHeaderRows` opens a 4×2 table with a
heading row, a cell merged down and one merged across, 25%/75% widths and a line break in a
cell. It also opens a second table straight after the first, and a nested table. The test
checks the grid, merges, widths, every paragraph's text and cell, and the body paragraphs
around the tables. It then saves as HTML and MHTML, reopens both and compares, and checks
that a shaded table is refused.

Microsoft Word 16.0.20625 opened the exported HTML (set `WORDFORGE_HTML_TABLE_EXPORT`) and
read two tables, 4×2 and 1×1, with all cell text in place:
`2026-12-04-html-tables-word-readback.json`.

Not covered: table and cell borders, shading, captions, nested tables, and pictures in HTML.
