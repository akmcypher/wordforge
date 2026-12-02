# Table pagination against Microsoft Word

Microsoft Word 16.0.20625 exported five controlled DOCX fixtures on Windows 11
ARM64 build 26300. Generate the fixtures with
`python tools/fidelity/table_pagination_fixtures.py --out <directory>` and use
`word-reference.ps1` to record Word PDFs, manifests and document facts.

The Wordforge candidate used the real layout and PDF renderer. PyMuPDF compared
both PDFs at 150, 200 and 300 DPI. The candidate matched the Word page counts in
all five fixtures and placed all 675 matched words on the same pages. Matched
line-start and font agreement were 100% on these fixtures.

| Fixture | Word and Wordforge pages | SSIM at 150 DPI |
| --- | ---: | ---: |
| Unsplittable rows | 3 | 0.63 |
| Headers with a split body row | 5 | 0.65 |
| Two repeating header rows | 5 | 0.53 |
| Two populated cells continuing | 4 | 0.47 |
| Tall row with a short adjacent cell | 4 | 0.70 |

Reapplying row insets on continuation fragments resolved the observed word-to-page
mismatch in the combined fixture. Comparisons still flag horizontal position
(Word offsets the table border left of the body margin in these fixtures) and
vertical metrics. The visual severity remains critical. This evidence covers the
tested simple rows and leading headers. Vertical merge groups still paginate
intact. Different cell line pitches, oversized headers, and table notes need
broader Word coverage. No round-trip certification is claimed.

The separate expansion generated 400 inputs across 20 families with
`expand_word_corpus.py`. Word produced 396 expanded references that passed
checksum verification on the first pass and four on retry, for 514 verified
references including the original 114. The first integrated candidate rendered
484 of the 514 and matched Word's page count in 404. All 30 render failures
involved a row taller than the page. The follow-up starts ordinary oversized
kept rows in a fresh writing area and continues their text across pages.

The updated PDF geometry run completed 514 of 514 with no render errors.
Wordforge and Word had matching page counts in 405 documents. The corpus
pixel comparison covered the five table fixtures above and five floating
picture fixtures at 150, 200 and 300 DPI.

| Corpus subset | Documents with matching page counts |
| --- | ---: |
| Original | 112 / 114 |
| Row splitting | 46 / 80 |
| Repeating headers | 63 / 80 |
| Floating pictures | 92 / 120 |
| Preservation | 92 / 120 |

Oversized kept rows account for 20 of the page-count mismatches. In
`expanded-split-oversize-g0-v0`, both renderers start the long second row on
page 2. The Word PDF starts row 3 on page 3. Wordforge continues the text of
row 2 through page 39. Total page counts are 22 in Word and 60 in Wordforge.
This is a pagination difference in how oversized kept rows are handled.
