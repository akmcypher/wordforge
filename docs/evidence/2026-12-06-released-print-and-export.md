# Printing and PDF export without every page's glyphs (0.6.24)

## Finding

Since bounded layout, the editor keeps glyphs and caret stops only for pages near the
view. Printing, PDF export and the table of contents did not use that. Each composed the
whole document again with every line's glyphs, which is the memory bounded layout had
removed:
- Exporting 1,067 pages took committed memory from 186 to 330 MiB.
- Exporting 5,334 pages took it from 408 to 1,063 MiB.
- Exporting 10,000 pages took it to about 1.8 GiB.
The memory stayed committed after the export. The PDF links and bookmarks used every
line's caret stops at once.

## Change

- **PDF export (`page_export.cpp`):** a new `renderPdf(engine, document, layout)` draws a
  layout with released lines.
  - Each released page is restored just before it is drawn, then released again, so only
    one page's glyphs are held at a time.
  - Bookmark placement and link targets are found up front from line ranges, which
    released lines keep.
  - Bookmark points and link rectangles are computed for each page while it is restored.
  - The renderer keeps no page pictures beyond the one being drawn.
  - The output is the same PDF, byte for byte.
- **Export and print (`PageView`):** both now draw from the view's own layout when it is
  complete, restoring each released page and releasing it again. This avoids composing
  the document a second time.
  - Pages the view keeps are drawn as they are.
  - While pagination is still running, or input-method text is shown, they compose the
    document once without glyphs instead.
- **Table of contents:** page numbers come from a composition that keeps no glyphs. Only
  each line's paragraph and page are needed.

## Tests

- **`Rendering.PdfFromReleasedLinesEqualsTheFullComposition`:** a document of 241 paragraphs
  (more than four pages) with a jump link to a late bookmark, a web link that wraps, and a bookmark in a table
  cell.
  - Its PDF from released lines equals, byte for byte, the PDF from a full composition.
  - Every page is released again afterwards.
  - A layout of another document is refused.
- **`DesktopTest::longDocumentsArePrintedAndExportedFromTheShownLayout`:** with 3,000
  paragraphs, about 100 pages:
  - Export PDF equals the PDF of a full composition.
  - Printing the last two pages succeeds.
  - The shown layout keeps its generation and the same released pages, and editing
    continues.
- **Mutation checks:**
  - Releasing a page before its links and bookmarks are placed fails the rendering test.
  - Printing without releasing pages again fails the desktop test.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen. `wordforge_desktop_benchmark --pdf N` paginates an
N-paragraph document in the window, then times `exportPdf` and reads committed private
memory (`PrivateUsage`, and its peak `PeakPagefileUsage`). Before is main d5633da built
with the same benchmark, alternated with after, three runs each. The PDF sizes are
equal.

| Pages | Export before | Export after | Committed before export | Peak during export: before → after | Left after: before → after |
| --- | --- | --- | --- | --- | --- |
| 1,067 | 3.23–3.25 s | 3.19–3.21 s | 187 MiB | 329–330 → 205–209 MiB | 326–330 → 187–209 MiB |
| 5,334 | 16.5 s | 15.9–16.0 s | 408–409 MiB | 1,063 → 429–443 MiB | 1,063 → 421–443 MiB |
| 10,000 | 30.7–39.0 s | 33.5–38.0 s | 648–1,562 MiB | 1,786 → 695 MiB (first run) | 1,290–1,765 → 675–686 MiB |

- **Memory:** at 5,334 pages, exporting now adds about 35 MiB instead of 655.
- **10,000 pages:** in the second and third runs, pagination itself had already peaked
  above the export (1.2–1.6 GiB), so only the first run shows the export's peak. What
  stays committed afterwards fell from 1.3–1.8 GiB to 0.69 GiB in every run.
- **Time:** unchanged. Restoring a page shapes its lines once, as the full composition
  did. A first attempt composed the document again without glyphs before restoring each
  page, which shaped everything twice. It took 1.8 times as long (29 s at 5,334 pages)
  and was dropped.
- **Not measured:** printing has no benchmark. It rasterizes each page at up to 300 dpi
  and now restores pages the same way as export.

## Still not done

- **Export time is linear:** 16 s for 5,334 pages, on the interface thread.
- **Memory is still linear:** about 77 KiB per page stays committed after pagination at
  5,334 pages (408 MiB), for the document model and released line geometry. A compact record for
  released lines is the next item.
- **Spelling and image-decode caches:** these still have no byte bounds.
