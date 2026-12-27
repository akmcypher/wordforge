# Tables in headers and footers (2026-12-28)

Until 0.6.32 a table in a header or footer became lines of text, with a warning. It is now a
table in the model, on the page, in the editor and in both file formats.

## What works

- **Reading:** a header's tables are read by the same code as the body's: table styles, borders,
  fills, margins, row heights, vertical alignment, merged cells, and tables inside cells up to 8
  deep. Page numbers, pictures and content controls' text in cells are kept.
- **Layout:** a header with tables is laid out as a small document of its own by the same engine
  as the body. A tall one moves the text, as other headers do.
- **Editing:** double-click the header, then use the table commands as in the text: insert, rows
  and columns, merge and split, widths, borders, shading, cell properties, Tab between cells.
- **Writing:** DOCX, and WFG31 (`docs/WFG_SCHEMA.md`), which is written only for these documents.

## Compared with Word

Eight generated documents (two cells with a page number; a footer; a tall table; merged and
shaded cells; exact and minimum row heights; a nested table; two tables between lines; only a
double bottom line, and wrapped text) were laid out by Microsoft Word on Windows with
`tools/fidelity/word-reference.ps1`, and by Wordforge. Two pages each.

| | Wordforge against Word |
| --- | --- |
| Page counts | 8 of 8 the same |
| Baselines, whole page | 0.3 pt apart at most |
| Words in headers and footers, sideways | 1.3 pt apart at most |

Word also laid out the same eight documents after Wordforge had opened and saved them: the same
page counts, and the same distances from Wordforge's own pages.

The 114-document corpus is unchanged against Word (113 page counts the same). None of its
documents has a table in a header, so it only shows that nothing else moved.

## Limits

- As in the body, a table is as wide as the text: a narrower or indented one is stretched.
- A table with more than 10 columns, or too many for the page's width, becomes lines of text,
  with a warning.
- A table cell without any cell margins in the file, not even in the default table style that
  Word always writes, gets Word's usual ones.
- Tracked changes to a header's tables are shown as accepted, with a warning.
- Lists, links, VML watermarks and fields other than page numbers are still not kept there.
