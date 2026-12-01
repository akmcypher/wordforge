# Table geometry, 0.6.20 (2026-12-01)

## Root causes and scope

The table engine used fixed 4 pt padding and a 24 pt minimum row height for every
document, omitted DOCX row-height and vertical-alignment properties, and could
not represent exact-height overflow. Word-native measurements distinguish each
of these causes from font or paragraph spacing. Native defaults remain unchanged
for older documents; DOCX resolves its own defaults and inherited properties.

One shared model now stores table padding, sparse cell padding/alignment
overrides and automatic/minimum/exact row rules. Layout uses these values for
wrapping, baseline placement and row sizing, including merged cells. Exact rows
remain fixed and clip overflow in the real renderer, with text retained in the
model. Incremental keys include the geometry. The inspector reports clipping.
New Table controls edit the geometry in one undoable operation. Structural row
and column edits move the metadata with their cells. WFG22 stores these additions;
old native versions remain readable and default-only documents keep older versions.

Further Word measurements confirmed shared maximum top insets across each row
and no synthetic gap between a table and the following paragraph. A wrapping
five-line paragraph fixture confirmed a 3+2 page split; Wordforge had reserved
the final three unnecessarily and split 2+3. The fix reserves three only at a
segment's start. The regression failed before the change and passes afterward;
the six existing widow/orphan tests also pass.

## Word references

Microsoft Word 16.0.20625 on Windows 11 10.0.26300 ARM64, locale en-IN.
Seven Word-created 2-by-2 table fixtures cover default/custom padding, minimum
and exact 50 pt row heights, centre/bottom alignment and overflowing exact rows.
Arial 12 pt, single spacing, no paragraph before/after, 72 pt page margins.

COM reported default top padding 0 pt and horizontal padding 5.4 pt. First text
tops were 72 pt for top alignment, 90 pt for centre and 108 pt for bottom in a
50 pt row. The custom-padding fixture reported 87 pt. Word's native PDF export
is the only reference. Seven checksummed manifests verify, with environment and
font inventory. Artifacts remain under `out/slice-0620/`.

Before/after comparisons use the same PyMuPDF rasteriser at 150/200/300 DPI, with
no positional normalisation.

| Seven table fixtures, mean | 0.6.19 | 0.6.20 |
|---|---:|---:|
| Baseline p95, pt | 31.3291 | 0.4626 |
| Lowest-page SSIM at 150 DPI | 0.9946 | 0.9993 |
| Matching page counts | 7/7 | 7/7 |
| Font, line-start and page assignment agreement | 100% | 100% |

All seven retain only the known PDF page-geometry category after the fixes.
This category keeps their automated severity critical; it is not suppressed.
The additional following-body fixture improves from 7.561 to 0.439 pt baseline
p95 after removing the synthetic gap (comparison against the intermediate build
with corrected cell geometry). Its SSIM150 rises from 0.9967 to 0.9990.

The wrapped widow fixture improves word page agreement from 83.33% to 100%,
baseline p95 from 13.322 to 0.478 pt and SSIM150 from 0.9246 to 0.9630. Both
tools have two pages, illustrating why page count alone cannot certify layout.
The rendering category remains on this small-page fixture; no threshold is
relaxed to hide the residual offset.

Permanent regressions cover geometry/undo/structural edits, inherited/direct
DOCX properties, WFG22 and old-reader-version selection, exact-height clipping,
fully clipped hit-testing, mixed-selection edits, incremental/fresh agreement,
row-shared insets, table-to-body spacing and the measured widow split.

## Validation

All six CTest suites pass on Windows ARM64 (153.71 seconds) and Ubuntu ARM64
through WSL (38.06 seconds). All 13 Python tests pass, all 41 matrix entries
validate, and the Word reference manifests verify.
Independent static review identified three integration issues (native style
serialization, mixed-selection overwrites and clipped-cell targeting); each was
fixed with regression coverage. The follow-up static review found no further
actionable issues in those fixes or the widow reservation change.

The 114-document corpus was rendered by 0.6.19 and the new frozen tool and
compared with the same verified Word reference set. All 114 round-trips report
zero warnings. This corpus remeasurement is geometry only; full-corpus pixel
comparison was not repeated.

| Corpus measure | 0.6.19 | 0.6.20 |
|---|---:|---:|
| Matching Word page counts | 111/114 | 112/114 |
| Median document baseline p95, pt | 3.3005 | 1.8355 |
| Mean document baseline p95, pt | 30.0940 | 18.5592 |
| Warning documents | 0 | 0 |

34 documents improve by more than 0.1 pt baseline p95, one worsens. 067-long now
has Word's 20 pages instead of 21. Remaining page-count mismatches: 068-long
(Word 20, Wordforge 21) and 111-headings+toc+spacing+character (Word 2, Wordforge 3).
089-headings+footnotes+table+spacing worsens from 38.134 to 43.730 pt p95 with
two pages in both. Its remaining failure is classified as pagination with note
reservation/table placement; no fixture-specific exception was added. It must
be investigated further rather than hidden by aggregate improvement.

## Limits

Rows still do not split across pages. Floating/nested tables, nonzero cell
spacing, table alignment/indent/width semantics, borders and table styles have
remaining limitations. Whole-point PDF page boxes remain. Long-document text
pitch and any remaining pagination mismatches require further measurement;
this increment does not assert full Word visual parity.
No feature is round-trip certified.
