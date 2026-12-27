# Editing headers and footers in place (2026-12-28)

0.6.29 showed Word's formatted headers, but the only way to change one was a dialog of plain
text, which removed its formatting. Headers and footers are now edited on the page.

## What changed

- Double-click a header or footer, or choose Insert > Edit header or Edit footer. The page's
  text dims, and typing, selection, fonts, sizes, colours, alignment, line breaks, pictures,
  clipboard and undo work there. Esc, or a double-click in the text, returns.
- The header edited is the one that page shows: its section's, and its first-page, even or
  default kind. A label names it. Every page showing it changes together.
- Insert > Page number and Number of pages add live fields. Each is one character to the caret.
- A plain header becomes a line with a centre and a right tab, and stays where it was.
- Commands with no meaning there (tables, notes, comments, links, breaks, lists) are refused
  with a message in the status bar.
- `core/document/bands.cpp` holds the model: `bandDraft` makes a small document of the header,
  the ordinary `Editor` edits it, and `Editor::setBand` stores it as one undo step.
- The native format is unchanged: the formatted content is WFG28's.

A tab took its height from a fallback font when the text's own font had no glyph for it, so a
line with a tab was too tall. It now uses the text's font, as Word does. This also changes
body text.

## Result against Word 16.0.20625

Ten documents whose headers and footers were edited with this code and saved as DOCX: five
generated (formatting, six-line header and five-line footer, first and even pages, two
sections, a picture) and five from the corpus. Word opened and exported all ten. 40 pages, every
page count equal, the same words on every page, and baselines within 0.20 pt. Horizontal
positions are within 0.4 pt except in the body of 108, whose numbered headings and justified
text, which this change does not touch, differ from Word.

The 114-document corpus against Word, 0.6.31 to now, from the tab height: page counts 112 to
113 of 114, documents within 1 pt vertically 67 to 72, none worse by more than 0.3 pt.

Speed, 1,000 pages: a keystroke in the header takes 1 to 2 ms to store and 18 to 20 ms until
the first pages are laid out. The remaining pages take 2.2 s after it, in the background,
because the header may move the text of any page.

## Verification

`BandEditing.*` cover a converted plain header's position, carets around numbers and pictures,
which section and kind an edit changes, and undo. `headersAreEditedInPlace` drives the window.
`LineBreaking.ATabDoesNotChangeTheLineHeight` covers the tab. All suites and the 114-document
round trip pass on Windows ARM64. All
seven CTest suites pass on local Ubuntu ARM64, with an m143 Skia whose package does not name its
commit (`WORDFORGE_ALLOW_UNTESTED_SKIA`); CI builds with the pinned one.

## Limits

- Tables, lists, links and tracked changes in headers cannot be edited or recorded there.
- Word's own watermarks (VML) are still omitted, with a warning.
- Fields other than page numbers keep their last text.
- No spelling marks in headers.
- A plain header shared by sections of different widths gets the tab stops of one of them.
