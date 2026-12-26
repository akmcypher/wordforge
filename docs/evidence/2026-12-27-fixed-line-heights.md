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
- On DOCX import, a height taller than the page is limited to it, with a warning.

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

## Limits

- A picture in line with text taller than an exact line overlaps the lines above; Word clips it.
- HTML export writes single spacing for a fixed height.
- Fonts with a typographic line gap (USE_TYPO_METRICS and a gap above 0) weren't measured.
