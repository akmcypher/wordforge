# Bounded layout result (0.6.24)

## Change

Before this change every composed line kept its glyph runs and caret stops, so the layout
of a long document grew by every glyph of every page. At 10,000 pages, glyphs and caret
stops took about 750 MiB (see `2026-12-04-compact-layout-memory.md`). Most pages are never
on screen.

- **`keep` option:** `ComposeLimit::keep` (page, paragraph) says which body lines a
  composition keeps with their glyphs. The others are *released* as each page is finished.
  A released line has no glyph runs and no caret stops, but keeps its page, position,
  height, width and text range. Pagination is unchanged.
- **Measurement inputs:** every line records what it was measured with: width, start
  offset, first footnote and endnote numbers, and list label.
- **Restoring lines:** `LayoutEngine::restore` measures released lines again through the
  same code (now `LayoutEngine::measure`, which composition also uses). Composition only
  moves a measured line's x, baseline and page, so the result is the same glyphs and caret
  stops. If a line no longer matches its paragraph, `restore` returns false.
- **Desktop view:** compositions keep the pages in view, two either side, and the
  selection's paragraphs. Edits, background slices, the first screen and the input-method
  fallback all use it. Before painting, placing the caret, moving up or down onto another
  page, or drawing a thumbnail, the view restores those pages. Pages restored this way are
  released again, oldest first, beyond 48 that are not in view.
- **Renderer:** the renderer neither keys nor records a page with released lines. Drawing
  one throws `std::logic_error`, so a missing restore fails visibly instead of showing an
  empty page.
- **Unchanged paths:** printing, PDF export and the table of contents compose in full as
  before.

## Tests

- **`BoundedLayout.ReleasedLinesAreRestoredExactly`:** a 400-paragraph document with lists,
  justified text, tabs, footnotes, a table with a repeated header, sections, two columns
  and a footer is composed keeping only page 3. Pages and baselines equal a full
  composition. After restoring some pages and then all of them, every line equals the
  full composition glyph for glyph (id, cluster, x, advance) and caret stop for caret
  stop. The same holds after releasing everything again and restoring.
- **`BoundedLayout.EditsAndSlicesKeepReleasedLinesRestorable`:** the same document is
  paginated in slices, then edited four times, reusing released lines. After restoring, it
  equals a fresh full composition. Restoring against a different document returns false.
- **Mutation check:** both tests fail when `restore` skips the caret stops.
- **`DesktopTest::longDocumentsKeepGlyphsOnlyNearTheView`:** in the real view, a
  6,000-paragraph document keeps glyphs on fewer than 20 pages once paginated.
  Thumbnails of a middle page and the last page, drawn from restored lines, equal the
  same pages of a full composition pixel for pixel. Ctrl+End restores the caret's page.
  After a thumbnail of every page, at most 68 pages hold glyphs.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen. `wordforge_desktop_benchmark --long N 100`, three
alternating runs each against main 433104e (background pagination). The machine was busier
than during earlier measurements, so absolute times are higher for both builds.

| Pages | Peak memory before → after | Keystroke P50 before → after | Paginated in before → after |
| --- | --- | --- | --- |
| 1,067 | 298.0–298.4 → 199.7–201.1 MiB | 2.45–3.09 → 2.46–2.67 ms | 3,942–4,570 → 3,725–4,676 ms |
| 5,334 | 943.5–944.7 → 463.7–465.0 MiB | 2.70–2.76 → 2.63–2.76 ms | 18,521–18,677 → 18,188–18,616 ms |
| 10,000 | 1,920–1,942 → 1,131–1,143 MiB | 3.49–4.10 → 3.34–3.43 ms | 34,822–35,700 → 34,661–36,773 ms |

- **Peak memory:** falls by 33% at 1,067 pages, 51% at 5,334 and 41% at 10,000.
- **Time:** keystrokes and pagination time are unchanged within noise.

## Still linear, and not done

- **Memory is still linear in pages.** At about 110 KiB per page it is roughly half the
  previous rate. What remains is the document model (about 350 MiB at 300,000
  paragraphs) and the geometry of every line. Each line is larger now: it carries its
  measurement inputs, and the empty run and stop vectors still take their size. A compact
  line record for released lines would lower the rest.
- **Full compositions keep every glyph.** Printing, PDF export and the table of contents
  still do. So do pages kept at composition time, until an edit recomposes them; only
  pages restored for the view are capped.
- **The spelling and image-decode caches** are not bounded by bytes yet.
- **A long pass at the end of pagination.** At 10,000 pages, one event-loop pass while
  paginating takes 0.8–0.9 s. It happens in both builds, so it is not caused by this
  change. It is not yet attributed. (Later attributed to the periodic recovery snapshot;
  see `2026-12-05-recovery-off-thread.md`.)
