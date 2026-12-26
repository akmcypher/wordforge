# Tables inside table cells (2026-12-27)

Wordforge flattened a table inside a cell into plain paragraphs of that cell, on screen and in
the saved file.

## What Word does

Measured from Word 16.0.20625's PDFs of generated documents:

- A nested table starts right below the line before it. The space after that paragraph, and
  the space before the paragraph that follows the table, count in full.
- It fills the width between the cell's paddings, and its horizontal borders take up their
  width as in any table.
- Word asks for a paragraph at the end of every cell. When a nested table comes right before
  it and it is empty, it takes no height, whatever its font or spacing.
- A nested table breaks across pages between its rows and inside a tall one. The borders above
  the outer and the nested row are drawn again on the next page. A piece also needs room for
  the nested border below it.

## What changed

- `Table::parent`: the cell a table is in. Tables can be 8 deep; deeper ones in a DOCX are
  flattened, with a warning. Rows, columns, merging, splitting, borders, shading, widths and
  removal work in either table, and a table moves or goes with the cell that holds it.
- Insert > Table works inside a cell.
- DOCX reads and writes nested tables, also inside content controls. WFG29 stores them, only
  when used.
- HTML, MHTML, Markdown, RTF, ODT and .doc refuse to save such a document rather than lose
  the inner table. Opening nested tables from RTF and HTML still flattens them.
- A blank line keeps the font size of its paragraph mark in DOCX, which gives it its height;
  before, it took the style's.

## Result

Sixteen generated documents: tables 2 to 9 deep, rows and pages breaking, a row taller than a
page, merged cells, header rows, exact and minimum heights, thick borders, spacing, narrow
cells and content controls. Every page count is as in Word:

| Largest vertical difference from Word | Shown by Wordforge | Shown by Word, from the file Wordforge saved |
|---|---|---|
| Fourteen documents | up to 0.27 pt | 0.00 pt |
| Nine deep (the ninth flattened) | 1.13 pt | 1.08 pt |
| A nested row across pages, with text of different sizes side by side | 31 pt | 0.00 pt |

In the last one Word ends each cell's text on the first page where it fits; Wordforge cuts a
nested row at a height that is between lines in every cell, so up to a few lines move on.

The 114-document corpus (none has nested tables) against Word, before and after: page counts
112 of 114 both times, median vertical error 0.17 pt both times, no document worse by more than
0.3 pt, two better by 1 pt from the blank lines.

Speed, best of three on Windows ARM64 (opening and writing a PDF), 0.6.28 to now: 1,500 tables
1.82 to 1.85 s, 1,000 rows with 4,000 paragraphs 1.16 to 1.17 s.

A test makes 160 random edits to nested tables; after each one the document is valid and the
incremental layout equals a full one.

## Not done

- A nested table always fills its cell: its own width, alignment and indent are not kept, as
  for other tables. With thick borders its text starts up to 2.3 pt left of Word's.
- Header rows of a nested table do not repeat on the next page.
