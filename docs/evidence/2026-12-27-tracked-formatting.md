# Tracked formatting changes (2026-12-27)

Wordforge dropped Word's tracked formatting (`w:rPrChange`, `w:pPrChange`) with a warning, and
formatted text without recording it while Track Changes was on.

## What Word does

Measured with Word 16's own tracked changes:

- A change stores the whole formatting from before it. Formatting the same text again keeps
  that first formatting and names the latest reviewer. A paragraph format put back as it was
  is no longer a change.
- Text keeps its new look and its own colour. The line gets a black bar halfway across the
  left margin (36 pt from the edge with a 72 pt margin).
- In an empty paragraph, the change of the paragraph mark's font is stored in `w:pPr/w:rPr`.

## What changed

- `Run::formatChange` and `Paragraph::formatChange` hold the revision and the formatting before
  it. What the old formatting did not set follows the styles, also when a style is edited.
- With Track Changes on, character and paragraph formatting, styles and Clear formatting are
  recorded. New paragraphs (Enter, page breaks, pasted ones, tables of contents) are not.
- Next change goes through a paragraph's text first, then selects the whole paragraph for its
  own format. Accept and Reject work on the selection, the change at the caret, or everything.
- Lines with any tracked change show a grey bar where Word has its black one, also in PDFs.
  Resting the pointer on a change tells what it is, who made it and when.
- DOCX reads and writes both kinds. WFG30 stores them, only when used. HTML, Markdown, RTF, ODT
  and .doc still refuse documents with tracked changes.
- Under a tracked change of a paragraph's style, the saved DOCX gives text only its own
  formatting; otherwise rejecting the style in Word left the new font on the text.
- Tracked changes to tables were dropped without a warning; they now have one.

## Result

Eleven documents tracked by Word (bold, several properties, set back, alignment, heading, bullet,
formatted insertion and deletion, style and colour, character style, two reviewers) were opened
and saved by Wordforge, then opened in Word again. Compared with the originals:

- 8 of 11 list the same revisions. In the other three, the text is the same: two leave out the
  paragraph mark (below), and the bullet's indent is written in another way.
- Reject All gives the same text and paragraph formatting in all 11. Accept All does in 9; the
  other two differ only in the font of a paragraph mark.

The 114-document corpus compares with Word as before. This was run on Windows ARM64.

## Limits

- The formatting of a paragraph mark is kept only in empty paragraphs, and so is its change.
- Tracked paragraph marks, and tracked changes to tables, sections and styles, are not editable.
- In headers and footers, formatting changes are shown as accepted, with a warning.
- Page breaks, links and notes' own formatting are not recorded as formatting changes.
