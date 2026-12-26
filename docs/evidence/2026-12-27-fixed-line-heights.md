# Fixed line heights and baselines (2026-12-27)

Word's "Exactly" and "At least" line spacing was replaced with a multiple of the font's
height, with a warning, so lines and page breaks moved and saving lost the setting.

## What Word does

Measured from Word 16.0.20625's own PDF export (compatibility mode 15): 44 paragraphs of three
lines, one per page, in Arial 12, Aptos 12, Calibri 11 and Times New Roman 20, single spaced,
exact at 8, 12, 14.4, 20, 30 and 45 pt and at least 8, 20, 30 and 45 pt, each followed by a
single-spaced Arial line.

- **Exactly:** the line has that height and its baseline is four fifths of the way down,
  whatever the font and size.
- **At least:** the larger of the two heights; the extra room is above the text.
- **Single spacing:** the font's external leading is also above the text. Wordforge kept it
  below, which `2026-11-28-word-fidelity-harness.md` listed as unverified.

## What changed

- `ParagraphFormat::lineHeight` (a rule and twips, four bytes in padding) beside
  `lineSpacing`, in the style cascade under the line spacing field. Set them with
  `setLineMultiple()` and `setLineHeight()`.
- Layout follows the rules above. External leading moved from the descent to the ascent.
- DOCX, .doc, RTF and ODT read and write both rules; WFG27 stores them.
- "Line spacing: custom…" dialog; the panel shows Custom… for a fixed height.
- A line taller than the writing area of its own section, or of its table cell, fills it. The
  document keeps its height; only layout limits it, so it survives saving and comes back when
  the page grows. Imported copies say so once. In rows that cannot be split (repeated headers,
  merged rows) such lines fall back to the font's own height if the rows would not fit.
- A picture taller than an exact line is cut off at the line's top.

## Result

| Rule | Largest difference from Word before the leading moved | After |
|---|---|---|
| Single | 0.92 pt | 0.08 pt |
| Exactly | 0.42 pt | 0.10 pt |
| At least | 0.92 pt | 0.08 pt |

The largest of the first baseline, both pitches and the next paragraph's baseline. Word's PDF
rounds positions by about this much.

## Verification

- All seven CTest suites pass on Windows ARM64 (Release, offscreen), with new tests for layout,
  DOCX, native, RTF, ODT, .doc and the dialog, and a frozen WFG27 migration fixture.
- The 114-document Word corpus still converts without warnings. None of its documents uses a
  fixed line height; the measurement document above does.
- **Saved file in Word:** the measurement document, saved by Wordforge and exported again by
  Word, has every baseline where the original has it (0.00 pt difference in all 44 cases).

## Review of the first version (d3dfa27)

A review found four regressions, fixed before merging, each with a regression test:

| Finding | Cause | Now |
|---|---|---|
| RTF, ODT and .doc files with a 750 pt exact line did not open | Only DOCX import limited heights; layout refused the rest | One rule in layout for every format, native files, paste and page changes |
| A 400 pt line became 251 pt because another section was shorter | DOCX import used the shortest section in the document | Each line uses its own section; values are never changed |
| An ODT child style's exact 20 pt became its parent's 30 pt minimum | The two attributes were merged as separate properties | Either replaces the other; 16 combinations tested through default, named and automatic styles |
| RTF `\sl-2147483648` overflowed | Absolute value taken before the range check | The signed value is checked first |

Measured in Word 16.0.20625: an 800 pt exact line gets a page of its own with its baseline
640 pt down, in the body and in a cell; in an exact 20 pt line only the bottom 16 pt of a
picture shows; letters taller than an exact line are not cut off. Wordforge's PDFs of the same
files agree within 0.1 pt, apart from the limits below.

## Limits

- Where Word would push the text of an oversized line off the page, Wordforge keeps it inside
  (400 pt on a page with 251 pt of room: Word's baseline is 320 pt down, Wordforge's 248).
- HTML export writes single spacing for a fixed height.
- Fonts with a typographic line gap (USE_TYPO_METRICS and a gap above 0) weren't measured.
