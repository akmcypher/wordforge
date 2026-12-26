# Word theme fonts (2026-12-26)

Word's default documents name their fonts through the theme: body text uses the theme's
minor font and headings its major font (`w:rFonts w:asciiTheme="minorHAnsi"`). Wordforge
showed the right font, but saved its plain name, so the text no longer followed the theme.

## What changed

- `CharacterStyle::themeFont` (and an optional in `CharacterProperties`) says that `family`
  came from the theme's major or minor font. Like a theme colour, the reference counts only
  while the font is still the one it stood for, so choosing another font drops it. It is
  part of the font field of the style cascade.
- DOCX reads it from `asciiTheme` in runs, styles and defaults, and writes the four theme
  attributes Word writes, beside the plain names. They are written only if the document's
  own (preserved) theme still names that font, because Word follows the theme, not the name.
- WFG26 stores `themeFont="major|minor"`, only in documents that use it. 0.6.26 and earlier
  cannot open those.
- The reference takes four bytes that were padding, so a run is no larger than before.
- Layout and rendering are unchanged: the font shown is the same.

## Verification

- **In Word** 16.0.20625 (COM, read-only copies of the first corpus document): the theme's
  body font was changed to Georgia and its heading font to Verdana, then the fonts read back.

  | File | First run | Normal | Heading 1 |
  |---|---|---|---|
  | Word's original | Georgia | Georgia | Verdana |
  | Saved by 0.6.26 | Aptos | Aptos | Aptos Display |
  | Saved by this build | Georgia | Georgia | Verdana |

- **Corpus:** all 114 Word documents convert without warnings, and all 114 saved files keep
  theme font references.
- **Tests:** all seven CTest suites pass on Windows ARM64 (Release, offscreen). New:
  `ThemeFonts.RunsAndStylesKeepTheirThemeReference`,
  `ThemeFonts.AnotherFontOrAMissingThemeDropsTheReference`,
  `NativeFormat.ThemeFontsNeedWfg26Only`, and the frozen WFG26 migration fixture.
- **Benchmark:** `wordforge_desktop_benchmark --long` (32,000 paragraphs), four alternating
  pairs against 0.6.26 (51fd1d9), overlap throughout: opening 27.2–28.9 ms against
  27.4–30.5, keystroke median 1.74–1.91 ms against 1.77–1.98.

## Limits

- Wordforge can't edit the theme or pick a theme font itself; it keeps the ones it reads.
- A theme's East Asian and complex-script fonts aren't used for display. Text that took its
  Latin font from the theme is saved with all four theme references.
- One document was checked in Word.
