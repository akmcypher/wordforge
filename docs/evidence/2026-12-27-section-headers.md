# Headers, footers and page numbers per section (2026-12-27)

Wordforge kept one set of headers and footers for the whole document. A Word file whose
sections have different ones showed the last section's everywhere, and saving it lost the
others. Page number starts and formats were dropped with a warning, and headers were centred
in the margin whatever Word's distance was.

## What Word does

Measured from Word 16.0.20625's PDFs of five generated documents (30 pages) with next-page,
continuous and odd-page sections, title pages, odd and even pages, restarts and formats:

- A page shows the header of the section its first content is in.
- Each kind (default, first, even; header, footer) that a section does not name comes from
  the section before.
- Odd and even follow the number shown, not the page's place in the document.
- A continuous section's restart counts from the page it starts on, though that page shows
  the section before; its title page is then never shown.

## What changed

- `SectionBreak::ownBands`: a section with headers and footers of its own. Documents whose
  sections share one set stay as they were.
- `PageStyle::firstPageNumber`, `pageNumberFormat`, `headerDistance` and `footerDistance`.
- DOCX reads and writes all of them, with a header part per section where they differ. WFG27
  (not yet released) stores them, only when used.
- Header and footer dialog: a switch for sections with their own headers, and page numbering
  of the section the cursor is in. One undo step.

## Result

| Pages with Word's header, footer and number | 0.6.27 | Now |
|---|---|---|
| Shown by Wordforge | 1 of 30 | 30 of 30 |
| Shown by Word, from the file Wordforge saved | 1 of 30 | 30 of 30 |

Three of the documents with one word of the text changed in Wordforge, through a native file and
back to DOCX, have only that word different in Word, except that footers sit 8 pt lower
because their paragraph spacing is not kept.

## Verification

`SectionHeaders.*` cover each rule, inheritance, round trips through DOCX and native files
after an unrelated edit, that shared headers need no WFG27, and that incremental layout equals
full layout after edits, new sections and undo. The dialog has a desktop test.

## Limits

- Header and footer text is still plain: one line of 10 pt text with left, centre and right
  parts. Its size differs from the document's, so baselines are up to 1.9 pt off (more for
  footers with paragraph spacing).
- Odd-page and even-page sections start on the next page, with a warning. Chapter numbers in
  page numbers are not shown.
- .doc export refuses headers, as before; RTF and ODT files hold the document's only.
