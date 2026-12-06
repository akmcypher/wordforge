# Compact line records (0.6.24)

## Finding

Bounded layout releases the glyphs and caret stops of lines away from the view, but every
line still had a 280-byte record. A probe composed 160,000 one-line paragraphs (5,334
pages) with every line released and no measurement cache:
- The document model took 181 MiB.
- The layout took 92 MiB, of which the line records were 43 MiB.
About 136 bytes of each line record were the list marker (shaped line and text), the list
label and the inputs it was measured with. The marker is shown only on a list paragraph's
first line, and the label is empty outside lists.

## Change

- **`Line`:**
  - A list paragraph's label and shaped marker are now one shared `LineLabel`, which its
    lines point to (`listLabel`, null outside lists). The marker is shown on the line
    marked as first (`marked`).
  - The measurement inputs stay inline as numbers: the width as a `double`; the starting
    offset and first note numbers as 32-bit values.
  - `marker()`, `markerText()` and `label()` read them.
  - A line record is now 184 bytes instead of 280.
- **Releasing a line:** it points to a variant of the label that keeps the marker's text
  and sizes but not its glyphs. The variant is made once per measurement, so released
  lines of a list still share one record. Restoring points the line back to the
  measured label.
- **Unchanged:** geometry, pagination and drawing are unchanged. Restored lines equal a
  full composition glyph for glyph, as before.

A first version moved all the measurement inputs into a shared record as well. That cost
an allocation per measurement, which a one-line paragraph pays in full. The probe's layout
went only from 92.4 to 89.9 MiB, so that version was replaced.

## Tests

- **`BoundedLayout.LinesShareListLabelsAndReleaseMarkerGlyphs`:** 60 wrapping numbered
  items and a plain paragraph, composed with only the first page kept.
  - The lines of an item share one label.
  - Only the first line shows the marker.
  - Lines outside the list have no label.
  - Released lines keep the marker's text and width but no glyphs.
  - Restoring them gives the full composition glyph for glyph.
  - The record is at most 184 bytes.
- **Existing tests:** `ReleasedLinesAreRestoredExactly` and
  `EditsAndSlicesKeepReleasedLinesRestorable` (lists, justification, tabs, notes,
  tables, sections, columns) still pass, comparing markers glyph for glyph.
- **Mutation check:** releasing without dropping the marker glyphs fails the new test.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen.

**Probe** (160,000 paragraphs, every line released, no measurement cache): the layout
fell from 92.4 to 77.5 MiB, and the line records from 42.7 to 28.1 MiB.

**`wordforge_desktop_benchmark --pdf N`:** committed private memory after the window has
paginated the document. Before is main f520319, alternated with after, three runs each.

| Pages | Committed after pagination: before → after | Export time before → after |
| --- | --- | --- |
| 1,067 | 186.8–187.0 → 183.5–184.0 MiB | 3.25–3.28 → 3.24–3.29 s |
| 5,334 | 407.8–408.7 → 390.6–390.7 MiB | 16.2–16.5 → 16.3–16.4 s |
| 10,000 | 647–654 → 623 MiB | 42–63 → 58–63 s |

- **Saving:** 17–18 MiB at 5,334 pages and 24–31 MiB at 10,000, about 3 KiB per page.
  Documents whose paragraphs wrap over several lines save more, since every line had the
  full record.
- **Export time at 10,000 pages:** this varied in both builds. During the longer runs the
  30-second recovery snapshot was written, which also set the peak (about 1.7 GiB in both
  builds).

## Still linear

Committed memory after pagination is still about 62 KiB per page at 10,000 pages.
- **Document model:** most of it. The probe measured 181 MiB for 160,000 short paragraphs,
  about 1.1 KiB per paragraph.
- **Layout engine:** keeps a 128-byte pagination checkpoint per paragraph.
- **Next steps:** both are larger than the line records were, and are the next places to
  look. Byte bounds for the spelling and image caches are still open.
