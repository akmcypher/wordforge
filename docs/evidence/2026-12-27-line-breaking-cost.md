# The cost of breaking lines (2026-12-27)

## What was slow

The long-document benchmarks used one-line paragraphs, where nothing wraps. A new one,
`wordforge_desktop_benchmark --report [pages] [prose|many|one|merged]`, measures paragraphs of
a hundred words, pages of text with a table on each, and long tables. It showed wrapped text to
be by far the slowest case: 500 pages of prose took 20 s to paginate, and an edit near the
start that moved later text held up typing for 0.94 s.

Layout shaped a line again for every place it could break: about fifteen shapings per line.

A first guess, that drawing a page looked at every table cell in the document, was measured
and was not the cause (29.0 to 27.5 ms per scroll). That scan is gone too, as cells are kept in
page order.

## What changed

The paragraph is shaped once (as before), and each line's end is looked up in those widths.
Only that line is then shaped, with the next longer one unless it is clearly too wide, so the
result is still decided by shaping and not by the estimate. Paragraphs with tabs are laid out as
before, because a tab's width depends on where its line starts.

## Result

Windows ARM64, Release, offscreen, the same machine and documents:

| Prose | 100 pages | 500 pages | 1000 pages |
|---|---|---|---|
| Whole document paginated, before | 4.1 s | 20.2 s | not finished in 100 s with the rest of the run |
| after | 0.56 s | 2.4 s | 4.6 s |
| Longest keystroke near the start, before | 943 ms | 941 ms | |
| after | 110 ms | 115 ms | 113 ms |
| Median keystroke near the start, before | 9.1 ms | 8.9 ms | |
| after | 2.7 ms | 2.9 ms | 3.0 ms |
| Scrolling to another place, before | 50 ms | 88 ms | |
| after | 8.4 ms | 11.6 ms | 11.1 ms |
| First view, before | 210 ms | 263 ms | |
| after | 91 ms | 142 ms | 89 ms |

| 1000 pages with a table on each | Before | After |
|---|---|---|
| Paginated | 13.3 s | 5.1 s |
| Scrolling | 29 ms | 11 ms |
| Keystroke, start / middle / end | 6.5 / 11.0 / 9.4 ms | 4.2 / 8.1 / 6.8 ms |

Peak memory grew by up to 10 MiB at 100 and 500 pages of prose (94 to 104 MiB at 500) and is
the same for the table documents. Plain one-line documents (`--long 30000`) are as fast as
before.

## The layout is the same

`inspect-layout` output (every line's text range, position and glyph runs) before and after,
byte for byte:

- 121 of 121: the 114 Word corpus documents and seven measurement documents.
- 24 of 24 generated documents, 720 paragraphs mixing English, Arabic, Hebrew, Hindi, Chinese,
  Japanese, Thai, emoji, long unbroken words, five fonts, sizes, letter spacing, small caps,
  tabs, justification, indents and narrow columns.

Tests: `LineBreaking.LinesHoldAsManyWordsAsFitInFewShapings` checks that each line holds what
fits, and that a wrapped paragraph takes a few shapings per line.
`DesktopTest::rapidEditsWhilePaginatingEndWithTheFullLayout` types, undoes and jumps about in
wrapped text, merged tables and sections while the rest is paginated in the background, then
compares the result with a full layout.

## What is left

- An edit that moves the rest of the document still takes about 0.11 s before typing goes on,
  for the 20 pages laid out at once.
- Each shaping still prepares the whole paragraph's text, so very long paragraphs cost more per
  line than short ones.
