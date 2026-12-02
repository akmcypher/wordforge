# Floating pictures and text wrapping

The current implementation has explicit point offsets, page and margin origins,
plus column and paragraph origins on the applicable axes. The body lays out
square and top/bottom wrapping and front/behind overlays. Format → Picture
placement edits those modes and offsets. Native and DOCX store supported
placement, and the real Skia output draws it. Layout inspection records resolved
boxes and reports placements it could not model.

Microsoft Word 16.0.20625 produced the authoritative PDFs below. Wordforge
used its normal PDF renderer. PyMuPDF compared both outputs at 150, 200 and
300 DPI after integrating the cell-anchor fallback and oversized kept-row
changes. All five still show visual differences.

| Expanded fixture | Word pages | Wordforge pages | SSIM at 150 DPI |
| --- | ---: | ---: | ---: |
| Overlay | 3 | 3 | 0.48 |
| Square | 9 | 10 | 0.56 |
| Top/bottom | 12 | 12 | 0.55 |
| Tight contour | 9 | 11 | 0.55 |
| Anchor with table | 22 | 23 | 0.48 |

The comparison flags line breaking, baseline placement and pagination. Tight
and through contours, one-sided wrapping, and anchored placement in cells
display inline and preserve the unsupported original for an unchanged DOCX save.
Wrap that reaches text before its anchor, and wrap that moves the first anchor
line to a subsequent page, remain layout limitations. These results provide
partial Word verification only.
