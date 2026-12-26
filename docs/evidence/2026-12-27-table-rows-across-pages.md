# Table rows across pages (2026-12-27)

A table with a group of merged rows taller than a page, such as a label merged down a long
column, stopped the whole document from opening ("Merged table rows are taller than the
page"). So did a header row taller than a page. Shorter merged groups moved to the next page
whole.

## What Word does

Measured from Word 16.0.20625's PDFs of 22 generated tables (Arial 12, fixed widths,
compatibility mode 15):

- Rows joined by a merged cell break between rows, and inside a row, like any others. The
  merged cell's text flows on beside them, and its last row grows to hold what is left.
- A "don't split" row moves on whole. So does a row in which some cell cannot fit its first
  line.
- The header rows stay together and with the start of the first row below them. A header
  taller than a page starts on a new page, splits and is not repeated.
- A horizontal border takes up its width above its row, the widest along the row counting,
  and the last one below the table. "At least" heights exclude it, exact ones include it. A
  double border counts all three thirds.

## What changed

- Layout places merged groups row by row (`flowRows` in `core/layout/layout.cpp`), with a
  piece of each merged cell on every page or column it reaches.
- Row heights and positions include border widths; borders are drawn inside that space.
- Header rows are kept with the row below. An exact row taller than the page is cut to it.

## Result

| 22 measured tables | 0.6.27 | Now |
|---|---|---|
| Open at all | 17 | 22 |
| Every line on Word's page | 0 of the 14 measured before the change | 22 |
| Largest distance from Word on the page | 137 pt | 0.27 pt |

The Word corpus (114 documents, `run_corpus.py`, 150 dpi), 0.6.26 against this change with the
fixed line heights:

| Measure | 0.6.26 | Now |
|---|---|---|
| Median of each document's 95th percentile vertical error | 2.00 pt | 0.18 pt |
| Documents within 1 pt | 52 | 64 |
| Same page count as Word | 112 | 112 |

Three documents (083, 086, 088) are 0.5-2 pt further off: each already differed before its
table, by a header or a keep rule, and the correct row heights add to it.

Files saved by Wordforge and opened in Word again: 12 of the tables, every line at the same
place as in the original (0.00 pt).

Edited files: four of the tables, with one word changed in Wordforge and saved, have only that
word different in Word.

## Verification

`TableFlow.*` (seven tests) cover each rule, columns, footnotes in split rows, and that
incremental layout equals full layout after edits and undo inside merged groups. All seven
CTest suites pass on Windows ARM64.

## Limits

- A merged group with a header and body rows merged together is not repeated as a header.
- Tables inside table cells are still flattened on import.
- Word's treatment of the bottom border of a row piece at a page's end was not measured.
