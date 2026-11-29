# Unequal margins, underline styles and capitals (2026-11-28)

Three Word formatting gaps of 0.6.15: every margin was shown at the top margin's value,
underline styles were single lines, and all caps and small caps were dropped.

## What changed

- **Unequal page margins (PR #74):**
  - `PageStyle` keeps `marginTop`, `marginBottom`, `marginLeft` and `marginRight`, with
    `contentWidth()`/`contentHeight()`, `setMargins()` and `PageStyle::uniform()`.
  - Layout starts text at the top margin, ends pages at the bottom one and offsets lines
    by the left one. Headers and footers sit halfway into the top and bottom margins.
  - DOCX reads and writes each `w:pgMar` side, for the document and each section; the old
    "margins were equalised" warning is gone. Page setup → Margins: custom… sets each
    side in centimetres; untouched sides keep their exact value.
- **Underline styles (PR #75):**
  - `UnderlineStyle` (single, double, thick, dotted, dashed, wavy) on characters and
    styles. The renderer draws each; Word's heavy and long variants map to the nearest,
    dot-dash and words-only are approximated with a warning.
  - Format → Underline style; Ctrl+U goes back to a single line. Clipboard HTML carries
    the style.
- **All caps and small caps (PR #76):**
  - `caps` and `smallCaps` on characters and styles, with a `CapsField` direct bit.
  - The shaper shows the run's letters in capitals using same-length case mappings only,
    so text indices stay aligned (ß stays as typed). Small caps are capitals at 80% of the
    size, synthesised; the font's `smcp` feature isn't used. The stored text is unchanged.
  - DOCX reads `w:caps`/`w:smallCaps` in runs and styles (they were kept unshown in
    styles and dropped with a warning in runs) and writes them in schema order.
  - Format → All caps (Ctrl+Shift+A) and Small caps (no shortcut: Ctrl+Shift+K is Insert
    link), Text panel buttons; clipboard CSS `text-transform`/`font-variant`.
  - Paragraphs without capitals don't copy their text for shaping.
- **Native format:** WFG21 adds the three margin attributes on the root and sections,
  `underlineStyle`, and `caps`/`smallCaps`. It is written only for documents that use
  them. See `docs/WFG_SCHEMA.md`.

## Verification

- **Tests:** all six CTest suites pass on Windows ARM64 (Release, offscreen), and CI passed
  on PRs #74–#76 (Ubuntu x64, Windows ARM64). New tests:
  - `PageMargins.WordUnequalMarginsRoundTrip`, `NativeFormat.UnequalMarginsNeedWfg21Only`,
    `Layout.UnequalMarginsPlaceTextHeadersAndFooters`, `DesktopTest::marginsDialogSetsEachSide`
  - `Underlines.WordUnderlineStylesRoundTrip`, `NativeFormat.UnderlineStylesNeedWfg21Only`,
    `NativeFormat.CharacterStylesKeepTheirUnderlineStyle`,
    `Rendering.UnderlineStylesDrawTheirPatterns`,
    `DesktopTest::underlineStyleCommandsSetAndClearTheStyle`
  - `CapitalText.AllCapsAndSmallCapsShowCapitalsWithoutChangingTheText`,
    `Capitals.WordCapsAndSmallCapsRoundTrip`, `Capitals.StylesWithCapsAreReadNotKept`,
    `NativeFormat.CapitalsNeedWfg21Only`, `DesktopTest::capsCommandsToggleCapitals`
- **Corpus:** all 115 Word documents still open without the import-limitations dialog.
- **Benchmark:** 1000-page keystroke (`wordforge_desktop_benchmark --long`, 32,000
  paragraphs, 50 keystrokes), alternating runs of 0.6.15 (a452901), 9faf6f4 (margins),
  50819f1 (underlines) and this branch, with the machine at 100% CPU from another build.
  Not measured reliably: medians ranged 4.9–16.8 ms and P95 7.5–60 ms across runs of the
  same build. The least loaded round gave 0.6.15 4.86 ms, margins 5.21, underlines 5.23
  and 0.6.16 5.31 ms median. No regression stood out, but a 5–10% difference can't be
  ruled out under this load.
- **Not verified:** saved files weren't opened in Word, and the drawn underlines and
  capitals weren't compared with Word's rendering.
