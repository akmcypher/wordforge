# Formatted headers and footers (2026-12-27)

Wordforge read a Word header as three pieces of plain text. Its fonts, sizes, colours, second
line and logo were lost, on screen and in the saved file, and a header taller than the margin
did not move the text.

## What Word does

Measured from Word 16.0.20625's PDFs of generated documents:

- A header starts at its distance from the top of the page; a footer ends at its distance
  from the bottom, its last paragraph's space after included.
- When the header is taller than the top margin, the text starts right below it, only on the
  pages that show that header: a first-page letterhead moves page 1, a tall even header the
  even pages. A tall footer ends the text above it in the same way.
- A negative margin means the text does not move.

## What changed

- `PageBand::content`: a header's paragraphs with their formatting and pictures. The left,
  centre and right texts stay beside it for editing as plain text.
- DOCX reads and writes fonts, sizes, colours, alignment, tabs, spacing, several lines, inline
  and placed PNG pictures, and page numbers. A logo shared by several sections is read once.
- Word's page-number gallery, which puts the number in a frame on a blank line, is shown on
  that line.
- Each page has its own top and bottom limits, from the header and footer it shows. At least
  72 pt is left for text.
- Headers and footers are drawn behind the rest of the page, as in Word, so a letterhead
  picture reaching into the text no longer covers it.
- WFG28 (not released) stores them, only when used.
- Header and footer dialog: formatted ones are marked, and keep their formatting unless their
  text is changed there.
- Text that ends exactly at the margin after a right tab, as in Word's Header style, no longer
  wraps because of rounding.

## Result

Nine generated documents (formatting, a tall header and footer, a first-page logo, an aligned
logo, a picture behind the text, a letterhead, a fixed margin, tall even headers, a framed
number), 20 pages, every page count as in Word:

| Largest vertical difference from Word | Shown by Wordforge | Shown by Word, from the file Wordforge saved |
|---|---|---|
| Six documents | up to 0.18 pt | 0.00 pt |
| Formatting | 1.00 pt | 0.00 pt |
| Letterhead | 1.53 pt | 0.00 pt |
| Framed number | 3.35 pt | 3.48 pt |

The framed number is 9 pt on a blank 12 pt line, whose height is not kept; with equal sizes
there is no such difference.

The 114-document corpus against Word, 0.6.28's table layout to now: page counts 112 of 114
both times, median vertical error 0.18 to 0.17 pt, no document worse by more than 0.3 pt, two
with headers better. Documents without formatted headers keep their layout (positions within
0.001 pt).

Speed, 834 pages with a formatted header, footer and "Page x of y": a keystroke takes 1.4 ms, as
with plain ones; an edit that adds pages takes 0.23 s instead of 0.12 s, because every page's
number line is made again.

## Verification

`FormattedHeaders.*` cover round trips through DOCX and native files, pictures surviving an
unrelated edit, tables, blank headers, fixed margins, per-page limits, and that incremental
layout equals full layout after edits and undo. The dialog has a desktop test and WFG28 a
frozen file. All suites pass on Windows ARM64.

## Limits

- Formatting cannot be edited in place; changing the text in the dialog makes it plain.
- Tables in headers become lines of text, with a warning.
- Word's own watermarks (VML) are omitted, with a warning.
- Fields other than page numbers keep their last text and are not updated.
